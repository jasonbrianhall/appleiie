// ppu.h - Apple II video generator and keyboard
#ifndef PPU_HPP
#define PPU_HPP

#include <cstdint>
#include <cstring>
#include <fstream>

extern std::ofstream debugLog;

class AppleIIMemory;
class StateWriter;
class StateReader;

class AppleIIVideo {
public:
    // Output framebuffer: 560x384 (each Apple scanline drawn twice), 0x00RRGGBB
    static const int FB_WIDTH = 560;
    static const int FB_HEIGHT = 384;
    uint32_t framebuffer[FB_WIDTH * FB_HEIGHT];

    enum DisplayType { COLOR = 0, MONO_GREEN = 1, MONO_AMBER = 2, MONO_WHITE = 3 };
    DisplayType displayType = COLOR;
    bool scanlines = false;

    // Soft switch state
    bool text = true;      // $C050/$C051
    bool mixed = false;    // $C052/$C053
    bool page2 = false;    // $C054/$C055
    bool hires = false;    // $C056/$C057
    bool an[4] = {false, false, false, false};  // annunciators $C058-$C05F
    bool col80 = false;    // //e $C00C/$C00D
    bool altChar = false;  // //e $C00E/$C00F
    bool dhires = false;   // //e: AN3 off ($C05E) enables double hi-res

    explicit AppleIIVideo(AppleIIMemory* mem);

    void reset(bool isIIe);
    void softSwitch(uint8_t lo, bool isIIe);

    // Save states: the soft switches (not the monitor type or scanlines,
    // which are the user's settings)
    void saveState(StateWriter& w) const;
    bool loadState(StateReader& r);

    // Render the current screen into framebuffer. frameCount drives flashing text.
    void render(uint64_t frameCount);

    // For the ncurses frontend: character on the 40/80 column text screen
    // (returns plain ASCII).
    int textColumns() const;
    char textCharAt(int row, int col) const;
    bool textInverseAt(int row, int col) const;

    bool inVBL(uint64_t cycle) const;
    uint8_t floatingBus(uint64_t cycle) const;

    // Helpers
    static uint16_t textRowAddress(int row, bool page2);
    static uint16_t hiresRowAddress(int line, bool page2);

    static const uint32_t PALETTE[16];

private:
    AppleIIMemory* mem;
    bool isIIe = true;

    bool displayPage2() const;
    uint32_t monoColor() const;
    uint32_t tint(uint32_t rgb) const;
    void putPixel(int x, int line, uint32_t c);

    // ascii: the character, or MOUSETEXT_BASE + n for MouseText symbol n
    static const int MOUSETEXT_BASE = 0x100;
    void glyphFor(uint8_t code, bool flashOn, int& ascii, bool& inverse) const;
    void renderTextLine(int line, bool flashOn);
    void renderLoresLine(int line);
    void renderDoubleLoresLine(int line);
    void renderHiresLine(int line);
    void renderDoubleHiresLine(int line);
};

class AppleIIKeyboard {
public:
    AppleIIKeyboard() = default;

    uint8_t data() const { return latch; }
    // Read by the CPU via $C000; remembers that software is waiting for a key
    uint8_t poll() { if (!(latch & 0x80)) waiting = true; return latch; }
    bool waitingForKey() const { return waiting && !(latch & 0x80); }
    bool strobe() const { return (latch & 0x80) != 0; }
    void clearStrobe() { latch &= 0x7F; }
    bool anyKeyDown() const { return keyHeld; }

    void injectKey(uint8_t key);

    void saveState(StateWriter& w) const;
    bool loadState(StateReader& r);
    void setKeyHeld(bool held) { keyHeld = held; }

private:
    uint8_t latch = 0;
    bool keyHeld = false;
    bool waiting = false;
};

#endif
