// disk.h - Apple II Disk II controller (slot 6) with two 5.25" drives
#ifndef DISK_H
#define DISK_H

#include <cstdint>
#include <string>
#include <vector>

class DiskII {
public:
    static const int NUM_DRIVES = 2;
    static const int SECTORS = 16;
    static const int MAX_TRACKS = 40;
    static const int SECTOR_TRACK_BYTES = 256 * SECTORS;  // 4096
    static const int NIB_TRACK_BYTES = 0x1A00;            // 6656

    enum ImageFormat { FORMAT_DOS = 0, FORMAT_PRODOS = 1, FORMAT_NIB = 2 };

    struct Drive {
        std::string path;
        bool loaded = false;
        bool writeProtected = true;
        bool dirty = false;
        ImageFormat format = FORMAT_DOS;
        int numTracks = 0;
        std::vector<uint8_t> image;    // original file contents (sector images)
        std::vector<uint8_t> nibbles;  // numTracks * NIB_TRACK_BYTES
        int halfTrack = 0;
        int nibblePos = 0;
    };

    DiskII();
    ~DiskII();

    // Insert a disk image (.dsk/.do = DOS order, .po = ProDOS order, .nib = raw).
    bool loadDisk(int drive, const std::string& filename, bool writeProtect = false);
    // Write back any changes and remove the disk.
    void eject(int drive);
    // Write modified tracks back to the image file. Returns false on error.
    bool flush(int drive);
    void flushAll();

    // Controller soft switches $C0E0-$C0EF (offset 0-15)
    uint8_t io(uint8_t offset, bool isWrite, uint8_t value);

    // Boot ROM at $C600-$C6FF
    uint8_t readROM(uint8_t offset) const { return BOOT_ROM[offset]; }
    // The card ROM is only exposed once a disk has been inserted, so that a
    // machine started without disks goes straight to BASIC instead of
    // spinning an empty drive forever.
    bool romEnabled() const { return everLoaded; }

    bool isMotorOn() const { return motorOn && (motorOffCycle == 0 || now() < motorOffCycle); }
    const uint64_t* cycles = nullptr;  // CPU cycle counter (for motor spin-down)
    void updateMotor();                // call periodically; stops a coasting motor
    int currentDrive() const { return curDrive; }
    int currentTrack(int drive) const { return drives[drive].halfTrack / 2; }
    const Drive& drive(int d) const { return drives[d]; }

    static const uint8_t BOOT_ROM[256];

private:
    Drive drives[NUM_DRIVES];
    int curDrive = 0;
    int phases = 0;
    bool motorOn = false;
    bool q6 = false, q7 = false;
    uint8_t latch = 0;
    bool latchFull = false;
    bool everLoaded = false;
    uint32_t noise = 0x12345678;
    uint64_t motorOffCycle = 0;  // when a requested motor-off takes effect
    uint64_t now() const { return cycles ? *cycles : 0; }

    void setPhase(int phase, bool on);
    uint8_t readNibble();
    void writeNibble(uint8_t value);

    static void nibblizeTrack(const uint8_t* sectors, uint8_t* out, int track, ImageFormat fmt);
    static bool denibblizeTrack(const uint8_t* nib, uint8_t* sectors, int track, ImageFormat fmt);
};

#endif
