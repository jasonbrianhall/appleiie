#include "disk.h"
#include "savestate.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <regex>
#ifdef _WIN32
#include <io.h>
#define access _access
#define W_OK 2
#else
#include <unistd.h>
#endif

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

int DiskII::denibblizeTrack(const uint8_t* nib, uint8_t* sectors, int track, ImageFormat fmt) {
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
    return foundCount;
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
    if (data.size() >= 12 && (memcmp(data.data(), "WOZ1", 4) == 0 || memcmp(data.data(), "WOZ2", 4) == 0)) {
        flush(d);
        Drive& drv = drives[d];
        int ht = drv.halfTrack;
        drv = Drive();
        drv.halfTrack = ht;
        std::string err;
        if (!loadWoz(drv, data, err)) {
            drv = Drive();
            drv.halfTrack = ht;
            fprintf(stderr, "Unsupported WOZ image (%s): %s\n", err.c_str(), filename.c_str());
            return false;
        }
        drv.path = filename;
        drv.format = FORMAT_WOZ;
        drv.image = data;
        drv.writeProtected = drv.writeProtected || writeProtect || access(filename.c_str(), W_OK) != 0;
        drv.loaded = true;
        drv.gen = ++genCounter;
        everLoaded = true;
        wozLastCycle = now();
        printf("Drive %d: %s (WOZ%c bitstream, %zu tracks%s)\n", d + 1, filename.c_str(), data[3],
               drv.wozTracks.size(), drv.writeProtected ? ", write-protected" : "");
        return true;
    }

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
    int keepHt = drv.halfTrack;
    drv = Drive();
    drv.halfTrack = keepHt;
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
    drv.gen = ++genCounter;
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

    if (drv.format == FORMAT_WOZ) {
        return saveWoz(drv);
    } else if (drv.format == FORMAT_NIB) {
        drv.image = drv.nibbles;
    } else {
        // Sectors that can't be decoded keep their previous contents: the
        // program wrote them in a form a .dsk/.po file can't hold (its own
        // format, or copy protection). Say so once for each such track.
        std::string bad;
        int badSectors = 0;
        for (int t = 0; t < drv.numTracks; t++) {
            uint8_t* sectors = &drv.image[(size_t)t * SECTOR_TRACK_BYTES];
            int found = denibblizeTrack(&drv.nibbles[(size_t)t * NIB_TRACK_BYTES], sectors, t, drv.format);
            if (found < SECTORS && !(drv.warnedTracks & (1ull << t))) {
                drv.warnedTracks |= 1ull << t;
                badSectors += SECTORS - found;
                bad += (bad.empty() ? "" : ", ") + std::to_string(t);
            }
        }
        if (badSectors) {
            std::string name = drv.path.substr(drv.path.find_last_of("/\\") + 1);
            std::string msg = "Drive " + std::to_string(d + 1) + ": " + std::to_string(badSectors) + " sector" +
                              (badSectors == 1 ? "" : "s") + " on track" + (bad.find(',') == std::string::npos ? " " : "s ") +
                              bad + " couldn't be saved to " + name +
                              ".\nThe program wrote them in a form a ." + lowerExt(drv.path) +
                              " file can't hold, so the file keeps what was there before.\n"
                              "A .woz or .nib image keeps everything.";
            fprintf(stderr, "%s\n", msg.c_str());
            warning = warning.empty() ? msg : warning + "\n\n" + msg;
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

void DiskII::swapDrives() {
    flushAll();
    int ht0 = drives[0].halfTrack, ht1 = drives[1].halfTrack;
    std::swap(drives[0], drives[1]);
    for (int d = 0; d < NUM_DRIVES; d++) {
        drives[d].halfTrack = d == 0 ? ht0 : ht1;   // the head belongs to the drive
        drives[d].lastTrackIndex = -1;
        drives[d].gen = ++genCounter;
    }
    wozLastCycle = now();
}

// Splits "Prince of Persia side A.woz" into the game ("prince of persia"),
// the side or disk ("a") and the extension ("woz"). False if the name has
// no side or disk at the end.
static bool sideOf(const std::string& fileName, std::string& game, std::string& side, std::string& ext) {
    size_t dot = fileName.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return false;
    ext = fileName.substr(dot + 1);
    std::string base = fileName.substr(0, dot);
    for (char& c : ext) c = (char)tolower((unsigned char)c);
    for (char& c : base) c = (char)tolower((unsigned char)c);
    // ... [separator or "side"/"disk"] [number or letter] [" of N"] [closing bracket]
    static const std::regex re(
        "^(.*?)(?:[ _\\-\\(\\[]+(?:side|disk|disc)?[ _\\-]*|(?:side|disk|disc)[ _\\-]*)"
        "([0-9]+|[a-z])(?: *of *[0-9]+)?[ \\)\\]]*$");
    std::smatch m;
    if (!std::regex_match(base, m, re)) return false;
    game = m[1].str();
    while (!game.empty() && (game.back() == ' ' || game.back() == '-' || game.back() == '_')) game.pop_back();
    side = m[2].str();
    return !game.empty();
}

std::string DiskII::nextSide(const std::string& fileName, const std::vector<std::string>& folderNames) {
    std::string game, side, ext;
    if (!sideOf(fileName, game, side, ext)) return "";
    auto order = [](const std::string& s) {   // numbers by value, letters A-Z
        return isdigit((unsigned char)s[0]) ? atol(s.c_str()) : 100000L + s[0];
    };
    long mine = order(side);
    std::string first, next;
    long firstKey = 0, nextKey = 0;
    for (const std::string& n : folderNames) {
        std::string g, s, e;
        if (!sideOf(n, g, s, e) || g != game || e != ext) continue;
        long k = order(s);
        if (k == mine) continue;
        if (first.empty() || k < firstKey) { first = n; firstKey = k; }
        if (k > mine && (next.empty() || k < nextKey)) { next = n; nextKey = k; }
    }
    return next.empty() ? first : next;
}

void DiskII::eject(int d) {
    if (d < 0 || d >= NUM_DRIVES) return;
    flush(d);
    int ht = drives[d].halfTrack;
    drives[d] = Drive();
    drives[d].halfTrack = ht;
    drives[d].gen = ++genCounter;
}

// ---------------------------------------------------------------------------
// Controller

void DiskII::setPhase(int phase, bool on) {
    if (isWoz()) wozAdvance();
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
        drv.gen = ++genCounter;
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
    // Bring the bitstream up to date before any state change
    if (isWoz()) wozAdvance();
    else wozLastCycle = now();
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
    case 0xA: curDrive = 0; wozLastCycle = now(); break;
    case 0xB: curDrive = 1; wozLastCycle = now(); break;
    case 0xC: q6 = false; break;
    case 0xD: q6 = true; break;
    case 0xE: q7 = false; break;
    case 0xF: q7 = true; break;
    }

    if (isWrite && q6 && q7 && (off & 1)) {
        latch = value;  // load data register for writing
        writeReg = value;
        return 0;
    }

    if (off == 0xC && isWoz()) return q7 ? latch : wozRead();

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

// ---------------------------------------------------------------------------
// WOZ bitstream support
//
// WOZ images store the raw bits of each track, so copy protection that
// depends on sync patterns, bit slips, track lengths, half tracks or timing
// works. The disk spins in real time: one bit cell every ~4 CPU cycles. Bits
// go through a simplified model of the controller's logic state sequencer:
// leading zeros are ignored, a byte is complete when bit 7 is set, and the
// completed byte stays readable for about two bit cells.

static uint32_t crc32(const uint8_t* p, size_t n) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }

bool DiskII::loadWoz(Drive& drv, const std::vector<uint8_t>& data, std::string& err) {
    if (data[4] != 0xFF || data[5] != 0x0A || data[6] != 0x0D || data[7] != 0x0A) {
        err = "bad header";
        return false;
    }
    int version = data[3] - '0';
    uint32_t storedCrc = rd32(&data[8]);
    if (storedCrc != 0 && storedCrc != crc32(&data[12], data.size() - 12)) {
        err = "CRC mismatch (file is damaged)";
        return false;
    }

    bool haveInfo = false, haveTmap = false, haveTrks = false;
    memset(drv.tmap, 0xFF, sizeof(drv.tmap));
    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        uint32_t id = rd32(&data[pos]);
        uint32_t size = rd32(&data[pos + 4]);
        size_t body = pos + 8;
        if (body + size > data.size()) break;
        const uint8_t* b = &data[body];
        if (id == 0x4F464E49) {  // "INFO"
            if (b[1] != 1) {
                err = "not a 5.25-inch disk";
                return false;
            }
            drv.writeProtected = b[2] != 0;
            if (version >= 2 && size > 39 && b[39] != 0) drv.cyclesPerBit = b[39] / 8.0;  // 125 ns units
            haveInfo = true;
        } else if (id == 0x50414D54) {  // "TMAP"
            memcpy(drv.tmap, b, std::min<uint32_t>(size, 160));
            haveTmap = true;
        } else if (id == 0x534B5254) {  // "TRKS"
            if (version == 1) {
                const size_t REC = 6656;
                for (size_t i = 0; i + REC <= size; i += REC) {
                    WozTrack t;
                    t.bitCount = rd16(b + i + 6648);
                    t.fileOffset = body + i;
                    size_t bytes = std::min<size_t>((t.bitCount + 7) / 8, 6646);
                    t.bits.assign(b + i, b + i + bytes);
                    drv.wozTracks.push_back(t);
                }
            } else {
                for (int i = 0; i < 160 && (size_t)i * 8 + 8 <= size; i++) {
                    uint16_t startBlock = rd16(b + i * 8);
                    uint16_t blockCount = rd16(b + i * 8 + 2);
                    uint32_t bitCount = rd32(b + i * 8 + 4);
                    WozTrack t;
                    if (startBlock && blockCount && bitCount) {
                        size_t off = (size_t)startBlock * 512;
                        size_t bytes = (bitCount + 7) / 8;
                        if (off + bytes > data.size()) {
                            err = "track data out of range";
                            return false;
                        }
                        t.bitCount = bitCount;
                        t.fileOffset = off;
                        t.bits.assign(&data[off], &data[off] + bytes);
                    }
                    drv.wozTracks.push_back(t);
                }
            }
            haveTrks = true;
        }
        pos = body + size;
    }
    if (!haveInfo || !haveTmap || !haveTrks) {
        err = "missing INFO/TMAP/TRKS chunk";
        return false;
    }
    drv.numTracks = 35;
    return true;
}

bool DiskII::saveWoz(Drive& drv) {
    std::vector<uint8_t>& f = drv.image;
    for (const WozTrack& t : drv.wozTracks) {
        if (t.bitCount && t.fileOffset + t.bits.size() <= f.size())
            memcpy(&f[t.fileOffset], t.bits.data(), t.bits.size());
    }
    uint32_t c = crc32(&f[12], f.size() - 12);
    f[8] = c & 0xFF; f[9] = (c >> 8) & 0xFF; f[10] = (c >> 16) & 0xFF; f[11] = c >> 24;
    std::ofstream out(drv.path, std::ios::binary | std::ios::trunc);
    if (!out) {
        fprintf(stderr, "Failed to save disk image: %s\n", drv.path.c_str());
        return false;
    }
    out.write((const char*)f.data(), f.size());
    return (bool)out;
}

DiskII::WozTrack* DiskII::wozCurrentTrack() {
    Drive& drv = drives[curDrive];
    int quarter = drv.halfTrack * 2;
    if (quarter >= 160) return nullptr;
    int idx = drv.tmap[quarter];
    if (idx == 0xFF || idx >= (int)drv.wozTracks.size() || drv.wozTracks[idx].bitCount == 0) return nullptr;
    WozTrack* t = &drv.wozTracks[idx];
    if (idx != drv.lastTrackIndex) {
        // Keep the same angular position when moving to a track of different length
        if (drv.lastTrackIndex >= 0 && drv.lastTrackIndex < (int)drv.wozTracks.size()) {
            uint32_t oldLen = drv.wozTracks[drv.lastTrackIndex].bitCount;
            if (oldLen) drv.bitPos = (uint32_t)((uint64_t)drv.bitPos * t->bitCount / oldLen);
        }
        drv.lastTrackIndex = idx;
    }
    if (drv.bitPos >= t->bitCount) drv.bitPos %= t->bitCount;
    return t;
}

void DiskII::wozAdvance() {
    uint64_t t = now();
    Drive& drv = drives[curDrive];
    if (!isMotorOn() || t <= wozLastCycle) {
        wozLastCycle = t;
        return;
    }
    double elapsed = (double)(t - wozLastCycle) + wozBitFrac;
    wozLastCycle = t;
    double cpb = drv.cyclesPerBit;
    uint64_t nbits = (uint64_t)(elapsed / cpb);
    wozBitFrac = elapsed - nbits * cpb;
    if (!nbits) return;

    WozTrack* trk = wozCurrentTrack();
    uint32_t len = trk ? trk->bitCount : 51200;
    // Long idle stretches: skip ahead, only simulating the last few bytes
    if (nbits > 256) {
        uint64_t skip = nbits - 256;
        drv.bitPos = (uint32_t)((drv.bitPos + skip) % len);
        nbits = 256;
    }

    for (uint64_t i = 0; i < nbits; i++) {
        uint64_t bitCycle = t - (uint64_t)((nbits - 1 - i) * cpb);
        if (q7) {
            // Write mode: shift the data register out one bit per bit cell
            int bit = writeReg >> 7;
            writeReg <<= 1;
            if (trk && !drv.writeProtected) {
                uint8_t& byte = trk->bits[drv.bitPos >> 3];
                uint8_t mask = 0x80 >> (drv.bitPos & 7);
                byte = bit ? (byte | mask) : (byte & ~mask);
                drv.dirty = true;
                drv.gen = ++genCounter;
            }
            drv.bitPos = (drv.bitPos + 1) % len;
            continue;
        }

        int raw = 0;
        if (trk) raw = (trk->bits[drv.bitPos >> 3] >> (7 - (drv.bitPos & 7))) & 1;
        drv.bitPos = (drv.bitPos + 1) % len;

        // MC3470 behaviour: long runs of zeros produce random "fake" bits
        headWindow = ((headWindow << 1) | raw) & 0x0F;
        int bit;
        if (headWindow != 0) {
            bit = (headWindow >> 1) & 1;
        } else {
            noise = noise * 1103515245 + 12345;
            bit = ((noise >> 16) % 10) < 3;
        }

        shiftReg = (uint8_t)((shiftReg << 1) | bit);
        if (shiftReg & 0x80) {
            latch = shiftReg;
            latchCycle = bitCycle;
            shiftReg = 0;
        }
    }
}

uint8_t DiskII::wozRead() {
    if (!isMotorOn()) return latch;
    // A completed byte is held for about two bit cells, then the register
    // shows the next byte shifting in (bit 7 clear).
    double hold = drives[curDrive].cyclesPerBit * 2;
    if ((latch & 0x80) && (double)(now() - latchCycle) < hold) return latch;
    return shiftReg;
}

// ---------------------------------------------------------------------------
// Save states

uint64_t DiskII::genCounter = 0;

std::shared_ptr<const DiskII::Drive> DiskII::shareDrive(int d) const {
    if (!shared[d] || shared[d]->gen != drives[d].gen) shared[d] = std::make_shared<const Drive>(drives[d]);
    return shared[d];
}

static void writeDrive(StateWriter& w, const DiskII::Drive& drv) {
    w.b(drv.loaded);
    w.str(drv.path);
    w.b(drv.writeProtected);
    w.b(drv.dirty);
    w.u8((uint8_t)drv.format);
    w.u32((uint32_t)drv.numTracks);
    w.vec(drv.image);
    w.vec(drv.nibbles);
    w.bytes(drv.tmap, sizeof(drv.tmap));
    w.u32((uint32_t)drv.wozTracks.size());
    for (const DiskII::WozTrack& t : drv.wozTracks) {
        w.vec(t.bits);
        w.u32(t.bitCount);
        w.u64(t.fileOffset);
    }
    w.f64(drv.cyclesPerBit);
}

static void readDrive(StateReader& r, DiskII::Drive& drv) {
    drv.loaded = r.b();
    drv.path = r.str();
    drv.writeProtected = r.b();
    drv.dirty = r.b();
    drv.format = (DiskII::ImageFormat)(r.u8() & 3);
    drv.numTracks = (int)r.u32();
    drv.image = r.vec();
    drv.nibbles = r.vec();
    r.bytes(drv.tmap, sizeof(drv.tmap));
    uint32_t n = r.u32();
    drv.wozTracks.clear();
    for (uint32_t i = 0; i < n && i < 1000 && r.ok; i++) {
        DiskII::WozTrack t;
        t.bits = r.vec();
        t.bitCount = r.u32();
        t.fileOffset = (size_t)r.u64();
        if (t.bits.size() < (t.bitCount + 7) / 8) t.bitCount = (uint32_t)t.bits.size() * 8;
        drv.wozTracks.push_back(std::move(t));
    }
    drv.cyclesPerBit = r.f64();
    // Don't trust sizes from a file further than the code that reads them
    if (drv.numTracks < 0 || drv.numTracks > DiskII::MAX_TRACKS ||
        (drv.format != DiskII::FORMAT_WOZ && drv.loaded &&
         drv.nibbles.size() < (size_t)drv.numTracks * DiskII::NIB_TRACK_BYTES) ||
        !(drv.cyclesPerBit > 0.5 && drv.cyclesPerBit < 64))
        r.ok = false;
}

void DiskII::saveState(StateWriter& w, bool withDisks) const {
    w.u8((uint8_t)curDrive);
    w.u8((uint8_t)phases);
    for (bool f : {motorOn, q6, q7, latchFull, everLoaded}) w.b(f);
    w.u8(latch);
    w.u32(noise);
    w.u64(motorOffCycle);
    w.u64(wozLastCycle);
    w.f64(wozBitFrac);
    w.u8(shiftReg);
    w.u64(latchCycle);
    w.u8(headWindow);
    w.u8(writeReg);
    for (int d = 0; d < NUM_DRIVES; d++) {
        const Drive& drv = drives[d];
        if (withDisks) writeDrive(w, drv);
        w.u32((uint32_t)drv.halfTrack);
        w.u32((uint32_t)drv.nibblePos);
        w.u32(drv.bitPos);
        w.u32((uint32_t)drv.lastTrackIndex);
    }
}

bool DiskII::loadState(StateReader& r, bool withDisks, const std::shared_ptr<const Drive>* from) {
    // Read everything first and only change the drives if it all read
    int cd = r.u8();
    int ph = r.u8();
    bool mo = r.b(), nq6 = r.b(), nq7 = r.b(), lf = r.b(), el = r.b();
    uint8_t la = r.u8();
    uint32_t no = r.u32();
    uint64_t moc = r.u64(), wlc = r.u64();
    double wbf = r.f64();
    uint8_t sr = r.u8();
    uint64_t lc = r.u64();
    uint8_t hw = r.u8(), wr = r.u8();
    Drive loaded[NUM_DRIVES];
    int pos[NUM_DRIVES][4];
    for (int d = 0; d < NUM_DRIVES; d++) {
        if (withDisks) readDrive(r, loaded[d]);
        for (int k = 0; k < 4; k++) pos[d][k] = (int)r.u32();
    }
    if (!r.ok || cd < 0 || cd >= NUM_DRIVES) return false;

    for (int d = 0; d < NUM_DRIVES; d++) {
        Drive& drv = drives[d];
        const Drive* src = withDisks ? &loaded[d] : (from && from[d] ? from[d].get() : nullptr);
        bool changed = src && (withDisks || src->gen != drv.gen);
        if (changed) {
            // A different disk file: save what is in the drive now first, so
            // nothing written to that file is lost
            if (drv.loaded && drv.path != src->path) flush(d);
            uint64_t oldGen = src->gen;
            drv = *src;
            if (withDisks) {
                drv.gen = ++genCounter;
                if (drv.loaded && access(drv.path.c_str(), W_OK) != 0) {
                    if (!drv.writeProtected)
                        fprintf(stderr, "Drive %d: %s can't be written, so it's write-protected\n", d + 1,
                                drv.path.c_str());
                    drv.writeProtected = true;
                }
            } else {
                // Rewind: the disk goes back as it was; it is saved to its
                // file again when the drive stops
                drv.gen = oldGen;
                drv.dirty = drv.loaded;
            }
        }
        drv.halfTrack = std::max(0, std::min(pos[d][0], MAX_TRACKS * 2 - 1));
        drv.nibblePos = pos[d][1] >= 0 && pos[d][1] < NIB_TRACK_BYTES ? pos[d][1] : 0;
        drv.bitPos = (uint32_t)pos[d][2];
        drv.lastTrackIndex = pos[d][3];
        if (drv.lastTrackIndex >= (int)drv.wozTracks.size()) drv.lastTrackIndex = -1;
        if (drv.lastTrackIndex >= 0 && drv.wozTracks[drv.lastTrackIndex].bitCount &&
            drv.bitPos >= drv.wozTracks[drv.lastTrackIndex].bitCount)
            drv.bitPos %= drv.wozTracks[drv.lastTrackIndex].bitCount;
    }
    curDrive = cd;
    phases = ph & 15;
    motorOn = mo; q6 = nq6; q7 = nq7; latchFull = lf; everLoaded = el;
    latch = la;
    noise = no;
    motorOffCycle = moc;
    wozLastCycle = wlc;
    wozBitFrac = wbf;
    shiftReg = sr;
    latchCycle = lc;
    headWindow = hw;
    writeReg = wr;
    return true;
}
