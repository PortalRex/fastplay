// Console harness for src/edit/exporter.cpp: exports segments from a small H.264 MP4 in every cut mode (separate
// and merged), one Discord size-limited re-encode, a keyframe cut from a big fragmented OBS recording, track
// extraction, black detection, lossless joins (incl. a fragmented MP4 through the concat "option" directive) and speed
// changes on a generated clip with audio (white flash + beep every second, for checking sync by ear or script).
// Every output goes under bench\edit-tests\export and is deleted at the end, unless EXPORT_TEST_KEEP is set.
#include "../../src/edit/exporter.h"
#include "../../src/edit/ffrun.h"
#include "../../src/edit/media.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>

using namespace edit;

static const wchar_t* kSmall = L"H:\\Claude\\p2cm-trailer.mp4";
static const wchar_t* kBig = L"D:\\Recordings\\Streams\\GTA\\2026-11-19 16-07-46.mp4";
static std::wstring kOut = L"H:\\Claude\\fastplay\\bench\\edit-tests\\export";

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

// How loud an audio track of a file is on average, in dB.
static double Loudness(const std::wstring& path, int track = 0) {
    auto r = ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-i", path, L"-map", L"0:a:" + std::to_wstring(track), L"-af",
                                    L"volumedetect", L"-f", L"null", L"-"}, nullptr);
    size_t at = r.err.find("mean_volume:");
    return at == std::string::npos ? 0 : atof(r.err.c_str() + at + 12);
}

// The highest peak of a file's first audio track, in dB: above 0 it is distorted when it is played.
static double Peak(const std::wstring& path) {
    auto r = ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-i", path, L"-map", L"0:a:0", L"-af",
                                    L"astats=measure_perchannel=none:measure_overall=Peak_level", L"-f", L"null", L"-"}, nullptr);
    size_t at = r.err.find("Peak level dB:");
    return at == std::string::npos ? -99 : atof(r.err.c_str() + at + 14);
}

// When a tone of 0.1 is heard for the first time in a file's first audio track, in seconds; -1 if it isn't in there. It counts
// from half its strength on, because encoding lets a trace of it be heard up to 0.04 s too early. Some players don't look at
// the times in the file and play one packet after the other: 'inARow'.
static double Begins(const std::wstring& path, int hertz, bool inARow = false) {
    const std::wstring filter = (inARow ? L"asetpts=N/SR/TB," : L"") + (L"bandpass=f=" + std::to_wstring(hertz)) +
                                L":width_type=h:w=60,silencedetect=n=0.05:d=0.1";
    auto r = ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-i", path, L"-map", L"0:a:0", L"-af", filter,
                                    L"-f", L"null", L"-"}, nullptr);
    const size_t start = r.err.find("silence_start:"), end = r.err.find("silence_end:");
    if (start == std::string::npos || atof(r.err.c_str() + start + 14) > 0.1) return 0;
    const double at = end == std::string::npos ? -1 : atof(r.err.c_str() + end + 12);
    return at >= Probe(path, nullptr).MediaDuration() - 0.1 ? -1 : at;  // it ends with the file: silence all the way
}

struct ToneTrack {
    const wchar_t* name;
    const wchar_t* sound;
    double seconds;
    double from = 0;
    int channels = 1;
};

struct Clip {
    MediaInfo media;
    KeyframeIndex keyframes;
    explicit Clip(const std::wstring& path) : media(Probe(path, nullptr)), keyframes(Keyframes(media, media.Video()->index, nullptr)) {}
};

// 6 s of picture, with a keyframe every second, and these sound tracks.
static Clip MakeClip(const wchar_t* name, const std::vector<ToneTrack>& tracks, const wchar_t* encoder = L"libx264") {
    const std::wstring path = kOut + L"\\" + name + L".mp4";
    std::vector<std::wstring> args = {L"-hide_banner", L"-nostdin", L"-y", L"-v", L"error", L"-f", L"lavfi", L"-i",
                                      L"testsrc2=s=320x240:r=30:d=6"};
    for (auto& t : tracks)
        args.insert(args.end(), {L"-itsoffset", Num(t.from), L"-f", L"lavfi", L"-i",
                                 std::wstring(L"aevalsrc='") + t.sound + (t.channels > 1 ? std::wstring(L"|") + t.sound : L"") +
                                     L"':s=48000:d=" + Num(t.seconds)});
    for (size_t i = 0; i <= tracks.size(); i++) args.insert(args.end(), {L"-map", std::to_wstring(i)});
    for (size_t i = 0; i < tracks.size(); i++)
        args.insert(args.end(), {L"-metadata:s:a:" + std::to_wstring(i), std::wstring(L"handler_name=") + tracks[i].name});
    args.insert(args.end(), {L"-c:v", encoder, L"-g", L"30", L"-pix_fmt", L"yuv420p", L"-c:a", L"aac", path});
    ff::Run(ff::Ffmpeg(), args, nullptr).Check();
    return Clip(path);
}

static void Check(const char* what, double found, double expected, double tolerance) {
    const bool ok = std::abs(found - expected) <= tolerance;
    if (!ok) failures++;
    printf("  %s: %s %.2f (expected %.2f)\n", ok ? "OK" : "FAILED", what, found, expected);
}

// An export of one file that has to hold a single sound track, this loud and this long.
static void CheckSound(const std::vector<std::wstring>& outs, double loudness, double seconds, double tolerance = 0.1) {
    if (outs.size() != 1) return Check("files", (double)outs.size(), 1, 0);
    const MediaInfo o = Probe(outs[0], nullptr);
    Check("sound tracks", (double)std::count_if(o.streams.begin(), o.streams.end(), [](auto& s) { return s.type == "audio"; }), 1, 0);
    Check("dB", Loudness(outs[0]), loudness, 0.4);
    Check("seconds of sound", o.Audio() ? o.Audio()->duration : 0, seconds, tolerance);
}

// An export of one file that keeps the sound tracks apart: their names, and how loud each of them has to be.
static void CheckTracks(const std::vector<std::wstring>& outs, const std::vector<std::pair<const wchar_t*, double>>& expected) {
    if (outs.size() != 1) return Check("files", (double)outs.size(), 1, 0);
    std::vector<std::wstring> names;
    for (auto& st : Probe(outs[0], nullptr).streams)
        if (st.type == "audio") names.push_back(st.title);
    Check("sound tracks", (double)names.size(), (double)expected.size(), 0);
    for (size_t i = 0; i < names.size() && i < expected.size(); i++) {
        if (names[i] != expected[i].first) Check(("name \"" + U(names[i]) + "\"").c_str(), 0, 1, 0);
        Check((U(names[i]) + ", dB").c_str(), Loudness(outs[0], (int)i), expected[i].second, 0.4);
    }
}

// The sound of a track as it is stored: the same for a copy.
static std::string Stored(const std::wstring& path, int track) {
    return ff::Run(ff::Ffmpeg(), {L"-hide_banner", L"-nostdin", L"-v", L"error", L"-i", path, L"-map", L"0:a:" + std::to_wstring(track),
                                  L"-c", L"copy", L"-f", L"md5", L"-"}, nullptr).out;
}

static int Pictures(const std::wstring& path) {
    auto r = ff::Run(ff::Ffprobe(), {L"-v", L"error", L"-select_streams", L"v:0", L"-count_packets", L"-show_entries",
                                     L"stream=nb_read_packets", L"-of", L"csv=p=0", path}, nullptr);
    return atoi(r.out.c_str());
}

static int CountFiles(const wchar_t* pattern) {
    int n = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((kOut + L"\\" + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do n += !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY); while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

static int CountTempFiles() { return CountFiles(L".fastcut-*"); }

// What a cancelled export has written so far is broken or unfinished, so nothing of it may stay. This one is cancelled as soon
// as there is a file with its final name in the given step.
static void CancelIn(const wchar_t* step, const MediaInfo& m, const KeyframeIndex& kfi, const EditSettings& s,
                     const std::vector<Segment>& segs) {
    printf("\n[cancelled in step \"%s\"]\n", U(step).c_str());
    auto outputs = [] { return CountFiles(L"*") - CountTempFiles(); };
    const int before = outputs();
    std::atomic<bool> isInStep{false}, hasEnded{false};
    Cancel ct;
    std::thread user([&] {
        while (!hasEnded && !(isInStep && outputs() > before)) Sleep(1);
        ct.flag = true;
    });
    bool cancelled = false;
    try {
        Exporter(m, s, AllStreams(m), -1, 1, kfi, [&](double, const std::wstring& doing) {
            if (doing.find(step) != std::wstring::npos) isInStep = true;
        }).Run(segs, &ct);
    } catch (const Cancelled&) {
        cancelled = true;
    } catch (const std::exception& e) {
        PrintError("cancel", e);
    }
    hasEnded = true;
    user.join();
    Check("cancelled in time", cancelled, 1, 0);
    Check("files that stay", outputs() - before, 0, 0);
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

    // A mix that no longer fits is made anew: without a program, and with one that is 10 dB louder. Tones of 0.1 are -23 dB
    // each, this one -13 dB. The tracks that stay as they were are copied.
    const Clip asRecorded = clip;
    const std::vector<Segment> whole = {Segment{0, 6}}, parts = {Segment{0, 2}, Segment{3, 5}};
    s.format = L"same";
    clip.media.streams[4].keep = false;
    CheckSound(ExportCase("without one program", clip.media, clip.keyframes, discord, whole), -20, 6);
    CheckTracks(ExportCase("without one program, tracks kept apart", clip.media, clip.keyframes, s, whole),
                {{L"Everything", -20}, {L"Microphone", -23}, {L"All programs", -23}, {L"portal2", -23}});
    clip.media.streams[4].keep = true;
    clip.media.streams[4].volume = 2;
    CheckSound(ExportCase("one program louder", clip.media, clip.keyframes, discord, whole), -12.2, 6);
    for (bool merge : {false, true}) {
        s.merge = discord.merge = merge;
        auto outs = ExportCase("one program louder, tracks kept apart", clip.media, clip.keyframes, s, merge ? parts : whole);
        CheckTracks(outs, {{L"Everything", -12.2}, {L"Microphone", -23}, {L"All programs", -12.6}, {L"Discord", -13}, {L"portal2", -23}});
        auto plain = ExportCase("... as it was recorded", asRecorded.media, clip.keyframes, s, merge ? parts : whole);
        if (outs.size() == 1 && plain.size() == 1) {
            Check("copied track", Stored(outs[0], 4) == Stored(plain[0], 4), 1, 0);
            Check("mixed track", Stored(outs[0], 0) == Stored(plain[0], 0), 0, 0);
            Check("pictures", Pictures(outs[0]), Pictures(plain[0]), 0);
        }
    }
    CheckSound(ExportCase("one program louder, merged", clip.media, clip.keyframes, discord, parts), -12.2, 4, 0.15);
    s.merge = false;
    s.format = L"mp3";
    CheckSound(ExportCase("one program louder, into mp3", clip.media, clip.keyframes, s, whole), -12.2, 6);
    s.format = L"mkv";
    clip.media.streams[4].volume = 0;
    CheckTracks(ExportCase("one program silent, as mkv", clip.media, clip.keyframes, s, whole),
                {{L"Everything", -20}, {L"Microphone", -23}, {L"All programs", -23}, {L"Discord", -91}, {L"portal2", -23}});

    // Two tones that would reach 6 dB together: the limiter holds them down.
    Clip loud = MakeClip(L"loud", {{L"Everything", L"0.64*sin(600*PI*t)", 6}, {L"Discord", L"0.32*sin(600*PI*t)", 6},
                                   {L"portal2", L"0.32*sin(600*PI*t)", 6}});
    for (int i : {2, 3}) loud.media.streams[i].volume = 2;
    for (bool merge : {false, true}) {
        discord.merge = merge;
        auto outs = ExportCase("louder than a file can hold", loud.media, loud.keyframes, discord, merge ? parts : whole);
        if (outs.size() == 1) Check("peak", Peak(outs[0]), 0, 0.5);
        else Check("files", (double)outs.size(), 1, 0);
    }

    // A track that the cut doesn't have leaves the names of the others right.
    Clip late = MakeClip(L"late game", {{L"Everything", L"0.1*sin(600*PI*t)+gt(t,4)*0.1*sin(1400*PI*t)+0.1*sin(3000*PI*t)", 6},
                                        {L"All programs", L"0.1*sin(600*PI*t)+gt(t,4)*0.1*sin(1400*PI*t)+0.1*sin(3000*PI*t)", 6},
                                        {L"Browser", L"0.1*sin(600*PI*t)", 6},
                                        {L"portal2", L"0.1*sin(1400*PI*t)", 2, 4},
                                        {L"Discord", L"0.1*sin(3000*PI*t)", 6}});
    late.media.streams[5].volume = 2;
    s.format = L"same";
    CheckTracks(ExportCase("a program that the part lacks", late.media, late.keyframes, s, {Segment{0, 3}}),
                {{L"Everything", -12.6}, {L"All programs", -12.6}, {L"Browser", -23}, {L"Discord", -13}});
}

// The only sound track of any other video can be louder or quieter too.
static void OneTrack(const EditSettings& base) {
    Clip clip = MakeClip(L"one", {{L"", L"0.1*sin(600*PI*t)", 6}});
    clip.media.streams[1].volume = 0.5;
    EditSettings s = base;
    CheckSound(ExportCase("the only track, quieter", clip.media, clip.keyframes, s, {Segment{0, 6}}), -33, 6);
    s.cutMode = L"smart";
    CheckSound(ExportCase("the only track, smart cut", clip.media, clip.keyframes, s, {Segment{0.5, 3.5}}), -33, 3);
    s.discordReady = s.mixAudio = true;
    s.discordSizeMB = 1;
    CheckSound(ExportCase("the only track, for Discord", clip.media, clip.keyframes, s, {Segment{0, 6}}), -33, 6);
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

    // The picture goes on for a moment after the sound, as it does at the end of many recordings.
    Clip shorter = MakeClip(L"shorter", {{L"", L"0.1*sin(600*PI*t)", 5.7}, {L"", L"0.1*sin(1400*PI*t)", 5.7}});
    EditSettings exact = base;
    exact.cutMode = L"exact";
    auto plain = ExportCase("up to the end, without mixing", shorter.media, shorter.keyframes, exact, {Segment{2.5, 6}});
    exact.discordReady = exact.mixAudio = true;
    auto mixed = ExportCase("up to the end", shorter.media, shorter.keyframes, exact, {Segment{2.5, 6}});
    if (plain.size() == 1 && mixed.size() == 1) Check("pictures", Pictures(mixed[0]), Pictures(plain[0]), 0);
    else Check("files", (double)(plain.size() + mixed.size()), 2, 0);
}

// Tracks that are not there all the time are heard when they were recorded. 300 Hz is the first track, 700 Hz the second.
static void TracksInTime(const EditSettings& base) {
    const wchar_t *first = L"0.1*sin(600*PI*t)", *second = L"0.1*sin(1400*PI*t)";
    Clip late = MakeClip(L"late", {{L"", first, 6}, {L"", second, 4, 2}});
    Clip early = MakeClip(L"early", {{L"", first, 2}, {L"", second, 6}});
    Clip silent = MakeClip(L"silent", {{L"", first, 2}, {L"", second, 2}});
    EditSettings mp3 = base, merged = base;
    mp3.format = L"mp3";
    merged.merge = merged.discordReady = merged.mixAudio = true;

    auto outs = ExportCase("a track that begins late, into mp3", late.media, late.keyframes, mp3, {Segment{1, 5}});
    CheckSound(outs, -21.2, 4);  // both tones for three quarters of it
    if (outs.size() == 1) Check("second track at", Begins(outs[0], 700), 1, 0.15);

    // The first piece lacks the first track, and joining takes the tracks of the first piece.
    outs = ExportCase("a track that the first piece lacks", early.media, early.keyframes, merged, {Segment{3, 5}, Segment{0, 2}});
    CheckSound(outs, -21.2, 4, 0.15);  // both tones for half of it
    if (outs.size() == 1) Check("first track at", Begins(outs[0], 300), 2, 0.15);

    // However many pieces there are, the sound doesn't fall behind the picture.
    std::vector<Segment> many;
    for (int i = 0; i < 4; i++) many.insert(many.end(), {Segment{3, 4}, Segment{4, 5}});
    many.push_back(Segment{0, 1});
    outs = ExportCase("nine pieces, the first track only in the last one", early.media, early.keyframes, merged, many);
    CheckSound(outs, -22.7, 9.6);  // both tones for a ninth of it; cuts at keyframes are a little longer than asked for
    if (outs.size() == 1) Check("first track in a row at", Begins(outs[0], 300, true), Begins(outs[0], 300), 0.03);

    // Nor when the pieces have to be encoded, like HEVC for Discord. The lower tone begins in the last one.
    Clip hevc = MakeClip(L"hevc", {{L"", L"0.1*sin(1400*PI*t)+gt(t,5)*0.1*sin(600*PI*t)", 6}}, L"libx265");
    many.assign(8, Segment{1.5, 2.5});
    many.push_back(Segment{5, 6});
    outs = ExportCase("nine encoded pieces", hevc.media, hevc.keyframes, merged, many);
    CheckSound(outs, -22.7, 9, 0.05);
    if (outs.size() == 1) {
        Check("lower tone at", Begins(outs[0], 300), 8, 0.05);
        Check("lower tone in a row at", Begins(outs[0], 300, true), 8, 0.05);
    }

    // Nor does it get ahead when the tracks are added up after joining. The sound of these pieces ends a bit before their
    // picture, 0.08 s in all. The lower tone is where it is in an export that keeps the tracks apart.
    const std::vector<Segment> uneven = {Segment{0.4, 1.77}, Segment{2.1, 3.3}, Segment{5, 6}};
    Clip both = MakeClip(L"both", {{L"", L"0.1*sin(1400*PI*t)+gt(t,5)*0.1*sin(600*PI*t)", 6}, {L"", L"0.1*sin(2600*PI*t)", 6}});
    EditSettings apart = merged;
    apart.mixAudio = false;
    outs = ExportCase("uneven pieces, mixed", both.media, both.keyframes, merged, uneven);
    const auto unmixed = ExportCase("uneven pieces, kept apart", both.media, both.keyframes, apart, uneven);
    if (outs.size() == 1 && unmixed.size() == 1) Check("lower tone at", Begins(outs[0], 300), Begins(unmixed[0], 300), 0.02);
    CancelIn(L"Mixing", both.media, both.keyframes, merged, many);

    // The only track begins after the first piece.
    Clip lone = MakeClip(L"lone", {{L"", first, 2, 4}});
    outs = ExportCase("a single track that the first piece lacks", lone.media, lone.keyframes, merged, {Segment{0, 2}, Segment{4, 6}});
    CheckSound(outs, -26, 4, 0.15);  // the tone for half of it
    if (outs.size() == 1) Check("track at", Begins(outs[0], 300), 2, 0.15);

    // A microphone in mono is as loud in the mix as it was on its own.
    Clip mono = MakeClip(L"mono", {{L"", first, 4, 0, 2}, {L"", second, 4}});
    CheckSound(ExportCase("stereo and mono, into mp3", mono.media, mono.keyframes, mp3, {Segment{0, 4}}), -20, 4);

    // A part without any sound doesn't keep the others from being written.
    const std::vector<Segment> parts = {Segment{0.5, 1.5}, Segment{3, 4}, Segment{1, 2}};
    outs = ExportCase("a silent part, into mp3", silent.media, silent.keyframes, mp3, parts);
    Check("files", (double)outs.size(), 3, 0);
    mp3.merge = true;
    outs = ExportCase("a silent part, merged into mp3", silent.media, silent.keyframes, mp3, parts);
    CheckSound(outs, -21.8, 3);  // both tones for two thirds of it
    mp3.merge = false;

    // Two windows export the same clip at the same moment: each gets a file of its own.
    std::vector<std::wstring> written[2];
    std::thread windows[2];
    for (int i = 0; i < 2; i++)
        windows[i] = std::thread([&, i] {
            Cancel ct;
            try {
                written[i] = Exporter(late.media, mp3, AllStreams(late.media), -1, 1, late.keyframes, [](double, const std::wstring&) {})
                                 .Run({Segment{0.0 + i, 5}}, &ct);
            } catch (const std::exception& e) {
                PrintError("two windows", e);
            }
        });
    for (auto& window : windows) window.join();
    printf("\n[two windows at the same moment]\n");
    for (int i = 0; i < 2; i++)
        if (written[i].size() == 1) Check("seconds of sound", Probe(written[i][0], nullptr).MediaDuration(), 5.0 - i, 0.1);
        else Check("files", (double)written[i].size(), 1, 0);
}

// Merged pieces that were made in different ways still play at the same speed, and the file says how long it is.
static void MergedPieces(const EditSettings& base) {
    Clip clip = MakeClip(L"pieces", {{L"", L"0.1*sin(600*PI*t)", 6}});
    EditSettings s = base;
    s.merge = true;
    s.cutMode = L"smart";
    const std::vector<Segment> parts = {Segment{0, 2}, Segment{2.5, 4.5}};
    auto outs = ExportCase("smart cut, first piece from a keyframe", clip.media, clip.keyframes, s, parts);
    s.merge = false;
    auto pieces = ExportCase("... each on its own", clip.media, clip.keyframes, s, parts);
    if (outs.size() == 1 && pieces.size() == 2) {
        const MediaInfo o = Probe(outs[0], nullptr);
        const int pictures = Pictures(pieces[0]) + Pictures(pieces[1]);
        Check("pictures", Pictures(outs[0]), pictures, 0);
        Check("seconds of picture", o.Video() ? o.Video()->duration : 0, pictures / 30.0, 0.05);
    } else Check("files", (double)(outs.size() + pieces.size()), 3, 0);
    s.merge = true;
    s.cutMode = L"keyframe";
    s.format = L"flac";
    outs = ExportCase("one track merged into flac", clip.media, clip.keyframes, s, parts);
    CheckSound(outs, -23, 4);
}

static void CleanOutDir() {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((kOut + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((kOut + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Every cut mode, separate and merged, and exports that have to fit into a size.
static void CutModes(const EditSettings& base, const MediaInfo& m, const KeyframeIndex& kfi) {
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
}

// Speed changes: the audio is sped up with the video (atempo), in every cut mode and in a re-encode. Then all formats.
static void SpeedsAndFormats(const EditSettings& base) {
    try {
        std::wstring sync = kOut + L"\\sync.mp4";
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
        std::wstring hevc = kOut + L"\\sync-hevc.mp4";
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
}

// The tools for whole files: extracting tracks, finding black, snapshots, and joining (also of a fragmented MP4, which
// needs the concat "option use_mfra_for pts" and a duration).
static void ToolsForFiles(const MediaInfo& m) {
    double t0;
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
        std::wstring frag = kOut + L"\\frag.mp4";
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
        std::wstring joined = kOut + L"\\joined.mp4";
        t0 = Now();
        tools::ConcatFiles(files, joined, false, 0, {}, nullptr);
        printf("ConcatFiles lossless: %.0f ms\n", (Now() - t0) * 1000);
        Describe(joined, 2 * m.duration);
        std::wstring joined2 = kOut + L"\\joined-reencode.mp4";
        t0 = Now();
        tools::ConcatFiles({kSmall, frag}, joined2, true, 2, {}, nullptr);
        printf("ConcatFiles re-encode (2 MB limit): %.0f ms\n", (Now() - t0) * 1000);
        Describe(joined2, 2 * m.duration);
    } catch (const std::exception& e) {
        PrintError("concat", e);
    }
}

// A big fragmented OBS recording on a hard disk.
static void BigRecording(const EditSettings& base) {
    try {
        const double t0 = Now();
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
        CancelIn(L"", big, bk, base, {Segment{1200, 1500}});
        s = base;
        s.merge = true;
        CancelIn(L"Merging", big, bk, s, {Segment{1200, 1220}, Segment{1300, 1320}, Segment{1400, 1420}});
        s = base;
        s.format = L"gif";  // real gameplay, 1440p60: 480 px / 15 fps comes out well over 10 MB, so it shrinks
        s.discordReady = true;
        s.discordSizeMB = 10;
        ExportCase("big gif fitted to 10 MB", big, bk, s, {Segment{1200, 1210}});
    } catch (const std::exception& e) {
        PrintError("big", e);
    }
}

static void Encoders() {
    printf("ffmpeg: %s\n", U(ff::Ffmpeg()).c_str());
    double t0 = Now();
    bool nv = Exporter::NvencAvailable();
    printf("NVENC available: %d (%.0f ms first check)\n", nv, (Now() - t0) * 1000);
    t0 = Now();
    Exporter::NvencAvailable();
    printf("NVENC second check: %.3f ms (cached)\n", (Now() - t0) * 1000);
}

// Without an argument all groups run one after the other. With the name of one (modes, volumes, tracks, times, ...)
// only that one, in a folder of its own, so that several can run at the same time.
int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    const std::string only = argc > 1 ? argv[1] : "";
    CreateDirectoryW(L"H:\\Claude\\fastplay\\bench", nullptr);
    CreateDirectoryW(L"H:\\Claude\\fastplay\\bench\\edit-tests", nullptr);
    CreateDirectoryW(kOut.c_str(), nullptr);
    if (!only.empty()) {
        kOut += L"\\" + util::Wide(only);
        CreateDirectoryW(kOut.c_str(), nullptr);
    }
    CleanOutDir();
    Encoders();

    EditSettings base;
    base.outDir = kOut;
    base.discordReady = false;
    const std::pair<const char*, std::function<void()>> groups[] = {
        {"modes", [&] {
            Clip small(kSmall);
            printf("\nsmall: %.3f s, %zu streams, format %s, %zu keyframes:", small.media.duration, small.media.streams.size(),
                   small.media.formatName.c_str(), small.keyframes.pts.size());
            for (size_t i = 0; i < small.keyframes.pts.size() && i < 12; i++) printf(" %.3f", small.keyframes.pts[i]);
            printf("\n");
            CutModes(base, small.media, small.keyframes);
        }},
        {"volumes", [&] { RecorderClip(base); OneTrack(base); }},
        {"tracks", [&] { TwoTracks(base); }},
        {"times", [&] { TracksInTime(base); MergedPieces(base); }},
        {"speeds", [&] { SpeedsAndFormats(base); }},
        {"tools", [&] { ToolsForFiles(Probe(kSmall, nullptr)); }},
        {"big", [&] { BigRecording(base); }},
    };
    bool isKnown = false;
    for (auto& [name, run] : groups) {
        if (!only.empty() && only != name) continue;
        isKnown = true;
        try {
            run();
        } catch (const std::exception& e) {
            PrintError(name, e);
        }
    }
    if (!isKnown) {
        failures++;
        printf("There is no group \"%s\"\n", only.c_str());
    }

    const int left = CountTempFiles();
    printf("\ntemp files left: %d\n", left);
    failures += left;
    if (!_wgetenv(L"EXPORT_TEST_KEEP")) {
        CleanOutDir();
        RemoveDirectoryW(kOut.c_str());
        RemoveDirectoryW(util::DirName(kOut).c_str());  // only if no other group is using it
    }
    printf("%s (%d failure(s))\n", failures ? "DONE WITH FAILURES" : "DONE", failures);
    return failures ? 1 : 0;
}
