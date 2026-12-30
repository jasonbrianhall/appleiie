// emulator.h - the complete machine (CPU, memory, video, disks, speaker),
// shared by the GTK/ncurses frontend (main.cpp) and the SDL3 frontend
// (main_sdl.cpp, also used for MS-DOS).
#ifndef EMULATOR_H
#define EMULATOR_H

#include "cpu.h"
#include "disk.h"
#include "memory.h"
#include "ppu.h"
#include "rewind.h"
#include "speaker.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <iostream>
#include <memory>
#include <string>

static const double CPU_HZ = 1020484.0;      // NTSC Apple II clock
static const uint64_t CYCLES_PER_FRAME = 17030;  // 262 lines x 65 cycles

// ---------------------------------------------------------------------------
// The machine

class Emulator {
public:
    AppleIIMemory mem;
    AppleIIVideo video{&mem};
    AppleIIKeyboard keyboard;
    DiskII disk;
    Speaker speaker;
    CPU6502 cpu{&mem};
    bool appleKey[2] = {false, false};  // Open/Closed Apple held on the keyboard

    // Joystick state, filled in by the frontend
    bool joyConnected = false;
    uint8_t joyPaddle[4] = {127, 127, 127, 127};
    bool joyButton[3] = {false, false, false};

    // What the Apple's joystick is. Auto: a gamepad if one is plugged in;
    // without one, the numeric keypad as soon as it is used (until then
    // the game port reads as empty, so programs that look for a joystick
    // don't find one).
    enum JoyMode { JOY_AUTO, JOY_GAMEPAD, JOY_KEYPAD, JOY_MOUSE, JOY_NONE };
    JoyMode joyMode = JOY_AUTO;
    // Keypad joystick: 1-9 directions (5 centres), 0 button 0, . or Enter button 1
    enum { KP_0, KP_1, KP_2, KP_3, KP_4, KP_5, KP_6, KP_7, KP_8, KP_9, KP_DOT, KP_ENTER };
    bool keypadUsed = false;
    bool keypadDown[12] = {};
    // Mouse joystick: position over the picture (0-255) and the two buttons
    uint8_t mousePaddle[2] = {127, 127};
    bool mouseButton[2] = {false, false};

    bool keypadIsJoystick() const { return joyMode == JOY_KEYPAD || (joyMode == JOY_AUTO && !joyConnected); }
    bool mouseIsJoystick() const { return joyMode == JOY_MOUSE; }
    // A keypad key (KP_...) went down or up. Returns false if the keypad
    // isn't the joystick now (then the key types as usual).
    bool keypadKey(int k, bool down) {
        if (k < 0 || k >= 12 || !keypadIsJoystick()) return false;
        keypadDown[k] = down;
        if (down) keypadUsed = true;
        return true;
    }
    void releaseKeypad() {
        for (bool& k : keypadDown) k = false;
    }
    static const char* joyModeName(JoyMode m) {
        static const char* names[] = {"Auto", "Gamepad", "Numeric Keypad", "Mouse", "None"};
        return names[m];
    }

    bool warp = false;          // run as fast as possible
    bool fastDisk = true;
    double (*wallClock)() = nullptr;   // seconds; set by the frontend       // run at full speed while a drive motor is on
    bool capsLock = true;       // force typed letters to upper case
    bool running = true;
    std::deque<uint16_t> typeQueue;   // 0x100 = pause one second
    uint64_t typePauseUntil = 0;

    // Save states and rewind (savestate.cpp, rewind.cpp)
    RewindHistory rewind;
    std::string stateFolder;   // where the save-state slots go ("" = here)
    std::string bootDisk;      // the disk the slots are named after

    // The machine as bytes. withDisks: the disk images too (files); without,
    // rewind passes the disks it kept in `drives`. A failed load changes nothing.
    std::vector<uint8_t> saveState(bool withDisks);
    bool loadState(const std::vector<uint8_t>& data, bool withDisks, std::string& err,
                   const std::shared_ptr<const DiskII::Drive>* drives = nullptr);
    bool saveStateFile(const std::string& path, std::string& err);
    bool loadStateFile(const std::string& path, std::string& err);
    static bool readStateInfo(const std::string& path, std::vector<uint16_t>& thumb, int64_t& savedAt);
    // Slots 1-4, named after the boot disk
    std::string slotName() const;
    std::string slotPath(int slot) const;
    bool saveSlot(int slot, std::string& err);
    bool loadSlot(int slot, std::string& err);
    bool slotInfo(int slot, std::vector<uint16_t>& thumb, int64_t& savedAt) const;
    static std::string savedAtText(int64_t unixTime);   // "Today 3:05 PM"
    // The screen at RewindHistory::THUMB_W x THUMB_H, RGB565
    void makeThumb(std::vector<uint16_t>& out);

    // Go back about `seconds` of Apple time
    bool rewindSeconds(int seconds, std::string& err) {
        int i = rewind.indexSecondsAgo(seconds);
        if (i < 0) {
            err = "nothing to rewind to yet";
            return false;
        }
        return rewind.rewindTo(*this, (size_t)i, err);
    }

    // Switching disks: the next side or disk of the game in a drive, from the
    // names in its folder (DiskII::nextSide), or else the next of the disks
    // given on the command line. "" if there is none.
    std::vector<std::string> diskSet;
    std::string nextDiskPath(int drive, const std::vector<std::string>& folderNames) const {
        const DiskII::Drive& drv = disk.drive(drive);
        if (!drv.loaded) return "";
        size_t slash = drv.path.find_last_of("/\\:");
        std::string dir = slash == std::string::npos ? "" : drv.path.substr(0, slash + 1);
        std::string n = DiskII::nextSide(drv.path.substr(dir.size()), folderNames);
        if (!n.empty()) return dir + n;
        for (size_t i = 0; i < diskSet.size() && diskSet.size() > 1; i++)
            if (diskSet[i] == drv.path) return diskSet[(i + 1) % diskSet.size()];
        return "";
    }
    // The folder a drive's disk is in ("." if none)
    std::string diskFolder(int drive) const {
        const std::string& p = disk.drive(drive).path;
        size_t slash = p.find_last_of("/\\:");
        return slash == std::string::npos ? "." : p.substr(0, slash + 1);
    }

    // A disk put in drive 1: the save-state slots follow it if nothing was booted yet
    bool insertDisk(int drive, const std::string& path, bool writeProtect = false) {
        if (!disk.loadDisk(drive, path, writeProtect)) return false;
        if (drive == 0 && bootDisk.empty()) bootDisk = path;
        return true;
    }

    Emulator() {
        mem.video = &video;
        mem.keyboard = &keyboard;
        mem.disk = &disk;
        mem.speaker = &speaker;
        mem.cycles = &cpu.totalCycles;
        disk.cycles = &cpu.totalCycles;
    }

    bool loadROM(const std::string& path) {
        std::string err;
        if (!mem.loadROM(path, err)) {
            std::cerr << "Error loading ROM: " << err << "\n";
            return false;
        }
        cpu.is65C02 = mem.model == AppleModel::APPLE_IIE_ENHANCED;
        builtinROM = false;
        static const char* names[] = {"Apple ][+", "Apple //e", "Apple //e (enhanced)"};
        printf("ROM: %s -> %s\n", path.c_str(), names[(int)mem.model]);
        return true;
    }

    bool builtinROM = false;    // running the built-in test ROM (no BASIC)
    void loadBuiltinROM() {
        mem.loadBuiltinROM();
        cpu.is65C02 = mem.model == AppleModel::APPLE_IIE_ENHANCED;
        builtinROM = true;
        printf("ROM: none found, using the built-in test ROM (no BASIC)\n");
    }

    const char* modelName() const {
        switch (mem.model) {
        case AppleModel::APPLE_II_PLUS: return "Apple ][+";
        case AppleModel::APPLE_IIE: return "Apple //e";
        default: return "Apple //e Enhanced";
        }
    }

    void powerCycle() {
        if (disk.drive(0).loaded) bootDisk = disk.drive(0).path;
        mem.powerOn();
        video.text = true;
        video.mixed = video.page2 = video.hires = false;
        cpu.regA = cpu.regX = cpu.regY = 0;
        cpu.regSP = 0xFF;
        cpu.regP = 0x24;
        cpu.reset();
    }

    void ctrlReset() {
        mem.reset();
        cpu.reset();
    }

    void typeText(const std::string& s) {
        for (size_t i = 0; i < s.size(); i++) {
            char c = s[i];
            if (c == '\\' && i + 1 < s.size() && s[i + 1] == 'n') {
                typeQueue.push_back('\r');
                i++;
            } else if (c == '\\' && i + 1 < s.size() && s[i + 1] == 'p') {
                typeQueue.push_back(0x100);
                i++;
            } else if (c == '\n' || c == '\r') {
                if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') i++;
                typeQueue.push_back('\r');
            } else if (c == '\t') {
                typeQueue.push_back(' ');
            } else if ((unsigned char)c >= 32 && (unsigned char)c < 127) {
                typeQueue.push_back(applyCaps((uint8_t)c));
            }
        }
    }

    uint8_t applyCaps(uint8_t c) const {
        if ((capsLock || mem.model == AppleModel::APPLE_II_PLUS) && c >= 'a' && c <= 'z') return c - 32;
        return c;
    }

    void pressKey(uint8_t c) {
        keyboard.injectKey(c);
    }

    // Run the CPU for the given number of cycles
    void run(uint64_t n) {
        uint64_t target = cpu.totalCycles + n;
        while (cpu.totalCycles < target) {
            // Feed queued/pasted text once the program has read the last key
            if (!typeQueue.empty() && typeQueue.front() == 0x100 && cpu.totalCycles >= typePauseUntil) {
                typeQueue.pop_front();
                typePauseUntil = cpu.totalCycles + (uint64_t)CPU_HZ;
            }
            if (!typeQueue.empty() && cpu.totalCycles >= typePauseUntil && keyboard.waitingForKey()) {
                keyboard.injectKey((uint8_t)typeQueue.front());
                typeQueue.pop_front();
            }
            for (int i = 0; i < 64 && cpu.totalCycles < target; i++) cpu.executeInstruction();
            rewind.tick(*this);
        }
        disk.updateMotor();
    }

    bool fullSpeed() const { return warp || (fastDisk && disk.isMotorOn()); }

    uint64_t frameCount() const { return cpu.totalCycles / CYCLES_PER_FRAME; }

    // Copy joystick and Apple-key state to the game port. With no joystick
    // the paddle inputs read like an empty port (timer runs to the maximum).
    void updateGamePort() {
        bool pad = joyConnected && (joyMode == JOY_AUTO || joyMode == JOY_GAMEPAD);
        bool kp = joyMode == JOY_KEYPAD || (joyMode == JOY_AUTO && !joyConnected && keypadUsed);
        bool mouse = joyMode == JOY_MOUSE;
        for (int i = 0; i < 4; i++) mem.paddle[i] = pad ? joyPaddle[i] : 255;
        if (kp) {
            const bool* d = keypadDown;
            bool left = d[KP_1] || d[KP_4] || d[KP_7], right = d[KP_3] || d[KP_6] || d[KP_9];
            bool up = d[KP_7] || d[KP_8] || d[KP_9], down = d[KP_1] || d[KP_2] || d[KP_3];
            mem.paddle[0] = left == right ? 127 : (left ? 0 : 255);
            mem.paddle[1] = up == down ? 127 : (up ? 0 : 255);
            mem.paddle[2] = mem.paddle[3] = 127;
        } else if (mouse) {
            mem.paddle[0] = mousePaddle[0];
            mem.paddle[1] = mousePaddle[1];
            mem.paddle[2] = mem.paddle[3] = 127;
        }
        mem.button[0] = appleKey[0] || (pad && joyButton[0]) || (kp && keypadDown[KP_0]) || (mouse && mouseButton[0]);
        mem.button[1] = appleKey[1] || (pad && joyButton[1]) || (kp && (keypadDown[KP_DOT] || keypadDown[KP_ENTER])) ||
                        (mouse && mouseButton[1]);
        mem.button[2] = pad && joyButton[2];
    }

    // Advance emulation by wall-clock time elapsed (seconds).
    void advance(double seconds, double maxWallSeconds) {
        updateGamePort();
        if (fullSpeed()) {
            // Run frames until the time slice is used up, but never more than
            // a fixed number per call, so the frontend always gets back to
            // drawing and input even if the host clock stalls (as it can
            // under a hypervisor).
            double start = wallClock();
            int frames = 0;
            do {
                run(CYCLES_PER_FRAME);
            } while (fullSpeed() && ++frames < 100 && wallClock() - start < maxWallSeconds);
            speaker.update(cpu.totalCycles, CPU_HZ, true);
        } else {
            seconds = std::min(seconds, 0.1);
            run((uint64_t)(seconds * CPU_HZ));
            speaker.update(cpu.totalCycles, CPU_HZ, false);
        }
    }

    std::string screenText() const {
        std::string out;
        int cols = video.textColumns();
        for (int r = 0; r < 24; r++) {
            std::string line;
            for (int c = 0; c < cols; c++) line += video.textCharAt(r, c);
            line.erase(line.find_last_not_of(' ') + 1);
            out += line + "\n";
        }
        return out;
    }

    std::string statusText() const {
        std::string s = modelName();
        for (int d = 0; d < 2; d++) {
            const DiskII::Drive& drv = disk.drive(d);
            s += "  |  D" + std::to_string(d + 1) + ": ";
            if (drv.loaded) {
                std::string name = drv.path.substr(drv.path.find_last_of("/\\") + 1);
                s += name;
                if (drv.writeProtected) s += " (WP)";
            } else {
                s += "empty";
            }
            if (disk.isMotorOn() && disk.currentDrive() == d) s += " [T" + std::to_string(disk.currentTrack(d)) + "]";
        }
        if (joyMode == JOY_MOUSE) s += "  |  Mouse joystick";
        else if (joyConnected && joyMode != JOY_NONE && joyMode != JOY_KEYPAD) s += "  |  Joystick";
        else if (keypadIsJoystick() && (keypadUsed || joyMode == JOY_KEYPAD)) s += "  |  Keypad joystick";
        if (warp) s += "  |  WARP";
        return s;
    }
};

#endif
