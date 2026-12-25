// Console harness for src/edit/exporter.cpp: exports segments from a small H.264 MP4 in every cut mode (separate
// and merged), one Discord size-limited re-encode, a keyframe cut from a big fragmented OBS recording, track
// extraction, black detection, lossless joins (incl. a fragmented MP4 through the concat "option" directive) and speed
// changes on a generated clip with audio (white flash + beep every second, for checking sync by ear or script).
// Every output goes under bench\edit-tests\export and is deleted at the end, unless EXPORT_TEST_KEEP is set.
#include "../../src/edit/exporter.h"
#include "../../src/edit/ffrun.h"
#include "../../src/edit/media.h"
#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace edit;

static const wchar_t* kSmall = L"H:\\Claude\\p2cm-trailer.mp4";
static const wchar_t* kBig = L"D:\\Recordings\\Streams\\GTA\\2026-11-19 16-07-46.mp4";
static const wchar_t* kOut = L"H:\\Claude\\fastplay\\bench\\edit-tests\\export";

static int failures = 0;

static double Now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static std::string U(const std::wstring& w) { return util::Utf8(w); }

static long long Size(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return -1;
    return ((long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

static void PrintError(const char* what, const std::exception& e) {
    failures++;
    auto* ee = dynamic_cast<const EditError*>(&e);
    printf("  FAILED %s: %s\n", what, ee ? U(ee->msg).c_str() : e.what());
    std::wstring log = ff::LogText();
    if (log.size() > 3000) log = log.substr(log.size() - 3000);
    printf("  --- log tail ---\n%s\n  ---\n", U(log).c_str());
}

static void Describe(const std::wstring& path, double expected) {
    try {
        MediaInfo o = Probe(path, nullptr);
        const StreamInfo* v = o.Video();
        printf("    %s: %.3f s (expected %.3f), %.2f MB, %s %dx%d, %zu streams\n", U(util::FileName(path)).c_str(),
               o.MediaDuration(), expected, Size(path) / 1e6, v ? v->codec.c_str() : "no video", v ? v->width : 0,
               v ? v->height : 0, o.streams.size());
    } catch (const std::exception& e) {
        PrintError("probe output", e);
    }
}

static std::vector<int> AllStreams(const MediaInfo& m) {
    std::vector<int> r;
    for (auto& st : m.streams)
        if (st.keep) r.push_back(st.index);
    return r;
}

static std::vector<std::wstring> ExportCase(const char* name, const MediaInfo& m, const KeyframeIndex& kfi, EditSettings s,
                                            const std::vector<Segment>& segs, double speed = 1) {
    printf("\n[%s] mode=%s merge=%d discord=%d limit=%dMB speed=%g\n", name, U(s.cutMode).c_str(), s.merge,
           s.discordReady, s.discordSizeMB, speed);
    int progressCalls = 0;
    double lastFrac = 0;
    Exporter ex(m, s, AllStreams(m), -1, speed, kfi, [&](double f, const std::wstring&) {
        progressCalls++;
        if (f >= 0) lastFrac = f;
    });
    Cancel ct;
    try {
        double t0 = Now();
        auto outs = ex.Run(segs, &ct);
        double t1 = Now();
        auto issues = ex.Verify(segs, outs, &ct);
        double t2 = Now();
        printf("  run %.0f ms, verify %.0f ms, transcoded=%d, progress calls=%d (last %.2f)\n", (t1 - t0) * 1000,
               (t2 - t1) * 1000, ex.Transcoded(), progressCalls, lastFrac);
        bool merged = s.merge && segs.size() > 1;
        for (size_t i = 0; i < outs.size(); i++) {
            double expected = 0;
            if (merged)
                for (auto& g : segs) expected += g.Duration();
            else
                expected = segs[i].Duration();
            Describe(outs[i], expected / speed);
        }
        if (issues.empty()) printf("  verify: OK\n");
        for (auto& is : issues) printf("  verify issue: %s\n", U(is).c_str());
        return outs;
    } catch (const std::exception& e) {
        PrintError(name, e);
    }
    return {};
}

// How loud a file's first audio track is on average, in dB.
static double Loudness(const std::wstring& path) {
    auto r = ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-i", path, L"-map", L"0:a:0", L"-af", L"volumedetect",
                                    L"-f", L"null", L"-"}, nullptr);
    size_t at = r.err.find("mean_volume:");
    return at == std::string::npos ? 0 : atof(r.err.c_str() + at + 12);
}

struct SoundTrack {
    const wchar_t* name;
    const wchar_t* sound;
    int seconds;
};

struct Clip {
    MediaInfo media;
    KeyframeIndex keyframes;
    explicit Clip(const std::wstring& path) : media(Probe(path, nullptr)), keyframes(Keyframes(media, media.Video()->index, nullptr)) {}
};

// 6 s of picture, with a keyframe every second, and these sound tracks.
static Clip MakeClip(const wchar_t* name, const std::vector<SoundTrack>& tracks) {
    const std::wstring path = std::wstring(kOut) + L"\\" + name + L".mp4";
    std::vector<std::wstring> args = {L"-hide_banner", L"-nostdin", L"-y", L"-v", L"error", L"-f", L"lavfi", L"-i",
                                      L"testsrc2=s=320x240:r=30:d=6"};
    for (auto& t : tracks)
        args.insert(args.end(), {L"-f", L"lavfi", L"-i", std::wstring(L"aevalsrc='") + t.sound + L"':s=48000:d=" + std::to_wstring(t.seconds)});
    for (size_t i = 0; i <= tracks.size(); i++) args.insert(args.end(), {L"-map", std::to_wstring(i)});
    for (size_t i = 0; i < tracks.size(); i++)
        args.insert(args.end(), {L"-metadata:s:a:" + std::to_wstring(i), std::wstring(L"handler_name=") + tracks[i].name});
    args.insert(args.end(), {L"-c:v", L"libx264", L"-g", L"30", L"-pix_fmt", L"yuv420p", L"-c:a", L"aac", path});
    ff::Run(ff::Ffmpeg(), args, nullptr).Check();
    return Clip(path);
}

static void Check(const char* what, double found, double expected, double tolerance) {
    const bool ok = std::abs(found - expected) <= tolerance;
    if (!ok) failures++;
    printf("  %s: %s %.2f (expected %.2f)\n", ok ? "OK" : "FAILED", what, found, expected);
}

// An export of one file that has to hold a single sound track, this loud and this long.
static void CheckSound(const std::vector<std::wstring>& outs, double loudness, double seconds) {
    if (outs.size() != 1) return Check("files", (double)outs.size(), 1, 0);
    const MediaInfo o = Probe(outs[0], nullptr);
    Check("sound tracks", (double)std::count_if(o.streams.begin(), o.streams.end(), [](auto& s) { return s.type == "audio"; }), 1, 0);
    Check("dB", Loudness(outs[0]), loudness, 0.4);
    Check("seconds of sound", o.Audio() ? o.Audio()->duration : 0, seconds, 0.1);
}

static int Pictures(const std::wstring& path) {
    auto r = ff::Run(ff::Ffprobe(), {L"-v", L"error", L"-select_streams", L"v:0", L"-count_packets", L"-show_entries",
                                     L"stream=nb_read_packets", L"-of", L"csv=p=0", path}, nullptr);
    return atoi(r.out.c_str());
}

// A clip like Monitor Recorder's: a mix, the microphone, the mix of the programs, and two programs. A Discord-ready
// export must not add the mixes to what they hold: three tones of 0.1 are -18.2 dB together, all five tracks -9.6 dB.
static void RecorderClip(const EditSettings& base) {
    Clip clip = MakeClip(L"tracks", {{L"Everything", L"0.1*sin(600*PI*t)+0.1*sin(1400*PI*t)+0.1*sin(3000*PI*t)", 6},
                                     {L"Microphone", L"0.1*sin(600*PI*t)", 6},
                                     {L"All programs", L"0.1*sin(1400*PI*t)+0.1*sin(3000*PI*t)", 6},
                                     {L"Discord", L"0.1*sin(1400*PI*t)", 6},
                                     {L"portal2", L"0.1*sin(3000*PI*t)", 6}});
    EditSettings s = base, discord = base;
    discord.discordReady = discord.mixAudio = true;
    CheckSound(ExportCase("recorder clip", clip.media, clip.keyframes, discord, {Segment{0, 6}}), -18.2, 6);

    s.format = L"mkv";  // a lossless copy keeps the tracks, and their names under another key
    auto copy = ExportCase("recorder clip as mkv", clip.media, clip.keyframes, s, {Segment{0, 6}});
    if (copy.size() == 1) {
        Clip mkv(copy[0]);
        CheckSound(ExportCase("recorder clip from mkv", mkv.media, mkv.keyframes, discord, {Segment{0, 6}}), -18.2, 6);
    }

    clip.media.Keep(4, false);
    CheckSound(ExportCase("recorder clip without one program", clip.media, clip.keyframes, discord, {Segment{0, 6}}), -20, 6);
}

// Two recorded tracks that end up in one: in files that hold a single track (whatever Discord-ready says), and when the
// first track ends before the other. Two tones of 0.1 are -20 dB, one is -23 dB.
static void TwoTracks(const EditSettings& base) {
    Clip clip = MakeClip(L"two", {{L"", L"0.1*sin(600*PI*t)", 6}, {L"", L"0.1*sin(1400*PI*t)", 6}});
    for (const wchar_t* format : {L"mp3", L"wav", L"flac"}) {
        for (bool merge : {false, true}) {
            EditSettings s = base;
            s.format = format;
            s.merge = s.discordReady = s.mixAudio = merge;
            const std::string name = "two tracks into " + U(format) + (merge ? " merged" : "");
            std::vector<Segment> segs = {Segment{0.5, 2.5}};
            if (merge) segs.push_back(Segment{3, 5});
            CheckSound(ExportCase(name.c_str(), clip.media, clip.keyframes, s, segs), -20, merge ? 4 : 2);
        }
    }
    EditSettings smart = base;
    smart.format = L"m4a";
    smart.cutMode = L"smart";
    auto outs = ExportCase("smart cut without the picture", clip.media, clip.keyframes, smart, {Segment{0.5, 2.5}});
    if (outs.size() == 1) Check("pictures", Pictures(outs[0]), 0, 0);

    // Mixing writes the cut anew, and has to keep all of its pictures: those of the same cut without mixing.
    auto discordCase = [&](const char* name, const Clip& from, const Segment& seg, double loudness, double seconds) {
        EditSettings s = base;
        auto plain = ExportCase("... without mixing", from.media, from.keyframes, s, {seg});
        s.discordReady = s.mixAudio = true;
        auto mixed = ExportCase(name, from.media, from.keyframes, s, {seg});
        CheckSound(mixed, loudness, seconds);
        if (plain.size() == 1 && mixed.size() == 1) Check("pictures", Pictures(mixed[0]), Pictures(plain[0]), 0);
    };
    Clip early = MakeClip(L"early", {{L"", L"0.1*sin(600*PI*t)", 2}, {L"", L"0.1*sin(1400*PI*t)", 6}});
    discordCase("two tracks from a keyframe", clip, Segment{2.5, 4.5}, -20, 2.5);       // the keyframe is at 2 s
    discordCase("first track ends early", early, Segment{0, 6}, -21.8, 6);              // both tones for a third of it
    discordCase("behind the end of the first track", early, Segment{3.5, 5.5}, -23, 2.5);
    EditSettings mp3 = base;
    mp3.format = L"mp3";
    CheckSound(ExportCase("the same into mp3", early.media, early.keyframes, mp3, {Segment{3.5, 5.5}}), -23, 2);
}

static int CountTempFiles() {
    int n = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((std::wstring(kOut) + L"\\.fastcut-*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do n++; while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

static void CleanOutDir() {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((std::wstring(kOut) + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((std::wstring(kOut) + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

int main() {
    SetConsoleOutputCP(CP_UTF8);
    CreateDirectoryW(L"H:\\Claude\\fastplay\\bench", nullptr);
    CreateDirectoryW(L"H:\\Claude\\fastplay\\bench\\edit-tests", nullptr);
    CreateDirectoryW(kOut, nullptr);
    CleanOutDir();
    printf("ffmpeg: %s\n", U(ff::Ffmpeg()).c_str());

    double t0 = Now();
    bool nv = Exporter::NvencAvailable();
    printf("NVENC available: %d (%.0f ms first check)\n", nv, (Now() - t0) * 1000);
    t0 = Now();
    Exporter::NvencAvailable();
    printf("NVENC second check: %.3f ms (cached)\n", (Now() - t0) * 1000);

    // ---- small file ----
    MediaInfo m;
    KeyframeIndex kfi;
    try {
        t0 = Now();
        m = Probe(kSmall, nullptr);
        double t1 = Now();
        kfi = Keyframes(m, m.Video()->index, nullptr);
        printf("\nsmall: %.3f s, %zu streams, format %s, probe %.0f ms, %zu keyframes (%.0f ms):", m.duration,
               m.streams.size(), m.formatName.c_str(), (t1 - t0) * 1000, kfi.pts.size(), (Now() - t1) * 1000);
        for (size_t i = 0; i < kfi.pts.size() && i < 12; i++) printf(" %.3f", kfi.pts[i]);
        printf("\n");
    } catch (const std::exception& e) {
        PrintError("probe small", e);
        return 1;
    }

    EditSettings base;
    base.outDir = kOut;
    base.discordReady = false;
    std::vector<Segment> segs(2);
    segs[0].start = 1.3, segs[0].end = 4.7, segs[0].name = L"first";
    segs[1].start = 6.2, segs[1].end = 9.5;
    // The small file has keyframes only at 0 and 8.333: an exact ("normal") cut drops video from a segment with no
    // keyframe inside (by design, Verify says so), so exact mode gets segments that contain one.
    std::vector<Segment> segsExact(2);
    segsExact[0].start = 0, segsExact[0].end = 3;
    segsExact[1].start = 7, segsExact[1].end = 10.5;
    for (const wchar_t* mode : {L"keyframe", L"exact", L"smart"}) {
        for (bool merge : {false, true}) {
            EditSettings s = base;
            s.cutMode = mode;
            s.merge = merge;
            std::string name = U(mode) + (merge ? " merged" : " separate");
            ExportCase(name.c_str(), m, kfi, s, std::wstring(mode) == L"exact" ? segsExact : segs);
        }
    }
    {
        EditSettings s = base;
        s.discordReady = true;
        s.discordSizeMB = 1;
        std::vector<Segment> one(1);
        one[0].start = 0.5, one[0].end = 10.5;
        ExportCase("discord 1MB", m, kfi, s, one);
        s.merge = true;
        ExportCase("discord 1MB merged", m, kfi, s, segs);
    }
    try {
        RecorderClip(base);
        TwoTracks(base);
    } catch (const std::exception& e) {
        PrintError("several sound tracks", e);
    }
    printf("\ntemp files left after exports: %d\n", CountTempFiles());

    // ---- speed changes: the audio is sped up with the video (atempo), in every cut mode and in a re-encode ----
    try {
        std::wstring sync = std::wstring(kOut) + L"\\sync.mp4";
        ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-y", L"-v", L"error", L"-f", L"lavfi", L"-i",
                               L"testsrc2=s=320x240:r=30:d=12", L"-f", L"lavfi", L"-i",
                               L"aevalsrc='0.5*sin(2*PI*880*t)*lt(mod(t,1),0.1)':s=48000:d=12", L"-vf",
                               L"drawbox=c=white:t=fill:enable='lt(mod(t,1),0.1)'", L"-c:v", L"libx264", L"-g", L"60",
                               L"-keyint_min", L"60", L"-sc_threshold", L"0", L"-pix_fmt", L"yuv420p", L"-c:a", L"aac",
                               L"-shortest", sync}, nullptr).Check();
        MediaInfo sm = Probe(sync, nullptr);
        KeyframeIndex sk = Keyframes(sm, sm.Video()->index, nullptr);
        std::vector<Segment> ssegs(2);
        ssegs[0].start = 1.3, ssegs[0].end = 4.7;  // keyframes every 2 s: both contain one, for the normal cut
        ssegs[1].start = 6.2, ssegs[1].end = 10.5;
        for (double speed : {2.0, 0.5}) {
            for (const wchar_t* mode : {L"keyframe", L"exact", L"smart"}) {
                EditSettings s = base;
                s.cutMode = mode;
                s.nameTemplate = std::wstring(L"{name}-") + mode + (speed > 1 ? L"-x2-{n}" : L"-half-{n}");
                std::string name = "speed " + U(mode);
                ExportCase(name.c_str(), sm, sk, s, ssegs, speed);
            }
        }
        EditSettings s = base;
        s.merge = true;
        s.mergeTemplate = L"{name}-merged-x2";
        ExportCase("speed merged", sm, sk, s, ssegs, 2);
        s.merge = false;
        s.discordReady = true;
        s.discordSizeMB = 1;
        s.nameTemplate = L"{name}-discord-x1.5-{n}";
        ExportCase("speed discord", sm, sk, s, {Segment{0.5, 11.5}}, 1.5);
        // HEVC: Discord-ready re-encodes it to H.264 (the audio goes through the encoder's atempo then).
        std::wstring hevc = std::wstring(kOut) + L"\\sync-hevc.mp4";
        ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-y", L"-v", L"error", L"-i", sync, L"-c:v", L"libx265",
                               L"-x265-params", L"log-level=error", L"-c:a", L"copy", hevc}, nullptr).Check();
        MediaInfo hm = Probe(hevc, nullptr);
        KeyframeIndex hk = Keyframes(hm, hm.Video()->index, nullptr);
        s.nameTemplate = L"{name}-discord-x1.5-{n}";
        ExportCase("speed discord re-encode", hm, hk, s, {ssegs[0]}, 1.5);
        s.discordReady = false;
        s.format = L"mkv";
        s.nameTemplate = L"{name}-mkv-x3-{n}";
        ExportCase("speed mkv x3", sm, sk, s, {ssegs[1]}, 3);
        s.format = L"mov";
        s.nameTemplate = L"{name}-x0.25-{n}";
        ExportCase("speed mov x0.25", sm, sk, s, {ssegs[0]}, 0.25);

        // ---- output formats: animations, WebM from H.264 (AV1 on the GPU, VP9 for Discord), sound-only files ----
        EditSettings f = base;
        f.cutMode = L"keyframe";
        for (const wchar_t* fmt : {L"gif", L"webp", L"apng", L"webm", L"mp3", L"m4a", L"flac", L"wav", L"ogg",
                                   L"opus", L"mka", L"ts", L"avi"}) {
            f.format = fmt;
            f.nameTemplate = std::wstring(L"{name}-fmt-") + fmt + L"-{n}";
            std::string name = "format " + U(fmt);
            ExportCase(name.c_str(), sm, sk, f, {ssegs[0]});
        }
        f.format = L"gif";
        f.merge = true;
        f.mergeTemplate = L"{name}-fmt-gif-merged";
        ExportCase("format gif merged x2", sm, sk, f, ssegs, 2);
        f.merge = false;
        f.format = L"webm";
        f.discordReady = true;
        f.nameTemplate = L"{name}-fmt-webm-discord-{n}";
        ExportCase("format webm discord", sm, sk, f, {ssegs[0]});
        // Discord-ready with a 1 MB limit: an 11 s GIF at full size and 30 fps is several MB, so it is made smaller.
        f.format = L"gif";
        f.animWidth = 0;
        f.animFps = 30;
        f.discordSizeMB = 1;
        f.nameTemplate = L"{name}-fmt-gif-fit-{n}";
        ExportCase("format gif fitted to 1 MB", sm, sk, f, {Segment{0.5, 11.5}});
    } catch (const std::exception& e) {
        PrintError("speed", e);
    }

    // ---- tools on the small file ----
    try {
        t0 = Now();
        auto outs = tools::ExtractTracks(m, m.streams, kOut, {}, nullptr);
        printf("\nExtractTracks: %zu file(s) in %.0f ms\n", outs.size(), (Now() - t0) * 1000);
        for (auto& o : outs) Describe(o, m.duration);
    } catch (const std::exception& e) {
        PrintError("ExtractTracks", e);
    }
    try {
        t0 = Now();
        auto found = tools::DetectBlack(m, 0.1, 0.10, {}, nullptr);
        printf("DetectBlack: %zu range(s) in %.0f ms:", found.size(), (Now() - t0) * 1000);
        for (auto& r : found) printf(" [%.3f-%.3f]", r.first, r.second);
        printf("\n");
    } catch (const std::exception& e) {
        PrintError("DetectBlack", e);
    }
    try {
        t0 = Now();
        auto snap = tools::Snapshot(m, 3.25, kOut, L"jpg", nullptr);
        printf("Snapshot: %s (%lld bytes) in %.0f ms\n", U(util::FileName(snap)).c_str(), Size(snap), (Now() - t0) * 1000);
    } catch (const std::exception& e) {
        PrintError("Snapshot", e);
    }

    // ---- lossless join of a fragmented MP4 (concat "option use_mfra_for pts" + duration) ----
    try {
        std::wstring frag = std::wstring(kOut) + L"\\frag.mp4";
        ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-y", L"-v", L"error", L"-i", kSmall, L"-c", L"copy", L"-movflags",
                               L"+frag_keyframe+empty_moov", frag}, nullptr).Check();
        auto fast = FastInputOptions(frag);
        std::wstring fo;
        for (auto& x : fast) fo += x + L" ";
        printf("\nfragmented copy: fast input options = [%s]\n", U(fo).c_str());
        std::vector<std::wstring> files = {frag, frag};
        t0 = Now();
        std::wstring why = tools::ConcatMismatch(files, {}, nullptr);
        printf("ConcatMismatch: \"%s\" (%.0f ms)\n", U(why).c_str(), (Now() - t0) * 1000);
        std::wstring joined = std::wstring(kOut) + L"\\joined.mp4";
        t0 = Now();
        tools::ConcatFiles(files, joined, false, 0, {}, nullptr);
        printf("ConcatFiles lossless: %.0f ms\n", (Now() - t0) * 1000);
        Describe(joined, 2 * m.duration);
        std::wstring joined2 = std::wstring(kOut) + L"\\joined-reencode.mp4";
        t0 = Now();
        tools::ConcatFiles({kSmall, frag}, joined2, true, 2, {}, nullptr);
        printf("ConcatFiles re-encode (2 MB limit): %.0f ms\n", (Now() - t0) * 1000);
        Describe(joined2, 2 * m.duration);
    } catch (const std::exception& e) {
        PrintError("concat", e);
    }

    // ---- big fragmented OBS recording on a hard disk ----
    try {
        t0 = Now();
        MediaInfo big = Probe(kBig, nullptr);
        double t1 = Now();
        printf("\nbig: %.3f s, fragmentedMfra=%d, probe %.0f ms\n", big.duration, big.fragmentedMfra, (t1 - t0) * 1000);
        KeyframeIndex bk = Keyframes(big, big.Video()->index, nullptr);
        printf("big: %zu keyframes in %.0f ms\n", bk.pts.size(), (Now() - t1) * 1000);
        EditSettings s = base;
        s.cutMode = L"keyframe";
        std::vector<Segment> one(1);
        one[0].start = 1200, one[0].end = 1210;
        ExportCase("big keyframe 1200-1210", big, bk, s, one);
        s.cutMode = L"smart";
        ExportCase("big smart 1200.5-1210", big, bk, s, {Segment{1200.5, 1210}});
        s.format = L"gif";  // real gameplay, 1440p60: 480 px / 15 fps comes out well over 10 MB, so it shrinks
        s.discordReady = true;
        s.discordSizeMB = 10;
        ExportCase("big gif fitted to 10 MB", big, bk, s, {Segment{1200, 1210}});
    } catch (const std::exception& e) {
        PrintError("big", e);
    }

    printf("\ntemp files left: %d\n", CountTempFiles());
    if (!_wgetenv(L"EXPORT_TEST_KEEP")) {
        CleanOutDir();
        RemoveDirectoryW(kOut);
    }
    printf("%s (%d failure(s))\n", failures ? "DONE WITH FAILURES" : "DONE", failures);
    return failures ? 1 : 0;
}
