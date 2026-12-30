// disk.h - Apple II Disk II controller (slot 6) with two 5.25" drives
#ifndef DISK_H
#define DISK_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class StateWriter;
class StateReader;

class DiskII {
public:
    static const int NUM_DRIVES = 2;
    static const int SECTORS = 16;
    static const int MAX_TRACKS = 40;
    static const int SECTOR_TRACK_BYTES = 256 * SECTORS;  // 4096
    static const int NIB_TRACK_BYTES = 0x1A00;            // 6656

    enum ImageFormat { FORMAT_DOS = 0, FORMAT_PRODOS = 1, FORMAT_NIB = 2, FORMAT_WOZ = 3 };

    // A bit-level track from a WOZ image
    struct WozTrack {
        std::vector<uint8_t> bits;  // packed, MSB first
        uint32_t bitCount = 0;
        size_t fileOffset = 0;      // where the bits live in the file (for saving)
    };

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

        // WOZ (bitstream) disks
        uint8_t tmap[160];               // quarter track -> track index (0xFF = none)
        std::vector<WozTrack> wozTracks;
        double cyclesPerBit = 4.0;
        uint32_t bitPos = 0;
        int lastTrackIndex = -1;

        // Changes whenever what is on the disk changes (insert, eject, a
        // write), so rewind can share one copy between snapshots
        uint64_t gen = 0;
        uint64_t warnedTracks = 0;   // tracks already reported as not saved
    };

    DiskII();
    ~DiskII();

    // Insert a disk image (.dsk/.do = DOS order, .po = ProDOS order, .nib = raw,
    // .woz = WOZ 1/2 bitstream, needed for copy-protected originals).
    bool loadDisk(int drive, const std::string& filename, bool writeProtect = false);
    // Write back any changes and remove the disk.
    void eject(int drive);
    // Swap the disks in drives 1 and 2 (the heads stay where they are)
    void swapDrives();
    // The next side or disk of the same game, found among the file names in
    // its folder: names that differ only in a side or disk number or letter
    // at the end ("Prince of Persia side A" -> "... side B", "Ultima IV
    // (Disk 2 of 4)" -> "(Disk 3 of 4)"; after the last one, the first).
    // Returns the file name, or "" if there is no other.
    static std::string nextSide(const std::string& fileName, const std::vector<std::string>& folderNames);
    // Write modified tracks back to the image file. Returns false on error.
    bool flush(int drive);
    void flushAll();
    // A message for the user about the last save (sectors that couldn't be
    // written to the file), once; empty if there is none
    std::string takeWarning() { std::string w; w.swap(warning); return w; }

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

    // Save states. withDisks: the disks themselves too (save-state files);
    // without, only where the heads are (rewind keeps the disks with
    // shareDrive and gives them back to loadState).
    void saveState(StateWriter& w, bool withDisks) const;
    bool loadState(StateReader& r, bool withDisks, const std::shared_ptr<const Drive>* shared);
    // A copy of a drive and its disk, made again only when the disk changed
    std::shared_ptr<const Drive> shareDrive(int d) const;

private:
    Drive drives[NUM_DRIVES];
    mutable std::shared_ptr<const Drive> shared[NUM_DRIVES];
    static uint64_t genCounter;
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

    // Bitstream (WOZ) engine
    uint64_t wozLastCycle = 0;
    double wozBitFrac = 0;
    uint8_t shiftReg = 0;
    uint64_t latchCycle = 0;
    uint8_t headWindow = 0;
    uint8_t writeReg = 0;
    bool isWoz() const { return drives[curDrive].loaded && drives[curDrive].format == FORMAT_WOZ; }
    WozTrack* wozCurrentTrack();
    void wozAdvance();
    uint8_t wozRead();
    bool loadWoz(Drive& drv, const std::vector<uint8_t>& data, std::string& err);
    bool saveWoz(Drive& drv);

    void setPhase(int phase, bool on);
    uint8_t readNibble();
    void writeNibble(uint8_t value);

    static void nibblizeTrack(const uint8_t* sectors, uint8_t* out, int track, ImageFormat fmt);
    // Returns how many of the 16 sectors it found
    static int denibblizeTrack(const uint8_t* nib, uint8_t* sectors, int track, ImageFormat fmt);
    std::string warning;
};

#endif
