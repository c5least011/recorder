#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace rec {

constexpr int kRate = 48000;

struct ClickEvent { double t; bool down; };   // t = seconds from the first video frame

// 16-bit PCM wav (any channels) -> mono float @48k. Empty on failure.
std::vector<float> loadWav(std::string const& path);
bool saveWavMono16(std::string const& path, std::vector<float> const& samples);

// Mixes click / release sounds at the exact event times (sample accurate).
std::vector<float> buildClickTrack(std::vector<ClickEvent> const& ev, double duration,
                                   std::vector<float> const& click, std::vector<float> const& release, float volume);
std::vector<float> synthClick(bool down);

// Microphone capture to a mono 16-bit wav file (streams to disk, nothing piles up in RAM).
class Mic {
public:
    ~Mic() { stop(); }
    bool start(std::string const& wavPath);
    void stop();
    bool running() const { return m_dev != nullptr; }
    double firstSampleTime() const { return m_firstTs; }   // game clock time of the first sample (-1 = none yet)
private:
    static void onData(void* dev, void* out, const void* in, uint32_t frames);
    void write(const int16_t* s, uint32_t n);
    void* m_dev = nullptr;        // ma_device*
    FILE* m_f = nullptr;
    uint32_t m_samples = 0;
    double m_firstTs = -1.0;
    std::mutex m_mx;
};

} // namespace rec
