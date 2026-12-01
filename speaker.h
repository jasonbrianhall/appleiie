// speaker.h - Apple II 1-bit speaker ($C030) with optional PulseAudio output
#ifndef SPEAKER_H
#define SPEAKER_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

class Speaker {
public:
    static const int SAMPLE_RATE = 44100;

    Speaker();
    ~Speaker();

    // Opens the audio device. Returns false if audio is unavailable
    // (built without WITH_AUDIO or no sound server).
    bool start();
    void stop();
    bool active() const { return running; }

    bool muted = false;

    void toggle(uint64_t cycle) { toggles.push_back(cycle); }

    // Convert speaker activity up to endCycle into audio samples.
    // If discard is true (e.g. running in warp mode) produce no sound.
    void update(uint64_t endCycle, double cpuHz, bool discard);

private:
    std::vector<uint64_t> toggles;
    bool level = false;
    double sampleCycle = 0;
    bool haveStart = false;
    double dcX = 0, dcY = 0;

    std::mutex mtx;
    std::vector<int16_t> ring;
    size_t ringRead = 0, ringWrite = 0, ringCount = 0;
    std::thread thread;
    std::atomic<bool> running{false};
    void* pa = nullptr;

    void push(int16_t s);
    void audioThread();
};

#endif
