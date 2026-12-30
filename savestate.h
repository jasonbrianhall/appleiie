// savestate.h - reading and writing the machine's state as bytes (save
// states and rewind). Little-endian, with a bounds check on every read: a
// short or damaged file sets ok = false instead of reading past the end.
#ifndef SAVESTATE_H
#define SAVESTATE_H

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

class StateWriter {
public:
    std::vector<uint8_t> buf;

    void u8(uint8_t v) { buf.push_back(v); }
    void b(bool v) { u8(v ? 1 : 0); }
    void u16(uint16_t v) { u8((uint8_t)v); u8((uint8_t)(v >> 8)); }
    void u32(uint32_t v) { u16((uint16_t)v); u16((uint16_t)(v >> 16)); }
    void u64(uint64_t v) { u32((uint32_t)v); u32((uint32_t)(v >> 32)); }
    void f64(double v) { uint64_t x; memcpy(&x, &v, 8); u64(x); }
    void bytes(const void* p, size_t n) {
        const uint8_t* s = (const uint8_t*)p;
        buf.insert(buf.end(), s, s + n);
    }
    void str(const std::string& s) { u32((uint32_t)s.size()); bytes(s.data(), s.size()); }
    void vec(const std::vector<uint8_t>& v) { u32((uint32_t)v.size()); bytes(v.data(), v.size()); }
};

class StateReader {
public:
    StateReader(const uint8_t* data, size_t n) : p(data), size(n) {}
    bool ok = true;

    uint8_t u8() {
        if (pos >= size) { ok = false; return 0; }
        return p[pos++];
    }
    bool b() { return u8() != 0; }
    uint16_t u16() { uint16_t lo = u8(); uint16_t hi = u8(); return (uint16_t)(lo | (hi << 8)); }
    uint32_t u32() { uint32_t lo = u16(); uint32_t hi = u16(); return lo | (hi << 16); }
    uint64_t u64() { uint64_t lo = u32(); uint64_t hi = u32(); return lo | (hi << 32); }
    double f64() { uint64_t x = u64(); double v; memcpy(&v, &x, 8); return v; }
    void bytes(void* out, size_t n) {
        if (!ok || size - pos < n) { ok = false; memset(out, 0, n); return; }
        memcpy(out, p + pos, n);
        pos += n;
    }
    std::string str() {
        uint32_t n = u32();
        if (!ok || size - pos < n) { ok = false; return ""; }
        std::string s((const char*)p + pos, n);
        pos += n;
        return s;
    }
    std::vector<uint8_t> vec() {
        uint32_t n = u32();
        if (!ok || size - pos < n) { ok = false; return {}; }
        std::vector<uint8_t> v(p + pos, p + pos + n);
        pos += n;
        return v;
    }

private:
    const uint8_t* p;
    size_t size, pos = 0;
};

// Run-length packing (PackBits): most of a state is RAM, which has long runs
// of the same byte. A control byte 0-127 is followed by that many + 1 bytes
// as they are; 128-255 by one byte repeated (control - 125) times (3 to 130).
std::vector<uint8_t> packBytes(const std::vector<uint8_t>& in);
bool unpackBytes(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t expectedSize);

#endif
