// Measures how far a recording's sound lags its picture over the whole file (capture cards that delay the audio, by
// an amount that can drift over an hour), by matching moments where the picture changes with moments where the sound
// changes.
#pragma once
#include "common.h"
#include <functional>
#include <utility>
#include <vector>

namespace edit {

// The "something happened" curves of a whole file, kAvFps samples per second.
constexpr int kAvFps = 20;
struct AvCurves {
    std::vector<float> picture;  // log of how much each frame differs from the one before
    std::vector<float> flux;     // spectral flux: how much louder the frequencies got
    std::vector<float> high;     // the same above 2 kHz
    std::vector<float> level;    // log loudness
};

struct AvDelayMap {
    std::vector<std::pair<double, double>> points;  // (picture time, seconds the sound comes late), by time
    int windows = 0;    // stretches measured
    int backed = 0;     // stretches whose own best match is the chosen delay
    bool found = false; // enough stretches back it to trust it
    double At(double t) const;      // linear between points, held at the ends
    bool InSync() const;            // under 40 ms everywhere
    std::wstring Save() const;      // "t:d t:d ..." (points only)
    static AvDelayMap Load(const std::wstring& text);
};

// Reads the whole file (picture and sound, a minute at a time, at idle CPU and very low disk priority).
// audioStream: ffmpeg stream index of the audio track (-1 = the first). progress gets 0..1 on this thread.
// Throws Cancelled / EditError.
AvCurves ReadAvCurves(const std::wstring& path, double duration, int audioStream, Cancel* ct,
                      const std::function<void(double)>& progress = {});

// The delay over time: per stretch of the file, how well every delay up to maxDelay either way lines the curves up,
// then the best path through those that changes slowly (a single stretch is often fooled, a path rarely is).
// jumpCost: path cost per second of change in the delay (score units); 0 = the default.
AvDelayMap AvDelayFromCurves(const AvCurves& c, double maxDelay = 20, double jumpCost = 0);

}  // namespace edit
