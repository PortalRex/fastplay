// Console harness for src/edit/avsync.cpp: the audio delay over a whole file.
//   test_avsync <file> [<curves cache>]
// Reads the file's curves (or loads them from the cache file when it exists, else saves them there), then prints
// the delay map once a minute, how many stretches back it, and the timings.
#include "../../src/edit/avsync.h"
#include "../../src/edit/media.h"
#include <chrono>
#include <cstdio>

using namespace edit;

static double Since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

static bool LoadCache(const wchar_t* path, AvCurves& c) {
    FILE* f = _wfopen(path, L"rb");
    if (!f) return false;
    size_t n = 0;
    bool ok = fread(&n, sizeof n, 1, f) == 1;
    for (auto* v : {&c.picture, &c.flux, &c.high, &c.level}) {
        v->resize(n);
        ok = ok && fread(v->data(), sizeof(float), n, f) == n;
    }
    fclose(f);
    return ok;
}

static void SaveCache(const wchar_t* path, const AvCurves& c) {
    FILE* f = _wfopen(path, L"wb");
    if (!f) return;
    size_t n = c.picture.size();
    fwrite(&n, sizeof n, 1, f);
    for (auto* v : {&c.picture, &c.flux, &c.high, &c.level}) fwrite(v->data(), sizeof(float), n, f);
    fclose(f);
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        printf("usage: test_avsync <file> [<curves cache>]\n");
        return 2;
    }
    try {
        AvCurves c;
        if (argc > 2 && LoadCache(argv[2], c)) {
            printf("curves from %s: %zu samples\n", util::Utf8(argv[2]).c_str(), c.picture.size());
        } else {
            auto t0 = std::chrono::steady_clock::now();
            double duration = Probe(argv[1], nullptr).duration;
            int lastPct = -1;
            c = ReadAvCurves(argv[1], duration, -1, nullptr, [&](double f) {
                int pct = (int)(f * 100);
                if (pct / 10 != lastPct / 10) printf("  read %d%% (%.0f s)\n", pct, Since(t0)), fflush(stdout);
                lastPct = pct;
            });
            printf("read %.1f min of curves in %.1f s\n", c.picture.size() / (double)kAvFps / 60, Since(t0));
            if (argc > 2) SaveCache(argv[2], c);
        }
        auto t1 = std::chrono::steady_clock::now();
        wchar_t jump[32] = L"";
        GetEnvironmentVariableW(L"AVSYNC_JUMP", jump, 32);  // tuning: path cost per second of change
        AvDelayMap m = AvDelayFromCurves(c, 20, _wtof(jump));
        printf("delay map in %.2f s: %d of %d stretches back it, %s%s\n", Since(t1), m.backed, m.windows,
               m.found ? "FOUND" : "not trusted", m.InSync() ? ", in sync" : "");
        double end = m.points.empty() ? 0 : m.points.back().first;
        for (double t = 0; t <= end + 30; t += 60) printf("  %5.1f min: %+7.3f s\n", t / 60, m.At(t));
        AvDelayMap back = AvDelayMap::Load(m.Save());
        printf("save/load round trip: %zu points, at 10 min %+.3f vs %+.3f\n", back.points.size(), back.At(600),
               m.At(600));
    } catch (const EditError& e) {
        printf("FAILED: %s\n", util::Utf8(e.msg).c_str());
        return 1;
    }
    return 0;
}
