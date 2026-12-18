#pragma once
#include "Audio.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rec {

enum class Mode { Idle, Live, Offline };

struct Frame {
    double ts = 0;                 // game clock (live) - unused in offline
    std::vector<uint8_t> px;       // RGBA, already flipped and scaled on the GPU
};

class Pipe {
public:
    bool start(std::wstring cmdline);
    bool write(const void* data, size_t n);
    void finish();                 // close stdin, wait for ffmpeg
    bool alive() const { return m_proc != nullptr; }
private:
    void* m_proc = nullptr;
    void* m_in = nullptr;
};

class Recorder {
public:
    Mode mode() const { return m_mode; }
    bool offline() const { return m_mode == Mode::Offline; }
    float fixedDt() const { return 1.f / float(m_fps); }

    void toggle(Mode m);           // F9 / F10
    void poll();                   // hotkeys, every scheduler tick
    void onSwap();                 // right before the back buffer is shown
    void onClick(bool down);       // from GJBaseGameLayer::handleButton
    void stop();

private:
    bool start(Mode m);
    void initGL(int w, int h);
    void freeGL();
    void capture();
    void deliver(int pbo, double ts);
    void flushPending();
    void push(Frame&& f);
    std::vector<uint8_t> takeBuf();
    void giveBuf(std::vector<uint8_t>&& b);
    void writerLive();
    void writerOffline();
    void finishAsync(std::string base, Mode m, int fps, double duration, double videoT0, double micT0, double micOffset);
    std::wstring ffmpegCmd(std::filesystem::path const& out) const;
    void notify(std::string const& msg, bool error = false);

    Mode m_mode = Mode::Idle;
    int m_w = 0, m_h = 0, m_fps = 60;
    bool m_adaptive = true;
    std::filesystem::path m_ffmpeg, m_dir;
    std::string m_base;

    // GL
    static constexpr int kPbo = 3;               // ring of readback buffers: the GPU gets 2 frames of slack before we map
    unsigned m_fbo = 0, m_tex = 0, m_pbo[kPbo] = {0, 0, 0};
    int m_head = 0, m_pending = 0;               // next slot to write / reads issued but not delivered yet
    double m_pboTs[kPbo] = {0, 0, 0};
    uint64_t m_swaps = 0, m_dropped = 0;
    bool m_skipToggle = false;

    // timing / clicks
    double m_videoT0 = -1.0;
    std::vector<ClickEvent> m_clicks;
    Mic m_mic;
    bool m_micOn = false;

    // queue + writer
    Pipe m_pipe;
    std::thread m_writer;
    std::mutex m_mx;
    std::condition_variable m_cv, m_cvSpace;
    std::deque<Frame> m_q;
    std::vector<std::vector<uint8_t>> m_pool;    // recycled frame buffers (no 8 MB allocation per frame)
    bool m_end = false;
    size_t m_cap = 8;
    uint64_t m_written = 0;
    bool m_f9 = false, m_f10 = false;
};

Recorder& R();

} // namespace rec
