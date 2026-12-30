// savestate.cpp - save states: the whole machine to a file and back, and
// the pieces rewind uses (see rewind.h).
#include "savestate.h"
#include "emulator.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

// ---------------------------------------------------------------------------
// PackBits

std::vector<uint8_t> packBytes(const std::vector<uint8_t>& in) {
    std::vector<uint8_t> out;
    out.reserve(in.size() / 3 + 16);
    size_t n = in.size(), i = 0;
    while (i < n) {
        // A run of 3 or more?
        size_t run = 1;
        while (i + run < n && run < 130 && in[i + run] == in[i]) run++;
        if (run >= 3) {
            out.push_back((uint8_t)(run + 125));
            out.push_back(in[i]);
            i += run;
            continue;
        }
        // Literals up to the next run of 3
        size_t start = i, len = 0;
        while (i < n && len < 128) {
            if (i + 2 < n && in[i] == in[i + 1] && in[i] == in[i + 2]) break;
            i++;
            len++;
        }
        out.push_back((uint8_t)(len - 1));
        out.insert(out.end(), in.begin() + start, in.begin() + start + len);
    }
    return out;
}

bool unpackBytes(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t expected) {
    out.clear();
    out.reserve(expected);
    size_t i = 0;
    while (i < n) {
        uint8_t c = in[i++];
        if (c < 128) {
            size_t len = c + 1u;
            if (i + len > n || out.size() + len > expected) return false;
            out.insert(out.end(), in + i, in + i + len);
            i += len;
        } else {
            size_t len = c - 125u;
            if (i >= n || out.size() + len > expected) return false;
            out.insert(out.end(), len, in[i++]);
        }
    }
    return out.size() == expected;
}

// ---------------------------------------------------------------------------
// The machine

std::vector<uint8_t> Emulator::saveState(bool withDisks) {
    StateWriter w;
    w.buf.reserve(withDisks ? 0xB0000 : 0x22800);
    mem.saveState(w);   // first: its model and ROM checksum are checked on load
    cpu.saveState(w);
    video.saveState(w);
    keyboard.saveState(w);
    disk.saveState(w, withDisks);
    w.str(bootDisk);
    return std::move(w.buf);
}

bool Emulator::loadState(const std::vector<uint8_t>& data, bool withDisks, std::string& err,
                         const std::shared_ptr<const DiskII::Drive>* drives) {
    if (data.size() < 5) {
        err = "the save state is empty or damaged";
        return false;
    }
    uint32_t crc = data[1] | (data[2] << 8) | (data[3] << 16) | ((uint32_t)data[4] << 24);
    if (data[0] != (uint8_t)mem.model) {
        static const char* names[] = {"an Apple ][+", "an Apple //e", "an enhanced Apple //e"};
        err = std::string("it was saved on ") + names[data[0] % 3] + ", and this is " +
              names[(int)mem.model];
        return false;
    }
    if (crc != mem.romCrc()) {
        err = "it was saved with a different ROM";
        return false;
    }

    // If the data turns out to be damaged halfway, go back to how things were
    std::shared_ptr<const DiskII::Drive> keepDrives[2] = {disk.shareDrive(0), disk.shareDrive(1)};
    std::vector<uint8_t> backup = saveState(false);
    std::string keepBoot = bootDisk;

    StateReader r(data.data(), data.size());
    bool ok = mem.loadState(r) && cpu.loadState(r) && video.loadState(r) && keyboard.loadState(r) &&
              disk.loadState(r, withDisks, drives);
    if (ok) {
        bootDisk = r.str();
        ok = r.ok;
    }
    if (!ok) {
        StateReader b(backup.data(), backup.size());
        mem.loadState(b);
        cpu.loadState(b);
        video.loadState(b);
        keyboard.loadState(b);
        disk.loadState(b, false, keepDrives);
        bootDisk = keepBoot;
        err = "the save state is damaged";
        return false;
    }
    typePauseUntil = 0;
    speaker.resync(cpu.totalCycles);
    rewind.resync(*this);
    return true;
}

// A 140x96 picture of the screen (a quarter of 560x384), RGB565
void Emulator::makeThumb(std::vector<uint16_t>& out) {
    video.render(frameCount());
    const int TW = RewindHistory::THUMB_W, TH = RewindHistory::THUMB_H;
    out.resize(TW * TH);
    const uint32_t* fb = video.framebuffer;
    for (int y = 0; y < TH; y++) {
        for (int x = 0; x < TW; x++) {
            // Average a 4x2 block of the even (not scanline-darkened) rows
            unsigned r = 0, g = 0, b = 0;
            for (int dy = 0; dy < 4; dy += 2)
                for (int dx = 0; dx < 4; dx++) {
                    uint32_t c = fb[(y * 4 + dy) * AppleIIVideo::FB_WIDTH + x * 4 + dx];
                    r += (c >> 16) & 255;
                    g += (c >> 8) & 255;
                    b += c & 255;
                }
            r /= 8; g /= 8; b /= 8;
            out[y * TW + x] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }
}

// ---------------------------------------------------------------------------
// Files: a header with a picture and the time, then the packed state

static const char MAGIC[8] = {'A', '2', 'S', 'T', 'A', 'T', 'E', 0x1A};
static const uint16_t FILE_VERSION = 1;

bool Emulator::saveStateFile(const std::string& path, std::string& err) {
    std::vector<uint16_t> thumb;
    makeThumb(thumb);
    std::vector<uint8_t> raw = saveState(true);
    std::vector<uint8_t> packed = packBytes(raw);

    StateWriter w;
    w.bytes(MAGIC, 8);
    w.u16(FILE_VERSION);
    w.u16(RewindHistory::THUMB_W);
    w.u16(RewindHistory::THUMB_H);
    for (uint16_t p : thumb) w.u16(p);
    w.u64((uint64_t)time(nullptr));
    w.u32((uint32_t)raw.size());
    w.u32((uint32_t)packed.size());
    w.bytes(packed.data(), packed.size());

    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "can't write " + path;
            return false;
        }
        out.write((const char*)w.buf.data(), w.buf.size());
        if (!out) {
            err = "can't write " + path + " (disk full?)";
            out.close();
            remove(tmp.c_str());
            return false;
        }
    }
    remove(path.c_str());   // (Windows and DOS rename won't replace a file)
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        err = "can't write " + path;
        return false;
    }
    return true;
}

static bool readHeader(StateReader& r, std::vector<uint16_t>* thumb, int64_t* savedAt, std::string& err) {
    char magic[8];
    r.bytes(magic, 8);
    if (!r.ok || memcmp(magic, MAGIC, 8) != 0) {
        err = "not an Apple II save state";
        return false;
    }
    if (r.u16() > FILE_VERSION) {
        err = "it was saved by a newer version of the emulator";
        return false;
    }
    int tw = r.u16(), th = r.u16();
    if (!r.ok || tw > 1024 || th > 1024) {
        err = "the save state is damaged";
        return false;
    }
    std::vector<uint16_t> t((size_t)tw * th);
    for (uint16_t& p : t) p = r.u16();
    int64_t when = (int64_t)r.u64();
    if (!r.ok) {
        err = "the save state is damaged";
        return false;
    }
    if (thumb) {
        if (tw == RewindHistory::THUMB_W && th == RewindHistory::THUMB_H) thumb->swap(t);
        else thumb->clear();
    }
    if (savedAt) *savedAt = when;
    return true;
}

static bool readFile(const std::string& path, std::vector<uint8_t>& data) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    data.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

bool Emulator::loadStateFile(const std::string& path, std::string& err) {
    std::vector<uint8_t> data;
    if (!readFile(path, data)) {
        err = "can't open " + path;
        return false;
    }
    StateReader r(data.data(), data.size());
    if (!readHeader(r, nullptr, nullptr, err)) return false;
    uint32_t rawSize = r.u32(), packedSize = r.u32();
    std::vector<uint8_t> packed(std::min<size_t>(packedSize, data.size()));
    r.bytes(packed.data(), packed.size());
    std::vector<uint8_t> raw;
    if (!r.ok || packed.size() != packedSize || rawSize > 64u * 1024 * 1024 ||
        !unpackBytes(packed.data(), packed.size(), raw, rawSize)) {
        err = "the save state is damaged";
        return false;
    }
    // So that loading by mistake can be undone with rewind
    rewind.snapshotNow(*this);
    return loadState(raw, true, err);
}

bool Emulator::readStateInfo(const std::string& path, std::vector<uint16_t>& thumb, int64_t& savedAt) {
    // Only the header is needed: read the first part of the file
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> head(16 + RewindHistory::THUMB_W * RewindHistory::THUMB_H * 2 + 8);
    in.read((char*)head.data(), head.size());
    head.resize((size_t)in.gcount());
    StateReader r(head.data(), head.size());
    std::string err;
    return readHeader(r, &thumb, &savedAt, err);
}

// ---------------------------------------------------------------------------
// Slots: STATES/<boot disk>.st1 ... .st4

static bool makeDirs(const std::string& dir) {
    if (dir.empty()) return true;
    std::string d = dir;
    while (!d.empty() && (d.back() == '/' || d.back() == '\\')) d.pop_back();
    if (d.empty() || (d.size() == 2 && d[1] == ':')) return true;
    struct stat st;
    if (stat(d.c_str(), &st) == 0) return (st.st_mode & S_IFDIR) != 0;
    size_t slash = d.find_last_of("/\\");
    if (slash != std::string::npos && !makeDirs(d.substr(0, slash + 1))) return false;
#ifdef _WIN32
    return _mkdir(d.c_str()) == 0 || errno == EEXIST;
#else
    return mkdir(d.c_str(), 0755) == 0 || errno == EEXIST;
#endif
}

std::string Emulator::slotName() const {
    std::string path = bootDisk;
    std::string name = path.substr(path.find_last_of("/\\:") + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name = name.substr(0, dot);
    if (name.empty()) name = "basic";
#ifdef __DJGPP__
    // DOS: 8.3 names
    std::string s;
    for (char c : name)
        if (isalnum((unsigned char)c) && s.size() < 8) s += (char)toupper((unsigned char)c);
    return s.empty() ? "BASIC" : s;
#else
    for (char& c : name)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            c = '_';
    return name;
#endif
}

std::string Emulator::slotPath(int slot) const {
    std::string dir = stateFolder;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
#ifdef __DJGPP__
    return dir + slotName() + ".ST" + std::to_string(slot);
#else
    return dir + slotName() + ".st" + std::to_string(slot);
#endif
}

bool Emulator::saveSlot(int slot, std::string& err) {
    if (!makeDirs(stateFolder)) {
        err = "can't make the folder " + stateFolder;
        return false;
    }
    return saveStateFile(slotPath(slot), err);
}

bool Emulator::loadSlot(int slot, std::string& err) {
    return loadStateFile(slotPath(slot), err);
}

bool Emulator::slotInfo(int slot, std::vector<uint16_t>& thumb, int64_t& savedAt) const {
    return readStateInfo(slotPath(slot), thumb, savedAt);
}

std::string Emulator::savedAtText(int64_t t) {
    time_t tt = (time_t)t, now = time(nullptr), yest = now - 24 * 3600;
    struct tm when = *localtime(&tt);
    struct tm today = *localtime(&now);
    struct tm yesterday = *localtime(&yest);
    char clock[16], date[32];
    int hour = when.tm_hour % 12;
    snprintf(clock, sizeof(clock), "%d:%02d %s", hour ? hour : 12, when.tm_min, when.tm_hour < 12 ? "AM" : "PM");
    static const char* const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const char* mon = months[(when.tm_mon % 12 + 12) % 12];
    if (when.tm_year == today.tm_year && when.tm_yday == today.tm_yday) return std::string("Today ") + clock;
    if (when.tm_year == yesterday.tm_year && when.tm_yday == yesterday.tm_yday)
        return std::string("Yesterday ") + clock;
    if (when.tm_year == today.tm_year) snprintf(date, sizeof(date), "%s %d %s", mon, when.tm_mday, clock);
    else snprintf(date, sizeof(date), "%s %d %d", mon, when.tm_mday, when.tm_year + 1900);
    return date;
}
