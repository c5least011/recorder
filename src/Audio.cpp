#include "Audio.hpp"
#include "Clock.hpp"
#include <cmath>
#include <cstring>
#include <algorithm>
#undef min
#undef max
#include <miniaudio.h>

namespace rec {

static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }
static uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

std::vector<float> loadWav(std::string const& path) {
    std::vector<float> out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    std::vector<uint8_t> b;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 44) { fclose(f); return out; }
    b.resize(size_t(n));
    if (fread(b.data(), 1, b.size(), f) != b.size()) { fclose(f); return out; }
    fclose(f);
    if (memcmp(b.data(), "RIFF", 4) || memcmp(b.data() + 8, "WAVE", 4)) return out;
    uint16_t fmt = 0, ch = 0, bits = 0; uint32_t rate = 0; size_t dataOff = 0, dataLen = 0;
    for (size_t p = 12; p + 8 <= b.size();) {
        uint32_t len = rd32(&b[p + 4]);
        if (!memcmp(&b[p], "fmt ", 4) && p + 8 + 16 <= b.size()) {
            fmt = rd16(&b[p + 8]); ch = rd16(&b[p + 10]); rate = rd32(&b[p + 12]); bits = rd16(&b[p + 22]);
        } else if (!memcmp(&b[p], "data", 4)) {
            dataOff = p + 8; dataLen = std::min<size_t>(len, b.size() - dataOff); break;
        }
        p += 8 + len + (len & 1);
    }
    if (fmt != 1 || bits != 16 || ch == 0 || rate == 0 || !dataLen) return out;
    size_t frames = dataLen / (2 * ch);
    std::vector<float> mono(frames);
    for (size_t i = 0; i < frames; ++i) {
        float s = 0;
        for (int c = 0; c < ch; ++c) s += int16_t(rd16(&b[dataOff + (i * ch + c) * 2])) / 32768.f;
        mono[i] = s / ch;
    }
    if (rate == kRate) return mono;
    size_t on = size_t(double(frames) * kRate / rate);           // linear resample
    out.resize(on);
    for (size_t i = 0; i < on; ++i) {
        double src = double(i) * rate / kRate;
        size_t a = size_t(src); float fr = float(src - a);
        float x0 = mono[std::min(a, frames - 1)], x1 = mono[std::min(a + 1, frames - 1)];
        out[i] = x0 + (x1 - x0) * fr;
    }
    return out;
}

static void wavHeader(FILE* f, uint32_t samples) {
    uint32_t dataLen = samples * 2, riff = 36 + dataLen, rate = kRate, byteRate = kRate * 2, sixteen = 16;
    uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&sixteen, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
    fwrite(&byteRate, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&dataLen, 4, 1, f);
}

bool saveWavMono16(std::string const& path, std::vector<float> const& s) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    wavHeader(f, uint32_t(s.size()));
    std::vector<int16_t> q(s.size());
    for (size_t i = 0; i < s.size(); ++i) q[i] = int16_t(std::max(-1.f, std::min(1.f, s[i])) * 32767.f);
    fwrite(q.data(), 2, q.size(), f);
    fclose(f);
    return true;
}

std::vector<float> synthClick(bool down) {
    int n = int((down ? 0.035 : 0.025) * kRate);
    std::vector<float> o(n);
    uint32_t seed = down ? 12345u : 54321u;
    float tau = (down ? 0.006f : 0.004f) * kRate, f = down ? 1800.f : 1200.f, amp = down ? 0.7f : 0.4f;
    for (int i = 0; i < n; ++i) {
        seed = seed * 1664525u + 1013904223u;
        float noise = (seed >> 8) / float(1 << 23) - 1.f;
        float env = std::exp(-i / tau);
        o[i] = amp * env * (0.6f * std::sin(6.2831853f * f * i / kRate) + 0.4f * noise);
    }
    return o;
}

std::vector<float> buildClickTrack(std::vector<ClickEvent> const& ev, double duration,
                                   std::vector<float> const& click, std::vector<float> const& release, float volume) {
    std::vector<float> out(size_t(std::max(0.0, duration) * kRate) + kRate / 2, 0.f);
    for (auto const& e : ev) {
        auto const& s = e.down ? click : release;
        if (e.t < 0) continue;
        size_t at = size_t(e.t * kRate);
        for (size_t i = 0; i < s.size() && at + i < out.size(); ++i) out[at + i] += s[i] * volume;
    }
    return out;
}

// ---------------------------------------------------------------- mic
void Mic::onData(void* dev, void*, const void* in, uint32_t frames) {
    auto* d = static_cast<ma_device*>(dev);
    auto* self = static_cast<Mic*>(d->pUserData);
    if (self && in) self->write(static_cast<const int16_t*>(in), frames);
}

void Mic::write(const int16_t* s, uint32_t n) {
    std::lock_guard<std::mutex> g(m_mx);
    if (!m_f) return;
    if (m_firstTs < 0) m_firstTs = nowSec() - double(n) / kRate;   // the buffer just ended now
    fwrite(s, 2, n, m_f);
    m_samples += n;
}

bool Mic::start(std::string const& path) {
    stop();
    m_f = fopen(path.c_str(), "wb");
    if (!m_f) return false;
    wavHeader(m_f, 0);
    m_samples = 0; m_firstTs = -1.0;
    auto* dev = new ma_device;
    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    cfg.capture.format = ma_format_s16;
    cfg.capture.channels = 1;
    cfg.sampleRate = kRate;
    cfg.dataCallback = reinterpret_cast<ma_device_data_proc>(&Mic::onData);
    cfg.pUserData = this;
    cfg.periodSizeInMilliseconds = 10;     // short period = small timestamp error
    if (ma_device_init(nullptr, &cfg, dev) != MA_SUCCESS) { delete dev; fclose(m_f); m_f = nullptr; return false; }
    if (ma_device_start(dev) != MA_SUCCESS) { ma_device_uninit(dev); delete dev; fclose(m_f); m_f = nullptr; return false; }
    m_dev = dev;
    return true;
}

void Mic::stop() {
    if (m_dev) {
        auto* d = static_cast<ma_device*>(m_dev);
        ma_device_uninit(d);                 // waits for the callback to finish
        delete d;
        m_dev = nullptr;
    }
    std::lock_guard<std::mutex> g(m_mx);
    if (m_f) { wavHeader(m_f, m_samples); fclose(m_f); m_f = nullptr; }
}

} // namespace rec
