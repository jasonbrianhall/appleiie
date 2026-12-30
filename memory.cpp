#include "memory.h"
#include "disk.h"
#include "ppu.h"
#include "savestate.h"
#include "speaker.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include "testrom.h"

AppleIIMemory::AppleIIMemory() {
    memset(rom, 0xFF, sizeof(rom));
    powerOn();
}

// True if a 16K image ($C000-$FFFF) looks like an Apple //e or //c ROM
static bool looksLikeIIeRom(const uint8_t* r) {
    uint16_t resetVec = r[0x3FFC] | (r[0x3FFD] << 8);
    return r[0xFBB3 - 0xC000] == 0x06 && resetVec >= 0xC000;
}

bool AppleIIMemory::loadROM(const std::string& filename, std::string& error) {
    std::ifstream file(filename, std::ios::binary);
    if (!file) {
        error = "cannot open " + filename;
        return false;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return loadROMData(data, error);
}

void AppleIIMemory::loadBuiltinROM() {
    std::string err;
    loadROMData(std::vector<uint8_t>(TEST_ROM, TEST_ROM + sizeof(TEST_ROM)), err);
}

bool AppleIIMemory::loadROMData(const std::vector<uint8_t>& data, std::string& error) {
    memset(rom, 0xFF, sizeof(rom));
    const uint8_t* image = nullptr;

    if (data.size() == 0x3000 || data.size() == 0x2000 || data.size() == 0x2800) {
        // Apple II / II+ ROM: occupies the top of the address space
        memcpy(rom + (0x4000 - data.size()), data.data(), data.size());
        model = AppleModel::APPLE_II_PLUS;
        return true;
    }

    if (data.size() == 0x4000) {
        image = data.data();
    } else if (data.size() > 0x4000) {
        // Larger dumps (20K, 32K, ...) usually hold the 16K //e ROM at the end
        // (mapped to $C000-$FFFF), sometimes at the start. Look for the //e ID
        // byte at $FBB3 and a sane reset vector in each 16K window.
        size_t last = data.size() - 0x4000;
        std::vector<size_t> candidates = {last, 0};
        for (size_t off = 0x1000; off < last; off += 0x1000) candidates.push_back(off);
        for (size_t off : candidates) {
            if (looksLikeIIeRom(&data[off])) {
                image = &data[off];
                if (data.size() != 0x5000)
                    printf("Using 16K //e ROM at offset $%zX of %zu-byte file\n", off, data.size());
                break;
            }
        }
        if (!image) {
            error = "no Apple //e ROM found in " + std::to_string(data.size()) +
                    "-byte file (expected a 12K II/II+ or 16K //e ROM)";
            return false;
        }
    } else {
        error = "unsupported ROM size " + std::to_string(data.size()) +
                " bytes (expected 12288 for II/II+ or 16384 for //e)";
        return false;
    }

    memcpy(rom, image, 0x4000);
    // //e ID bytes: $FBB3 = $06; $FBC0 = $EA (unenhanced), $E0 (enhanced), $00 (//c)
    uint8_t id1 = rom[0xFBB3 - 0xC000];
    uint8_t id2 = rom[0xFBC0 - 0xC000];
    if (id1 == 0x06 && id2 == 0x00) {
        error = "this is an Apple //c ROM; only the ][+ and //e are supported";
        return false;
    }
    model = (id1 == 0x06 && id2 == 0xE0) ? AppleModel::APPLE_IIE_ENHANCED : AppleModel::APPLE_IIE;
    return true;
}

void AppleIIMemory::powerOn() {
    // Real DRAM powers up in a semi-random pattern; a simple alternating
    // pattern is enough to make the ROM do a cold start.
    for (int i = 0; i < 0x10000; i++) {
        mainRam[i] = (i & 2) ? 0xFF : 0x00;
        auxRam[i] = mainRam[i];
    }
    memset(lcBank1Main, 0, sizeof(lcBank1Main));
    memset(lcBank1Aux, 0, sizeof(lcBank1Aux));
    reset();
}

void AppleIIMemory::reset() {
    lcReadRam = false;
    lcWriteEnable = true;
    lcBank2 = true;
    lcPrewrite = false;
    store80 = ramRd = ramWrt = intCxRom = altZp = slotC3Rom = intC8Rom = false;
    if (video) video->reset(isIIe());
}

// ---------------------------------------------------------------------------
// Address decoding helpers

uint8_t* AppleIIMemory::ramPtr(uint16_t a, bool forWrite) {
    if (!isIIe()) return &mainRam[a];
    bool aux;
    if (a < 0x0200) {
        aux = altZp;
    } else {
        aux = forWrite ? ramWrt : ramRd;
        if (store80) {
            if (a >= 0x0400 && a < 0x0800)
                aux = video->page2;
            else if (video->hires && a >= 0x2000 && a < 0x4000)
                aux = video->page2;
        }
    }
    return aux ? &auxRam[a] : &mainRam[a];
}

uint8_t* AppleIIMemory::lcPtr(uint16_t a) {
    bool aux = isIIe() && altZp;
    if (a < 0xE000 && !lcBank2)
        return aux ? &lcBank1Aux[a - 0xD000] : &lcBank1Main[a - 0xD000];
    return aux ? &auxRam[a] : &mainRam[a];
}

uint8_t AppleIIMemory::floatingBus() const {
    // Approximation of the value left on the data bus by the video scanner
    return video ? video->floatingBus(*cycles) : 0;
}

// ---------------------------------------------------------------------------

uint8_t AppleIIMemory::read(uint16_t a) {
    if (a < 0xC000) return *ramPtr(a, false);
    if (a >= 0xD000) return lcReadRam ? *lcPtr(a) : rom[a - 0xC000];
    if (a < 0xC100) return io(a, false, 0);
    return cxRead(a);
}

void AppleIIMemory::write(uint16_t a, uint8_t v) {
    if (a < 0xC000) {
        *ramPtr(a, true) = v;
        return;
    }
    if (a >= 0xD000) {
        if (lcWriteEnable) *lcPtr(a) = v;
        return;
    }
    if (a < 0xC100) {
        io(a, true, v);
        return;
    }
    if (a == 0xCFFF) intC8Rom = false;
}

uint8_t AppleIIMemory::cxRead(uint16_t a) {
    if (a == 0xCFFF) {
        uint8_t v = (isIIe() && (intCxRom || intC8Rom)) ? rom[a - 0xC000] : 0xFF;
        intC8Rom = false;
        return v;
    }
    if (isIIe() && intCxRom) return rom[a - 0xC000];

    if (a < 0xC800) {
        int slot = (a >> 8) & 7;
        if (isIIe() && slot == 3 && !slotC3Rom) {
            intC8Rom = true;
            return rom[a - 0xC000];
        }
        if (slot == 6 && disk && disk->romEnabled())
            return disk->readROM(a & 0xFF);
        return floatingBus();
    }

    // $C800-$CFFF expansion ROM space
    if (isIIe() && intC8Rom) return rom[a - 0xC000];
    return floatingBus();
}

void AppleIIMemory::languageCard(uint16_t a, bool isWrite) {
    lcBank2 = (a & 0x08) == 0;
    lcReadRam = ((a & 3) == 0) || ((a & 3) == 3);
    if (a & 1) {
        if (!isWrite) {
            if (lcPrewrite) lcWriteEnable = true;
            lcPrewrite = true;
        } else {
            lcPrewrite = false;
        }
    } else {
        lcWriteEnable = false;
        lcPrewrite = false;
    }
}

uint8_t AppleIIMemory::io(uint16_t a, bool isWrite, uint8_t v) {
    uint8_t lo = a & 0xFF;
    uint64_t now = cycles ? *cycles : 0;

    // $C000-$C00F: keyboard (read) / //e memory switches (write)
    if (lo < 0x10) {
        if (isWrite && isIIe()) {
            switch (lo) {
            case 0x00: store80 = false; break;
            case 0x01: store80 = true; break;
            case 0x02: ramRd = false; break;
            case 0x03: ramRd = true; break;
            case 0x04: ramWrt = false; break;
            case 0x05: ramWrt = true; break;
            case 0x06: intCxRom = false; break;
            case 0x07: intCxRom = true; break;
            case 0x08: altZp = false; break;
            case 0x09: altZp = true; break;
            case 0x0A: slotC3Rom = false; break;
            case 0x0B: slotC3Rom = true; break;
            case 0x0C: video->col80 = false; break;
            case 0x0D: video->col80 = true; break;
            case 0x0E: video->altChar = false; break;
            case 0x0F: video->altChar = true; break;
            }
            return 0;
        }
        return keyboard->poll();
    }

    // $C010-$C01F: keyboard strobe / //e status flags
    if (lo < 0x20) {
        uint8_t key = keyboard->data() & 0x7F;
        if (lo == 0x10 || isWrite || !isIIe()) {
            bool down = keyboard->anyKeyDown();
            keyboard->clearStrobe();
            return isIIe() ? (uint8_t)((down ? 0x80 : 0) | key) : floatingBus();
        }
        bool flag = false;
        switch (lo) {
        case 0x11: flag = lcBank2; break;
        case 0x12: flag = lcReadRam; break;
        case 0x13: flag = ramRd; break;
        case 0x14: flag = ramWrt; break;
        case 0x15: flag = intCxRom; break;
        case 0x16: flag = altZp; break;
        case 0x17: flag = slotC3Rom; break;
        case 0x18: flag = store80; break;
        case 0x19: flag = !video->inVBL(now); break;
        case 0x1A: flag = video->text; break;
        case 0x1B: flag = video->mixed; break;
        case 0x1C: flag = video->page2; break;
        case 0x1D: flag = video->hires; break;
        case 0x1E: flag = video->altChar; break;
        case 0x1F: flag = video->col80; break;
        }
        return (flag ? 0x80 : 0) | key;
    }

    // $C020: cassette output (ignored)
    if (lo < 0x30) return floatingBus();

    // $C030: speaker
    if (lo < 0x40) {
        if (speaker) speaker->toggle(now);
        return floatingBus();
    }

    // $C040: utility strobe
    if (lo < 0x50) return floatingBus();

    // $C050-$C05F: video modes and annunciators
    if (lo < 0x60) {
        video->softSwitch(lo, isIIe());
        return floatingBus();
    }

    // $C060-$C06F: cassette in, push buttons, paddles
    if (lo < 0x70) {
        uint8_t fb = floatingBus() & 0x7F;
        switch (lo & 0x07) {
        case 0x00: return fb;  // cassette input
        case 0x01: return (button[0] ? 0x80 : 0) | fb;
        case 0x02: return (button[1] ? 0x80 : 0) | fb;
        case 0x03: return (button[2] ? 0x80 : 0) | fb;
        default: {
            int p = (lo & 0x07) - 4;
            uint64_t elapsed = now - paddleTriggerCycle;
            return (elapsed < (uint64_t)paddle[p] * 11 ? 0x80 : 0) | fb;
        }
        }
    }

    // $C070: paddle timer trigger
    if (lo < 0x80) {
        paddleTriggerCycle = now;
        return floatingBus();
    }

    // $C080-$C08F: language card
    if (lo < 0x90) {
        languageCard(a, isWrite);
        return floatingBus();
    }

    // $C090-$C0FF: slot I/O
    int slot = (lo >> 4) - 8;
    if (slot == 6 && disk) return disk->io(lo & 0x0F, isWrite, v);
    return floatingBus();
}

// ---------------------------------------------------------------------------
// Save states

uint32_t AppleIIMemory::romCrc() const {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < sizeof(rom); i++) {
        crc ^= rom[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
    return ~crc;
}

void AppleIIMemory::saveState(StateWriter& w) const {
    w.u8((uint8_t)model);
    w.u32(romCrc());
    w.bytes(mainRam, sizeof(mainRam));
    w.bytes(auxRam, sizeof(auxRam));
    w.bytes(lcBank1Main, sizeof(lcBank1Main));
    w.bytes(lcBank1Aux, sizeof(lcBank1Aux));
    for (bool f : {lcReadRam, lcWriteEnable, lcBank2, lcPrewrite, store80, ramRd, ramWrt, intCxRom,
                   altZp, slotC3Rom, intC8Rom})
        w.b(f);
    w.u64(paddleTriggerCycle);
}

bool AppleIIMemory::loadState(StateReader& r) {
    // (model and ROM are checked by the caller before anything is changed)
    r.u8();
    r.u32();
    r.bytes(mainRam, sizeof(mainRam));
    r.bytes(auxRam, sizeof(auxRam));
    r.bytes(lcBank1Main, sizeof(lcBank1Main));
    r.bytes(lcBank1Aux, sizeof(lcBank1Aux));
    for (bool* f : {&lcReadRam, &lcWriteEnable, &lcBank2, &lcPrewrite, &store80, &ramRd, &ramWrt, &intCxRom,
                    &altZp, &slotC3Rom, &intC8Rom})
        *f = r.b();
    paddleTriggerCycle = r.u64();
    return r.ok;
}
