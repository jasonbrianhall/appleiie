// main_sdl.cpp - SDL3 frontend (Linux/Windows/macOS desktop and MS-DOS via
// SDL3's DOS port: VESA/VGA video, Sound Blaster, keyboard, gameport).
//
// The Apple screen (560x384) is put straight on the window surface (there is
// no SDL renderer on DOS). Disks are chosen with a built-in file browser.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "charset.h"
#include "emulator.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

std::ofstream debugLog;

#ifdef __DJGPP__
static const bool IS_DOS = true;
#else
static const bool IS_DOS = false;
#endif

static const int FBW = AppleIIVideo::FB_WIDTH, FBH = AppleIIVideo::FB_HEIGHT;

static Emulator* emu = nullptr;
static SDL_Window* window = nullptr;
static SDL_Surface* fbSurface = nullptr;   // wraps the emulator framebuffer
static SDL_AudioStream* audio = nullptr;
static SDL_Joystick* joystick = nullptr;
static bool quitRequested = false;
static bool needClear = true;

static double wallClock() { return SDL_GetTicksNS() / 1e9; }

// ---------------------------------------------------------------------------
// On-screen text (80x24 grid of 7x16 cells over the framebuffer)

static void drawChar(int col, int row, char ch, uint32_t fg, uint32_t bg) {
    if (col < 0 || col >= 80 || row < 0 || row >= 24) return;
    unsigned c = (unsigned char)ch;
    if (c < 0x20 || c > 0x7F) c = '?';
    const uint8_t* glyph = CHARSET[c - 0x20];
    uint32_t* fb = emu->video.framebuffer;
    for (int y = 0; y < 16; y++) {
        uint8_t bits = glyph[y >> 1];
        uint32_t* p = &fb[(row * 16 + y) * FBW + col * 7];
        for (int x = 0; x < 7; x++) p[x] = ((bits >> x) & 1) ? fg : bg;
    }
}

static void drawText(int col, int row, const std::string& s, uint32_t fg = 0xFFFFFF, uint32_t bg = 0x202060) {
    for (size_t i = 0; i < s.size(); i++) drawChar(col + (int)i, row, s[i], fg, bg);
}

static std::string fit(const std::string& s, size_t width) {
    if (s.size() <= width) return s + std::string(width - s.size(), ' ');
    return s.substr(0, width);
}

// Transient message on the bottom line
static std::string osdText;
static double osdUntil = 0;
static void message(const std::string& s, double seconds = 2.5) {
    osdText = s;
    osdUntil = wallClock() + seconds;
    SDL_Log("%s", s.c_str());
}

// ---------------------------------------------------------------------------
// Disk file browser

struct Browser {
    bool open = false;
    int drive = 0;
    std::string dir = ".";
    struct Entry { std::string name; bool isDir; };
    std::vector<Entry> entries;
    int sel = 0, top = 0;
} browser;

static bool isDiskImage(const std::string& name) {
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = name.substr(dot + 1);
    for (char& c : e) c = (char)tolower((unsigned char)c);
    return e == "dsk" || e == "do" || e == "po" || e == "nib" || e == "woz";
}

static std::string joinPath(const std::string& dir, const std::string& name) {
    if (dir.empty() || dir == ".") return name;
    char last = dir.back();
    return (last == '/' || last == '\\' || last == ':') ? dir + name : dir + "/" + name;
}

static SDL_EnumerationResult SDLCALL enumCb(void* ud, const char* dirname, const char* fname) {
    std::vector<Browser::Entry>* list = (std::vector<Browser::Entry>*)ud;
    std::string name = fname;
    if (name == "." || name == "..") return SDL_ENUM_CONTINUE;
    std::string full = std::string(dirname) + name;
    SDL_PathInfo info;
    bool isDir = SDL_GetPathInfo(full.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
    if (isDir || isDiskImage(name)) list->push_back({name, isDir});
    return SDL_ENUM_CONTINUE;
}

static void browserLoad(const std::string& dir) {
    browser.dir = dir;
    browser.entries.clear();
    browser.entries.push_back({"..", true});
    std::vector<Browser::Entry> found;
    SDL_EnumerateDirectory(dir.c_str(), enumCb, &found);
    std::sort(found.begin(), found.end(), [](const Browser::Entry& a, const Browser::Entry& b) {
        if (a.isDir != b.isDir) return a.isDir;
        return SDL_strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    browser.entries.insert(browser.entries.end(), found.begin(), found.end());
    browser.sel = browser.entries.size() > 1 ? 1 : 0;
    browser.top = 0;
}

static void browserOpen(int drive) {
    browser.open = true;
    browser.drive = drive;
    browserLoad(browser.dir);
}

static std::string parentDir(const std::string& dir) {
    if (dir == ".") return "..";
    size_t slash = dir.find_last_of("/\\");
    std::string last = slash == std::string::npos ? dir : dir.substr(slash + 1);
    if (last == "..") return dir + "/..";
    return slash == std::string::npos ? "." : dir.substr(0, slash);
}

static void browserActivate() {
    if (browser.entries.empty()) return;
    const Browser::Entry& e = browser.entries[browser.sel];
    if (e.isDir) {
        browserLoad(e.name == ".." ? parentDir(browser.dir) : joinPath(browser.dir, e.name));
        return;
    }
    std::string path = joinPath(browser.dir, e.name);
    if (emu->disk.loadDisk(browser.drive, path))
        message("Drive " + std::to_string(browser.drive + 1) + ": " + e.name);
    else
        message("Could not load " + e.name);
    browser.open = false;
    needClear = true;
}

static void browserKey(SDL_Keycode k) {
    int n = (int)browser.entries.size();
    const int ROWS = 18;
    switch (k) {
    case SDLK_ESCAPE: browser.open = false; needClear = true; return;
    case SDLK_UP: browser.sel = std::max(0, browser.sel - 1); break;
    case SDLK_DOWN: browser.sel = std::min(n - 1, browser.sel + 1); break;
    case SDLK_PAGEUP: browser.sel = std::max(0, browser.sel - ROWS); break;
    case SDLK_PAGEDOWN: browser.sel = std::min(n - 1, browser.sel + ROWS); break;
    case SDLK_HOME: browser.sel = 0; break;
    case SDLK_END: browser.sel = n - 1; break;
    case SDLK_RETURN: case SDLK_KP_ENTER: browserActivate(); return;
    case SDLK_BACKSPACE: browserLoad(parentDir(browser.dir)); return;
    case SDLK_DELETE:
        emu->disk.eject(browser.drive);
        message("Drive " + std::to_string(browser.drive + 1) + " ejected");
        browser.open = false;
        needClear = true;
        return;
    default:
        if (k >= 'a' && k <= 'z') {  // jump to the next entry starting with that letter
            for (int i = 1; i <= n; i++) {
                int j = (browser.sel + i) % n;
                if (tolower((unsigned char)browser.entries[j].name[0]) == (int)k) { browser.sel = j; break; }
            }
        }
    }
    if (browser.sel < browser.top) browser.top = browser.sel;
    if (browser.sel >= browser.top + ROWS) browser.top = browser.sel - ROWS + 1;
}

static void browserDraw() {
    const int ROWS = 18, X = 10, W = 60;
    const uint32_t BG = 0x202060, HI = 0xFFFF80;
    drawText(X, 1, fit(" Insert disk in drive " + std::to_string(browser.drive + 1), W), HI);
    drawText(X, 2, fit(" " + browser.dir, W), 0xC0C0FF);
    drawText(X, 3, std::string(W, ' '));
    for (int i = 0; i < ROWS; i++) {
        int idx = browser.top + i;
        std::string line;
        if (idx < (int)browser.entries.size()) {
            const Browser::Entry& e = browser.entries[idx];
            line = e.isDir ? " [" + e.name + "]" : " " + e.name;
        }
        bool sel = idx == browser.sel;
        drawText(X, 4 + i, fit(line, W), sel ? BG : 0xFFFFFF, sel ? 0xFFFFFF : BG);
    }
    drawText(X, 22, fit(" Enter: insert   Esc: cancel   Del: eject   Bksp: up", W), HI);
}

// ---------------------------------------------------------------------------
// Video output

static bool screenIndexed = false;
static SDL_Rect dest;

#ifdef __DJGPP__
// Pick a fullscreen mode: APPLE_VIDEO=WxHxBPP if set, otherwise the smallest
// hicolor mode of at least 560x384 (640x480), else VGA mode 13h (picture halved).
static const SDL_DisplayMode* pickDosMode() {
    int count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &count);
    if (!modes || count == 0) return nullptr;
    int ww = 0, wh = 0, wb = 0;
    const char* env = getenv("APPLE_VIDEO");
    if (env) sscanf(env, "%dx%dx%d", &ww, &wh, &wb);
    const SDL_DisplayMode* best = nullptr;
    long bestScore = -1;
    for (int i = 0; i < count; i++) {
        const SDL_DisplayMode* m = modes[i];
        int bpp = SDL_BITSPERPIXEL(m->format);
        bool indexed = SDL_ISPIXELFORMAT_INDEXED(m->format);
        if (indexed && (m->w != 320 || m->h != 200)) continue;
        long score;
        if (ww > 0) {
            score = 100000 - labs((long)m->w * m->h - (long)ww * wh) / 16;
            if (m->w == ww && m->h == wh) score += 100000;
            if (wb && bpp == wb) score += 50000;
        } else {
            score = indexed ? 0 : 1000000;
            if (!indexed && m->w >= FBW && m->h >= FBH) score += 200000;
            score += 100000 - ((long)m->w * m->h) / 16;
            if (bpp == 16) score += 3;  // least to copy
            else if (bpp == 15) score += 2;
            else if (bpp == 32) score += 1;
        }
        if (score > bestScore) { bestScore = score; best = m; }
    }
    static SDL_DisplayMode chosen;
    if (best) chosen = *best;
    SDL_free(modes);
    return best ? &chosen : nullptr;
}
#endif

static bool createWindow(bool fullscreen) {
#ifdef __DJGPP__
    (void)fullscreen;
    const SDL_DisplayMode* mode = pickDosMode();
    int w = mode ? mode->w : 640, h = mode ? mode->h : 480;
    window = SDL_CreateWindow("Apple IIe", w, h, SDL_WINDOW_FULLSCREEN);
    if (!window) return false;
    if (mode) SDL_SetWindowFullscreenMode(window, mode);
    SDL_SyncWindow(window);
#else
    window = SDL_CreateWindow("Apple IIe", FBW * 2, FBH * 2,
                              SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
    if (!window) return false;
#endif
    SDL_Surface* screen = SDL_GetWindowSurface(window);
    if (!screen) return false;
    screenIndexed = SDL_ISPIXELFORMAT_INDEXED(screen->format);
    if (screenIndexed) {
        SDL_Surface* internal = (SDL_Surface*)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                                    "SDL.internal.window.surface", nullptr);
        SDL_Palette* pal = internal ? SDL_GetSurfacePalette(internal) : nullptr;
        if (pal) SDL_SetSurfacePalette(screen, pal);
        else if (!SDL_GetSurfacePalette(screen)) SDL_CreateSurfacePalette(screen);
    }
    SDL_Log("Video: %dx%d, %d bits%s", screen->w, screen->h, SDL_BITSPERPIXEL(screen->format),
            screenIndexed ? " (VGA mode 13h)" : "");
    return true;
}

// 8-bit modes: the picture is halved to 280x192 and colours get palette
// slots as they appear (the Apple only shows a few dozen distinct colours).
static void presentIndexed(SDL_Surface* screen) {
    static uint32_t key[256];
    static int used = 0;
    static bool dirty = true;
    auto indexOf = [&](uint32_t c) -> uint8_t {
        for (int i = 0; i < used; i++)
            if (key[i] == c) return (uint8_t)i;
        if (used == 256) used = 1;  // palette full: start over (rare)
        key[used] = c;
        dirty = true;
        return (uint8_t)used++;
    };
    if (used == 0) { key[0] = 0; used = 1; }
    int ox = (screen->w - FBW / 2) / 2, oy = (screen->h - FBH / 2) / 2;
    const uint32_t* fb = emu->video.framebuffer;
    uint8_t* row = (uint8_t*)screen->pixels + oy * screen->pitch + ox;
    for (int y = 0; y < FBH / 2; y++, row += screen->pitch) {
        const uint32_t* src = &fb[(y * 2) * FBW];
        for (int x = 0; x < FBW / 2; x++) row[x] = indexOf(src[x * 2] & 0xFFFFFF);
    }
    if (dirty) {
        SDL_Color pal[256];
        for (int i = 0; i < used; i++) {
            pal[i].r = key[i] >> 16; pal[i].g = key[i] >> 8; pal[i].b = key[i]; pal[i].a = 255;
        }
        SDL_Palette* p = SDL_GetSurfacePalette(screen);
        if (p) SDL_SetPaletteColors(p, pal, 0, used);
        dirty = false;
    }
}

static void present() {
    SDL_Surface* screen = SDL_GetWindowSurface(window);
    if (!screen) return;
    if (needClear) {
        SDL_FillSurfaceRect(screen, nullptr, 0);
        needClear = false;
    }
    if (screenIndexed) {
        presentIndexed(screen);
    } else {
        // Largest whole-number scale that fits; shrink to fit if even 1x is too big
        int scale = std::min(screen->w / FBW, screen->h / FBH);
        if (scale >= 1) {
            dest.w = FBW * scale;
            dest.h = FBH * scale;
        } else {
            double s = std::min((double)screen->w / FBW, (double)screen->h / FBH);
            dest.w = (int)(FBW * s);
            dest.h = (int)(FBH * s);
        }
        dest.x = (screen->w - dest.w) / 2;
        dest.y = (screen->h - dest.h) / 2;
        if (dest.w == FBW && dest.h == FBH)
            SDL_BlitSurface(fbSurface, nullptr, screen, &dest);
        else
            SDL_BlitSurfaceScaled(fbSurface, nullptr, screen, &dest,
                                  scale >= 1 ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
    }
    SDL_UpdateWindowSurface(window);
}

static void renderFrame() {
    emu->video.render(emu->frameCount());
    if (browser.open) browserDraw();
    else if (wallClock() < osdUntil) drawText(0, 23, fit(" " + osdText, 80), 0xFFFF80, 0x202060);
}

static void saveScreenshot() {
    for (int i = 0; i < 10000; i++) {
        char name[32];
        SDL_snprintf(name, sizeof(name), "SNAP%04d.BMP", i);
        SDL_PathInfo info;
        if (SDL_GetPathInfo(name, &info)) continue;
        emu->video.render(emu->frameCount());
        if (SDL_SaveBMP(fbSurface, name)) message(std::string("Saved ") + name);
        else message(std::string("Screenshot failed: ") + SDL_GetError());
        return;
    }
}

// ---------------------------------------------------------------------------
// Keyboard

static int keysHeld = 0;

static int appleKeyFor(const SDL_KeyboardEvent& k) {
    switch (k.key) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return 0x0D;
    case SDLK_BACKSPACE: case SDLK_LEFT: return 0x08;
    case SDLK_RIGHT: return 0x15;
    case SDLK_UP: return 0x0B;
    case SDLK_DOWN: return 0x0A;
    case SDLK_ESCAPE: return 0x1B;
    case SDLK_TAB: return 0x09;
    case SDLK_DELETE: return 0x7F;
    }
    // Use the unshifted key and apply Shift ourselves (US layout), so the
    // result is the same on every platform, DOS included.
    SDL_Keycode base = SDL_GetKeyFromScancode(k.scancode, SDL_KMOD_NONE, false);
    if (base < 0x20 || base > 0x7E) return -1;
    int c = (int)base;
    bool shift = (k.mod & SDL_KMOD_SHIFT) != 0;
    if (c >= 'a' && c <= 'z') {
        if (shift) c -= 32;
    } else if (shift) {
        static const char* plain = "1234567890-=[]\\;',./`";
        static const char* shifted = "!@#$%^&*()_+{}|:\"<>?~";
        const char* p = strchr(plain, c);
        if (p) c = shifted[p - plain];
    }
    if (k.mod & SDL_KMOD_CTRL) {
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= '@' && c <= '_') return c & 0x1F;
        return -1;
    }
    return c;
}

static void toggleFullscreen() {
    if (IS_DOS) return;
    bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(window, !fs);
    needClear = true;
}

static void showHelp() {
    message("F3/F4 disk 1/2  F5 monitor  F6 scanlines  F8 warp  F9 mute  F10 snap  F12 reset  Ctrl+Q quit", 6);
}

static void onKeyDown(const SDL_KeyboardEvent& k) {
    Emulator& e = *emu;
    if (browser.open) {
        browserKey(k.key);
        return;
    }
    bool ctrl = k.mod & SDL_KMOD_CTRL, shift = k.mod & SDL_KMOD_SHIFT, alt = k.mod & SDL_KMOD_ALT;
    switch (k.key) {
    case SDLK_F1: showHelp(); return;
    case SDLK_F3: browserOpen(0); return;
    case SDLK_F4: browserOpen(1); return;
    case SDLK_F5: {
        static const char* names[] = {"Color", "Green", "Amber", "White"};
        e.video.displayType = (AppleIIVideo::DisplayType)((e.video.displayType + 1) % 4);
        message(std::string(names[e.video.displayType]) + " monitor");
        return;
    }
    case SDLK_F6: e.video.scanlines = !e.video.scanlines; return;
    case SDLK_F8: e.warp = !e.warp; message(e.warp ? "Warp speed on" : "Warp speed off"); return;
    case SDLK_F9: e.speaker.muted = !e.speaker.muted; message(e.speaker.muted ? "Sound off" : "Sound on"); return;
    case SDLK_F10: saveScreenshot(); return;
    case SDLK_F11: toggleFullscreen(); return;
    case SDLK_F12:
        if (ctrl || shift) { e.powerCycle(); message("Power cycle"); }
        else e.ctrlReset();
        return;
    case SDLK_INSERT:
        if (shift && SDL_HasClipboardText()) {
            char* t = SDL_GetClipboardText();
            e.typeText(t);
            SDL_free(t);
        }
        return;
    case SDLK_CAPSLOCK:
        e.capsLock = !e.capsLock;
        message(e.capsLock ? "Caps lock on" : "Caps lock off");
        return;
    case SDLK_LALT: case SDLK_LGUI: e.appleKey[0] = true; return;
    case SDLK_RALT: case SDLK_RGUI: e.appleKey[1] = true; return;
    case SDLK_RETURN:
        if (alt) { toggleFullscreen(); return; }
        break;
    }
    if (ctrl && k.key == SDLK_Q) {
        quitRequested = true;
        return;
    }
    int c = appleKeyFor(k);
    if (c < 0) return;
    e.pressKey(e.applyCaps((uint8_t)c));
    if (!k.repeat) keysHeld++;
    e.keyboard.setKeyHeld(keysHeld > 0);
}

static void onKeyUp(const SDL_KeyboardEvent& k) {
    Emulator& e = *emu;
    switch (k.key) {
    case SDLK_LALT: case SDLK_LGUI: e.appleKey[0] = false; return;
    case SDLK_RALT: case SDLK_RGUI: e.appleKey[1] = false; return;
    }
    if (appleKeyFor(k) >= 0 && keysHeld > 0) keysHeld--;
    e.keyboard.setKeyHeld(keysHeld > 0);
}

// ---------------------------------------------------------------------------
// Joystick and audio

static void updateJoystick() {
    Emulator& e = *emu;
    e.joyConnected = joystick != nullptr;
    if (!joystick) return;
    int axes = SDL_GetNumJoystickAxes(joystick);
    for (int i = 0; i < 4; i++) {
        int v = i < axes ? SDL_GetJoystickAxis(joystick, i) : 0;
        e.joyPaddle[i] = (uint8_t)((v + 32768) * 255 / 65535);
    }
    int buttons = SDL_GetNumJoystickButtons(joystick);
    for (int i = 0; i < 3; i++) e.joyButton[i] = i < buttons && SDL_GetJoystickButton(joystick, i);
}

static void pumpAudio() {
    if (!audio) return;
    int16_t buf[1024];
    size_t n;
    while ((n = emu->speaker.readSamples(buf, 1024)) > 0)
        SDL_PutAudioStreamData(audio, buf, (int)(n * sizeof(int16_t)));
    // Keep latency bounded
    int maxBytes = emu->speaker.sampleRate() / 5 * (int)sizeof(int16_t);
    if (SDL_GetAudioStreamQueued(audio) > maxBytes) SDL_ClearAudioStream(audio);
}

static void startAudio() {
    int rate = IS_DOS ? 22050 : 44100;
    SDL_AudioSpec spec;
    spec.format = SDL_AUDIO_S16;
    spec.channels = 1;
    spec.freq = rate;
    audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!audio) {
        SDL_Log("No sound: %s", SDL_GetError());
        return;
    }
    emu->speaker.enableExternalOutput(rate);
    SDL_ResumeAudioStreamDevice(audio);
}

// ---------------------------------------------------------------------------

static void usage(const char* prog) {
    SDL_Log("Usage: %s [options] [rom.bin] [disk1] [disk2]\n"
            "  ROM defaults to APPLE2E.ROM (or APPLE2P.ROM / APPLE2.ROM) in this folder.\n"
            "  Disks: .dsk .do .po .nib .woz\n"
            "Options:\n"
            "  -wp            insert disks write-protected\n"
            "  -mono          green monochrome monitor\n"
            "  -nosound       no audio\n"
            "  -warp          start in warp speed\n"
            "  -fullscreen    start full screen (desktop)\n"
            "  -type TEXT     type TEXT after boot (\\n = Return, \\p = pause 1 s)\n"
            "  -input FILE    type the contents of FILE\n"
            "Keys: F1 help, F3/F4 insert disk, F5 monitor, F6 scanlines, F8 warp,\n"
            "      F9 mute, F10 screenshot, F11 full screen, F12 reset,\n"
            "      Ctrl+F12 power cycle, Alt = Open/Closed Apple, Ctrl+Q quit",
            prog);
}

static bool fileExists(const std::string& p) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(p.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

int main(int argc, char* argv[]) {
#ifdef __DJGPP__
    setvbuf(stdout, nullptr, _IONBF, 0);
#endif
    bool writeProtect = false, mono = false, noSound = false, warp = false, fullscreen = false;
    std::string rom, inputFile, typeText;
    std::vector<std::string> disks;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        std::string al = a;
        for (char& c : al) c = (char)tolower((unsigned char)c);
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (al == "-wp") writeProtect = true;
        else if (al == "-mono") mono = true;
        else if (al == "-nosound") noSound = true;
        else if (al == "-warp") warp = true;
        else if (al == "-fullscreen") fullscreen = true;
        else if (al == "-type") typeText = next();
        else if (al == "-input") inputFile = next();
        else if (al == "-h" || al == "-help" || al == "--help" || al == "/?") { usage(argv[0]); return 0; }
        else if (!a.empty() && a[0] == '-') { usage(argv[0]); return 1; }
        else if (rom.empty() && !isDiskImage(a)) rom = a;
        else disks.push_back(a);
    }
    if (rom.empty()) {
        for (const char* r : {"apple2e.rom", "APPLE2E.ROM", "apple2p.rom", "APPLE2P.ROM", "apple2.rom", "APPLE2.ROM"})
            if (fileExists(r)) { rom = r; break; }
    }
    if (rom.empty()) {
        usage(argv[0]);
        SDL_Log("No ROM found: put APPLE2E.ROM next to the program or name it on the command line.");
        return 1;
    }

    static Emulator e;
    emu = &e;
    e.wallClock = wallClock;
    if (!e.loadROM(rom)) return 1;
    for (size_t d = 0; d < disks.size() && d < 2; d++)
        if (!e.disk.loadDisk((int)d, disks[d], writeProtect))
            SDL_Log("Could not load disk %d: %s", (int)d + 1, disks[d].c_str());
    if (mono) e.video.displayType = AppleIIVideo::MONO_GREEN;
    e.warp = warp;
    e.powerCycle();
    if (!inputFile.empty()) {
        std::ifstream in(inputFile);
        if (in) e.typeText(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }
    if (!typeText.empty()) e.typeText(typeText);

    SDL_InitFlags flags = SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | (noSound ? 0 : SDL_INIT_AUDIO);
    if (!SDL_Init(flags)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    if (!createWindow(fullscreen)) {
        SDL_Log("Could not open the display: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    fbSurface = SDL_CreateSurfaceFrom(FBW, FBH, SDL_PIXELFORMAT_XRGB8888, e.video.framebuffer, FBW * 4);
    if (!noSound) startAudio();
    message("F1 for help", 3);

    // On DOS, drawing the screen is the expensive part: 30 frames a second.
    const double frameInterval = IS_DOS ? 1.0 / 30 : 1.0 / 60;
    double last = wallClock(), lastFrame = 0;
    std::string lastTitle;

    while (!quitRequested) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_EVENT_QUIT: quitRequested = true; break;
            case SDL_EVENT_KEY_DOWN: onKeyDown(ev.key); break;
            case SDL_EVENT_KEY_UP: onKeyUp(ev.key); break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                keysHeld = 0;
                e.keyboard.setKeyHeld(false);
                e.appleKey[0] = e.appleKey[1] = false;
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_RESIZED:
                needClear = true;
                break;
            case SDL_EVENT_JOYSTICK_ADDED:
                if (!joystick) {
                    joystick = SDL_OpenJoystick(ev.jdevice.which);
                    if (joystick) message(std::string("Joystick: ") + SDL_GetJoystickName(joystick));
                }
                break;
            case SDL_EVENT_JOYSTICK_REMOVED:
                if (joystick && SDL_GetJoystickID(joystick) == ev.jdevice.which) {
                    SDL_CloseJoystick(joystick);
                    joystick = nullptr;
                    message("Joystick disconnected");
                }
                break;
            }
        }

        double now = wallClock();
        double elapsed = now - last;
        last = now;
        updateJoystick();
        if (!browser.open) e.advance(elapsed, IS_DOS ? 0.02 : 0.010);
        pumpAudio();

        if (now - lastFrame >= frameInterval) {
            lastFrame = now;
            renderFrame();
            present();
            if (!IS_DOS) {
                std::string t = e.statusText();
                if (t != lastTitle) { SDL_SetWindowTitle(window, t.c_str()); lastTitle = t; }
            }
        }
        if (!e.fullSpeed()) SDL_Delay(IS_DOS ? 1 : 4);
    }

    e.disk.flushAll();
    if (audio) SDL_DestroyAudioStream(audio);
    if (joystick) SDL_CloseJoystick(joystick);
    SDL_DestroySurface(fbSurface);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
