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

// Final live track on the video timeline = mic (shifted by the constant latency only) + click sounds.
//  anchorReal=false: sound at the game's input time (matches what the video shows).
//  anchorReal=true : sound at the real physical click (per click), game time if that click was not found.
//  reduce (0..1): attenuates only the HIGH band of each *matched* real click (~20 ms, smooth fades). Voice body,
//  and everything where no click was matched, stays bit-identical.
std::vector<float> buildLiveAudio(std::vector<float> const& mic, double micStartInVideo, MicSyncResult const& sync,
                                  std::vector<ClickEvent> const& ev, double duration,
                                  std::vector<float> const& click, std::vector<float> const& release,
                                  float volume, float reduce, bool anchorReal);

} // namespace rec
