// rewind.h - rewind: save states kept in memory while the Apple runs, one
// every second of Apple time, each with a small picture of the screen. The
// rewind menu shows the pictures so you can pick a point to go back to;
// "back 5 seconds" jumps straight back. Same idea as WarpNES's Rewind.hpp.
//
// A snapshot is the machine state without the disks, stored as what changed
// since a keyframe (one in every 30 snapshots keeps the whole state), packed.
// The disks are shared between snapshots (DiskII::shareDrive) and only copied
// again when something was written to them.
#ifndef REWIND_H
#define REWIND_H

#include "disk.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class Emulator;

class RewindHistory {
public:
    // Pictures: the 560x384 screen at a quarter size, RGB565
    enum { THUMB_W = 140, THUMB_H = 96 };

    struct Snapshot {
        std::vector<uint8_t> state;   // packed (packBytes) XOR with base
        size_t rawSize = 0;
        std::shared_ptr<const std::vector<uint8_t>> base;   // the keyframe
        bool ownsBase = false;        // the keyframe was made for this one
        std::shared_ptr<const DiskII::Drive> drives[2];
        std::vector<uint16_t> thumb;
        uint64_t time = 0;            // Apple cycles on the rewind clock
    };

    bool enabled = true;

    // intervalSeconds of Apple time between snapshots; at most maxSnapshots
    // kept (the oldest go first), using no more than maxBytes (0: no limit).
    // If memory runs out anyway, fewer are kept: rewind never stops the Apple.
    void setLimits(double intervalSeconds, int maxSnapshots, size_t maxBytes);
    void clear();

    // Called by Emulator::run: takes a snapshot when one is due
    void tick(Emulator& e);
    // Take one now (before loading a save state, so that can be undone)
    void snapshotNow(Emulator& e);
    // The CPU clock jumped (a state was loaded): carry on from there
    void resync(Emulator& e);

    // Oldest first
    size_t count() const { return snaps.size(); }
    const Snapshot& at(size_t i) const { return snaps[i]; }
    int ageSeconds(size_t i) const;        // Apple seconds ago
    int indexSecondsAgo(int seconds) const;  // newest at least that old; -1 if none
    size_t memoryUsed() const { return bytes; }

    // Go back to snapshot i; the ones after it are dropped (playing on from
    // there is a new timeline)
    bool rewindTo(Emulator& e, size_t i, std::string& err);

private:
    std::deque<Snapshot> snaps;
    uint64_t interval = 1020484;
    int capacity = 300;
    size_t maxBytes = 64u << 20, bytes = 0;
    uint64_t clock = 0;         // Apple time since start, not counting jumps
    uint64_t lastCycle = 0;
    bool haveLastCycle = false;
    uint64_t lastSnapTime = 0;
    std::shared_ptr<const std::vector<uint8_t>> keyframe;
    int sinceKeyframe = 0;

    void advanceClock(Emulator& e);
    void take(Emulator& e);
    void dropOldest();
    static size_t sizeOf(const Snapshot& s) {
        return s.state.capacity() + s.thumb.capacity() * sizeof(uint16_t) + sizeof(Snapshot) +
               (s.ownsBase && s.base ? s.base->capacity() : 0);
    }
};

#endif
