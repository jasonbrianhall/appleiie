// speaker.h - Apple II 1-bit speaker ($C030)
//
// Speaker activity is turned into 16-bit mono samples in a ring buffer.
// Output either goes through the built-in PulseAudio backend (Linux GTK
// build, WITH_AUDIO) or is pulled by the frontend with readSamples()
// (SDL build, including MS-DOS, where there are no threads).
#ifndef SPEAKER_H
#define SPEAKER_H

#include <cstddef>
#include <cstdint>
#include <vector>

#ifdef WITH_AUDIO
#include <atomic>
#include <mutex>
#include <thread>
#endif

class Speaker {
public:
    explicit Speaker(int sampleRate = 44100);
    ~Speaker();

    int sampleRate() const { return rate; }

    // PulseAudio backend. Returns false if unavailable (or built without it).
    bool start();
    void stop();

    // For frontends that do their own audio output: generate samples into
    // the ring buffer for readSamples() to collect.
    void enableExternalOutput(int sampleRate);
    size_t readSamples(int16_t* out, size_t max);
    size_t samplesQueued() const { return ringCount; }

    bool active() const { return outputOn; }
    bool muted = false;

    void toggle(uint64_t cycle) { toggles.push_back(cycle); }

    // Convert speaker activity up to endCycle into audio samples.
    // If discard is true (e.g. running in warp mode) produce no sound.
    void update(uint64_t endCycle, double cpuHz, bool discard);

    // The CPU clock jumped (a save state was loaded): forget clicks
    // that haven't been turned into sound and carry on from cycle.
    void resync(uint64_t cycle) {
        toggles.clear();
        sampleCycle = (double)cycle;
        haveStart = true;
    }

private:
    int rate;
    bool outputOn = false;
    std::vector<uint64_t> toggles;
    bool level = false;
    double sampleCycle = 0;
    bool haveStart = false;
    double dcX = 0, dcY = 0;

    std::vector<int16_t> ring;
    size_t ringRead = 0, ringWrite = 0, ringCount = 0;
    size_t maxLatency;
    void push(int16_t s);

#ifdef WITH_AUDIO
    std::mutex mtx;
    std::thread thread;
    std::atomic<bool> running{false};
    void* pa = nullptr;
    void audioThread();
#endif
};

#endif
