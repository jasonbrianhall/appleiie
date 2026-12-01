#include "speaker.h"
#include <algorithm>
#include <chrono>

#ifdef WITH_AUDIO
#include <pulse/error.h>
#include <pulse/simple.h>
#endif

static const size_t RING_SIZE = Speaker::SAMPLE_RATE;           // 1 second
static const size_t MAX_LATENCY = Speaker::SAMPLE_RATE / 8;     // 125 ms

Speaker::Speaker() : ring(RING_SIZE, 0) {}

Speaker::~Speaker() { stop(); }

bool Speaker::start() {
#ifdef WITH_AUDIO
    if (running) return true;
    pa_sample_spec ss;
    ss.format = PA_SAMPLE_S16LE;
    ss.channels = 1;
    ss.rate = SAMPLE_RATE;
    pa_buffer_attr attr;
    attr.maxlength = (uint32_t)-1;
    attr.tlength = SAMPLE_RATE * 2 / 20;  // ~50 ms
    attr.prebuf = (uint32_t)-1;
    attr.minreq = (uint32_t)-1;
    attr.fragsize = (uint32_t)-1;
    int err = 0;
    pa_simple* s = pa_simple_new(nullptr, "Apple IIe Emulator", PA_STREAM_PLAYBACK, nullptr,
                                 "Speaker", &ss, nullptr, &attr, &err);
    if (!s) return false;
    pa = s;
    running = true;
    thread = std::thread(&Speaker::audioThread, this);
    return true;
#else
    return false;
#endif
}

void Speaker::stop() {
    if (!running) return;
    running = false;
    if (thread.joinable()) thread.join();
#ifdef WITH_AUDIO
    if (pa) {
        pa_simple_free((pa_simple*)pa);
        pa = nullptr;
    }
#endif
}

void Speaker::push(int16_t s) {
    std::lock_guard<std::mutex> lock(mtx);
    if (ringCount >= MAX_LATENCY) {  // drop oldest to bound latency
        ringRead = (ringRead + 1) % RING_SIZE;
        ringCount--;
    }
    ring[ringWrite] = s;
    ringWrite = (ringWrite + 1) % RING_SIZE;
    ringCount++;
}

void Speaker::update(uint64_t endCycle, double cpuHz, bool discard) {
    if (!haveStart) {
        sampleCycle = (double)endCycle;
        haveStart = true;
    }
    if (!running || discard || muted) {
        // Keep the level in sync but generate nothing
        if (toggles.size() & 1) level = !level;
        toggles.clear();
        sampleCycle = (double)endCycle;
        return;
    }

    const double cyclesPerSample = cpuHz / SAMPLE_RATE;
    size_t ti = 0;
    while (sampleCycle + cyclesPerSample <= (double)endCycle) {
        double s0 = sampleCycle, s1 = sampleCycle + cyclesPerSample;
        double t = s0, acc = 0;
        while (ti < toggles.size() && (double)toggles[ti] < s1) {
            double tc = std::max((double)toggles[ti], t);
            acc += (tc - t) * (level ? 1.0 : -1.0);
            t = tc;
            level = !level;
            ti++;
        }
        acc += (s1 - t) * (level ? 1.0 : -1.0);
        double x = acc / cyclesPerSample;
        // DC-blocking high-pass so a speaker left "on" decays to silence
        double y = x - dcX + 0.995 * dcY;
        dcX = x;
        dcY = y;
        push((int16_t)(y * 6000));
        sampleCycle = s1;
    }
    toggles.erase(toggles.begin(), toggles.begin() + ti);
}

void Speaker::audioThread() {
#ifdef WITH_AUDIO
    const size_t CHUNK = 256;
    int16_t buf[CHUNK];
    while (running) {
        size_t n = 0;
        {
            std::lock_guard<std::mutex> lock(mtx);
            while (n < CHUNK && ringCount > 0) {
                buf[n++] = ring[ringRead];
                ringRead = (ringRead + 1) % RING_SIZE;
                ringCount--;
            }
        }
        // Underflow: pad with silence (the last level decays to 0 anyway)
        while (n < CHUNK) buf[n++] = 0;
        int err;
        if (pa_simple_write((pa_simple*)pa, buf, sizeof(buf), &err) < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
#endif
}
