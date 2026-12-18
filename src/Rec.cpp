#include "Rec.hpp"
#include <cstring>
#include "Clock.hpp"
#include "MicSync.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/cocos/platform/CCGL.h>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>

using namespace geode::prelude;

namespace rec {

Recorder& R() { static Recorder r; return r; }

// newer Geode SDKs use asp::fs::Path for file settings and save dirs; the rest of the mod uses std::filesystem
static std::filesystem::path toFs(asp::fs::Path const& p) { return std::filesystem::path(p.native()); }

// ---------------------------------------------------------------- process pipe
bool Pipe::start(std::wstring cmd) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 22)) return false;
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{}; si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = rd; si.hStdOutput = nul; si.hStdError = nul;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                             nullptr, nullptr, &si, &pi);
    CloseHandle(rd);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(wr); return false; }
    CloseHandle(pi.hThread);
    m_proc = pi.hProcess; m_in = wr;
    return true;
}

bool Pipe::write(const void* data, size_t n) {
    auto* p = static_cast<const uint8_t*>(data);
    while (n) {
        DWORD w = 0;
        if (!WriteFile(m_in, p, DWORD(std::min<size_t>(n, 1 << 24)), &w, nullptr) || !w) return false;
        p += w; n -= w;
    }
    return true;
}

void Pipe::finish() {
    if (m_in) { CloseHandle(m_in); m_in = nullptr; }
    if (m_proc) { WaitForSingleObject(m_proc, 120000); CloseHandle(m_proc); m_proc = nullptr; }
}

static bool runAndWait(std::wstring cmd, DWORD ms) {
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    DWORD r = WaitForSingleObject(pi.hProcess, ms);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return r == WAIT_OBJECT_0 && code == 0;
}

static std::wstring q(std::filesystem::path const& p) { return L"\"" + p.wstring() + L"\""; }

// ---------------------------------------------------------------- helpers
void Recorder::notify(std::string const& msg, bool error) {
    Notification::create(msg, error ? NotificationIcon::Error : NotificationIcon::Success, 2.5f)->show();
}

std::wstring Recorder::ffmpegCmd(std::filesystem::path const& out) const {
    auto* mod = Mod::get();
    std::string codec = mod->getSettingValue<std::string>("codec");
    int quality = int(mod->getSettingValue<int64_t>("quality"));
    std::string preset = m_mode == Mode::Offline ? "slow" : mod->getSettingValue<std::string>("preset");
    std::string opts;
    if (codec == "libx264") opts = "-preset " + preset + " -crf " + std::to_string(quality);
    else if (codec == "h264_nvenc") opts = "-preset p5 -rc vbr -cq " + std::to_string(quality) + " -b:v 0";
    else if (codec == "h264_amf") opts = "-quality quality -rc cqp -qp_i " + std::to_string(quality) + " -qp_p " + std::to_string(quality);
    else opts = "-global_quality " + std::to_string(quality) + " -preset medium";   // qsv
    std::string a = " -y -f rawvideo -pix_fmt rgba -s " + std::to_string(m_w) + "x" + std::to_string(m_h) +
                    " -framerate " + std::to_string(m_fps) + " -i - -an -c:v " + codec + " " + opts + " -pix_fmt yuv420p ";
    return q(m_ffmpeg) + std::wstring(a.begin(), a.end()) + q(out);
}

// ---------------------------------------------------------------- control
void Recorder::poll() {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0; GetWindowThreadProcessId(fg, &pid);
    if (pid != GetCurrentProcessId()) return;
    bool f9 = GetAsyncKeyState(VK_F9) & 0x8000, f10 = GetAsyncKeyState(VK_F10) & 0x8000;
    if (f9 && !m_f9) toggle(Mode::Live);
    if (f10 && !m_f10) toggle(Mode::Offline);
    m_f9 = f9; m_f10 = f10;
}

void Recorder::toggle(Mode m) {
    if (m_mode != Mode::Idle) { stop(); return; }
    start(m);
}

bool Recorder::start(Mode m) {
    auto* mod = Mod::get();
    m_ffmpeg = toFs(mod->getSettingValue<asp::fs::Path>("ffmpeg-path"));
    std::error_code ec;
    if (m_ffmpeg.empty() || !std::filesystem::exists(m_ffmpeg, ec)) { notify("Set ffmpeg.exe in the mod settings", true); return false; }
    m_w = int(mod->getSettingValue<int64_t>("width")) & ~1;
    m_h = int(mod->getSettingValue<int64_t>("height")) & ~1;
    m_fps = int(mod->getSettingValue<int64_t>("fps"));
    m_adaptive = mod->getSettingValue<bool>("adaptive");
    auto defDir = toFs(mod->getSaveDir() / "recordings");
    auto custom = toFs(mod->getSettingValue<asp::fs::Path>("output-dir"));
    m_dir = custom.empty() ? defDir : custom;
    std::filesystem::create_directories(m_dir, ec);
    if (ec || !std::filesystem::is_directory(m_dir, ec)) {
        notify("Output folder is not usable, using the default one", true);
        m_dir = defDir;
        std::filesystem::create_directories(m_dir, ec);
    }
    char ts[32]; std::time_t t = std::time(nullptr); std::strftime(ts, sizeof ts, "%Y%m%d_%H%M%S", std::localtime(&t));
    m_base = ts;
    m_mode = m;                                   // ffmpegCmd reads it
    if (!m_pipe.start(ffmpegCmd(m_dir / (m_base + ".video.mkv")))) { m_mode = Mode::Idle; notify("Could not start ffmpeg", true); return false; }

    m_micOn = false;
    if (m == Mode::Live && mod->getSettingValue<bool>("mic")) {
        m_micOn = m_mic.start((m_dir / (m_base + ".mic.wav")).string());
        if (!m_micOn) notify("Microphone unavailable, recording without it", true);
    }
    m_q.clear(); m_end = false; m_written = 0; m_dropped = 0; m_swaps = 0; m_head = 0; m_pending = 0; m_pool.clear();
    m_videoT0 = -1.0; m_clicks.clear(); m_skipToggle = false;
    // live: absorb encoder / disk hiccups in a ~384 MB queue instead of dropping frames; offline: small, it blocks the game
    size_t frameBytes = size_t(m_w) * size_t(m_h) * 4;
    m_cap = m == Mode::Live ? std::clamp<size_t>((size_t(384) << 20) / frameBytes, 8, 60) : 6;
    m_writer = std::thread(m == Mode::Live ? &Recorder::writerLive : &Recorder::writerOffline, this);
    notify(m == Mode::Live ? "Live recording started (F9 to stop)" : "Offline render started (F10 to stop)");
    return true;
}

void Recorder::stop() {
    if (m_mode == Mode::Idle) return;
    Mode m = m_mode;
    flushPending();
    { std::lock_guard<std::mutex> g(m_mx); m_end = true; }
    m_cv.notify_all(); m_cvSpace.notify_all();
    if (m_writer.joinable()) m_writer.join();
    m_pipe.finish();
    double micT0 = m_mic.firstSampleTime();
    if (m_micOn) m_mic.stop();
    freeGL();
    m_mode = Mode::Idle;

    double duration = double(m_written) / m_fps;
    // click log (for calibration / debugging)
    {
        std::ofstream f(m_dir / (m_base + ".clicks.json"));
        f << "[";
        for (size_t i = 0; i < m_clicks.size(); ++i)
            f << (i ? "," : "") << "{\"t\":" << m_clicks[i].t << ",\"down\":" << (m_clicks[i].down ? "true" : "false") << "}";
        f << "]";
    }
    notify(m_dropped ? "Finishing the file... (" + std::to_string(m_dropped) + " frames dropped: encoder too slow, try a faster preset / lower resolution / GPU codec)" : std::string("Finishing the file..."));
    finishAsync(m_base, m, m_fps, duration, m_videoT0, m_micOn ? micT0 : -1.0,
                double(Mod::get()->getSettingValue<int64_t>("mic-offset")) / 1000.0);
}

// ---------------------------------------------------------------- clicks
void Recorder::onClick(bool down) {
    if (m_mode == Mode::Idle) return;
    double t;
    if (m_mode == Mode::Offline) t = double(m_swaps) / m_fps;           // exact: the frame this tick will be drawn in
    else { if (m_videoT0 < 0) return; t = nowSec() - m_videoT0; }
    m_clicks.push_back({t, down});
}


// ---------------------------------------------------------------- GL capture
void Recorder::initGL(int w, int h) {
    GLint prevTex = 0, prevFbo = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGenTextures(1, &m_tex);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_tex, 0);
    glGenBuffers(kPbo, m_pbo);
    GLint prevPbo = 0; glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPbo);
    for (int i = 0; i < kPbo; ++i) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[i]);
        glBufferData(GL_PIXEL_PACK_BUFFER, size_t(w) * h * 4, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, prevPbo);
    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo);
    glBindTexture(GL_TEXTURE_2D, prevTex);
}

void Recorder::freeGL() {
    if (m_fbo) { glDeleteFramebuffers(1, &m_fbo); m_fbo = 0; }
    if (m_tex) { glDeleteTextures(1, &m_tex); m_tex = 0; }
    if (m_pbo[0]) { glDeleteBuffers(kPbo, m_pbo); for (auto& b : m_pbo) b = 0; }
}

std::vector<uint8_t> Recorder::takeBuf() {
    std::lock_guard<std::mutex> g(m_mx);
    if (m_pool.empty()) return {};
    auto b = std::move(m_pool.back()); m_pool.pop_back();
    return b;
}

void Recorder::giveBuf(std::vector<uint8_t>&& b) {
    std::lock_guard<std::mutex> g(m_mx);
    if (m_pool.size() < m_cap + 4) m_pool.push_back(std::move(b));
}

void Recorder::push(Frame&& f) {
    std::unique_lock<std::mutex> g(m_mx);
    if (m_mode == Mode::Offline) {
        m_cvSpace.wait(g, [&] { return m_q.size() < m_cap || m_end; });   // back-pressure: the game slows down, no frame is lost
    } else if (m_q.size() >= m_cap) {                                      // live: never stall the game
        ++m_dropped;
        if (m_pool.size() < m_cap + 4) m_pool.push_back(std::move(f.px));
        return;
    }
    m_q.push_back(std::move(f));
    g.unlock();
    m_cv.notify_one();
}

// copy the pixels of an already finished async read into a (recycled) Frame buffer
void Recorder::deliver(int pbo, double ts) {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[pbo]);
    if (auto* p = static_cast<const uint8_t*>(glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY))) {
        size_t sz = size_t(m_w) * size_t(m_h) * 4;
        Frame f; f.ts = ts; f.px = takeBuf();
        f.px.resize(sz);                                   // no-op for a recycled buffer
        std::memcpy(f.px.data(), p, sz);
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        push(std::move(f));
    }
}

void Recorder::flushPending() {
    if (m_pending <= 0 || !m_fbo) return;
    GLint prevPbo = 0; glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPbo);
    while (m_pending > 0) {                                // oldest first
        int slot = (m_head - m_pending + kPbo) % kPbo;
        deliver(slot, m_pboTs[slot]);
        --m_pending;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, prevPbo);
}

void Recorder::onSwap() {
    if (m_mode == Mode::Idle) return;
    double ts = nowSec();
    if (m_mode == Mode::Live && m_adaptive) {
        std::lock_guard<std::mutex> g(m_mx);
        if (m_q.size() * 10 >= m_cap * 6) {            // encoder is behind: capture every other frame (writer repeats the last one)
            m_skipToggle = !m_skipToggle;
            if (m_skipToggle) return;
        }
    }
    if (!m_fbo) initGL(m_w, m_h);

    GLint vp[4]; glGetIntegerv(GL_VIEWPORT, vp);              // the drawn area (no letterbox bars)
    GLint rfb = 0, dfb = 0, rbuf = 0, pbo = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dfb);
    glGetIntegerv(GL_READ_BUFFER, &rbuf);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_fbo);
    // GPU scale + vertical flip in one blit (dst y is reversed)
    glBlitFramebuffer(vp[0], vp[1], vp[0] + vp[2], vp[1] + vp[3], 0, m_h, m_w, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[m_head]);
    glReadPixels(0, 0, m_w, m_h, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);   // async into the PBO
    m_pboTs[m_head] = ts;
    if (m_videoT0 < 0) m_videoT0 = ts;
    m_head = (m_head + 1) % kPbo;
    ++m_pending;
    if (m_pending >= kPbo) {                                            // deliver the read issued 2 frames ago: the GPU is long done with it
        deliver(m_head, m_pboTs[m_head]);
        --m_pending;
    }
    ++m_swaps;

    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rfb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dfb);
    glReadBuffer(rbuf);
}

// ---------------------------------------------------------------- writers
void Recorder::writerOffline() {
    for (;;) {
        Frame f;
        {
            std::unique_lock<std::mutex> g(m_mx);
            m_cv.wait(g, [&] { return !m_q.empty() || m_end; });
            if (m_q.empty()) return;
            f = std::move(m_q.front()); m_q.pop_front();
        }
        m_cvSpace.notify_one();
        if (!m_pipe.write(f.px.data(), f.px.size())) return;
        ++m_written;
        giveBuf(std::move(f.px));
    }
}

// constant fps out of a variable game fps: repeat the last frame until the next one is due
void Recorder::writerLive() {
    const double step = 1.0 / m_fps;
    Frame last; bool have = false; double next = 0;
    for (;;) {
        Frame f;
        {
            std::unique_lock<std::mutex> g(m_mx);
            m_cv.wait(g, [&] { return !m_q.empty() || m_end; });
            if (m_q.empty()) break;
            f = std::move(m_q.front()); m_q.pop_front();
        }
        if (!have) { next = f.ts; have = true; last = std::move(f); continue; }
        while (next + step * 0.5 <= f.ts) {
            if (!m_pipe.write(last.px.data(), last.px.size())) return;
            ++m_written; next += step;
        }
        giveBuf(std::move(last.px));
        last = std::move(f);
    }
    if (have && m_pipe.write(last.px.data(), last.px.size())) ++m_written;
}

// ---------------------------------------------------------------- mux
void Recorder::finishAsync(std::string base, Mode m, int fps, double duration, double videoT0, double micT0, double micOffset) {
    auto dir = m_dir; auto ff = m_ffmpeg; auto clicks = m_clicks;
    std::string clickWav = toFs(Mod::get()->getSettingValue<asp::fs::Path>("click-sound")).string();
    std::string releaseWav = toFs(Mod::get()->getSettingValue<asp::fs::Path>("release-sound")).string();
    float vol = float(Mod::get()->getSettingValue<double>("click-volume"));
    bool autoSync = Mod::get()->getSettingValue<bool>("mic-autosync");
    float reduce = float(Mod::get()->getSettingValue<double>("mic-click-reduce"));
    bool liveClicks = Mod::get()->getSettingValue<bool>("live-click-sound");
    bool anchorReal = Mod::get()->getSettingValue<bool>("click-at-real");
    bool realClick = Mod::get()->getSettingValue<bool>("click-real-sound");
    float denoiseAmt = float(Mod::get()->getSettingValue<double>("mic-denoise"));
    (void)fps;
    std::thread([=] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);   // analysis / denoise must not hitch the game
        auto video = dir / (base + ".video.mkv");
        auto out = dir / (base + ".mp4");
        std::filesystem::path audio;
        std::wstring audioOpts = L" -shortest";
        std::string info;
        auto loadClicks = [&](std::vector<float>& c, std::vector<float>& r) {
            c = loadWav(clickWav);   if (c.empty()) c = synthClick(true);
            r = loadWav(releaseWav); if (r.empty()) r = synthClick(false);
        };
        if (m == Mode::Offline) {
            std::vector<float> c, r; loadClicks(c, r);
            audio = dir / (base + ".clicks.wav");                 // the separate, already synced audio
            saveWavMono16(audio.string(), buildClickTrack(clicks, duration, c, r, vol));
        } else {
            std::vector<float> mic;
            double start = 0;
            if (micT0 >= 0 && videoT0 >= 0) {
                mic = loadWav((dir / (base + ".mic.wav")).string());
                start = (micT0 - videoT0) + micOffset;            // where mic sample 0 sits on the video timeline
            }
            if (!mic.empty() || liveClicks) {
                MicSyncResult sync;
                if (!mic.empty()) {
                    sync = analyseMicClicks(mic, clicks, start, autoSync);
                    info = " (mic clicks " + std::to_string(sync.detected) + "/" + std::to_string(sync.total) +
                           ", input delay " + std::to_string(int(std::lround(sync.minDelay * 1000))) + ".." +
                           std::to_string(int(std::lround(sync.maxDelay * 1000))) + " ms)";
                }
                std::vector<float> c, r;
                if (liveClicks) loadClicks(c, r);
                audio = dir / (base + ".live.wav");               // mic shifted onto the video clock + click track
                LiveOpts lo;
                lo.volume = liveClicks ? vol : 0.f; lo.reduce = reduce; lo.denoise = denoiseAmt;
                lo.anchorReal = anchorReal; lo.realClick = liveClicks && realClick;
                saveWavMono16(audio.string(), buildLiveAudio(mic, start, sync, clicks, duration, c, r, lo));
            }
        }
        std::wstring cmd = q(ff) + L" -y -i " + q(video);
        if (!audio.empty()) {
            cmd += L" -i " + q(audio) + L" -map 0:v -map 1:a -c:v copy -c:a aac -b:a 192k" + audioOpts;
        } else cmd += L" -c:v copy";
        cmd += L" " + q(out);
        bool ok = runAndWait(cmd, 600000);
        if (ok) { std::error_code ec; std::filesystem::remove(video, ec); }
        Loader::get()->queueInMainThread([ok, out, info] {
            Notification::create(ok ? "Saved: " + out.filename().string() + info : "Mux failed, the .video.mkv is kept",
                                 ok ? NotificationIcon::Success : NotificationIcon::Error, 4.f)->show();
        });
    }).detach();
}

} // namespace rec
