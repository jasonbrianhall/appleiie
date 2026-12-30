// sdl_gui.cpp - see sdl_gui.h. Look and feel follow WarpNES's SDLGui.cpp
// (https://github.com/jasonbrianhall/warpnes, MIT), including its DejaVu
// Sans Mono GUI font (GuiFontDejaVu.h, Bitstream Vera licence).

#include "sdl_gui.h"
#include "GuiFontDejaVu.h"
#include "emulator.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>

// ---------------------------------------------------------------- canvas

// The canvas being drawn on: Gui::W x Gui::H canvas pixels, each S x S
// real pixels. Over the Apple picture (560x384) S is 2; on a big window the
// desktop builds draw the GUI on its own layer at the window's resolution,
// so boxes stay sharp and the text is rendered at that size (DejaVu Sans
// Mono, a TrueType font) instead of being blown up. Pixels are ARGB: on the
// layer, alpha 0 is see-through.
static uint32_t* cv = nullptr;
static int S = 2, FBW = 560, FBH = 384;
static bool onLayer = false;   // drawing on a see-through layer, not over the picture

static const uint32_t C_FACE = 0xC0C0C0, C_LIGHT = 0xFFFFFF, C_SHADOW = 0x808080, C_DARK = 0x000000;
static const uint32_t C_TITLE = 0x000080, C_TEXT = 0x000000, C_WHITE = 0xFFFFFF, C_GRAY = 0x808080;
static const uint32_t C_DIR = 0x0000A0, C_ACCENT = 0xB00000;

static const int CHAR_W = 6, LINE_H = 10, BAR_H = 11;

static void fill(int x, int y, int w, int h, uint32_t c) {
    int x0 = std::max(0, x * S), y0 = std::max(0, y * S);
    int x1 = std::min(FBW, (x + w) * S), y1 = std::min(FBH, (y + h) * S);
    c |= 0xFF000000u;
    for (int py = y0; py < y1; py++) {
        uint32_t* row = cv + py * FBW;
        for (int px = x0; px < x1; px++) row[px] = c;
    }
}
static void hline(int x, int y, int w, uint32_t c) { fill(x, y, w, 1, c); }
static void vline(int x, int y, int h, uint32_t c) { fill(x, y, 1, h, c); }
static void pset(int x, int y, uint32_t c) { fill(x, y, 1, 1, c); }

static void bevel(int x, int y, int w, int h, bool raised) {
    uint32_t tl = raised ? C_LIGHT : C_SHADOW, br = raised ? C_DARK : C_LIGHT;
    hline(x, y, w, tl);
    vline(x, y, h, tl);
    hline(x, y + h - 1, w, br);
    vline(x + w - 1, y, h, br);
    if (raised) {
        hline(x + 1, y + h - 2, w - 2, C_SHADOW);
        vline(x + w - 2, y + 1, h - 2, C_SHADOW);
    }
}

static uint32_t mix(uint32_t d, uint32_t c, int a) {  // a/255 of c over d
    uint32_t r = (((d >> 16) & 255) * (255 - a) + ((c >> 16) & 255) * a) / 255;
    uint32_t g = (((d >> 8) & 255) * (255 - a) + ((c >> 8) & 255) * a) / 255;
    uint32_t b = ((d & 255) * (255 - a) + (c & 255) * a) / 255;
    return (r << 16) | (g << 8) | b;
}

// a/255 of colour c over pixel d; over a see-through pixel, c that opaque
static void blend(uint32_t& d, uint32_t c, int a) {
    if (onLayer && !(d >> 24)) d = ((uint32_t)a << 24) | (c & 0xFFFFFF);
    else d = 0xFF000000u | mix(d, c, a);
}

#ifndef __DJGPP__
// ---- DejaVu Sans Mono at any size (desktop), with stb_truetype; the same
// font and placement as WarpNES's menus
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "third_party/stb_truetype.h"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
#include "third_party/DejaVuMono.h"
#include <map>

struct GlyphImage { int x0 = 0, y0 = 0, w = 0, h = 0; std::vector<uint8_t> a; };
static std::vector<uint8_t> ttfData;
static stbtt_fontinfo ttf;
static int ttfState = 0;   // 0 not loaded yet, 1 ready, -1 failed

static bool loadTTF() {
    if (ttfState) return ttfState > 0;
    ttfState = -1;
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int map[256];
    for (int i = 0; i < 256; i++) map[i] = -1;
    for (int i = 0; i < 64; i++) map[(unsigned char)b64[i]] = i;
    ttfData.reserve(DEJAVU_REGULAR_FONT_ORIGINAL_SIZE);
    unsigned int acc = 0;
    int bits = 0;
    for (size_t i = 0; i < DEJAVU_REGULAR_FONT_B64_SIZE; i++) {
        int v = map[(unsigned char)DEJAVU_REGULAR_FONT_B64[i]];
        if (v < 0) continue;   // '=' padding
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) { bits -= 8; ttfData.push_back((uint8_t)(acc >> bits)); }
    }
    if (ttfData.size() != DEJAVU_REGULAR_FONT_ORIGINAL_SIZE) return false;
    if (!stbtt_InitFont(&ttf, ttfData.data(), stbtt_GetFontOffsetForIndex(ttfData.data(), 0))) return false;
    ttfState = 1;
    return true;
}

// The glyph for ch at scale s (a 6s x 10s cell), rendered once and kept
static const GlyphImage* ttfGlyph(unsigned char ch, int s) {
    static std::map<int, std::vector<GlyphImage>> cache;
    auto it = cache.find(s);
    if (it == cache.end()) {
        if (!loadTTF()) return nullptr;
        std::vector<GlyphImage> set(95);
        float sc = stbtt_ScaleForMappingEmToPixels(&ttf, 10.0f * s);
        for (int c = 33; c <= 126; c++) {
            GlyphImage& g = set[c - 32];
            int x1, y1;
            stbtt_GetCodepointBitmapBox(&ttf, c, sc, sc, &g.x0, &g.y0, &x1, &y1);
            g.w = x1 - g.x0;
            g.h = y1 - g.y0;
            if (g.w <= 0 || g.h <= 0) { g.w = g.h = 0; continue; }
            g.a.resize((size_t)g.w * g.h);
            stbtt_MakeCodepointBitmap(&ttf, g.a.data(), g.w, g.h, g.w, sc, sc, c);
        }
        it = cache.emplace(s, std::move(set)).first;
    }
    return &it->second[ch - 32];
}
#endif

// Text in the GUI font. y is the top of the 8-pixel glyph box (the 6x10
// cell starts a line above it, the baseline is at y + 7). Over the picture
// (S = 2) and on MS-DOS: the hinted bitmap font; larger: the TrueType font
// rendered at that size.
static void text(int x, int y, const std::string& s, uint32_t c) {
#ifndef __DJGPP__
    if (S > 2 && loadTTF()) {
        for (size_t i = 0; i < s.size(); i++, x += CHAR_W) {
            unsigned char ch = (unsigned char)s[i];
            if (ch == ' ') continue;
            if (ch < 33 || ch > 126) ch = '?';
            const GlyphImage* gl = ttfGlyph(ch, S);
            if (!gl || !gl->w) continue;
            int ox = x * S + gl->x0, oy = (y + 7) * S + gl->y0;
            for (int r = 0; r < gl->h; r++) {
                int py = oy + r;
                if (py < 0 || py >= FBH) continue;
                const uint8_t* src = &gl->a[(size_t)r * gl->w];
                uint32_t* row = cv + py * FBW;
                for (int k = 0; k < gl->w; k++) {
                    int a = src[k], px = ox + k;
                    if (!a || px < 0 || px >= FBW) continue;
                    blend(row[px], c, a);
                }
            }
        }
        return;
    }
#endif
    for (size_t i = 0; i < s.size(); i++, x += CHAR_W) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == ' ') continue;
        if (ch < 33 || ch > 126) ch = '?';
        const unsigned int* g = guiFont[ch - 32];
        for (int row = 0; row < GUI_FONT_H; row++) {
            unsigned int bits = g[row];
            for (int col = 0; col < GUI_FONT_W && bits; col++, bits >>= 3) {
                int a = bits & 7;
                if (!a) continue;
                int px = (x + col) * S, py = (y - 1 + row) * S;
                if (px < 0 || py < 0 || px + 1 >= FBW || py + 1 >= FBH) continue;
                for (int dy = 0; dy < S; dy++)
                    for (int dx = 0; dx < S; dx++) {
                        uint32_t& d = cv[(py + dy) * FBW + px + dx];
                        blend(d, c, a >= GUI_FONT_LEVELS ? 255 : a * 255 / GUI_FONT_LEVELS);
                    }
            }
        }
    }
}

static int textWidth(const std::string& s) { return (int)s.size() * CHAR_W; }

static std::string fitText(const std::string& s, int maxW, bool keepEnd = false) {
    int maxChars = maxW / CHAR_W;
    if ((int)s.size() <= maxChars) return s;
    if (maxChars <= 3) return s.substr(0, std::max(maxChars, 0));
    if (keepEnd) return "..." + s.substr(s.size() - (maxChars - 3));
    return s.substr(0, maxChars - 3) + "...";
}

static void window(int x, int y, int w, int h, const std::string& title) {
    fill(x, y, w, h, C_FACE);
    bevel(x, y, w, h, true);
    fill(x + 2, y + 2, w - 4, 10, C_TITLE);
    text(x + 4, y + 3, fitText(title, w - 8), C_WHITE);
}

static bool inside(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static const char* const cursorShape[] = {
    "1", "11", "121", "1221", "12221", "122221", "1222221", "12222221",
    "122222221", "1222211111", "1221221", "121 1221", "11  1221", "1    1221",
    "     1221", "      11",
};

static void drawCursor(int x, int y) {
    for (int r = 0; r < 16; r++)
        for (int c = 0; cursorShape[r][c]; c++) {
            char k = cursorShape[r][c];
            if (k == '1') pset(x + c, y + r, C_DARK);
            else if (k == '2') pset(x + c, y + r, C_WHITE);
        }
}

static void checkMark(int x, int y, uint32_t c) {
    static const char* shape[] = {"     1", "    11", "1  11 ", "1111  ", " 11   "};
    for (int r = 0; r < 5; r++)
        for (int k = 0; shape[r][k]; k++)
            if (shape[r][k] == '1') pset(x + k, y + r, c);
}

// An RGB565 picture (tw x th) into a canvas rectangle, drawn at full
// framebuffer resolution
static void blitThumb(int x, int y, int w, int h, const std::vector<uint16_t>& pic, int tw, int th) {
    if ((int)pic.size() < tw * th) {
        fill(x, y, w, h, 0x000000);
        return;
    }
    int x0 = x * S, y0 = y * S, dw = w * S, dh = h * S;
    for (int py = 0; py < dh; py++) {
        if (y0 + py < 0 || y0 + py >= FBH) continue;
        const uint16_t* src = &pic[(size_t)(py * th / dh) * tw];
        uint32_t* row = cv + (y0 + py) * FBW;
        for (int px = 0; px < dw; px++) {
            if (x0 + px < 0 || x0 + px >= FBW) continue;
            uint16_t c = src[px * tw / dw];
            uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
            row[x0 + px] = 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
        }
    }
}

struct Button {
    int x = 0, y = 0, w = 0, h = 0;
    std::string label;
    void set(int bx, int by, int bw, const std::string& l) { x = bx; y = by; w = bw; h = 13; label = l; }
    bool hit(int px, int py) const { return inside(px, py, x, y, w, h); }
    void draw() const {
        fill(x, y, w, h, C_FACE);
        bevel(x, y, w, h, true);
        std::string t = fitText(label, w - 4);
        text(x + (w - textWidth(t)) / 2, y + 3, t, C_TEXT);
    }
};

// ---------------------------------------------------------------- dialogs

enum class Result { Keep, Close };

class GuiDialog {
public:
    explicit GuiDialog(Gui& g) : gui(g) {}
    virtual ~GuiDialog() {}
    virtual void draw(uint32_t now) = 0;
    virtual Result key(int scancode, int keycode, bool ctrl, bool shift) = 0;
    virtual Result mouse(int x, int y, int button, bool down, uint32_t now) = 0;
    virtual Result wheel(int) { return Result::Keep; }
    Gui& gui;
};

class MessageDialog : public GuiDialog {
public:
    MessageDialog(Gui& g, const std::string& t, const std::string& body) : GuiDialog(g), title(t) {
        size_t p = 0;
        const size_t maxChars = (Gui::W - 24) / CHAR_W;
        while (p <= body.size()) {
            size_t n = body.find('\n', p);
            if (n == std::string::npos) n = body.size();
            // Wrap long lines at spaces
            std::string line = body.substr(p, n - p);
            while (line.size() > maxChars) {
                size_t cut = line.rfind(' ', maxChars);
                if (cut == std::string::npos || cut == 0) cut = maxChars;
                lines.push_back(line.substr(0, cut));
                line = line.substr(cut + (line[cut] == ' ' ? 1 : 0));
            }
            lines.push_back(line);
            p = n + 1;
        }
        int tw = textWidth(title) + 16;
        for (auto& l : lines) tw = std::max(tw, textWidth(l) + 16);
        w = std::min(Gui::W - 8, std::max(tw, 90));
        // Never taller than the screen below the menu bar, so OK stays visible
        const int maxLines = (Gui::H - BAR_H - 2 - 16 - 22) / LINE_H;
        if ((int)lines.size() > maxLines) {
            lines.resize(maxLines);
            lines.back() = "...";
        }
        h = 16 + (int)lines.size() * LINE_H + 22;
        x = (Gui::W - w) / 2;
        y = std::max(BAR_H + 2, (Gui::H - h) / 2);
        ok.set(x + (w - 50) / 2, y + h - 18, 50, "OK");
    }
    void draw(uint32_t) override {
        window(x, y, w, h, title);
        for (size_t i = 0; i < lines.size(); i++) text(x + 8, y + 16 + (int)i * LINE_H, fitText(lines[i], w - 12), C_TEXT);
        ok.draw();
    }
    Result key(int sc, int, bool, bool) override {
        return (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER ||
                sc == SDL_SCANCODE_SPACE) ? Result::Close : Result::Keep;
    }
    Result mouse(int mx, int my, int button, bool down, uint32_t) override {
        return (button == 1 && !down && ok.hit(mx, my)) ? Result::Close : Result::Keep;
    }

private:
    std::string title;
    std::vector<std::string> lines;
    int x, y, w, h;
    Button ok;
};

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

static std::string parentDir(const std::string& dir) {
    if (dir == ".") return "..";
    size_t slash = dir.find_last_of("/\\");
    std::string last = slash == std::string::npos ? dir : dir.substr(slash + 1);
    if (last == "..") return dir + "/..";
    return slash == std::string::npos ? "." : dir.substr(0, slash);
}

class DiskDialog : public GuiDialog {
public:
    struct Entry { std::string name; bool isDir; };

    DiskDialog(Gui& g, int d) : GuiDialog(g), drive(d) {
        x = 10; y = BAR_H + 3; w = Gui::W - 20; h = Gui::H - y - 4;
        listX = x + 6; listY = y + 26; listW = w - 12;
        rows = (h - 26 - 24) / LINE_H;
        int bw = 56, by = y + h - 18, gap = 8;
        int bx = x + (w - (3 * bw + 2 * gap)) / 2;
        bInsert.set(bx, by, bw, "Insert");
        bEject.set(bx + bw + gap, by, bw, "Eject");
        bCancel.set(bx + 2 * (bw + gap), by, bw, "Cancel");
        load(gui.startDir);
    }

    void load(const std::string& d) {
        dir = d;
        entries.clear();
        entries.push_back({"..", true});
        std::vector<Entry> found;
        SDL_EnumerateDirectory(dir.c_str(), enumCb, &found);
        std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
            if (a.isDir != b.isDir) return a.isDir;
            return SDL_strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
        });
        entries.insert(entries.end(), found.begin(), found.end());
        sel = entries.size() > 1 ? 1 : 0;
        // Start on the disk that is in the drive, if it is in this folder
        const DiskII::Drive& drv = gui.host.emu().disk.drive(drive);
        if (drv.loaded) {
            std::string cur = drv.path.substr(drv.path.find_last_of("/\\") + 1);
            for (size_t i = 0; i < entries.size(); i++)
                if (!entries[i].isDir && entries[i].name == cur) sel = (int)i;
        }
        top = std::max(0, sel - rows / 2);
        clampTop();
    }

    static SDL_EnumerationResult SDLCALL enumCb(void* ud, const char* dirname, const char* fname) {
        std::vector<Entry>* list = (std::vector<Entry>*)ud;
        std::string name = fname;
        if (name == "." || name == "..") return SDL_ENUM_CONTINUE;
        SDL_PathInfo info;
        bool isDir = SDL_GetPathInfo((std::string(dirname) + name).c_str(), &info) &&
                     info.type == SDL_PATHTYPE_DIRECTORY;
        if (isDir || isDiskImage(name)) list->push_back({name, isDir});
        return SDL_ENUM_CONTINUE;
    }

    void clampTop() {
        int n = (int)entries.size();
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        top = std::max(0, std::min(top, std::max(0, n - rows)));
    }

    Result activate() {
        if (entries.empty()) return Result::Keep;
        const Entry& e = entries[sel];
        if (e.isDir) {
            load(e.name == ".." ? parentDir(dir) : joinPath(dir, e.name));
            return Result::Keep;
        }
        std::string path = joinPath(dir, e.name);
        if (gui.host.emu().insertDisk(drive, path)) {
            gui.startDir = dir;
            gui.toast("Drive " + std::to_string(drive + 1) + ": " + e.name, SDL_GetTicks());
            return Result::Close;
        }
        gui.showMessage("Insert Disk", "Could not load\n" + e.name + "\n\nUnsupported or damaged image.");
        return Result::Keep;
    }

    Result eject() {
        gui.host.emu().disk.eject(drive);
        gui.toast("Drive " + std::to_string(drive + 1) + " ejected", SDL_GetTicks());
        return Result::Close;
    }

    void draw(uint32_t) override {
        window(x, y, w, h, "Insert Disk in Drive " + std::to_string(drive + 1));
        const DiskII::Drive& drv = gui.host.emu().disk.drive(drive);
        std::string inDrive = drv.loaded ? drv.path.substr(drv.path.find_last_of("/\\") + 1) : "(empty)";
        // "In drive: ..." on the left, the folder shown on the right (gray)
        std::string inLine = fitText("In drive: " + inDrive, (w - 12) / 2);
        text(x + 6, y + 15, inLine, C_TEXT);
        int dirW = w - 12 - textWidth(inLine) - CHAR_W * 2;
        std::string dirText = fitText(dir, dirW, true);
        text(x + w - 6 - textWidth(dirText), y + 15, dirText, C_SHADOW);
        // list box
        int lh = rows * LINE_H + 4;
        fill(listX, listY, listW, lh, C_WHITE);
        bevel(listX, listY, listW, lh, false);
        for (int i = 0; i < rows; i++) {
            int idx = top + i;
            if (idx >= (int)entries.size()) break;
            const Entry& e = entries[idx];
            int ry = listY + 2 + i * LINE_H;
            uint32_t col = e.isDir ? C_DIR : C_TEXT;
            if (idx == sel) {
                fill(listX + 2, ry, listW - 4, LINE_H, C_TITLE);
                col = C_WHITE;
            }
            std::string label = e.isDir ? "[" + e.name + "]" : e.name;
            text(listX + 4, ry + 1, fitText(label, listW - 10), col);
        }
        // scroll position marker
        int n = (int)entries.size();
        if (n > rows) {
            int th = std::max(6, (lh - 4) * rows / n);
            int ty = listY + 2 + (lh - 4 - th) * top / std::max(1, n - rows);
            fill(listX + listW - 5, ty, 3, th, C_SHADOW);
        }
        bInsert.draw();
        bEject.draw();
        bCancel.draw();
    }

    Result key(int sc, int kc, bool, bool) override {
        int n = (int)entries.size();
        switch (sc) {
        case SDL_SCANCODE_ESCAPE: return Result::Close;
        case SDL_SCANCODE_UP: sel = std::max(0, sel - 1); break;
        case SDL_SCANCODE_DOWN: sel = std::min(n - 1, sel + 1); break;
        case SDL_SCANCODE_PAGEUP: sel = std::max(0, sel - rows); break;
        case SDL_SCANCODE_PAGEDOWN: sel = std::min(n - 1, sel + rows); break;
        case SDL_SCANCODE_HOME: sel = 0; break;
        case SDL_SCANCODE_END: sel = n - 1; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return activate();
        case SDL_SCANCODE_BACKSPACE: load(parentDir(dir)); return Result::Keep;
        case SDL_SCANCODE_DELETE: return eject();
        default:
            if (kc >= 'a' && kc <= 'z') {
                for (int i = 1; i <= n; i++) {
                    int j = (sel + i) % n;
                    if (tolower((unsigned char)entries[j].name[0]) == kc) { sel = j; break; }
                }
            }
        }
        clampTop();
        return Result::Keep;
    }

    Result mouse(int mx, int my, int button, bool down, uint32_t now) override {
        if (button != 1) return Result::Keep;
        if (!down) {
            if (bInsert.hit(mx, my)) return activate();
            if (bEject.hit(mx, my)) return eject();
            if (bCancel.hit(mx, my)) return Result::Close;
            return Result::Keep;
        }
        if (inside(mx, my, listX, listY + 2, listW - 6, rows * LINE_H)) {
            int idx = top + (my - listY - 2) / LINE_H;
            if (idx < (int)entries.size()) {
                bool dbl = idx == sel && now - lastClick < 450;
                sel = idx;
                lastClick = now;
                if (dbl) return activate();
            }
        }
        return Result::Keep;
    }

    Result wheel(int dy) override {
        sel = std::max(0, std::min((int)entries.size() - 1, sel - dy * 3));
        clampTop();
        return Result::Keep;
    }

private:
    int drive;
    std::string dir;
    std::vector<Entry> entries;
    int sel = 0, top = 0, rows = 10;
    int x, y, w, h, listX, listY, listW;
    uint32_t lastClick = 0;
    Button bInsert, bEject, bCancel;
};

// ---------------------------------------------------------------- rewind

static std::string ageText(int secs) {
    if (secs <= 0) return "Just now";
    char b[24];
    if (secs < 60) snprintf(b, sizeof(b), "%ds ago", secs);
    else snprintf(b, sizeof(b), "%d:%02d ago", secs / 60, secs % 60);
    return b;
}

static std::string backText(int secs) {
    char b[32];
    if (secs < 60) snprintf(b, sizeof(b), "Back %d second%s", secs, secs == 1 ? "" : "s");
    else snprintf(b, sizeof(b), "Back %d:%02d", secs / 60, secs % 60);
    return b;
}

// Full screen: a big picture of the point chosen, a strip of five around it
// and a timeline. Left/Right: a second, Up/Down: ten, Enter: go back there.
class RewindDialog : public GuiDialog {
public:
    explicit RewindDialog(Gui& g) : GuiDialog(g) {
        gui.host.emu().makeThumb(nowThumb);
        sel = items() - 1;   // "Now"
    }

    int items() const { return (int)gui.host.emu().rewind.count() + 1; }
    const std::vector<uint16_t>& thumb(int i) const {
        const RewindHistory& r = gui.host.emu().rewind;
        return i < (int)r.count() ? r.at(i).thumb : nowThumb;
    }
    int age(int i) const {
        const RewindHistory& r = gui.host.emu().rewind;
        return i < (int)r.count() ? r.ageSeconds(i) : 0;
    }

    void draw(uint32_t) override {
        const int TW = RewindHistory::THUMB_W, TH = RewindHistory::THUMB_H;
        static const uint32_t BG = 0x141420, HI = 0xFFC800, DIM = 0x9696AA;
        int n = items();
        sel = std::max(0, std::min(sel, n - 1));
        fill(0, 0, Gui::W, Gui::H, BG);
        fill(0, 0, Gui::W, 12, C_TITLE);
        text(4, 2, "Rewind", C_WHITE);
        std::string cnt = std::to_string(n - 1) + " points";
        text(Gui::W - 4 - textWidth(cnt), 2, cnt, DIM);

        // The chosen one, big (one picture pixel per canvas pixel)
        int px = (Gui::W - TW) / 2, py = 15;
        fill(px - 2, py - 2, TW + 4, TH + 4, HI);
        blitThumb(px, py, TW, TH, thumb(sel), TW, TH);
        std::string lbl = sel == n - 1 ? "Now" : ageText(age(sel));
        text((Gui::W - textWidth(lbl)) / 2, py + TH + 4, lbl, C_WHITE);

        // Strip: five pictures, the chosen one in the middle
        stripY = py + TH + 16;
        for (int k = -2; k <= 2; k++) {
            int i = sel + k;
            if (i < 0 || i >= n) continue;
            int tx = slotX(k), b = k == 0 ? 2 : 1;
            fill(tx - b, stripY - b, SW + 2 * b, SH + 2 * b, k == 0 ? HI : 0x5A5A6E);
            blitThumb(tx, stripY, SW, SH, thumb(i), TW, TH);
            if (i == n - 1) {
                fill(tx, stripY + SH - 9, SW, 9, 0);
                text(tx + (SW - textWidth("Now")) / 2, stripY + SH - 9, "Now", C_WHITE);
            }
        }
        if (sel - 2 > 0) text(0, stripY + SH / 2 - 4, "<", HI);
        if (sel + 2 < n - 1) text(Gui::W - CHAR_W, stripY + SH / 2 - 4, ">", HI);

        // Timeline: a tick for each point, oldest on the left
        int y = stripY + SH + 5, lx = 8, lw = Gui::W - 16;
        hline(lx, y + 2, lw, 0x46465A);
        int oldest = n > 1 ? age(0) : 0;
        auto posOf = [&](int a) { return lx + (oldest > 0 ? (int)((long)(oldest - a) * (lw - 1) / oldest) : lw - 1); };
        bool sparse = n * 4 > lw;
        for (int i = 0; i < n; i++) {
            int a = age(i);
            if (!sparse || a % 10 == 0) vline(posOf(a), y + 1, 3, DIM);
        }
        fill(posOf(age(sel)) - 1, y, 3, 5, HI);

        const char* hint = "<> 1s  ^v 10s  Enter: go back  Esc: cancel";
        text((Gui::W - textWidth(hint)) / 2, Gui::H - 11, hint, DIM);
    }

    Result key(int sc, int, bool, bool) override {
        int n = items();
        switch (sc) {
        case SDL_SCANCODE_LEFT: sel = std::max(0, sel - 1); break;
        case SDL_SCANCODE_RIGHT: sel = std::min(n - 1, sel + 1); break;
        case SDL_SCANCODE_UP: case SDL_SCANCODE_PAGEUP: sel = std::max(0, sel - 10); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_PAGEDOWN: sel = std::min(n - 1, sel + 10); break;
        case SDL_SCANCODE_HOME: sel = 0; break;
        case SDL_SCANCODE_END: sel = n - 1; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: return pick();
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F7: return Result::Close;
        }
        return Result::Keep;
    }

    Result mouse(int mx, int my, int button, bool down, uint32_t) override {
        if (!down) return Result::Keep;
        if (button == 3) return Result::Close;
        if (button != 1) return Result::Keep;
        int n = items();
        if (my >= stripY && my < stripY + SH) {
            for (int k = -2; k <= 2; k++) {
                int i = sel + k;
                if (i < 0 || i >= n || mx < slotX(k) || mx >= slotX(k) + SW) continue;
                if (k == 0) return pick();   // the chosen one again: go
                sel = i;
            }
        } else if (my > 12 && my < stripY - 12) {
            return pick();   // the big picture
        }
        return Result::Keep;
    }

    Result wheel(int dy) override {
        sel = std::max(0, std::min(items() - 1, sel - dy));
        return Result::Keep;
    }

private:
    enum { SW = 44, SH = 30 };
    static int slotX(int k) { return 6 + (k + 2) * (SW + 10); }
    int sel = 0, stripY = 0;
    std::vector<uint16_t> nowThumb;

    Result pick() {
        Emulator& e = gui.host.emu();
        if (sel >= (int)e.rewind.count()) return Result::Close;   // "Now"
        int a = age(sel);
        std::string err;
        if (e.rewind.rewindTo(e, (size_t)sel, err)) gui.toast(backText(a), SDL_GetTicks());
        else gui.toast("Rewind: " + err, SDL_GetTicks());
        return Result::Close;
    }
};

// ---------------------------------------------------------------- save states

// Four slots with their pictures and when they were saved
class SlotsDialog : public GuiDialog {
public:
    SlotsDialog(Gui& g, bool save) : GuiDialog(g), saving(save) {
        x = 10; y = BAR_H + 2; w = Gui::W - 20; h = Gui::H - y - 3;
        Emulator& e = gui.host.emu();
        int newest = -1;
        int64_t newestAt = 0;
        for (int i = 0; i < 4; i++) {
            used[i] = e.slotInfo(i + 1, thumbs[i], when[i]);
            if (used[i] && when[i] >= newestAt) { newest = i; newestAt = when[i]; }
        }
        // Loading: start on the newest; saving: on the first empty one
        sel = 0;
        if (!saving && newest >= 0) sel = newest;
        if (saving)
            for (int i = 3; i >= 0; i--)
                if (!used[i]) sel = i;
    }

    void draw(uint32_t) override {
        window(x, y, w, h, std::string(saving ? "Save State" : "Load State") + " - " + gui.host.emu().slotName());
        for (int i = 0; i < 4; i++) {
            int cx, cy;
            cell(i, cx, cy);
            int tx = cx + (CW - TW) / 2;
            bool on = i == sel;
            fill(tx - 2, cy - 2, TW + 4, TH + 4, on ? C_TITLE : C_SHADOW);
            if (used[i]) {
                blitThumb(tx, cy, TW, TH, thumbs[i], RewindHistory::THUMB_W, RewindHistory::THUMB_H);
            } else {
                fill(tx, cy, TW, TH, 0x303030);
                text(tx + (TW - textWidth("Empty")) / 2, cy + TH / 2 - 4, "Empty", C_GRAY);
            }
            std::string name = "Slot " + std::to_string(i + 1);
            text(cx + (CW - textWidth(name)) / 2, cy + TH + 3, name, on ? C_TITLE : C_TEXT);
            std::string t = used[i] ? fitText(Emulator::savedAtText(when[i]), CW) : (saving ? "" : "-");
            text(cx + (CW - textWidth(t)) / 2, cy + TH + 11, t, C_SHADOW);
        }
    }

    Result key(int sc, int kc, bool, bool) override {
        switch (sc) {
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_RIGHT: sel ^= 1; break;
        case SDL_SCANCODE_UP: case SDL_SCANCODE_DOWN: sel ^= 2; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: return go(sel);
        case SDL_SCANCODE_ESCAPE: return Result::Close;
        default:
            if (kc >= '1' && kc <= '4') return go(kc - '1');
        }
        return Result::Keep;
    }

    Result mouse(int mx, int my, int button, bool down, uint32_t) override {
        if (!down) return Result::Keep;
        if (button == 3) return Result::Close;
        if (button != 1) return Result::Keep;
        for (int i = 0; i < 4; i++) {
            int cx, cy;
            cell(i, cx, cy);
            if (inside(mx, my, cx, cy - 2, CW, TH + 22)) return go(i);
        }
        if (!inside(mx, my, x, y, w, h)) return Result::Close;
        return Result::Keep;
    }

private:
    enum { CW = 125, TW = 82, TH = 56 };
    bool saving;
    int x, y, w, h, sel = 0;
    bool used[4] = {};
    std::vector<uint16_t> thumbs[4];
    int64_t when[4] = {};

    void cell(int i, int& cx, int& cy) const {
        cx = x + 3 + (i & 1) * (CW + 2);
        cy = y + 15 + (i >> 1) * 80;
    }

    Result go(int i) {
        sel = i;
        if (!saving && !used[i]) return Result::Keep;
        Emulator& e = gui.host.emu();
        std::string err, slot = "slot " + std::to_string(i + 1);
        if (saving ? e.saveSlot(i + 1, err) : e.loadSlot(i + 1, err)) {
            gui.toast(saving ? "Saved to " + slot : "Loaded " + slot, SDL_GetTicks());
            return Result::Close;
        }
        gui.showMessage(saving ? "Save State" : "Load State",
                        std::string("Couldn't ") + (saving ? "save to " : "load ") + slot + ":\n" + err);
        return Result::Keep;
    }
};

// ---------------------------------------------------------------- menus

enum MenuId {
    M_DISK1 = 1, M_DISK2, M_NEXT1, M_NEXT2, M_SWAP, M_EJECT1, M_EJECT2, M_SAVESTATE, M_LOADSTATE, M_SHOT, M_PASTE, M_EXIT,
    M_REWIND, M_BACK5, M_REWINDON,
    M_JOY_AUTO, M_JOY_PAD, M_JOY_KEYPAD, M_JOY_MOUSE, M_JOY_NONE,
    M_RESET, M_POWER, M_WARP, M_FASTDISK, M_CAPS, M_SOUND,
    M_COLOR, M_GREEN, M_AMBER, M_WHITE, M_SCAN, M_FULL,
    M_KEYS, M_ABOUT
};

struct MenuItem { std::string label; std::string keys; int id; };  // empty label: separator
struct Menu { std::string title; std::vector<MenuItem> items; };

static std::vector<Menu> buildMenus(GuiHost& host) {
    std::vector<Menu> m;
    Menu file{"File", {{"Insert Disk 1...", "F3", M_DISK1}, {"Insert Disk 2...", "F4", M_DISK2},
                       {"Next Side in Drive 1", "Sh+F3", M_NEXT1}, {"Next Side in Drive 2", "Sh+F4", M_NEXT2},
                       {"Swap Drives 1 and 2", "Ctrl+F3", M_SWAP},
                       {"Eject Disk 1", "", M_EJECT1}, {"Eject Disk 2", "", M_EJECT2},
                       {"", "", 0}, {"Save State...", "F2", M_SAVESTATE}, {"Load State...", "Sh+F2", M_LOADSTATE},
                       {"", "", 0}, {"Save Screenshot", "", M_SHOT}}};
    if (host.canPaste()) file.items.push_back({"Paste Text", "Sh+Ins", M_PASTE});
    file.items.push_back({"", "", 0});
    file.items.push_back({"Exit", "Ctrl+Q", M_EXIT});
    m.push_back(file);

    std::string joy = host.joystickName();
    m.push_back({"Machine", {{"Reset", "F12", M_RESET}, {"Power Cycle", "Ctrl+F12", M_POWER},
                             {"", "", 0},
                             {"Rewind...", "F7", M_REWIND}, {"Back 5 Seconds", "Sh+F7", M_BACK5},
                             {"Keep Rewind History", "", M_REWINDON},
                             {"", "", 0},
                             {"Warp Speed", "F8", M_WARP}, {"Fast Disk Access", "", M_FASTDISK},
                             {"Caps Lock", "", M_CAPS}, {"Sound", "F9", M_SOUND}}});

    m.push_back({"Input", {{"Auto Joystick", "", M_JOY_AUTO},
                           {"Gamepad: " + (joy.empty() ? std::string("none") : joy), "", M_JOY_PAD},
                           {"Numeric Keypad", "", M_JOY_KEYPAD},
                           {"Mouse", "", M_JOY_MOUSE},
                           {"No Joystick", "", M_JOY_NONE}}});

    Menu video{"Video", {{"Color Monitor", "F5", M_COLOR}, {"Green Monitor", "", M_GREEN},
                         {"Amber Monitor", "", M_AMBER}, {"White Monitor", "", M_WHITE},
                         {"", "", 0}, {"Scanlines", "F6", M_SCAN}}};
    if (host.canFullscreen()) video.items.push_back({"Full Screen", "F11", M_FULL});
    m.push_back(video);

    m.push_back({"Help", {{"Keys...", "F1", M_KEYS}, {"About...", "", M_ABOUT}}});
    return m;
}

static bool itemChecked(GuiHost& host, int id) {
    Emulator& e = host.emu();
    switch (id) {
    case M_WARP: return e.warp;
    case M_FASTDISK: return e.fastDisk;
    case M_CAPS: return e.capsLock;
    case M_SOUND: return !e.speaker.muted;
    case M_COLOR: return e.video.displayType == AppleIIVideo::COLOR;
    case M_GREEN: return e.video.displayType == AppleIIVideo::MONO_GREEN;
    case M_AMBER: return e.video.displayType == AppleIIVideo::MONO_AMBER;
    case M_WHITE: return e.video.displayType == AppleIIVideo::MONO_WHITE;
    case M_SCAN: return e.video.scanlines;
    case M_FULL: return host.isFullscreen();
    case M_REWINDON: return e.rewind.enabled;
    case M_JOY_AUTO: return e.joyMode == Emulator::JOY_AUTO;
    case M_JOY_PAD: return e.joyMode == Emulator::JOY_GAMEPAD;
    case M_JOY_KEYPAD: return e.joyMode == Emulator::JOY_KEYPAD;
    case M_JOY_MOUSE: return e.joyMode == Emulator::JOY_MOUSE;
    case M_JOY_NONE: return e.joyMode == Emulator::JOY_NONE;
    }
    return false;
}

static bool itemEnabled(GuiHost& host, int id) {
    switch (id) {
    case M_EJECT1: case M_NEXT1: return host.emu().disk.drive(0).loaded;
    case M_NEXT2: return host.emu().disk.drive(1).loaded;
    case M_SWAP: return host.emu().disk.drive(0).loaded || host.emu().disk.drive(1).loaded;
    case M_EJECT2: return host.emu().disk.drive(1).loaded;
    case M_REWIND: case M_BACK5: return host.emu().rewind.count() > 0;
    }
    return true;
}

static int menuTitleX(const std::vector<Menu>& m, int menu) {
    int x = 6;
    for (int i = 0; i < menu; i++) x += textWidth(m[i].title) + 12;
    return x;
}

// Each line fits the dialog without wrapping (42 characters at most)
static const char* KEYS_TEXT =
    "F10, right-click   Menus\n"
    "F3 / F4            Insert disk 1 / 2\n"
    "Shift+F3 / F4      Next side, drive 1 / 2\n"
    "Ctrl+F3            Swap drives 1 and 2\n"
    "F2 / Shift+F2      Save / load state\n"
    "F5 / F6            Monitor / scanlines\n"
    "F7 / Shift+F7      Rewind / back 5 seconds\n"
    "F8 / F9            Warp speed / sound\n"
    "F12                Reset (Ctrl-Reset)\n"
    "Ctrl+F12           Power cycle\n"
    "Left / Right Alt   Open / Closed Apple\n"
    "Keypad 1-9, 0, .   Joystick and buttons\n"
    "Ctrl+Q             Exit";

// ---------------------------------------------------------------- Gui

Gui::Gui(GuiHost& h) : host(h) {}
Gui::~Gui() {}

void Gui::open() {
    barOpen = true;
    openMenu = -1;
    hotItem = -1;
}

void Gui::close() {
    barOpen = false;
    openMenu = -1;
    hotItem = -1;
    dialog.reset();
    pendingMessage.reset();
}

void Gui::openDiskBrowser(int drive) {
    barOpen = true;
    openMenu = -1;
    dialog.reset(new DiskDialog(*this, drive));
}

void Gui::openRewind() {
    if (host.emu().rewind.count() == 0) {
        toast(host.emu().rewind.enabled ? "Nothing to rewind to yet" : "Rewind history is off (Machine menu)",
              SDL_GetTicks());
        return;
    }
    barOpen = true;
    openMenu = -1;
    dialog.reset(new RewindDialog(*this));
}

void Gui::backSeconds(int seconds) {
    std::string err;
    Emulator& e = host.emu();
    if (e.rewind.count() == 0) err = e.rewind.enabled ? "nothing to rewind to yet" : "rewind history is off";
    int i = e.rewind.indexSecondsAgo(seconds);
    int a = i >= 0 ? e.rewind.ageSeconds((size_t)i) : 0;
    close();
    if (i >= 0 && e.rewind.rewindTo(e, (size_t)i, err)) toast(backText(a), SDL_GetTicks());
    else toast("Rewind: " + err, SDL_GetTicks());
}

static SDL_EnumerationResult SDLCALL listNames(void* ud, const char*, const char* fname) {
    ((std::vector<std::string>*)ud)->push_back(fname);
    return SDL_ENUM_CONTINUE;
}

static std::string fileName(const std::string& path) { return path.substr(path.find_last_of("/\\:") + 1); }

void Gui::nextDisk(int drive) {
    Emulator& e = host.emu();
    std::string d = "Drive " + std::to_string(drive + 1);
    if (!e.disk.drive(drive).loaded) {
        toast(d + " is empty", SDL_GetTicks());
        return;
    }
    std::vector<std::string> names;
    SDL_EnumerateDirectory(e.diskFolder(drive).c_str(), listNames, &names);
    std::string next = e.nextDiskPath(drive, names);
    if (next.empty()) {
        showMessage("Next Side", "No other side or disk of\n" + fileName(e.disk.drive(drive).path) +
                                     "\nwas found in its folder. Its name needs to end\n"
                                     "in a side or disk number or letter, like\n"
                                     "\"Game side A\" or \"Game (Disk 2 of 4)\".");
        return;
    }
    if (e.insertDisk(drive, next)) toast(d + ": " + fileName(next), SDL_GetTicks());
    else showMessage("Next Side", "Couldn't load\n" + next);
}

void Gui::swapDrives() {
    Emulator& e = host.emu();
    e.disk.swapDrives();
    auto name = [&](int d) { return e.disk.drive(d).loaded ? fileName(e.disk.drive(d).path) : std::string("empty"); };
    toast("1: " + name(0) + "  2: " + name(1), SDL_GetTicks());
}

void Gui::openStates(bool save) {
    barOpen = true;
    openMenu = -1;
    dialog.reset(new SlotsDialog(*this, save));
}

void Gui::showMessage(const std::string& title, const std::string& text) {
    barOpen = true;
    pendingMessage.reset(new MessageDialog(*this, title, text));
}

void Gui::showKeys() {
    barOpen = true;
    openMenu = -1;
    dialog.reset(new MessageDialog(*this, "Keys", KEYS_TEXT));
}

void Gui::toast(const std::string& text, uint32_t now) {
    toastText = text;
    toastStart = now ? now : 1;
}

void Gui::menuBox(int menu, int& x, int& y, int& w, int& h) const {
    std::vector<Menu> m = buildMenus(host);
    int labelW = 0, keysW = 0;
    for (const MenuItem& it : m[menu].items) {
        if (it.label.empty()) continue;
        labelW = std::max(labelW, textWidth(it.label));
        keysW = std::max(keysW, textWidth(it.keys));
    }
    w = labelW + (keysW ? keysW + 18 : 0) + 16;
    h = 4;
    for (const MenuItem& it : m[menu].items) h += it.label.empty() ? 5 : LINE_H + 1;
    x = menuTitleX(m, menu) - 2;
    if (x + w > W - 1) x = W - 1 - w;
    y = BAR_H;
}

int Gui::menuAt(int x, int y) const {
    if (y < 0 || y >= BAR_H) return -1;
    std::vector<Menu> m = buildMenus(host);
    for (size_t i = 0; i < m.size(); i++) {
        int tx = menuTitleX(m, (int)i) - 4;
        if (x >= tx && x < tx + textWidth(m[i].title) + 8) return (int)i;
    }
    return -1;
}

int Gui::itemAt(int menu, int px, int py) const {
    if (menu < 0) return -1;
    int x, y, w, h;
    menuBox(menu, x, y, w, h);
    if (!inside(px, py, x, y, w, h)) return -1;
    std::vector<Menu> m = buildMenus(host);
    int iy = y + 2;
    for (size_t i = 0; i < m[menu].items.size(); i++) {
        int ih = m[menu].items[i].label.empty() ? 5 : LINE_H + 1;
        if (py >= iy && py < iy + ih) return m[menu].items[i].label.empty() ? -1 : (int)i;
        iy += ih;
    }
    return -1;
}

void Gui::moveHot(int menu, int dir) {
    std::vector<Menu> m = buildMenus(host);
    int n = (int)m[menu].items.size();
    int i = hotItem;
    for (int k = 0; k < n; k++) {
        i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
        const MenuItem& it = m[menu].items[i];
        if (!it.label.empty() && itemEnabled(host, it.id)) { hotItem = i; return; }
    }
}

void Gui::runItem(int menu, int item) {
    std::vector<Menu> m = buildMenus(host);
    const MenuItem& it = m[menu].items[item];
    if (!itemEnabled(host, it.id)) return;
    Emulator& e = host.emu();
    openMenu = -1;
    hotItem = -1;
    uint32_t now = SDL_GetTicks();
    switch (it.id) {
    case M_DISK1: dialog.reset(new DiskDialog(*this, 0)); return;
    case M_DISK2: dialog.reset(new DiskDialog(*this, 1)); return;
    case M_SAVESTATE: dialog.reset(new SlotsDialog(*this, true)); return;
    case M_LOADSTATE: dialog.reset(new SlotsDialog(*this, false)); return;
    case M_REWIND: dialog.reset(new RewindDialog(*this)); return;
    case M_BACK5: backSeconds(5); return;
    case M_JOY_AUTO: case M_JOY_PAD: case M_JOY_KEYPAD: case M_JOY_MOUSE: case M_JOY_NONE: {
        e.joyMode = (Emulator::JoyMode)(it.id - M_JOY_AUTO);
        e.releaseKeypad();
        e.mouseButton[0] = e.mouseButton[1] = false;
        static const char* says[] = {"Joystick: a gamepad, or the numeric keypad", "Joystick: the gamepad",
                                     "Joystick: keypad 1-9, buttons 0 and .", "Joystick: the mouse (F10 for menus)",
                                     "No joystick"};
        toast(says[e.joyMode], now);
        break;
    }
    case M_REWINDON:
        e.rewind.enabled = !e.rewind.enabled;
        if (!e.rewind.enabled) e.rewind.clear();
        break;
    case M_NEXT1: close(); nextDisk(0); return;
    case M_NEXT2: close(); nextDisk(1); return;
    case M_SWAP: close(); swapDrives(); return;
    case M_EJECT1: e.disk.eject(0); toast("Drive 1 ejected", now); break;
    case M_EJECT2: e.disk.eject(1); toast("Drive 2 ejected", now); break;
    case M_SHOT: close(); host.screenshot(); return;
    case M_PASTE: host.paste(); break;
    case M_EXIT: host.quit(); return;
    case M_RESET: e.ctrlReset(); break;
    case M_POWER: e.powerCycle(); toast("Power cycle", now); break;
    case M_WARP: e.warp = !e.warp; break;
    case M_FASTDISK: e.fastDisk = !e.fastDisk; break;
    case M_CAPS: e.capsLock = !e.capsLock; break;
    case M_SOUND: e.speaker.muted = !e.speaker.muted; break;
    case M_COLOR: e.video.displayType = AppleIIVideo::COLOR; break;
    case M_GREEN: e.video.displayType = AppleIIVideo::MONO_GREEN; break;
    case M_AMBER: e.video.displayType = AppleIIVideo::MONO_AMBER; break;
    case M_WHITE: e.video.displayType = AppleIIVideo::MONO_WHITE; break;
    case M_SCAN: e.video.scanlines = !e.video.scanlines; break;
    case M_FULL: host.toggleFullscreen(); break;
    case M_KEYS: dialog.reset(new MessageDialog(*this, "Keys", KEYS_TEXT)); return;
    case M_ABOUT: {
        std::string about = std::string(e.modelName()) + " emulator\n\n"
                            "Disk II: .dsk .do .po .nib .woz\n"
                            "https://github.com/jasonbrianhall/appleiie";
        std::string vm = host.videoModeName();
        if (!vm.empty()) about += "\n\nVideo: " + vm;
        dialog.reset(new MessageDialog(*this, "About", about));
        return;
    }
    }
    close();  // most items go straight back to the Apple
}

bool Gui::keyDown(int sc, int kc, bool ctrl, bool shift, uint32_t now) {
    (void)now;
    if (pendingMessage) {
        if (pendingMessage->key(sc, kc, ctrl, shift) == Result::Close) {
            pendingMessage.reset();
            if (!dialog) close();
        }
        return true;
    }
    if (dialog) {
        if (dialog->key(sc, kc, ctrl, shift) == Result::Close) close();
        return true;
    }
    if (sc == SDL_SCANCODE_F10) {
        if (barOpen) close();
        else { open(); openMenu = 0; moveHot(0, 1); }
        return true;
    }
    if (!barOpen) return false;

    std::vector<Menu> m = buildMenus(host);
    int n = (int)m.size();
    switch (sc) {
    case SDL_SCANCODE_ESCAPE:
        if (openMenu >= 0) { openMenu = -1; hotItem = -1; }
        else close();
        return true;
    case SDL_SCANCODE_LEFT:
        openMenu = openMenu < 0 ? 0 : (openMenu + n - 1) % n;
        hotItem = -1; moveHot(openMenu, 1);
        return true;
    case SDL_SCANCODE_RIGHT:
        openMenu = openMenu < 0 ? 0 : (openMenu + 1) % n;
        hotItem = -1; moveHot(openMenu, 1);
        return true;
    case SDL_SCANCODE_DOWN:
        if (openMenu < 0) { openMenu = 0; hotItem = -1; }
        moveHot(openMenu, 1);
        return true;
    case SDL_SCANCODE_UP:
        if (openMenu < 0) { openMenu = 0; hotItem = -1; }
        moveHot(openMenu, -1);
        return true;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
        if (openMenu < 0) { openMenu = 0; hotItem = -1; moveHot(0, 1); }
        else if (hotItem >= 0) runItem(openMenu, hotItem);
        return true;
    default:
        if (kc >= 'a' && kc <= 'z') {
            if (openMenu < 0) {  // menu title by its first letter
                for (int i = 0; i < n; i++)
                    if (tolower((unsigned char)m[i].title[0]) == kc) { openMenu = i; hotItem = -1; moveHot(i, 1); }
            } else {             // next item starting with that letter
                int cnt = (int)m[openMenu].items.size();
                for (int k = 1; k <= cnt; k++) {
                    int j = (std::max(hotItem, 0) + k) % cnt;
                    const MenuItem& it = m[openMenu].items[j];
                    if (!it.label.empty() && itemEnabled(host, it.id) &&
                        tolower((unsigned char)it.label[0]) == kc) { hotItem = j; break; }
                }
            }
        }
        return true;  // the Apple doesn't get keys while the menus are open
    }
}

bool Gui::mouseMove(int x, int y, uint32_t now) {
    // The mouse is the Apple's joystick: it doesn't bring up the menu bar (F10 does)
    if (!active() && host.emu().mouseIsJoystick()) return false;
    if (x != mouseX || y != mouseY) {
        mouseX = std::max(0, std::min(W - 1, x));
        mouseY = std::max(0, std::min(H - 1, y));
        lastMouseMove = now ? now : 1;
        mouseSeen = true;
    }
    if (barOpen && !dialog && !pendingMessage) {
        int mi = menuAt(mouseX, mouseY);
        if (mi >= 0 && openMenu >= 0 && mi != openMenu) { openMenu = mi; hotItem = -1; }
        if (openMenu >= 0) {
            int it = itemAt(openMenu, mouseX, mouseY);
            if (it >= 0) hotItem = it;
        }
    }
    return active();
}

bool Gui::mouseButton(int x, int y, int button, bool down, uint32_t now) {
    if (!active() && host.emu().mouseIsJoystick()) return false;
    mouseMove(x, y, now);
    if (pendingMessage) {
        if (pendingMessage->mouse(mouseX, mouseY, button, down, now) == Result::Close) {
            pendingMessage.reset();
            if (!dialog) close();
        }
        return true;
    }
    if (dialog) {
        if (dialog->mouse(mouseX, mouseY, button, down, now) == Result::Close) close();
        return true;
    }
    bool barShowing = barOpen || (mouseSeen && now - lastMouseMove < 2500);
    if (down && button == 3) {
        if (barOpen) close();
        else open();
        return true;
    }
    if (button != 1) return barOpen;
    if (down) {
        int mi = barShowing ? menuAt(mouseX, mouseY) : -1;
        if (mi >= 0) {
            if (barOpen && openMenu == mi) { openMenu = -1; hotItem = -1; }
            else { open(); openMenu = mi; hotItem = -1; }
            return true;
        }
        if (barOpen && (openMenu < 0 || itemAt(openMenu, mouseX, mouseY) < 0)) {
            int bx, by, bw, bh;
            bool inMenu = false;
            if (openMenu >= 0) { menuBox(openMenu, bx, by, bw, bh); inMenu = inside(mouseX, mouseY, bx, by, bw, bh); }
            if (!inMenu) close();
            return true;
        }
        return barOpen;
    }
    // button released over a menu item: run it
    if (barOpen && openMenu >= 0) {
        int it = itemAt(openMenu, mouseX, mouseY);
        if (it >= 0) runItem(openMenu, it);
        return true;
    }
    return barOpen;
}

bool Gui::mouseWheel(int dy, uint32_t now) {
    (void)now;
    if (pendingMessage) return true;
    if (dialog) { dialog->wheel(dy); return true; }
    return barOpen;
}

bool Gui::showing(uint32_t now) const {
    return barOpen || dialog || pendingMessage || (toastStart && now - toastStart < 2500) ||
           (mouseSeen && now - lastMouseMove < 2500) || host.drawsOwnCursor();
}

void Gui::draw(uint32_t* fb, uint32_t now) {
    drawAt(fb, 2, false, now);
}

void Gui::draw(uint32_t* pixels, int scale, uint32_t now) {
    drawAt(pixels, scale, true, now);
}

void Gui::drawAt(uint32_t* pixels, int scale, bool layer, uint32_t now) {
    onLayer = layer;
    cv = pixels;
    S = std::max(1, scale);
    FBW = W * S;
    FBH = H * S;
    bool recentMouse = mouseSeen && now - lastMouseMove < 2500;
    std::vector<Menu> m = buildMenus(host);

    if (barOpen || recentMouse) {
        fill(0, 0, W, BAR_H, C_FACE);
        hline(0, BAR_H - 1, W, C_SHADOW);
        for (size_t i = 0; i < m.size(); i++) {
            int tx = menuTitleX(m, (int)i);
            if ((int)i == openMenu) {
                fill(tx - 3, 1, textWidth(m[i].title) + 6, BAR_H - 2, C_TITLE);
                text(tx, 2, m[i].title, C_WHITE);
            } else {
                text(tx, 2, m[i].title, C_TEXT);
            }
        }
        if (barOpen) text(W - textWidth("Paused") - 4, 2, "Paused", C_ACCENT);
    }

    if (barOpen && openMenu >= 0 && !dialog) {
        int x, y, mw, mh;
        menuBox(openMenu, x, y, mw, mh);
        fill(x, y, mw, mh, C_FACE);
        bevel(x, y, mw, mh, true);
        int iy = y + 2;
        const Menu& menu = m[openMenu];
        for (size_t i = 0; i < menu.items.size(); i++) {
            const MenuItem& it = menu.items[i];
            if (it.label.empty()) {
                hline(x + 3, iy + 2, mw - 6, C_SHADOW);
                hline(x + 3, iy + 3, mw - 6, C_LIGHT);
                iy += 5;
                continue;
            }
            bool enabled = itemEnabled(host, it.id);
            uint32_t col = enabled ? C_TEXT : C_GRAY;
            if ((int)i == hotItem && enabled) {
                fill(x + 2, iy, mw - 4, LINE_H + 1, C_TITLE);
                col = C_WHITE;
            }
            if (itemChecked(host, it.id)) checkMark(x + 2, iy + 3, col);
            text(x + 9, iy + 2, it.label, col);
            if (!it.keys.empty()) text(x + mw - 6 - textWidth(it.keys), iy + 2, it.keys, col);
            iy += LINE_H + 1;
        }
    }

    if (dialog) dialog->draw(now);
    if (pendingMessage) pendingMessage->draw(now);

    if (toastStart && now - toastStart < 2500) {
        std::string t = fitText(toastText, W - 24);
        int tw = textWidth(t) + 10, th = 14;
        int tx = (W - tw) / 2, ty = H - th - 4;
        fill(tx, ty, tw, th, C_FACE);
        bevel(tx, ty, tw, th, true);
        text(tx + 5, ty + 3, t, C_TEXT);
    }

    if (host.drawsOwnCursor() && (active() || recentMouse)) drawCursor(mouseX, mouseY);
}
