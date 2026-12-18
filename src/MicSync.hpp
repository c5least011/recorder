#pragma once
#include "Audio.hpp"
#include <vector>

namespace rec {

struct MicSyncResult {
    double autoShift = 0.0;        // constant mic latency removed from the whole track (seconds)
    bool aligned = false;          // autoShift was estimated (needs enough clicks)
    int detected = 0, total = 0;   // events matched to a real click in the mic / events logged
    double minDelay = 0, maxDelay = 0;  // spread of (real click -> game input) per click, ms info
    std::vector<double> realT;     // per event: video time of its real click in the mic (after autoShift), -1 = not found
};

// Dynamic per-click sync. The game registers a click `b` seconds after the physical press (input buffer / polling) and
// `b` changes every time, so every logged event is matched to its own real click transient in the mic.
// Read-only: it never touches the audio.
MicSyncResult analyseMicClicks(std::vector<float> const& mic, std::vector<ClickEvent> const& ev,
                               double micStartInVideo, bool wantAlign);

struct LiveOpts {
    float volume = 1.f;         // click sounds (synthetic or moved real ones)
    float reduce = 0.f;         // 0..1, attenuate matched real click's high band (only when not moving it)
    float denoise = 0.f;        // 0..1, gentle stationary-noise reduction, off at 0
    bool anchorReal = false;    // click sound at the physical press instead of the game's input time
    bool realClick = false;     // use the user's REAL click (high band cut out of the mic and moved to the input time)
};

// Final live track on the video timeline = mic (shifted by the constant latency) [+ gentle denoise] + click sounds.
//  Real-click mode: for each matched click only the high band (>1.5 kHz, ~20 ms, smooth fades) is lifted out of the
//  mic and re-inserted at the game's input time. Voice (low band) never moves. Unmatched clicks fall back to the
//  synthetic sound. Denoise never touches the ~35 ms around a matched click.
std::vector<float> buildLiveAudio(std::vector<float> const& mic, double micStartInVideo, MicSyncResult const& sync,
                                  std::vector<ClickEvent> const& ev, double duration,
                                  std::vector<float> const& click, std::vector<float> const& release,
                                  LiveOpts const& o);

} // namespace rec
