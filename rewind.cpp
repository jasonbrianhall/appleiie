// rewind.cpp - see rewind.h
#include "rewind.h"
#include "emulator.h"
#include "savestate.h"

#include <algorithm>
#include <cstdio>
#include <new>

void RewindHistory::setLimits(double intervalSeconds, int maxSnapshots, size_t maxBytes_) {
    interval = (uint64_t)(std::max(0.1, intervalSeconds) * CPU_HZ);
    capacity = std::max(1, maxSnapshots);
    maxBytes = maxBytes_;
    while ((int)snaps.size() > capacity) dropOldest();
    while (maxBytes && bytes > maxBytes && snaps.size() > 1) dropOldest();
}

void RewindHistory::clear() {
    snaps.clear();
    keyframe.reset();
    bytes = 0;
    lastSnapTime = clock;
}

void RewindHistory::dropOldest() {
    if (snaps.empty()) return;
    bytes -= std::min(bytes, sizeOf(snaps.front()));
    snaps.pop_front();
}

void RewindHistory::advanceClock(Emulator& e) {
    uint64_t now = e.cpu.totalCycles;
    // A jump backwards or of more than a few seconds is a loaded state, not time
    if (haveLastCycle && now > lastCycle && now - lastCycle < (uint64_t)(5 * CPU_HZ)) clock += now - lastCycle;
    lastCycle = now;
    haveLastCycle = true;
}

void RewindHistory::resync(Emulator& e) {
    lastCycle = e.cpu.totalCycles;
    haveLastCycle = true;
}

void RewindHistory::tick(Emulator& e) {
    advanceClock(e);
    if (!enabled) return;
    // The first one a second in (past the power-on screen), then one each interval
    uint64_t wait = snaps.empty() ? std::max<uint64_t>(interval, (uint64_t)CPU_HZ) : interval;
    if (clock - lastSnapTime < wait) return;
    take(e);
}

void RewindHistory::snapshotNow(Emulator& e) {
    advanceClock(e);
    if (enabled) take(e);
}

void RewindHistory::take(Emulator& e) {
    lastSnapTime = clock;
    try {
        Snapshot s;
        std::vector<uint8_t> raw = e.saveState(false);
        s.rawSize = raw.size();
        if (!keyframe || keyframe->size() != raw.size() || ++sinceKeyframe >= 30) {
            keyframe = std::make_shared<const std::vector<uint8_t>>(raw);
            sinceKeyframe = 0;
            s.ownsBase = true;   // (its size is counted with this snapshot)
        }
        s.base = keyframe;
        for (size_t k = 0; k < raw.size(); k++) raw[k] ^= (*keyframe)[k];
        s.state = packBytes(raw);
        s.state.shrink_to_fit();
        s.drives[0] = e.disk.shareDrive(0);
        s.drives[1] = e.disk.shareDrive(1);
        e.makeThumb(s.thumb);
        s.time = clock;
        if (!snaps.empty() && snaps.back().time == clock) {   // twice at one moment: keep the newer
            bytes -= std::min(bytes, sizeOf(snaps.back()));
            snaps.pop_back();
        }
        bytes += sizeOf(s);
        snaps.push_back(std::move(s));
        while ((int)snaps.size() > capacity) dropOldest();
        while (maxBytes && bytes > maxBytes && snaps.size() > 1) dropOldest();
    } catch (const std::bad_alloc&) {
        // Out of memory (MS-DOS): keep three quarters and carry on
        size_t keep = snaps.size() * 3 / 4;
        while (snaps.size() > keep) dropOldest();
        capacity = std::max(1, (int)keep);
        fprintf(stderr, "Rewind: out of memory, keeping %d snapshots\n", capacity);
    }
}

int RewindHistory::ageSeconds(size_t i) const {
    if (i >= snaps.size()) return 0;
    return (int)((clock - snaps[i].time + (uint64_t)(CPU_HZ / 2)) / (uint64_t)CPU_HZ);
}

int RewindHistory::indexSecondsAgo(int seconds) const {
    if (snaps.empty()) return -1;
    uint64_t back = (uint64_t)(seconds * CPU_HZ);
    for (int i = (int)snaps.size() - 1; i >= 0; i--)
        if (clock - snaps[i].time >= back) return i;
    return 0;
}

bool RewindHistory::rewindTo(Emulator& e, size_t i, std::string& err) {
    if (i >= snaps.size()) {
        err = "nothing to rewind to yet";
        return false;
    }
    try {
        std::vector<uint8_t> raw;
        const Snapshot& s = snaps[i];
        if (!unpackBytes(s.state.data(), s.state.size(), raw, s.rawSize) || !s.base ||
            s.base->size() != raw.size()) {
            err = "that rewind point is damaged";
            return false;
        }
        for (size_t k = 0; k < raw.size(); k++) raw[k] ^= (*s.base)[k];
        std::shared_ptr<const DiskII::Drive> drives[2] = {s.drives[0], s.drives[1]};
        if (!e.loadState(raw, false, err, drives)) return false;
    } catch (const std::bad_alloc&) {
        err = "not enough memory";
        return false;
    }
    clock = snaps[i].time;
    lastSnapTime = clock;
    keyframe.reset();   // the next snapshot starts a new one
    while (snaps.size() > i + 1) {
        bytes -= std::min(bytes, sizeOf(snaps.back()));
        snaps.pop_back();
    }
    return true;
}
