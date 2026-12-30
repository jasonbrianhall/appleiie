// sdl_gui.h - menu bar, drop-down menus and dialogs for the SDL3 frontend
// (desktop and MS-DOS), in the style of WarpNES's NESticle-like GUI.
//
// Everything is drawn in software over the Apple picture, on a 280x192
// canvas drawn at 2x into the 560x384 framebuffer (so in VGA mode 13h, where
// the picture is halved, it is 1:1). The frontend turns SDL events into
// calls here, in canvas coordinates, and implements GuiHost.
#ifndef SDL_GUI_H
#define SDL_GUI_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Emulator;

class GuiHost {
public:
    virtual ~GuiHost() {}
    virtual Emulator& emu() = 0;
    virtual void quit() = 0;
    virtual void screenshot() = 0;
    virtual void paste() {}
    virtual bool canPaste() { return false; }
    virtual bool canFullscreen() { return false; }
    virtual bool isFullscreen() { return false; }
    virtual void toggleFullscreen() {}
    virtual bool drawsOwnCursor() { return true; }   // DOS: no system pointer
    virtual std::string joystickName() { return ""; }
    virtual std::string videoModeName() { return ""; }
};

class GuiDialog;

class Gui {
public:
    static const int W = 280, H = 192;  // canvas size

    explicit Gui(GuiHost& host);
    ~Gui();

    // Menus or a dialog are open: the emulation is paused
    bool active() const { return barOpen || dialog != nullptr; }
    void open();    // show the menu bar (F10)
    void close();
    void openDiskBrowser(int drive);
    void showMessage(const std::string& title, const std::string& text);
    void showKeys();  // Help > Keys
    void openRewind();             // F7: pick a point to go back to
    void backSeconds(int seconds); // Shift+F7
    void openStates(bool save);    // F2 / Shift+F2: the four slots
    void nextDisk(int drive);      // Shift+F3 / F4: the next side of the game
    void swapDrives();             // Ctrl+F3

    // Short notice at the bottom of the screen
    void toast(const std::string& text, uint32_t nowMs);

    // Input. Return true when the GUI used the event.
    // key: SDL scancode; keycode: SDL keycode (for letters)
    bool keyDown(int scancode, int keycode, bool ctrl, bool shift, uint32_t nowMs);
    bool mouseMove(int x, int y, uint32_t nowMs);
    bool mouseButton(int x, int y, int button, bool down, uint32_t nowMs);
    bool mouseWheel(int dy, uint32_t nowMs);

    // Draw over the 560x384 XRGB framebuffer
    void draw(uint32_t* fb, uint32_t nowMs);
    // Draw at `scale` pixels per canvas pixel ((W * scale) x (H * scale)
    // ARGB; alpha 0 is see-through): a layer over a big window, so boxes
    // stay sharp and text is rendered at that size
    void draw(uint32_t* pixels, int scale, uint32_t nowMs);
    // Whether draw() puts anything on the screen now
    bool showing(uint32_t nowMs) const;

    GuiHost& host;
    std::string startDir = ".";   // where the disk browser starts

private:
    friend class GuiDialog;
    friend class DiskDialog;
    friend class MessageDialog;
    friend class RewindDialog;
    friend class SlotsDialog;
    void runItem(int menu, int item);
    void drawAt(uint32_t* pixels, int scale, bool layer, uint32_t nowMs);
    int menuAt(int x, int y) const;
    int itemAt(int menu, int x, int y) const;
    void menuBox(int menu, int& x, int& y, int& w, int& h) const;
    void moveHot(int menu, int dir);

    bool barOpen = false;
    int openMenu = -1;
    int hotItem = -1;
    std::unique_ptr<GuiDialog> dialog;
    std::unique_ptr<GuiDialog> pendingMessage;
    int mouseX = W / 2, mouseY = H / 2;
    uint32_t lastMouseMove = 0;
    bool mouseSeen = false;
    std::string toastText;
    uint32_t toastStart = 0;
};

#endif
