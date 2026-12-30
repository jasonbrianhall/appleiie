// main_sdl.cpp - SDL3 frontend (Linux/Windows/macOS desktop and MS-DOS via
// SDL3's DOS port: VESA/VGA video, Sound Blaster, keyboard, gameport).
//
// The Apple screen (560x384) is put straight on the window surface (there is
// no SDL renderer on DOS). Menus and dialogs are drawn by sdl_gui.cpp
// (F10, or the mouse).

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "emulator.h"
#include "sdl_gui.h"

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
// Menus and dialogs (sdl_gui.cpp)

class Host : public GuiHost {
public:
    Emulator& emu() override { return *::emu; }
    void quit() override { quitRequested = true; }
    void screenshot() override;
    bool canPaste() override { return !IS_DOS; }
    void paste() override {
        if (SDL_HasClipboardText()) {
            char* t = SDL_GetClipboardText();
            ::emu->typeText(t);
            SDL_free(t);
        }
    }
    bool canFullscreen() override { return !IS_DOS; }
    bool isFullscreen() override { return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0; }
    void toggleFullscreen() override {
        SDL_SetWindowFullscreen(window, !isFullscreen());
        needClear = true;
    }
    bool drawsOwnCursor() override { return IS_DOS; }
    std::string joystickName() override { return joystick ? SDL_GetJoystickName(joystick) : ""; }
    std::string videoModeName() override {
        SDL_Surface* s = SDL_GetWindowSurface(window);
        if (!s) return "";
        return std::to_string(s->w) + "x" + std::to_string(s->h) + ", " +
               std::to_string(SDL_BITSPERPIXEL(s->format)) + "-bit\nClock: " + clockName();
    }
    static std::string clockName() {
        Uint64 hz = SDL_GetPerformanceFrequency();
        if (IS_DOS && hz == 1193180) return "PIT (uclock)";
        if (IS_DOS) {
            char buf[48];
            SDL_snprintf(buf, sizeof(buf), "CPU TSC, %.0f MHz", hz / 1e6);
            return buf;
        }
        return "SDL";
    }
};
static Host host;
static Gui* gui = nullptr;

static void message(const std::string& s) {
    SDL_Log("%s", s.c_str());
    if (gui) gui->toast(s, SDL_GetTicks());
}

static bool isDiskImage(const std::string& name) {
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = name.substr(dot + 1);
    for (char& c : e) c = (char)tolower((unsigned char)c);
    return e == "dsk" || e == "do" || e == "po" || e == "nib" || e == "woz";
}

// ---------------------------------------------------------------------------
// Video output

static bool screenIndexed = false;
static SDL_Rect dest;                 // where the picture is on the screen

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
#ifdef __DJGPP__
    // SDL's DOS driver draws its own mouse pointer onto the screen; the GUI
    // (sdl_gui.cpp) already draws one, so hide SDL's or there are two.
    SDL_HideCursor();
#endif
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
    dest = {ox, oy, FBW / 2, FBH / 2};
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

// The whole-number scale the picture is shown at (0: less than 1x)
static int pictureScale(SDL_Surface* screen) {
    return std::min(screen->w / FBW, screen->h / FBH);
}

// Desktop, picture shown 2x or more: the menus are drawn on a layer of
// their own at the window's resolution (sharp boxes, text rendered at that
// size, as in WarpNES) instead of on the 560x384 picture and blown up
static bool guiOnLayer() {
    if (IS_DOS || screenIndexed) return false;
    SDL_Surface* screen = SDL_GetWindowSurface(window);
    return screen && pictureScale(screen) >= 2;
}

// The menus are drawn at a whole-number scale (the largest that fits the
// picture) and stretched the rest of the way, so they line up with it
static void drawGuiLayer(SDL_Surface* screen) {
    static SDL_Surface* layer = nullptr;
    Uint32 now = SDL_GetTicks();
    if (!gui->showing(now)) return;
    int s = std::max(1, std::min(dest.w / Gui::W, dest.h / Gui::H));
    if (!layer || layer->w != Gui::W * s || layer->h != Gui::H * s) {
        if (layer) SDL_DestroySurface(layer);
        layer = SDL_CreateSurface(Gui::W * s, Gui::H * s, SDL_PIXELFORMAT_ARGB8888);
        if (!layer) return;
        SDL_SetSurfaceBlendMode(layer, SDL_BLENDMODE_BLEND);
    }
    if (layer->pitch != layer->w * 4) return;   // (never: 32-bit rows are not padded)
    memset(layer->pixels, 0, (size_t)layer->pitch * layer->h);
    gui->draw((uint32_t*)layer->pixels, s, now);
    if (layer->w == dest.w && layer->h == dest.h)
        SDL_BlitSurface(layer, nullptr, screen, &dest);
    else
        SDL_BlitSurfaceScaled(layer, nullptr, screen, &dest, SDL_SCALEMODE_LINEAR);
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
        // Fill the window (or the screen, full screen) keeping the shape.
        // Whole-number scales are drawn with square pixels; in between, the
        // picture is blown up to the next whole number with square pixels
        // and then smoothed down to fit, which keeps it sharp without
        // uneven rows.
        double s = std::min((double)screen->w / FBW, (double)screen->h / FBH);
        if (IS_DOS && s >= 1) s = (int)s;   // DOS: whole numbers only (speed)
        dest.w = (int)(FBW * s);
        dest.h = (int)(FBH * s);
        dest.x = (screen->w - dest.w) / 2;
        dest.y = (screen->h - dest.h) / 2;
        int whole = (int)s;
        if (dest.w == FBW && dest.h == FBH) {
            SDL_BlitSurface(fbSurface, nullptr, screen, &dest);
        } else if (whole >= 1 && dest.w == FBW * whole && dest.h == FBH * whole) {
            SDL_BlitSurfaceScaled(fbSurface, nullptr, screen, &dest, SDL_SCALEMODE_NEAREST);
        } else if (s > 1) {
            static SDL_Surface* big = nullptr;
            int k = whole + 1;
            if (!big || big->w != FBW * k || big->h != FBH * k) {
                if (big) SDL_DestroySurface(big);
                big = SDL_CreateSurface(FBW * k, FBH * k, SDL_PIXELFORMAT_XRGB8888);
            }
            if (big) {
                SDL_BlitSurfaceScaled(fbSurface, nullptr, big, nullptr, SDL_SCALEMODE_NEAREST);
                SDL_BlitSurfaceScaled(big, nullptr, screen, &dest, SDL_SCALEMODE_LINEAR);
            } else {
                SDL_BlitSurfaceScaled(fbSurface, nullptr, screen, &dest, SDL_SCALEMODE_NEAREST);
            }
        } else {
            SDL_BlitSurfaceScaled(fbSurface, nullptr, screen, &dest, SDL_SCALEMODE_LINEAR);
        }
        if (guiOnLayer()) drawGuiLayer(screen);
    }
    SDL_UpdateWindowSurface(window);
}

static void renderFrame() {
    emu->video.render(emu->frameCount());
    if (!guiOnLayer()) gui->draw(emu->video.framebuffer, SDL_GetTicks());
}

void Host::screenshot() {
    for (int i = 0; i < 10000; i++) {
        char name[32];
        SDL_snprintf(name, sizeof(name), "SNAP%04d.BMP", i);
        SDL_PathInfo info;
        if (SDL_GetPathInfo(name, &info)) continue;
        ::emu->video.render(::emu->frameCount());
        if (SDL_SaveBMP(fbSurface, name)) message(std::string("Saved ") + name);
        else message(std::string("Screenshot failed: ") + SDL_GetError());
        return;
    }
}

// Window position -> GUI canvas (280x192) position
static void toCanvas(float wx, float wy, int& cx, int& cy) {
    if (dest.w <= 0 || dest.h <= 0) { cx = cy = 0; return; }
    cx = (int)((wx - dest.x) * Gui::W / dest.w);
    cy = (int)((wy - dest.y) * Gui::H / dest.h);
}

// Mouse joystick: where the pointer is over the picture is where the stick is
static void mouseJoystick(int cx, int cy) {
    emu->mousePaddle[0] = (uint8_t)std::max(0, std::min(255, cx * 255 / (Gui::W - 1)));
    emu->mousePaddle[1] = (uint8_t)std::max(0, std::min(255, cy * 255 / (Gui::H - 1)));
}

// ---------------------------------------------------------------------------
// Keyboard

static int keysHeld = 0;

// The numeric keypad as a joystick (Emulator::KP_...), or -1
static int keypadFor(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_KP_0: return Emulator::KP_0;
    case SDL_SCANCODE_KP_1: return Emulator::KP_1;
    case SDL_SCANCODE_KP_2: return Emulator::KP_2;
    case SDL_SCANCODE_KP_3: return Emulator::KP_3;
    case SDL_SCANCODE_KP_4: return Emulator::KP_4;
    case SDL_SCANCODE_KP_5: return Emulator::KP_5;
    case SDL_SCANCODE_KP_6: return Emulator::KP_6;
    case SDL_SCANCODE_KP_7: return Emulator::KP_7;
    case SDL_SCANCODE_KP_8: return Emulator::KP_8;
    case SDL_SCANCODE_KP_9: return Emulator::KP_9;
    case SDL_SCANCODE_KP_PERIOD: return Emulator::KP_DOT;
    case SDL_SCANCODE_KP_ENTER: return Emulator::KP_ENTER;
    default: return -1;
    }
}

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

static void onKeyDown(const SDL_KeyboardEvent& k) {
    Emulator& e = *emu;
    bool ctrl = k.mod & SDL_KMOD_CTRL, shift = k.mod & SDL_KMOD_SHIFT, alt = k.mod & SDL_KMOD_ALT;
    SDL_Keycode base = SDL_GetKeyFromScancode(k.scancode, SDL_KMOD_NONE, false);

    if (ctrl && k.scancode == SDL_SCANCODE_Q) {
        quitRequested = true;
        return;
    }
    if (gui->keyDown(k.scancode, (int)base, ctrl, shift, SDL_GetTicks())) return;
    if (e.keypadKey(keypadFor(k.scancode), true)) return;

    switch (k.scancode) {
    case SDL_SCANCODE_F1: gui->showKeys(); return;
    case SDL_SCANCODE_F2: gui->openStates(!shift); return;
    case SDL_SCANCODE_F7:
        if (shift) gui->backSeconds(5);
        else gui->openRewind();
        return;
    case SDL_SCANCODE_F3:
        if (ctrl) gui->swapDrives();
        else if (shift) gui->nextDisk(0);
        else gui->openDiskBrowser(0);
        return;
    case SDL_SCANCODE_F4:
        if (shift) gui->nextDisk(1);
        else gui->openDiskBrowser(1);
        return;
    case SDL_SCANCODE_F5: {
        static const char* names[] = {"Color", "Green", "Amber", "White"};
        e.video.displayType = (AppleIIVideo::DisplayType)((e.video.displayType + 1) % 4);
        message(std::string(names[e.video.displayType]) + " monitor");
        return;
    }
    case SDL_SCANCODE_F6: e.video.scanlines = !e.video.scanlines; return;
    case SDL_SCANCODE_F8: e.warp = !e.warp; message(e.warp ? "Warp speed on" : "Warp speed off"); return;
    case SDL_SCANCODE_F9: e.speaker.muted = !e.speaker.muted; message(e.speaker.muted ? "Sound off" : "Sound on"); return;
    case SDL_SCANCODE_F11: if (host.canFullscreen()) host.toggleFullscreen(); return;
    case SDL_SCANCODE_F12:
        if (ctrl || shift) { e.powerCycle(); message("Power cycle"); }
        else e.ctrlReset();
        return;
    case SDL_SCANCODE_INSERT:
        if (shift) host.paste();
        return;
    case SDL_SCANCODE_CAPSLOCK:
        e.capsLock = !e.capsLock;
        message(e.capsLock ? "Caps lock on" : "Caps lock off");
        return;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_LGUI: e.appleKey[0] = true; return;
    case SDL_SCANCODE_RALT: case SDL_SCANCODE_RGUI: e.appleKey[1] = true; return;
    case SDL_SCANCODE_RETURN:
        if (alt && host.canFullscreen()) { host.toggleFullscreen(); return; }
        break;
    default: break;
    }
    int c = appleKeyFor(k);
    if (c < 0) return;
    e.pressKey(e.applyCaps((uint8_t)c));
    if (!k.repeat) keysHeld++;
    e.keyboard.setKeyHeld(keysHeld > 0);
}

static void onKeyUp(const SDL_KeyboardEvent& k) {
    Emulator& e = *emu;
    int kp = keypadFor(k.scancode);
    if (kp >= 0 && e.keypadDown[kp]) {
        e.keypadDown[kp] = false;
        return;
    }
    switch (k.scancode) {
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_LGUI: e.appleKey[0] = false; return;
    case SDL_SCANCODE_RALT: case SDL_SCANCODE_RGUI: e.appleKey[1] = false; return;
    default: break;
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
    SDL_Log("Usage: %s [options] [rom.bin] [disk1] [disk2] [more disks...]\n"
            "  ROM defaults to APPLE2E.ROM (or APPLE2P.ROM / APPLE2.ROM) in this folder,\n"
            "  the program's folder, or the per-user folder (%%APPDATA%%\\appleiie on Windows).\n"
            "  With none, the built-in test ROM runs: DOS 3.3 disks boot, but there is no BASIC.\n"
            "  Disks: .dsk .do .po .nib .woz\n"
            "Options:\n"
            "  -wp            insert disks write-protected\n"
            "  -mono          green monochrome monitor\n"
            "  -nosound       no audio\n"
            "  -warp          start in warp speed\n"
            "  -fullscreen    start full screen (desktop)\n"
            "  -type TEXT     type TEXT after boot (\\n = Return, \\p = pause 1 s)\n"
            "  -input FILE    type the contents of FILE\n"
            "  -state FILE    start from a save state (.st1 ... .st4)\n"
            "  -joystick M    auto (gamepad, else the numeric keypad), gamepad,\n"
            "                 keypad, mouse or none\n"
            "Keys: F10 or right-click menus, F1 help, F2/Shift+F2 save/load state,\n"
            "      F3/F4 insert disk (Shift: next side, Ctrl+F3: swap drives), F5 monitor,\n"
            "      F6 scanlines, F7 rewind (Shift: back 5 s),\n"
            "      F8 warp, F9 mute, F11 full screen, F12 reset,\n"
            "      Ctrl+F12 power cycle, Alt = Open/Closed Apple, Ctrl+Q exit",
            prog);
}

static bool fileExists(const std::string& p) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(p.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

// Where to look for a ROM when none is given: the current folder, the
// program's folder, and (desktop) the per-user folder, e.g. %APPDATA%\appleiie
static std::vector<std::string> romFolders() {
    std::vector<std::string> dirs = {""};
    const char* base = SDL_GetBasePath();
    if (base && *base) dirs.push_back(base);
    if (!IS_DOS) {
        char* pref = SDL_GetPrefPath("", "appleiie");
        if (pref) {
            dirs.push_back(pref);
            SDL_free(pref);
        }
    }
    return dirs;
}

static std::string findRom() {
    for (const std::string& d : romFolders())
        for (const char* r : {"apple2e.rom", "APPLE2E.ROM", "apple2p.rom", "APPLE2P.ROM", "apple2.rom", "APPLE2.ROM"})
            if (fileExists(d + r)) return d + r;
    return "";
}

int main(int argc, char* argv[]) {
#ifdef __DJGPP__
    setvbuf(stdout, nullptr, _IONBF, 0);
#endif
    bool writeProtect = false, mono = false, noSound = false, warp = false, fullscreen = false;
    std::string rom, inputFile, typeText, stateFile, joyMode;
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
        else if (al == "-state") stateFile = next();
        else if (al == "-joystick") joyMode = next();
        else if (al == "-h" || al == "-help" || al == "--help" || al == "/?") { usage(argv[0]); return 0; }
        else if (!a.empty() && a[0] == '-') { usage(argv[0]); return 1; }
        else if (rom.empty() && !isDiskImage(a)) rom = a;
        else disks.push_back(a);
    }
    if (rom.empty()) rom = findRom();
    if (rom.empty()) {
        SDL_Log("No Apple II ROM found (APPLE2E.ROM, APPLE2P.ROM or APPLE2.ROM in this folder,\n"
                "the program's folder or the per-user folder): using the built-in test ROM");
    }

    static Emulator e;
    emu = &e;
    e.wallClock = wallClock;
    if (rom.empty()) e.loadBuiltinROM();
    else if (!e.loadROM(rom)) return 1;
    e.diskSet = disks;   // more than two: Shift+F3 goes through them
    for (size_t d = 0; d < disks.size() && d < 2; d++)
        if (!e.insertDisk((int)d, disks[d], writeProtect))
            SDL_Log("Could not load disk %d: %s", (int)d + 1, disks[d].c_str());
    if (mono) e.video.displayType = AppleIIVideo::MONO_GREEN;
    e.warp = warp;
    static const char* joyNames[] = {"auto", "gamepad", "keypad", "mouse", "none"};
    for (char& c : joyMode) c = (char)tolower((unsigned char)c);
    for (int m = 0; m <= Emulator::JOY_NONE; m++)
        if (joyMode == joyNames[m]) e.joyMode = (Emulator::JoyMode)m;
    if (!joyMode.empty() && e.joyMode == Emulator::JOY_AUTO && joyMode != "auto")
        SDL_Log("Unknown -joystick %s (auto, gamepad, keypad, mouse or none)", joyMode.c_str());
    e.powerCycle();
    // Save states: STATES next to the program on DOS, the per-user folder
    // elsewhere. Rewind: a snapshot every second, five minutes of them;
    // MS-DOS keeps less (DOS boxes often have 16-32 MB).
    if (IS_DOS) {
        e.stateFolder = "STATES";
        e.rewind.setLimits(1.0, 300, 8u << 20);
    } else {
        char* pref = SDL_GetPrefPath("", "appleiie");
        e.stateFolder = std::string(pref ? pref : "") + "states";
        if (pref) SDL_free(pref);
        e.rewind.setLimits(1.0, 300, 64u << 20);
    }
    if (!stateFile.empty()) {
        std::string err;
        if (!e.loadStateFile(stateFile, err)) SDL_Log("Could not load %s: %s", stateFile.c_str(), err.c_str());
    }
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
    static Gui g(host);
    gui = &g;
    message(e.builtinROM ? "No Apple ROM found: test ROM, no BASIC" : "F10 or right-click: menus");

    // On DOS, drawing the screen is the expensive part: 30 frames a second.
    const double frameInterval = IS_DOS ? 1.0 / 30 : 1.0 / 60;
    if (IS_DOS) SDL_Log("Clock: %s", Host::clockName().c_str());
    double last = wallClock(), lastFrame = -1;
    int passesSinceFrame = 0;
    std::string lastTitle;

    while (!quitRequested) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_EVENT_QUIT: quitRequested = true; break;
            case SDL_EVENT_KEY_DOWN: onKeyDown(ev.key); break;
            case SDL_EVENT_KEY_UP: onKeyUp(ev.key); break;
            case SDL_EVENT_MOUSE_MOTION: {
                int cx, cy;
                toCanvas(ev.motion.x, ev.motion.y, cx, cy);
                if (!gui->mouseMove(cx, cy, SDL_GetTicks()) && e.mouseIsJoystick()) mouseJoystick(cx, cy);
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                int cx, cy;
                bool down = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                toCanvas(ev.button.x, ev.button.y, cx, cy);
                if (!gui->mouseButton(cx, cy, ev.button.button, down, SDL_GetTicks()) && e.mouseIsJoystick()) {
                    if (ev.button.button == SDL_BUTTON_LEFT) e.mouseButton[0] = down;
                    if (ev.button.button == SDL_BUTTON_RIGHT) e.mouseButton[1] = down;
                }
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL:
                gui->mouseWheel(ev.wheel.y > 0 ? 1 : (ev.wheel.y < 0 ? -1 : 0), SDL_GetTicks());
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                e.releaseKeypad();
                e.mouseButton[0] = e.mouseButton[1] = false;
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
        if (!gui->active()) e.advance(elapsed, IS_DOS ? 0.02 : 0.010);
        pumpAudio();
        std::string diskWarning = e.disk.takeWarning();
        if (!diskWarning.empty()) gui->showMessage("Disk not fully saved", diskWarning);

        // Draw on time, or after enough passes even if the clock looks stuck
        if (now - lastFrame >= frameInterval || ++passesSinceFrame >= 200) {
            lastFrame = now;
            passesSinceFrame = 0;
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
