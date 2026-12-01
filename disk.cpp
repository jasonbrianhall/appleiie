#include "disk.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unistd.h>

// Disk II 16-sector boot ROM (P5, 341-0027), mapped at $C600-$C6FF
const uint8_t DiskII::BOOT_ROM[256] = {
    0xA2,0x20,0xA0,0x00,0xA2,0x03,0x86,0x3C,0x8A,0x0A,0x24,0x3C,0xF0,0x10,0x05,0x3C,
    0x49,0xFF,0x29,0x7E,0xB0,0x08,0x4A,0xD0,0xFB,0x98,0x9D,0x56,0x03,0xC8,0xE8,0x10,
    0xE5,0x20,0x58,0xFF,0xBA,0xBD,0x00,0x01,0x0A,0x0A,0x0A,0x0A,0x85,0x2B,0xAA,0xBD,
    0x8E,0xC0,0xBD,0x8C,0xC0,0xBD,0x8A,0xC0,0xBD,0x89,0xC0,0xA0,0x50,0xBD,0x80,0xC0,
    0x98,0x29,0x03,0x0A,0x05,0x2B,0xAA,0xBD,0x81,0xC0,0xA9,0x56,0x20,0xA8,0xFC,0x88,
    0x10,0xEB,0x85,0x26,0x85,0x3D,0x85,0x41,0xA9,0x08,0x85,0x27,0x18,0x08,0xBD,0x8C,
    0xC0,0x10,0xFB,0x49,0xD5,0xD0,0xF7,0xBD,0x8C,0xC0,0x10,0xFB,0xC9,0xAA,0xD0,0xF3,
    0xEA,0xBD,0x8C,0xC0,0x10,0xFB,0xC9,0x96,0xF0,0x09,0x28,0x90,0xDF,0x49,0xAD,0xF0,
    0x25,0xD0,0xD9,0xA0,0x03,0x85,0x40,0xBD,0x8C,0xC0,0x10,0xFB,0x2A,0x85,0x3C,0xBD,
    0x8C,0xC0,0x10,0xFB,0x25,0x3C,0x88,0xD0,0xEC,0x28,0xC5,0x3D,0xD0,0xBE,0xA5,0x40,
    0xC5,0x41,0xD0,0xB8,0xB0,0xB7,0xA0,0x56,0x84,0x3C,0xBC,0x8C,0xC0,0x10,0xFB,0x59,
    0xD6,0x02,0xA4,0x3C,0x88,0x99,0x00,0x03,0xD0,0xEE,0x84,0x3C,0xBC,0x8C,0xC0,0x10,
    0xFB,0x59,0xD6,0x02,0xA4,0x3C,0x91,0x26,0xC8,0xD0,0xEF,0xBC,0x8C,0xC0,0x10,0xFB,
    0x59,0xD6,0x02,0xD0,0x87,0xA0,0x00,0xA2,0x56,0xCA,0x30,0xFB,0xB1,0x26,0x5E,0x00,
    0x03,0x2A,0x5E,0x00,0x03,0x2A,0x91,0x26,0xC8,0xD0,0xEE,0xE6,0x27,0xE6,0x3D,0xA5,
    0x3D,0xCD,0x00,0x08,0xA6,0x2B,0x90,0xDB,0x4C,0x01,0x08,0x00,0x00,0x00,0x00,0x00,
};

// 6-and-2 write translate table
static const uint8_t GCR62[64] = {
    0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6, 0xA7, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB2, 0xB3,
    0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3,
    0xD6, 0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xE5, 0xE6, 0xE7, 0xE9, 0xEA, 0xEB, 0xEC,
    0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,
};

// Physical sector -> sector index within the image file's track
static const int DOS_ORDER[16] = {0x0, 0x7, 0xE, 0x6, 0xD, 0x5, 0xC, 0x4,
                                  0xB, 0x3, 0xA, 0x2, 0x9, 0x1, 0x8, 0xF};
static const int PRODOS_ORDER[16] = {0x0, 0x8, 0x1, 0x9, 0x2, 0xA, 0x3, 0xB,
                                     0x4, 0xC, 0x5, 0xD, 0x6, 0xE, 0x7, 0xF};

static const uint8_t FLIP2[4] = {0, 2, 1, 3};
static const int VOLUME = 254;

DiskII::DiskII() {}

DiskII::~DiskII() { flushAll(); }

// ---------------------------------------------------------------------------
// Image <-> nibble conversion

void DiskII::nibblizeTrack(const uint8_t* sectors, uint8_t* out, int track, ImageFormat fmt) {
    const int* order = fmt == FORMAT_PRODOS ? PRODOS_ORDER : DOS_ORDER;
    int pos = 0;
    auto put = [&](uint8_t b) { if (pos < NIB_TRACK_BYTES) out[pos++] = b; };
    auto put44 = [&](uint8_t v) { put((v >> 1) | 0xAA); put(v | 0xAA); };

    // 16 sectors of ~363 nibbles leave ~848 nibbles of gap per track
    const int gap1 = 48, gap2 = 6, gap3 = 27;
    for (int i = 0; i < gap1; i++) put(0xFF);

    for (int phys = 0; phys < SECTORS; phys++) {
        // Address field
        put(0xD5); put(0xAA); put(0x96);
        put44(VOLUME); put44(track); put44(phys); put44(VOLUME ^ track ^ phys);
        put(0xDE); put(0xAA); put(0xEB);
        for (int i = 0; i < gap2; i++) put(0xFF);

        // Data field (6-and-2 encoded)
        const uint8_t* data = sectors + order[phys] * 256;
        uint8_t buf[342];
        for (int i = 0; i < 86; i++) {
            uint8_t v = FLIP2[data[i] & 3] | (FLIP2[data[i + 86] & 3] << 2);
            if (i + 172 < 256) v |= FLIP2[data[i + 172] & 3] << 4;
            buf[i] = v;
        }
        for (int i = 0; i < 256; i++) buf[86 + i] = data[i] >> 2;

        put(0xD5); put(0xAA); put(0xAD);
        uint8_t prev = 0;
        for (int i = 0; i < 342; i++) {
            put(GCR62[buf[i] ^ prev]);
            prev = buf[i];
        }
        put(GCR62[prev]);
        put(0xDE); put(0xAA); put(0xEB);
        for (int i = 0; i < gap3; i++) put(0xFF);
    }
    while (pos < NIB_TRACK_BYTES) out[pos++] = 0xFF;
}

bool DiskII::denibblizeTrack(const uint8_t* nib, uint8_t* sectors, int track, ImageFormat fmt) {
    static int8_t decode[256];
    static bool init = false;
    if (!init) {
        memset(decode, -1, sizeof(decode));
        for (int i = 0; i < 64; i++) decode[GCR62[i]] = (int8_t)i;
        init = true;
    }
    const int* order = fmt == FORMAT_PRODOS ? PRODOS_ORDER : DOS_ORDER;
    const int N = NIB_TRACK_BYTES;
    auto at = [&](int i) { return nib[((i % N) + N) % N]; };
    auto dec44 = [&](int i) { return (uint8_t)(((at(i) << 1) | 1) & at(i + 1)); };

    bool found[SECTORS] = {false};
    int foundCount = 0;
    for (int i = 0; i < N; i++) {
        if (at(i) != 0xD5 || at(i + 1) != 0xAA || at(i + 2) != 0x96) continue;
        uint8_t vol = dec44(i + 3), trk = dec44(i + 5), sec = dec44(i + 7), chk = dec44(i + 9);
        if ((vol ^ trk ^ sec) != chk || sec >= SECTORS || trk != track) continue;

        // Find the data field that follows
        int d = -1;
        for (int j = i + 11; j < i + 11 + 64; j++) {
            if (at(j) == 0xD5 && at(j + 1) == 0xAA && at(j + 2) == 0xAD) { d = j + 3; break; }
            if (at(j) == 0xD5 && at(j + 1) == 0xAA && at(j + 2) == 0x96) break;
        }
        if (d < 0) continue;

        uint8_t buf[342];
        uint8_t prev = 0;
        bool ok = true;
        for (int k = 0; k < 342; k++) {
            int v = decode[at(d + k)];
            if (v < 0) { ok = false; break; }
            buf[k] = prev ^ (uint8_t)v;
            prev = buf[k];
        }
        if (!ok) continue;
        int c = decode[at(d + 342)];
        if (c < 0 || (uint8_t)c != prev) continue;

        uint8_t* data = sectors + order[sec] * 256;
        for (int k = 0; k < 256; k++) {
            uint8_t two = buf[k % 86] >> (2 * (k / 86));
            data[k] = (buf[86 + k] << 2) | FLIP2[two & 3];
        }
        if (!found[sec]) { found[sec] = true; foundCount++; }
        i = d + 342;
    }
    return foundCount == SECTORS;
}

// ---------------------------------------------------------------------------
// Disk insertion / saving

static std::string lowerExt(const std::string& path) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string e = path.substr(dot + 1);
    std::transform(e.begin(), e.end(), e.begin(), ::tolower);
    return e;
}

bool DiskII::loadDisk(int d, const std::string& filename, bool writeProtect) {
    if (d < 0 || d >= NUM_DRIVES) return false;

    std::ifstream file(filename, std::ios::binary);
    if (!file) {
        fprintf(stderr, "Failed to open disk image: %s\n", filename.c_str());
        return false;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();

    std::string ext = lowerExt(filename);
    ImageFormat fmt;
    int tracks;
    if (ext == "nib" || (data.size() % NIB_TRACK_BYTES == 0 && data.size() / NIB_TRACK_BYTES >= 35 &&
                         data.size() % SECTOR_TRACK_BYTES != 0)) {
        fmt = FORMAT_NIB;
        tracks = (int)(data.size() / NIB_TRACK_BYTES);
    } else {
        if (data.size() % SECTOR_TRACK_BYTES != 0) {
            fprintf(stderr, "Unsupported disk image size (%zu bytes): %s\n", data.size(), filename.c_str());
            return false;
        }
        tracks = (int)(data.size() / SECTOR_TRACK_BYTES);
        if (ext == "po") {
            fmt = FORMAT_PRODOS;
        } else if (ext == "do") {
            fmt = FORMAT_DOS;
        } else {
            // .dsk can be either order: look for a ProDOS volume directory
            // header in block 2 as it would appear in a ProDOS-ordered file.
            bool prodosOrder = data.size() > 0x405 && data[0x400] == 0 && data[0x401] == 0 &&
                               (data[0x404] & 0xF0) == 0xF0 && (data[0x404] & 0x0F) != 0 &&
                               data[0x405] >= 'A' && data[0x405] <= 'Z';
            fmt = prodosOrder ? FORMAT_PRODOS : FORMAT_DOS;
        }
    }
    if (tracks < 35 || tracks > MAX_TRACKS) {
        fprintf(stderr, "Unsupported track count (%d): %s\n", tracks, filename.c_str());
        return false;
    }

    flush(d);
    Drive& drv = drives[d];
    drv = Drive();
    drv.path = filename;
    drv.format = fmt;
    drv.numTracks = tracks;
    drv.image = data;
    drv.nibbles.assign((size_t)tracks * NIB_TRACK_BYTES, 0xFF);
    if (fmt == FORMAT_NIB) {
        drv.nibbles = data;
    } else {
        for (int t = 0; t < tracks; t++)
            nibblizeTrack(&data[(size_t)t * SECTOR_TRACK_BYTES], &drv.nibbles[(size_t)t * NIB_TRACK_BYTES], t, fmt);
    }
    drv.writeProtected = writeProtect || access(filename.c_str(), W_OK) != 0;
    drv.loaded = true;
    everLoaded = true;

    static const char* names[] = {"DOS 3.3 order", "ProDOS order", "nibble"};
    printf("Drive %d: %s (%d tracks, %s%s)\n", d + 1, filename.c_str(), tracks, names[fmt],
           drv.writeProtected ? ", write-protected" : "");
    return true;
}

bool DiskII::flush(int d) {
    Drive& drv = drives[d];
    if (!drv.loaded || !drv.dirty) return true;
    drv.dirty = false;
    if (drv.writeProtected) return true;

    if (drv.format == FORMAT_NIB) {
        drv.image = drv.nibbles;
    } else {
        for (int t = 0; t < drv.numTracks; t++) {
            uint8_t* sectors = &drv.image[(size_t)t * SECTOR_TRACK_BYTES];
            if (!denibblizeTrack(&drv.nibbles[(size_t)t * NIB_TRACK_BYTES], sectors, t, drv.format)) {
                // Sectors that could not be decoded keep their previous contents.
            }
        }
    }
    std::ofstream out(drv.path, std::ios::binary | std::ios::trunc);
    if (!out) {
        fprintf(stderr, "Failed to save disk image: %s\n", drv.path.c_str());
        return false;
    }
    out.write((const char*)drv.image.data(), drv.image.size());
    return (bool)out;
}

void DiskII::flushAll() {
    for (int d = 0; d < NUM_DRIVES; d++) flush(d);
}

void DiskII::eject(int d) {
    if (d < 0 || d >= NUM_DRIVES) return;
    flush(d);
    int ht = drives[d].halfTrack;
    drives[d] = Drive();
    drives[d].halfTrack = ht;
}

// ---------------------------------------------------------------------------
// Controller

void DiskII::setPhase(int phase, bool on) {
    if (on) phases |= (1 << phase);
    else phases &= ~(1 << phase);

    // Head moves toward an energised magnet adjacent to its current position
    Drive& drv = drives[curDrive];
    int ht = drv.halfTrack;
    int dir = 0;
    if (phases & (1 << ((ht + 1) & 3))) dir += 1;
    if (phases & (1 << ((ht + 3) & 3))) dir -= 1;
    if (dir) {
        ht += dir;
        ht = std::max(0, std::min(ht, MAX_TRACKS * 2 - 1));
        drv.halfTrack = ht;
    }
}

uint8_t DiskII::readNibble() {
    Drive& drv = drives[curDrive];
    if (!isMotorOn()) return latch;
    int track = drv.halfTrack / 2;
    if (!drv.loaded || track >= drv.numTracks) {
        noise = noise * 1103515245 + 12345;
        latch = (noise >> 16) & 0x7F;  // no disk: random bits, never a valid nibble
        return latch;
    }
    // Between complete nibbles the real latch holds a partially shifted-in
    // value with bit 7 clear. Software polls with LDA/BPL so it skips these,
    // and DOS's "is the drive spinning?" check sees the latch changing even
    // inside runs of identical sync bytes.
    if (latchFull) {
        latchFull = false;
        latch >>= 1;
        return latch;
    }
    latch = drv.nibbles[(size_t)track * NIB_TRACK_BYTES + drv.nibblePos];
    drv.nibblePos = (drv.nibblePos + 1) % NIB_TRACK_BYTES;
    latchFull = true;
    return latch;
}

void DiskII::writeNibble(uint8_t value) {
    Drive& drv = drives[curDrive];
    if (!isMotorOn() || !drv.loaded) return;
    int track = drv.halfTrack / 2;
    if (track >= drv.numTracks) return;
    if (!drv.writeProtected) {
        drv.nibbles[(size_t)track * NIB_TRACK_BYTES + drv.nibblePos] = value;
        drv.dirty = true;
    }
    drv.nibblePos = (drv.nibblePos + 1) % NIB_TRACK_BYTES;
}

void DiskII::updateMotor() {
    if (motorOn && motorOffCycle && now() >= motorOffCycle) {
        motorOn = false;
        motorOffCycle = 0;
        flushAll();  // persist writes when the drive stops
    }
}

uint8_t DiskII::io(uint8_t off, bool isWrite, uint8_t value) {
    updateMotor();
    switch (off) {
    case 0x0: case 0x1: case 0x2: case 0x3:
    case 0x4: case 0x5: case 0x6: case 0x7:
        setPhase(off >> 1, off & 1);
        break;
    case 0x8:
        // A real drive keeps spinning for about a second after power is removed
        if (motorOn && motorOffCycle == 0) motorOffCycle = now() + 1000000;
        break;
    case 0x9: motorOn = true; motorOffCycle = 0; break;
    case 0xA: curDrive = 0; break;
    case 0xB: curDrive = 1; break;
    case 0xC: q6 = false; break;
    case 0xD: q6 = true; break;
    case 0xE: q7 = false; break;
    case 0xF: q7 = true; break;
    }

    if (isWrite && q6 && q7 && (off & 1)) {
        latch = value;  // load data register for writing
        return 0;
    }

    if (off == 0xC) {
        if (q7) {
            writeNibble(latch);
            return latch;
        }
        return readNibble();
    }
    if (!(off & 1)) {
        if (q6 && !q7) {
            // Sense write protect: bit 7 set when protected
            const Drive& drv = drives[curDrive];
            return (drv.writeProtected ? 0x80 : 0x00) | (latch & 0x7F);
        }
        return latch;
    }
    return 0;
}
