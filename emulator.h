// emulator.h - the complete machine (CPU, memory, video, disks, speaker),
// shared by the GTK/ncurses frontend (main.cpp) and the SDL3 frontend
// (main_sdl.cpp, also used for MS-DOS).
#ifndef EMULATOR_H
#define EMULATOR_H

#include "cpu.h"
#include "disk.h"
#include "memory.h"
#include "ppu.h"
#include "speaker.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <iostream>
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

    bool warp = false;          // run as fast as possible
    bool fastDisk = true;
    double (*wallClock)() = nullptr;   // seconds; set by the frontend       // run at full speed while a drive motor is on
    bool capsLock = true;       // force typed letters to upper case
    bool running = true;
    std::deque<uint16_t> typeQueue;   // 0x100 = pause one second
    uint64_t typePauseUntil = 0;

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
        static const char* names[] = {"Apple ][+", "Apple //e", "Apple //e (enhanced)"};
        printf("ROM: %s -> %s\n", path.c_str(), names[(int)mem.model]);
        return true;
    }

    const char* modelName() const {
        switch (mem.model) {
        case AppleModel::APPLE_II_PLUS: return "Apple ][+";
        case AppleModel::APPLE_IIE: return "Apple //e";
        default: return "Apple //e Enhanced";
        }
    }

    void powerCycle() {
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
        }
        disk.updateMotor();
    }

    bool fullSpeed() const { return warp || (fastDisk && disk.isMotorOn()); }

    uint64_t frameCount() const { return cpu.totalCycles / CYCLES_PER_FRAME; }

    // Copy joystick and Apple-key state to the game port. With no joystick
    // the paddle inputs read like an empty port (timer runs to the maximum).
    void updateGamePort() {
        bool js = joyConnected;
        for (int i = 0; i < 4; i++) mem.paddle[i] = js ? joyPaddle[i] : 255;
        mem.button[0] = appleKey[0] || (js && joyButton[0]);
        mem.button[1] = appleKey[1] || (js && joyButton[1]);
        mem.button[2] = js && joyButton[2];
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
        if (joyConnected) s += "  |  Joystick";
        if (warp) s += "  |  WARP";
        return s;
    }
};

#endif
