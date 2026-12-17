#include "MicSync.hpp"
#include <algorithm>
#include <cmath>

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
                                  float volume, float reduce, bool anchorReal) {
    std::vector<float> out(size_t(std::max(0.0, duration) * kRate) + kRate / 2, 0.f);
    long shift = long(std::llround((micStartInVideo + sync.autoShift) * kRate));
    for (size_t i = 0; i < mic.size(); ++i) {              // pure copy: no gating, no gain change
        long k = long(i) + shift;
        if (k >= 0 && k < (long)out.size()) out[size_t(k)] = mic[i];
    }

    if (reduce > 0.f) {                                    // tame each matched real click, high band only
        reduce = std::min(reduce, 1.f);
        const float alpha = 1.f - std::exp(-6.2831853f * 1500.f / kRate);
        const long pre = long(0.003 * kRate), flat = long(0.006 * kRate), tail = long(0.022 * kRate), warm = 256;
        std::vector<float> low;
        for (double t : sync.realT) {
            if (t < 0) continue;
            long c = long(std::llround(t * kRate));
            long a = c - pre, b = c + tail;
            if (a < warm || b >= (long)out.size()) continue;
            low.assign(size_t(b - a + warm + 1), 0.f);
            float y = out[size_t(a - warm)];
            for (long i = a - warm; i <= b; ++i) { y += alpha * (out[size_t(i)] - y); low[size_t(i - (a - warm))] = y; }
            for (long i = a; i <= b; ++i) {
                double w;
                if (i < c) w = 0.5 - 0.5 * std::cos(3.14159265 * double(i - a) / double(pre));
                else if (i < c + flat) w = 1.0;
                else w = 0.5 + 0.5 * std::cos(3.14159265 * double(i - c - flat) / double(tail - flat));
                float l = low[size_t(i - (a - warm))], x = out[size_t(i)];
                out[size_t(i)] = l + (x - l) * float(1.0 - reduce * w);
            }
        }
    }

    for (size_t k = 0; k < ev.size(); ++k) {
        auto const& e = ev[k];
        auto const& s = e.down ? click : release;
        if (e.t < 0) continue;
        double t = (anchorReal && k < sync.realT.size() && sync.realT[k] >= 0) ? sync.realT[k] : e.t;
        size_t at = size_t(std::max(0.0, t) * kRate);
        for (size_t i = 0; i < s.size() && at + i < out.size(); ++i) out[at + i] += s[i] * volume;
    }
    return out;
}

} // namespace rec
