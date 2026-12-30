// memory.h - Apple II / II+ / //e memory map, soft switches and I/O dispatch
#ifndef MEMORY_H
#define MEMORY_H

#include <cstdint>
#include <string>
#include <vector>

class AppleIIVideo;
class StateWriter;
class StateReader;
class AppleIIKeyboard;
class DiskII;
class Speaker;

enum class AppleModel {
    APPLE_II_PLUS,      // 12K ROM ($D000-$FFFF), 48K + 16K language card
    APPLE_IIE,          // 16K ROM ($C000-$FFFF), 128K (64K main + 64K aux)
    APPLE_IIE_ENHANCED  // same as //e but with 65C02 + enhanced ROM
};

class AppleIIMemory {
public:
    AppleIIMemory();

    // Devices (owned elsewhere)
    AppleIIVideo* video = nullptr;
    AppleIIKeyboard* keyboard = nullptr;
    DiskII* disk = nullptr;
    Speaker* speaker = nullptr;
    const uint64_t* cycles = nullptr;  // CPU cycle counter

    AppleModel model = AppleModel::APPLE_IIE;
    bool isIIe() const { return model != AppleModel::APPLE_II_PLUS; }

    // RAM
    uint8_t mainRam[0x10000];      // $D000-$DFFF here is language-card bank 2
    uint8_t auxRam[0x10000];
    uint8_t lcBank1Main[0x1000];   // language-card bank 1 ($D000-$DFFF)
    uint8_t lcBank1Aux[0x1000];

    // ROM image covering $C000-$FFFF (only $D000+ valid on a II+)
    uint8_t rom[0x4000];

    // Language card state
    bool lcReadRam = false;
    bool lcWriteEnable = true;
    bool lcBank2 = true;
    bool lcPrewrite = false;

    // //e memory soft switches
    bool store80 = false;
    bool ramRd = false;
    bool ramWrt = false;
    bool intCxRom = false;
    bool altZp = false;
    bool slotC3Rom = false;
    bool intC8Rom = false;

    // Game I/O
    uint8_t paddle[4] = {255, 255, 255, 255};  // 255 = nothing connected
    bool button[3] = {false, false, false};
    uint64_t paddleTriggerCycle = 0;

    // Load a ROM file and select the machine model from its size / ID bytes.
    bool loadROM(const std::string& filename, std::string& error);
    bool loadROMData(const std::vector<uint8_t>& data, std::string& error);
    // The test ROM built into the program (Applefreerom/testrom.s): used
    // when no Apple ROM is found
    void loadBuiltinROM();

    void powerOn();   // clear RAM, reset all switches
    void reset();     // Ctrl-Reset: reset soft switches (RAM preserved)

    uint8_t read(uint16_t address);
    void write(uint16_t address, uint8_t value);

    // Save states: RAM and every switch (not the ROM; romCrc() tells
    // whether a state was made with the same one)
    void saveState(StateWriter& w) const;
    bool loadState(StateReader& r);
    uint32_t romCrc() const;

    // Side-effect-free access for the video renderer / debugger
    uint8_t peekMain(uint16_t a) const { return mainRam[a]; }
    uint8_t peekAux(uint16_t a) const { return auxRam[a]; }

private:
    uint8_t* ramPtr(uint16_t address, bool forWrite);
    uint8_t* lcPtr(uint16_t address);
    uint8_t io(uint16_t address, bool isWrite, uint8_t value);
    uint8_t cxRead(uint16_t address);
    void languageCard(uint16_t address, bool isWrite);
    uint8_t floatingBus() const;
};

#endif
