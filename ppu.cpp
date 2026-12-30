#include "ppu.h"
#include "savestate.h"
#include "charset.h"
#include "memory.h"

// Standard Apple II 16-colour palette (lo-res / double hi-res numbering)
const uint32_t AppleIIVideo::PALETTE[16] = {
    0x000000,  // 0  black
    0xE31E60,  // 1  magenta
    0x604EBD,  // 2  dark blue
    0xFF44FD,  // 3  purple / violet
    0x00A360,  // 4  dark green
    0x9C9C9C,  // 5  grey 1
    0x14CFFD,  // 6  medium blue
    0xD0C3FF,  // 7  light blue
    0x607203,  // 8  brown
    0xFF6A3C,  // 9  orange
    0x9C9C9C,  // 10 grey 2
    0xFFA0D0,  // 11 pink
    0x14F53C,  // 12 light green
    0xD0DD8D,  // 13 yellow
    0x72FFD0,  // 14 aqua
    0xFFFFFF,  // 15 white
};

static const int HGR_VIOLET = 3, HGR_GREEN = 12, HGR_BLUE = 6, HGR_ORANGE = 9;

AppleIIVideo::AppleIIVideo(AppleIIMemory* m) : mem(m) {
    memset(framebuffer, 0, sizeof(framebuffer));
}

void AppleIIVideo::reset(bool iie) {
    isIIe = iie;
    col80 = false;
    altChar = false;
    dhires = false;
    for (bool& a : an) a = false;
}

void AppleIIVideo::softSwitch(uint8_t lo, bool iie) {
    switch (lo) {
    case 0x50: text = false; break;
    case 0x51: text = true; break;
    case 0x52: mixed = false; break;
    case 0x53: mixed = true; break;
    case 0x54: page2 = false; break;
    case 0x55: page2 = true; break;
    case 0x56: hires = false; break;
    case 0x57: hires = true; break;
    default:
        if (lo >= 0x58 && lo <= 0x5F) {
            an[(lo - 0x58) >> 1] = (lo & 1) != 0;
            if (iie && lo == 0x5E) dhires = true;
            if (iie && lo == 0x5F) dhires = false;
        }
        break;
    }
}

uint16_t AppleIIVideo::textRowAddress(int row, bool p2) {
    return (p2 ? 0x0800 : 0x0400) + ((row & 7) << 7) + (row >> 3) * 40;
}

uint16_t AppleIIVideo::hiresRowAddress(int line, bool p2) {
    return (p2 ? 0x4000 : 0x2000) + ((line & 7) << 10) + (((line >> 3) & 7) << 7) + (line >> 6) * 40;
}

bool AppleIIVideo::displayPage2() const {
    // With 80STORE on, PAGE2 selects aux memory rather than the display page
    return page2 && !(isIIe && mem->store80);
}

bool AppleIIVideo::inVBL(uint64_t cycle) const {
    return (cycle % 17030) >= 192 * 65;
}

uint8_t AppleIIVideo::floatingBus(uint64_t cycle) const {
    int c = (int)(cycle % 17030);
    int v = (c / 65) % 192;
    int h = c % 65;
    int col = h < 25 ? 0 : h - 25;
    bool p2 = displayPage2();
    bool textLine = text || (mixed && v >= 160);
    uint16_t addr = (!textLine && hires) ? hiresRowAddress(v, p2) : textRowAddress(v >> 3, p2);
    return mem->peekMain(addr + col);
}

uint32_t AppleIIVideo::monoColor() const {
    switch (displayType) {
    case MONO_GREEN: return 0x33FF66;
    case MONO_AMBER: return 0xFFB000;
    default: return 0xFFFFFF;
    }
}

// In monochrome modes, convert a colour to a shade of the monitor phosphor
uint32_t AppleIIVideo::tint(uint32_t rgb) const {
    if (displayType == COLOR) return rgb;
    int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    int lum = (r * 30 + g * 59 + b * 11) / 100;
    uint32_t m = monoColor();
    int mr = ((m >> 16) & 0xFF) * lum / 255;
    int mg = ((m >> 8) & 0xFF) * lum / 255;
    int mb = (m & 0xFF) * lum / 255;
    return (mr << 16) | (mg << 8) | mb;
}

inline void AppleIIVideo::putPixel(int x, int line, uint32_t c) {
    uint32_t* p = &framebuffer[(line * 2) * FB_WIDTH + x];
    p[0] = c;
    p[FB_WIDTH] = scanlines ? ((c >> 1) & 0x7F7F7F) : c;
}

// ---------------------------------------------------------------------------
// Text

void AppleIIVideo::glyphFor(uint8_t code, bool flashOn, int& ascii, bool& inverse) const {
    auto upper = [](int c) { c &= 0x3F; return c < 0x20 ? c + 0x40 : c; };
    if (code >= 0x80) {
        inverse = false;
        ascii = code & 0x7F;
        if (!isIIe && ascii >= 0x60) ascii -= 0x40;  // II/II+: no lower case
        if (ascii < 0x20) ascii += 0x40;
        return;
    }
    if (code < 0x40) {
        inverse = true;
        ascii = upper(code);
        return;
    }
    if (isIIe && altChar) {
        // $40-$5F is MouseText on an enhanced //e (shown as it is, not
        // inverse); an unenhanced //e shows inverse upper case there.
        if (code < 0x60 && mem->model == AppleModel::APPLE_IIE_ENHANCED) {
            inverse = false;
            ascii = MOUSETEXT_BASE + (code - 0x40);
            return;
        }
        inverse = true;
        ascii = code < 0x60 ? upper(code) : code;
        return;
    }
    inverse = flashOn;
    ascii = upper(code);
}

int AppleIIVideo::textColumns() const { return (isIIe && col80) ? 80 : 40; }

static uint8_t textByte(const AppleIIMemory* mem, int row, int col, bool col80, bool p2) {
    if (col80) {
        uint16_t a = AppleIIVideo::textRowAddress(row, false) + (col >> 1);
        return (col & 1) ? mem->peekMain(a) : mem->peekAux(a);
    }
    return mem->peekMain(AppleIIVideo::textRowAddress(row, p2) + col);
}

char AppleIIVideo::textCharAt(int row, int col) const {
    int ascii;
    bool inv;
    glyphFor(textByte(mem, row, col, textColumns() == 80, displayPage2()), false, ascii, inv);
    if (ascii >= MOUSETEXT_BASE) {
        // Nearest plain characters for MouseText (text-only frontend)
        static const char near[] = "@@>X/V*R<.v^-<#<>v^-L>::[]|*=+#|";
        return near[ascii - MOUSETEXT_BASE];
    }
    return (char)(ascii == 0x7F ? ' ' : ascii);
}

bool AppleIIVideo::textInverseAt(int row, int col) const {
    int ascii;
    bool inv;
    glyphFor(textByte(mem, row, col, textColumns() == 80, displayPage2()), false, ascii, inv);
    return inv;
}

void AppleIIVideo::renderTextLine(int line, bool flashOn) {
    int row = line >> 3, cy = line & 7;
    bool c80 = isIIe && col80;
    bool p2 = displayPage2();
    uint32_t fg = displayType == COLOR ? 0xFFFFFF : monoColor();
    int cols = c80 ? 80 : 40;
    int scale = c80 ? 1 : 2;
    for (int col = 0; col < cols; col++) {
        int ascii;
        bool inverse;
        glyphFor(textByte(mem, row, col, c80, p2), flashOn, ascii, inverse);
        uint8_t bits = ascii >= MOUSETEXT_BASE ? MOUSETEXT[ascii - MOUSETEXT_BASE][cy] : CHARSET[ascii - 0x20][cy];
        if (inverse) bits = ~bits & 0x7F;
        int x0 = col * 7 * scale;
        for (int px = 0; px < 7; px++) {
            uint32_t c = ((bits >> px) & 1) ? fg : 0;
            for (int s = 0; s < scale; s++) putPixel(x0 + px * scale + s, line, c);
        }
    }
}

// ---------------------------------------------------------------------------
// Lo-res

void AppleIIVideo::renderLoresLine(int line) {
    int row = line >> 3;
    uint16_t base = textRowAddress(row, displayPage2());
    int shift = (line & 7) < 4 ? 0 : 4;
    for (int col = 0; col < 40; col++) {
        int color = (mem->peekMain(base + col) >> shift) & 0x0F;
        for (int k = 0; k < 14; k++) {
            uint32_t c;
            if (displayType == COLOR) {
                c = PALETTE[color];
            } else {
                // Monochrome monitors show the raw dot pattern
                int bit = (k + (col & 1) * 2) & 3;
                c = ((color >> bit) & 1) ? monoColor() : 0;
            }
            putPixel(col * 14 + k, line, c);
        }
    }
}

void AppleIIVideo::renderDoubleLoresLine(int line) {
    int row = line >> 3;
    uint16_t base = textRowAddress(row, false);
    int shift = (line & 7) < 4 ? 0 : 4;
    for (int col = 0; col < 40; col++) {
        int a = (mem->peekAux(base + col) >> shift) & 0x0F;
        a = ((a << 1) | (a >> 3)) & 0x0F;  // aux colours are stored rotated
        int m = (mem->peekMain(base + col) >> shift) & 0x0F;
        for (int k = 0; k < 7; k++) {
            putPixel(col * 14 + k, line, tint(PALETTE[a]));
            putPixel(col * 14 + 7 + k, line, tint(PALETTE[m]));
        }
    }
}

// ---------------------------------------------------------------------------
// Hi-res

void AppleIIVideo::renderHiresLine(int line) {
    uint16_t base = hiresRowAddress(line, displayPage2());
    uint8_t bits[282] = {0};  // padded by one on each side
    uint8_t hb[282] = {0};
    for (int col = 0; col < 40; col++) {
        uint8_t b = mem->peekMain(base + col);
        for (int bit = 0; bit < 7; bit++) {
            bits[1 + col * 7 + bit] = (b >> bit) & 1;
            hb[1 + col * 7 + bit] = b >> 7;
        }
    }

    if (displayType != COLOR) {
        // 560-dot monochrome with the half-dot delay of the high bit
        uint8_t dots[562] = {0};
        for (int x = 0; x < 280; x++) {
            if (bits[x + 1]) {
                int d = x * 2 + hb[x + 1];
                dots[d] = dots[d + 1] = 1;
            }
        }
        uint32_t fg = monoColor();
        for (int d = 0; d < 560; d++) putPixel(d, line, dots[d] ? fg : 0);
        return;
    }

    auto hcolor = [&](int x) {  // x is 0-based pixel position
        bool odd = x & 1;
        if (hb[x + 1]) return odd ? HGR_ORANGE : HGR_BLUE;
        return odd ? HGR_GREEN : HGR_VIOLET;
    };
    for (int x = 0; x < 280; x++) {
        bool on = bits[x + 1], left = bits[x], right = bits[x + 2];
        int color;
        if (on)
            color = (left || right) ? 15 : hcolor(x);
        else
            color = (left && right) ? hcolor(x - 1) : 0;
        uint32_t c = PALETTE[color];
        putPixel(x * 2, line, c);
        putPixel(x * 2 + 1, line, c);
    }
}

void AppleIIVideo::renderDoubleHiresLine(int line) {
    uint16_t base = hiresRowAddress(line, false);
    uint8_t dots[560];
    for (int col = 0; col < 40; col++) {
        uint8_t a = mem->peekAux(base + col);
        uint8_t m = mem->peekMain(base + col);
        for (int bit = 0; bit < 7; bit++) {
            dots[col * 14 + bit] = (a >> bit) & 1;
            dots[col * 14 + 7 + bit] = (m >> bit) & 1;
        }
    }
    if (displayType != COLOR) {
        uint32_t fg = monoColor();
        for (int d = 0; d < 560; d++) putPixel(d, line, dots[d] ? fg : 0);
        return;
    }
    for (int g = 0; g < 140; g++) {
        int c = dots[g * 4] | (dots[g * 4 + 1] << 1) | (dots[g * 4 + 2] << 2) | (dots[g * 4 + 3] << 3);
        c = ((c << 1) | (c >> 3)) & 0x0F;  // the dot stream is one dot out of phase with lo-res colours
        for (int k = 0; k < 4; k++) putPixel(g * 4 + k, line, PALETTE[c]);
    }
}

// ---------------------------------------------------------------------------

void AppleIIVideo::render(uint64_t frameCount) {
    bool flashOn = (frameCount / 16) & 1;
    bool doubleRes = isIIe && col80 && dhires;
    for (int line = 0; line < 192; line++) {
        bool textLine = text || (mixed && line >= 160);
        if (textLine)
            renderTextLine(line, flashOn);
        else if (hires)
            doubleRes ? renderDoubleHiresLine(line) : renderHiresLine(line);
        else
            doubleRes ? renderDoubleLoresLine(line) : renderLoresLine(line);
    }
}

// ========== AppleIIKeyboard ==========

void AppleIIKeyboard::injectKey(uint8_t key) {
    if (key == '\n') key = '\r';
    latch = key | 0x80;
    waiting = false;
}

// ---------------------------------------------------------------------------
// Save states

void AppleIIVideo::saveState(StateWriter& w) const {
    for (bool f : {text, mixed, page2, hires, an[0], an[1], an[2], an[3], col80, altChar, dhires, isIIe})
        w.b(f);
}

bool AppleIIVideo::loadState(StateReader& r) {
    for (bool* f : {&text, &mixed, &page2, &hires, &an[0], &an[1], &an[2], &an[3], &col80, &altChar, &dhires, &isIIe})
        *f = r.b();
    return r.ok;
}

void AppleIIKeyboard::saveState(StateWriter& w) const {
    w.u8(latch);
    w.b(waiting);
}

bool AppleIIKeyboard::loadState(StateReader& r) {
    latch = r.u8();
    waiting = r.b();
    return r.ok;
}
