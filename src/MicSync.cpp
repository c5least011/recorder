#include "MicSync.hpp"
#include <algorithm>
#include <cmath>
#include <complex>

// windows.h (pulled in by the Geode precompiled header) defines min/max macros that break std::min/std::max
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace rec {

namespace {

constexpr double kBefore = 0.300;      // real click may come up to 300 ms BEFORE the game registers it (input buffer)
constexpr double kAfter  = 0.150;      // ...or a bit after (mic latency / timestamp error)
constexpr int    kWin = 96;            // 2 ms energy window
constexpr int    kHop = 48;            // 1 ms frames
constexpr double kRatio = 10.0;        // transient must be >= 10x (10 dB) above the running background
constexpr double kMinAbs = 2.5e-3;     // and audible (rms of the first difference)

struct Transient { double pos; };      // onset, in mic samples

// every sharp click-like transient in the whole mic track (O(n): running background, no per-click windows)
std::vector<Transient> findTransients(std::vector<float> const& x) {
    std::vector<Transient> out;
    size_t n = x.size();
    if (n < size_t(kWin * 4)) return out;
    std::vector<double> pre(n + 1, 0.0);
    std::vector<float> d(n, 0.f);
    for (size_t i = 1; i < n; ++i) { d[i] = x[i] - x[i - 1]; pre[i + 1] = pre[i] + double(d[i]) * d[i]; }
    size_t F = (n - kWin) / kHop;
    auto e = [&](size_t f) { return (pre[f * kHop + kWin] - pre[f * kHop]) / kWin; };
    double bg = 0; size_t init = std::min<size_t>(F, 200);
    for (size_t f = 0; f < init; ++f) bg += e(f);
    bg = std::max(bg / std::max<size_t>(init, 1), 1e-10);
    const double minE = kMinAbs * kMinAbs;
    for (size_t f = 0; f < F;) {
        double v = e(f);
        if (v > kRatio * bg && v > minE) {                                   // run start
            size_t s = f, pk = f; double pv = v;
            while (f < F && f - s < 40 && e(f) > kRatio * bg && e(f) > minE) { if (e(f) > pv) { pv = e(f); pk = f; } ++f; }
            double md = 0;                                                    // sample-accurate onset
            size_t a = s * kHop, b = std::min(n - 1, pk * kHop + kWin);
            for (size_t i = a; i <= b; ++i) md = std::max(md, double(std::fabs(d[i])));
            size_t on = a;
            for (size_t i = a; i <= b; ++i) if (std::fabs(d[i]) >= 0.2 * md) { on = i; break; }
            out.push_back({double(on)});
            while (f < F && e(f) > 3 * bg) ++f;                               // let the tail die out
        } else {
            bg += (std::min(v, 3 * bg + 1e-12) - bg) / 200.0;                 // background follows slowly, clipped
            if (bg < 1e-10) bg = 1e-10;
            ++f;
        }
    }
    return out;
}

using cf = std::complex<float>;

struct Fft {
    size_t n; std::vector<cf> tw; std::vector<size_t> rev;
    explicit Fft(size_t n_) : n(n_), tw(n_ / 2), rev(n_) {
        for (size_t k = 0; k < n / 2; ++k) tw[k] = std::polar(1.f, -6.2831853f * float(k) / float(n));
        size_t lg = 0; while ((size_t(1) << lg) < n) ++lg;
        for (size_t i = 0; i < n; ++i) { size_t r = 0; for (size_t b = 0; b < lg; ++b) if (i & (size_t(1) << b)) r |= size_t(1) << (lg - 1 - b); rev[i] = r; }
    }
    void run(std::vector<cf>& a, bool inv) const {
        for (size_t i = 0; i < n; ++i) if (i < rev[i]) std::swap(a[i], a[rev[i]]);
        for (size_t len = 2; len <= n; len <<= 1) {
            size_t step = n / len, hl = len / 2;
            for (size_t i = 0; i < n; i += len)
                for (size_t j = 0; j < hl; ++j) {
                    cf w = tw[j * step]; if (inv) w = std::conj(w);
                    cf u = a[i + j], v = a[i + j + hl] * w;
                    a[i + j] = u + v; a[i + j + hl] = u - v;
                }
        }
        if (inv) for (auto& v : a) v /= float(n);
    }
};

// Gentle spectral gate. Noise profile = 20th percentile of the power per bin over frames that are not near a click
// (bias-corrected to the mean noise power).
// Max reduction 14 dB * strength, fast open / slow close gains, smoothed across frequency: no hard gating, no "musical noise".
// Frames touching a protected window (matched clicks) get gain 1.
void denoise(std::vector<float>& x, float strength, std::vector<std::pair<long, long>> const& prot) {
    const size_t N = 1024, H = 256, K = N / 2 + 1;
    strength = std::min(strength, 1.f);
    if (strength <= 0.f || x.size() < N * 8) return;
    const float gmin = std::pow(10.f, -14.f * strength / 20.f), alpha = 1.f + 0.5f * strength;
    Fft fft(N);
    std::vector<float> win(N);
    for (size_t i = 0; i < N; ++i) win[i] = 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(N));
    std::vector<float> pad(x.size() + 2 * N, 0.f), ola(pad.size(), 0.f);
    std::copy(x.begin(), x.end(), pad.begin() + long(N));
    size_t nf = (pad.size() - N) / H + 1;
    size_t ps = 0;
    auto isProt = [&](size_t f) {
        long s0 = long(f * H) - long(N), s1 = s0 + long(N);
        while (ps < prot.size() && prot[ps].second < s0) ++ps;     // frames come in order
        for (size_t k = ps; k < prot.size() && prot[k].first <= s1; ++k) if (prot[k].second >= s0) return true;
        return false;
    };
    std::vector<cf> buf(N);
    auto spectrum = [&](size_t f) {
        for (size_t i = 0; i < N; ++i) buf[i] = cf(pad[f * H + i] * win[i], 0.f);
        fft.run(buf, false);
    };
    // pass 1: noise profile
    std::vector<std::vector<float>> samples;
    size_t stride = std::max<size_t>(1, nf / 3000);
    ps = 0;
    for (size_t f = 0; f < nf; ++f) {
        bool p = isProt(f);
        if (p || f % stride) continue;
        spectrum(f);
        std::vector<float> P(K);
        for (size_t k = 0; k < K; ++k) P[k] = std::norm(buf[k]);
        samples.push_back(std::move(P));
    }
    if (samples.size() < 20) return;
    std::vector<float> noise(K), col(samples.size());
    for (size_t k = 0; k < K; ++k) {
        for (size_t s = 0; s < samples.size(); ++s) col[s] = samples[s][k];
        std::nth_element(col.begin(), col.begin() + long(col.size() / 5), col.end());
        noise[k] = col[col.size() / 5] * 4.48f;     // 20th percentile of an exponential power distribution = 0.223 x mean
    }
    samples.clear(); samples.shrink_to_fit();
    // pass 2: apply
    std::vector<float> prev(K, 1.f), g(K), gs(K);
    ps = 0;
    for (size_t f = 0; f < nf; ++f) {
        bool p = isProt(f);
        spectrum(f);
        for (size_t k = 0; k < K; ++k) {
            float P = std::norm(buf[k]) + 1e-20f;
            float gk = p ? 1.f : std::sqrt(std::max(gmin * gmin, 1.f - alpha * noise[k] / P));
            gk = gk >= prev[k] ? gk : 0.6f * prev[k] + 0.4f * gk;          // fast open, slow close
            prev[k] = gk; g[k] = gk;
        }
        for (size_t k = 0; k < K; ++k) {
            float a = g[k == 0 ? 0 : k - 1], b = g[k], c = g[k + 1 < K ? k + 1 : K - 1];
            gs[k] = 0.25f * a + 0.5f * b + 0.25f * c;
        }
        for (size_t k = 0; k < K; ++k) buf[k] *= gs[k];
        for (size_t k = 1; k + 1 < K; ++k) buf[N - k] = std::conj(buf[k]);
        fft.run(buf, true);
        for (size_t i = 0; i < N; ++i) ola[f * H + i] += buf[i].real() * win[i];
    }
    for (size_t i = 0; i < x.size(); ++i) x[i] = ola[i + N] / 1.5f;       // sum of hann^2 at 75% overlap = 1.5
}

double median(std::vector<double> v) {
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

} // namespace

MicSyncResult analyseMicClicks(std::vector<float> const& mic, std::vector<ClickEvent> const& ev,
                               double micStartInVideo, bool wantAlign) {
    MicSyncResult r;
    r.total = int(ev.size());
    r.realT.assign(ev.size(), -1.0);
    auto tr = findTransients(mic);
    std::vector<double> tt(tr.size());                                        // transient times on the video clock
    for (size_t i = 0; i < tr.size(); ++i) tt[i] = tr[i].pos / kRate + micStartInVideo;

    std::vector<double> deltas, recent;                                       // delta = real click - game event
    std::vector<size_t> evIdx;
    long last = -1;
    for (size_t i = 0; i < ev.size(); ++i) {
        if (ev[i].t < 0) continue;
        double ref = recent.empty() ? 0.0 : median(recent);                   // the delay drifts, follow it
        double e = ev[i].t, enext = -1;
        for (size_t k = i + 1; k < ev.size(); ++k) if (ev[k].t >= 0) { enext = ev[k].t; break; }
        long best = -1; double bd = 1e9;
        for (long k = last + 1; k < (long)tt.size(); ++k) {                   // ordered: transients and events stay in sequence
            double dl = tt[k] - e;
            if (dl < -kBefore) continue;
            if (dl > kAfter) break;
            if (enext >= 0 && std::fabs(tt[k] - (enext + ref)) < std::fabs(tt[k] - (e + ref))) continue;  // belongs to the next click
            double cost = std::fabs(dl - ref);
            if (cost < bd) { bd = cost; best = k; }
        }
        if (best < 0) continue;
        last = best;
        double dl = tt[best] - e;
        deltas.push_back(dl); evIdx.push_back(i);
        recent.push_back(dl); if (recent.size() > 5) recent.erase(recent.begin());
    }
    r.detected = int(deltas.size());
    if (!deltas.empty()) { r.minDelay = *std::min_element(deltas.begin(), deltas.end()); r.maxDelay = *std::max_element(deltas.begin(), deltas.end()); }
    // delta = L - b, with b >= 0 (the game never sees a click before it happens) and L = constant mic latency.
    // So the UPPER part of the distribution carries L; the median would also remove the input-buffer delay itself.
    if (wantAlign && deltas.size() >= 5) {
        std::vector<double> s = deltas; std::sort(s.begin(), s.end());
        r.autoShift = -s[size_t(0.9 * double(s.size() - 1))];
        r.aligned = true;
    }
    for (size_t j = 0; j < deltas.size(); ++j) r.realT[evIdx[j]] = ev[evIdx[j]].t + deltas[j] + r.autoShift;
    return r;
}

std::vector<float> buildLiveAudio(std::vector<float> const& mic, double micStartInVideo, MicSyncResult const& sync,
                                  std::vector<ClickEvent> const& ev, double duration,
                                  std::vector<float> const& click, std::vector<float> const& release,
                                  LiveOpts const& o) {
    std::vector<float> out(size_t(std::max(0.0, duration) * kRate) + kRate / 2, 0.f);
    long shift = long(std::llround((micStartInVideo + sync.autoShift) * kRate));
    for (size_t i = 0; i < mic.size(); ++i) {              // pure copy: no gating, no gain change
        long k = long(i) + shift;
        if (k >= 0 && k < (long)out.size()) out[size_t(k)] = mic[i];
    }

    if (o.denoise > 0.f) {                                 // clicks are protected, so they stay intact
        std::vector<std::pair<long, long>> prot;
        for (double t : sync.realT) if (t >= 0) { long c = long(std::llround(t * kRate)); prot.push_back({c - long(0.005 * kRate), c + long(0.030 * kRate)}); }
        std::sort(prot.begin(), prot.end());
        denoise(out, o.denoise, prot);
    }

    float removal = o.realClick ? 1.f : std::min(o.reduce, 1.f);
    if (removal > 0.f) {                                   // lift the high band of each matched real click
        const float alpha = 1.f - std::exp(-6.2831853f * 1500.f / kRate);
        const long pre = long(0.003 * kRate), flat = long(0.006 * kRate), tail = long(0.022 * kRate), warm = 256;
        std::vector<float> low, ins;
        if (o.realClick) ins.assign(out.size(), 0.f);
        for (size_t k = 0; k < sync.realT.size() && k < ev.size(); ++k) {
            double t = sync.realT[k];
            if (t < 0) continue;
            long c = long(std::llround(t * kRate));
            long a = c - pre, b = c + tail;
            if (a < warm || b >= (long)out.size()) continue;
            long sh = 0;
            if (o.realClick && !o.anchorReal) sh = long(std::llround((ev[k].t - t) * kRate));   // move to the game's input time
            low.assign(size_t(b - a + warm + 1), 0.f);
            float y = out[size_t(a - warm)];
            for (long i = a - warm; i <= b; ++i) { y += alpha * (out[size_t(i)] - y); low[size_t(i - (a - warm))] = y; }
            for (long i = a; i <= b; ++i) {
                double w;
                if (i < c) w = 0.5 - 0.5 * std::cos(3.14159265 * double(i - a) / double(pre));
                else if (i < c + flat) w = 1.0;
                else w = 0.5 + 0.5 * std::cos(3.14159265 * double(i - c - flat) / double(tail - flat));
                float l = low[size_t(i - (a - warm))];
                float snip = (out[size_t(i)] - l) * float(w);             // the click's high band, smoothly windowed
                out[size_t(i)] -= removal * snip;
                if (o.realClick) { long j = i + sh; if (j >= 0 && j < (long)out.size()) ins[size_t(j)] += snip * o.volume; }
            }
        }
        if (o.realClick) for (size_t i = 0; i < out.size(); ++i) out[i] += ins[i];
    }

    for (size_t k = 0; k < ev.size(); ++k) {               // synthetic sound: everything the real click did not cover
        auto const& e = ev[k];
        auto const& s = e.down ? click : release;
        if (e.t < 0 || s.empty() || o.volume <= 0.f) continue;
        bool matched = k < sync.realT.size() && sync.realT[k] >= 0;
        if (o.realClick && matched) continue;
        double t = (o.anchorReal && matched) ? sync.realT[k] : e.t;
        size_t at = size_t(std::max(0.0, t) * kRate);
        for (size_t i = 0; i < s.size() && at + i < out.size(); ++i) out[at + i] += s[i] * o.volume;
    }
    return out;
}

} // namespace rec
