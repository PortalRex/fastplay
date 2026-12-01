// Audio/video delay over a whole file. The picture and sound become "something happened" curves (rises in how much
// each frame differs from the one before; spectral flux, high-band flux and loudness rises), kAvFps per second. Each
// stretch of the file gives a score for every candidate delay (picture/sound pairings correlated, normalized, summed);
// a Viterbi pass then picks the delay per stretch that scores best overall while changing slowly.
#include "avsync.h"
#include "ffrun.h"
#include "media.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cwchar>
#include <limits>
#include <sstream>
#include <thread>

namespace edit {
namespace {

using Args = std::vector<std::wstring>;
using Curve = std::vector<double>;

constexpr int kFps = kAvFps;
constexpr int kW = 64, kH = 36;       // the picture is compared at this size (gray)
constexpr int kRate = 24000;          // audio sample rate for the sound curves
constexpr int kHop = kRate / kFps;    // audio samples per curve sample (1200)
constexpr int kFft = 2048;
constexpr double kHighHz = 2000;      // "high band" starts here
constexpr double kChunk = 60;         // seconds read per ffmpeg run
constexpr double kWindow = 60;        // stretch length for the scores
constexpr double kStep = 15;          // between stretch starts
constexpr double kJumpCost = 100;     // path cost per second of change in the delay (in score units)
constexpr double kBackedNear = 0.15;  // a stretch backs the path when its own best is this close (seconds)
constexpr double kBackedScore = 3.5;  // ... and that best stands out this much
const double kPi = 3.14159265358979323846;

// In-place radix-2 FFT.
void Fft(std::vector<std::complex<double>>& x) {
    const size_t n = x.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(x[i], x[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        std::complex<double> w(std::cos(-2 * kPi / len), std::sin(-2 * kPi / len));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> wk(1, 0);
            for (size_t k = 0; k < len / 2; k++) {
                std::complex<double> a = x[i + k], b = x[i + k + len / 2] * wk;
                x[i + k] = a + b;
                x[i + k + len / 2] = a - b;
                wk *= w;
            }
        }
    }
}

Curve Rise(const Curve& x) {
    Curve r(x.size(), 0);
    for (size_t i = 1; i < x.size(); i++) r[i] = std::max(0.0, x[i] - x[i - 1]);
    return r;
}

// Centered moving average over n samples, counting missing samples at the ends as zero.
Curve MovingAverage(const Curve& x, int n) {
    std::vector<double> prefix(x.size() + 1, 0);
    for (size_t i = 0; i < x.size(); i++) prefix[i + 1] = prefix[i] + x[i];
    Curve r(x.size());
    for (int i = 0; i < (int)x.size(); i++) {
        int a = std::max(0, i - n / 2), b = std::min((int)x.size(), i - n / 2 + n);
        r[i] = (prefix[b] - prefix[a]) / n;
    }
    return r;
}

// Rises above the last second's average, scaled by the recent level: a loud stretch doesn't drown the quiet ones.
Curve Whiten(const Curve& x) {
    Curve avg = MovingAverage(x, kFps), y(x.size()), sq(x.size());
    for (size_t i = 0; i < x.size(); i++) y[i] = std::max(0.0, x[i] - avg[i]), sq[i] = y[i] * y[i];
    Curve level = MovingAverage(sq, 5 * kFps);
    for (size_t i = 0; i < x.size(); i++) y[i] /= std::sqrt(level[i]) + 1e-9;
    return y;
}

// A sound curve with running sums, so any stretch's mean and spread come for free.
struct Sound {
    Curve a, sum, sum2;
    explicit Sound(Curve c) : a(std::move(c)), sum(a.size() + 1, 0), sum2(a.size() + 1, 0) {
        for (size_t i = 0; i < a.size(); i++) sum[i + 1] = sum[i] + a[i], sum2[i + 1] = sum2[i] + a[i] * a[i];
    }
};

// Pearson correlation of picture samples [from, from + n) with the sound shifted by each lag (the sound of picture
// sample i is at i + lag), normalized to (c - median) / spread across lags; 0 where the sound doesn't cover it.
Curve Scores(const Curve& v, const Sound& s, int from, int n, int maxLag) {
    double mean = 0, var = 0;
    for (int i = from; i < from + n; i++) mean += v[i];
    mean /= n;
    for (int i = from; i < from + n; i++) var += (v[i] - mean) * (v[i] - mean);
    double sdv = std::sqrt(var / n) + 1e-12;
    Curve c(2 * maxLag + 1, 0);
    std::vector<char> ok(c.size(), 0);
    std::vector<double> valid;
    for (int lag = -maxLag; lag <= maxLag; lag++) {
        int j0 = from + lag;
        if (j0 < 0 || j0 + n > (int)s.a.size()) continue;
        double ma = (s.sum[j0 + n] - s.sum[j0]) / n;
        double sda = std::sqrt(std::max(0.0, (s.sum2[j0 + n] - s.sum2[j0]) / n - ma * ma)) + 1e-12;
        double dot = 0;
        for (int i = 0; i < n; i++) dot += (v[from + i] - mean) * s.a[j0 + i];
        c[lag + maxLag] = dot / n / (sdv * sda);
        ok[lag + maxLag] = 1;
        valid.push_back(c[lag + maxLag]);
    }
    if (valid.size() < 3) return Curve(c.size(), 0);
    std::vector<double> sorted = valid;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    double median = sorted[sorted.size() / 2], m = 0, sd = 0;
    for (double x : valid) m += x;
    m /= valid.size();
    for (double x : valid) sd += (x - m) * (x - m);
    sd = std::sqrt(sd / valid.size()) + 1e-12;
    for (size_t i = 0; i < c.size(); i++) c[i] = ok[i] ? (c[i] - median) / sd : 0;
    return c;
}

std::vector<uint8_t> Extract(const Args& args, Cancel* ct, size_t expected) {
    std::vector<uint8_t> data;
    data.reserve(expected + (1 << 16));
    ff::RunStream(
        ff::Ffmpeg(), args, ct, [&](const uint8_t* p, size_t n) {
            data.insert(data.end(), p, p + n);
            return true;
        },
        true);
    return data;
}

// Sound curves for one chunk, continuing from the previous chunk's last spectrum (prev).
void AddSound(const std::vector<uint8_t>& pcm, size_t samples, std::vector<double>& prev, AvCurves& out) {
    const int16_t* s = reinterpret_cast<const int16_t*>(pcm.data());
    const size_t have = pcm.size() / 2;
    static const std::vector<double> window = [] {
        std::vector<double> w(kHop);
        for (int i = 0; i < kHop; i++) w[i] = 0.5 - 0.5 * std::cos(2 * kPi * i / (kHop - 1));
        return w;
    }();
    const size_t highBin = (size_t)std::ceil(kHighHz * kFft / kRate);
    std::vector<double> mag(kFft / 2 + 1);
    std::vector<std::complex<double>> x(kFft);
    for (size_t b = 0; b < samples; b++) {
        double energy = 0;
        for (int i = 0; i < kFft; i++) {
            size_t at = b * kHop + i;
            double v = i < kHop && at < have ? s[at] * window[i] : 0.0;
            energy += v * v;
            x[i] = v;
        }
        Fft(x);
        double flux = 0, high = 0;
        for (size_t k = 0; k < mag.size(); k++) {
            mag[k] = std::log1p(std::abs(x[k]));
            double up = prev.empty() ? 0 : std::max(0.0, mag[k] - prev[k]);
            flux += up;
            if (k >= highBin) high += up;
        }
        prev = mag;
        out.flux.push_back((float)flux);
        out.high.push_back((float)high);
        out.level.push_back((float)std::log1p(std::sqrt(energy / kHop)));
    }
}

}  // namespace

AvCurves ReadAvCurves(const std::wstring& path, double duration, int audioStream, Cancel* ct,
                      const std::function<void(double)>& progress) {
    if (duration <= 0) throw EditError(L"The file's length is unknown");
    const Args fast = FastInputOptions(path);
    const std::wstring map = audioStream >= 0 ? L"0:" + std::to_wstring(audioStream) : L"0:a:0";
    const std::wstring filter = L"fps=" + std::to_wstring(kFps) + L",scale=" + std::to_wstring(kW) + L":" +
                                std::to_wstring(kH) + L":flags=area,format=gray";
    const size_t px = (size_t)kW * kH;
    AvCurves out;
    std::vector<uint8_t> lastFrame;
    std::vector<double> lastSpectrum;
    const int chunks = (int)std::ceil(duration / kChunk);
    for (int c = 0; c < chunks; c++) {
        double from = c * kChunk, len = std::min(kChunk, duration - from);
        size_t samples = (size_t)std::lround((from + len) * kFps) - out.picture.size();
        if (samples == 0) break;
        // Picture first: reading it brings this minute of the file into the system's cache, where the sound is then
        // read from. Non-reference frames are skipped (a third of the decoding for 60 fps recordings with B-frames).
        Args v = {L"-v", L"error", L"-nostdin", L"-skip_frame", L"noref", L"-skip_loop_filter",
                  L"all", L"-flags2", L"+fast", L"-ss", Num(from)};
        v.insert(v.end(), fast.begin(), fast.end());
        v.insert(v.end(), {L"-i", path, L"-t", Num(len), L"-map", L"0:v:0", L"-vf", filter, L"-f", L"rawvideo",
                           L"pipe:1"});
        std::vector<uint8_t> gray = Extract(v, ct, samples * px);
        size_t frames = gray.size() / px;
        if (frames == 0 && c == 0) throw EditError(L"Couldn't read the picture of this file");
        for (size_t f = 0; f < samples; f++) {
            // Missing frames at a chunk's end (rounding) repeat the last one: no change.
            const uint8_t* cur = f < frames ? &gray[f * px] : (frames ? &gray[(frames - 1) * px] : nullptr);
            double level = 0;
            if (cur && !lastFrame.empty()) {
                long long sum = 0;
                for (size_t i = 0; i < px; i++) sum += std::abs((int)cur[i] - (int)lastFrame[i]);
                level = std::log1p((double)sum / px);
            }
            out.picture.push_back((float)level);
            if (cur) lastFrame.assign(cur, cur + px);
        }

        Args a = {L"-v", L"error", L"-nostdin", L"-ss", Num(from)};
        a.insert(a.end(), fast.begin(), fast.end());
        a.insert(a.end(), {L"-i", path, L"-t", Num(len), L"-map", map, L"-ac", L"1", L"-ar", std::to_wstring(kRate),
                           L"-f", L"s16le", L"pipe:1"});
        std::vector<uint8_t> pcm = Extract(a, ct, samples * kHop * 2);
        if (pcm.empty() && c == 0) throw EditError(L"Couldn't read the sound of this file");
        AddSound(pcm, samples, lastSpectrum, out);
        if (progress) progress((double)(c + 1) / chunks);
    }
    return out;
}

AvDelayMap AvDelayFromCurves(const AvCurves& c, double maxDelay, double jumpCost) {
    AvDelayMap r;
    const int n = (int)std::min(c.picture.size(), c.flux.size());
    const int w = (int)(kWindow * kFps), step = (int)(kStep * kFps), maxLag = (int)std::lround(maxDelay * kFps);
    if (n < w + 2 * kFps) throw EditError(L"The file is too short to measure a delay");

    Curve level(c.picture.begin(), c.picture.begin() + n);
    Curve change = Rise(level), changeW = Whiten(change);
    Curve flux(c.flux.begin(), c.flux.begin() + n);
    Sound sFlux(flux), sHigh(Curve(c.high.begin(), c.high.begin() + n)), sFluxW(Whiten(flux)),
        sLoud(Rise(Curve(c.level.begin(), c.level.begin() + n)));
    const std::pair<const Curve*, const Sound*> pairs[] = {
        {&change, &sFlux}, {&change, &sHigh}, {&change, &sLoud}, {&changeW, &sFlux}, {&change, &sFluxW}};

    // Scores per stretch and delay.
    std::vector<int> starts;
    for (int s = 0; s + w <= n; s += step) starts.push_back(s);
    const int lags = 2 * maxLag + 1;
    std::vector<Curve> score(starts.size(), Curve(lags, 0));
    for (size_t k = 0; k < starts.size(); k++)
        for (auto& pr : pairs) {
            Curve sc = Scores(*pr.first, *pr.second, starts[k], w, maxLag);
            for (int j = 0; j < lags; j++) score[k][j] += sc[j];
        }

    // Viterbi: the delay per stretch maximizing the summed scores minus kJumpCost per second of change. The best
    // predecessor for every delay comes from two sweeps (the cost is linear in the distance), so this is linear too.
    const double jump = (jumpCost > 0 ? jumpCost : kJumpCost) / kFps;  // per lag step
    Curve total = score[0];
    std::vector<std::vector<int>> back(starts.size(), std::vector<int>(lags, 0));
    for (size_t k = 1; k < starts.size(); k++) {
        // best[j] = max over i of total[i] - jump * |i - j|: one sweep up for i <= j, one down for i >= j.
        Curve best(lags);
        std::vector<int> from(lags);
        double up = -1e300;
        int upAt = 0;
        for (int j = 0; j < lags; j++) {
            up -= jump;
            if (total[j] > up) up = total[j], upAt = j;
            best[j] = up, from[j] = upAt;
        }
        double down = -1e300;
        int downAt = lags - 1;
        for (int j = lags - 1; j >= 0; j--) {
            down -= jump;
            if (total[j] > down) down = total[j], downAt = j;
            if (down > best[j]) best[j] = down, from[j] = downAt;
        }
        for (int j = 0; j < lags; j++) total[j] = best[j] + score[k][j], back[k][j] = from[j];
    }
    std::vector<int> path(starts.size());
    path.back() = (int)(std::max_element(total.begin(), total.end()) - total.begin());
    for (size_t k = starts.size() - 1; k > 0; k--) path[k - 1] = back[k][path[k]];

    // How many stretches back the path on their own, and the points (median of 5 stretches: no single-stretch blips).
    r.windows = (int)starts.size();
    for (size_t k = 0; k < starts.size(); k++) {
        int own = (int)(std::max_element(score[k].begin(), score[k].end()) - score[k].begin());
        if (std::abs(own - path[k]) <= kBackedNear * kFps && score[k][own] >= kBackedScore) r.backed++;
    }
    for (size_t k = 0; k < starts.size(); k++) {
        std::vector<int> around;
        for (int d = -2; d <= 2; d++) {
            int i = (int)k + d;
            if (i >= 0 && i < (int)starts.size()) around.push_back(path[i]);
        }
        std::nth_element(around.begin(), around.begin() + around.size() / 2, around.end());
        double t = (starts[k] + w / 2.0) / kFps;
        r.points.push_back({t, (double)(around[around.size() / 2] - maxLag) / kFps});
    }
    r.found = r.backed >= 3 && r.backed * 10 >= r.windows;
    return r;
}

double AvDelayMap::At(double t) const {
    if (points.empty()) return 0;
    if (t <= points.front().first) return points.front().second;
    if (t >= points.back().first) return points.back().second;
    auto it = std::lower_bound(points.begin(), points.end(), std::make_pair(t, -1e300));
    auto a = *(it - 1), b = *it;
    return a.second + (b.second - a.second) * (t - a.first) / (b.first - a.first);
}

bool AvDelayMap::InSync() const {
    return std::all_of(points.begin(), points.end(), [](auto& p) { return std::abs(p.second) < 0.04; });
}

std::wstring AvDelayMap::Save() const {
    std::wstring s;
    wchar_t b[64];
    for (auto& p : points) {
        swprintf(b, 64, L"%s%.2f:%.3f", s.empty() ? L"" : L" ", p.first, p.second);
        s += b;
    }
    return s;
}

AvDelayMap AvDelayMap::Load(const std::wstring& text) {
    AvDelayMap m;
    std::wistringstream in(text);
    std::wstring item;
    while (in >> item) {
        double t, d;
        if (swscanf(item.c_str(), L"%lf:%lf", &t, &d) == 2) m.points.push_back({t, d});
    }
    std::sort(m.points.begin(), m.points.end());
    m.found = !m.points.empty();
    return m;
}

}  // namespace edit
