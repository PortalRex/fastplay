// Edit mode (FastCut port): shared types. Everything under src/edit is only touched once the user switches to
// Edit mode, so View mode's start-up and memory stay exactly as they were.
#pragma once
#include "../util.h"
#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

class Ini;

namespace edit {

struct Segment {
    double start = 0, end = 0;
    std::wstring name;  // label
    std::wstring tags;  // "key=value, key=value"
    bool enabled = true;
    int color = 0;      // palette index
    double Duration() const { return end - start; }
};

// Keyframe display times (seconds from the file's start, i.e. pts - format start_time, the same timeline mpv's
// time-pos and ffmpeg's "-copyts -start_at_zero" use) plus how far each keyframe's decode timestamp precedes it
// (-1 = unknown).
struct KeyframeIndex {
    std::vector<double> pts, dtsLag;
};

struct StreamInfo {
    int index = 0;
    int id = 0;         // the number that the file itself gives it (0 = none)
    std::string type;   // video, audio, subtitle, data, attachment
    std::string codec;
    std::wstring language, title;
    int width = 0, height = 0;
    double fps = 0;
    std::string pixFmt, profile;
    long long bitRate = 0;
    double startTime = 0, duration = 0;
    int sampleRate = 0, channels = 0;
    int rotation = 0;
    bool isCoverArt = false;
    bool encrypted = false;  // DRM (iTunes FairPlay "drmi"/"drms"...): ffmpeg can neither copy nor decode it
    bool keep = true;    // exported (Tracks tab)
    double volume = 1;   // how loud it is played and exported (Tracks tab): 1 = as it was recorded, see VolumeFilter
    std::wstring Details() const;  // "aac · 48 kHz · stereo"
};

struct Chapter {
    double start = 0, end = 0;
    std::wstring title;
};

// One of the audio tracks that are added up, and how loud.
struct SoundPart {
    int stream = 0;
    double volume = 1;
};

// An audio track of an export: which of the source's it is, and what is added up for it.
struct SoundTrack {
    int stream = 0;
    std::vector<SoundPart> parts;
    bool IsAsRecorded() const { return parts.size() == 1 && parts[0].stream == stream && parts[0].volume == 1; }
};

struct MediaInfo {
    std::wstring path;
    double duration = 0, startTime = 0;
    std::string formatName;
    long long bitRate = 0;
    std::vector<StreamInfo> streams;
    std::vector<Chapter> chapters;
    std::string rawJson;          // ffprobe output (Stream details)
    bool fragmentedMfra = false;  // fragmented MP4 with an mfra index: ffmpeg/ffprobe get "-use_mfra_for pts"

    const StreamInfo* Video() const;  // first non-cover-art video stream
    const StreamInfo* Audio() const;
    double MediaDuration() const;     // longest audio/video stream (container duration can be stretched by subtitles)

    // What the boxes and volumes of the Tracks tab make of the sound. A ready mix (see HoldsTrack) follows them: when
    // something in it is unticked or has another volume, it is mixed anew from what is ticked.
    std::vector<SoundPart> Heard() const;         // all ticked audio tracks together, each sound once
    std::vector<SoundTrack> SoundTracks() const;  // ... kept apart, as in a lossless export
    bool IsMixedAnew(const StreamInfo& mix) const;
    bool IsLeftOut(const StreamInfo& s) const;    // ticked, but in no mix: the second microphone next to the first one

private:
    bool IsMix(const StreamInfo& s) const;
    std::vector<SoundPart> PartsOf(const StreamInfo* mix) const;
};

// Monitor Recorder's clips have an audio track per program and, before those, ready mixes: "Everything", and "All
// programs" (without the microphone). Whether the first of these two tracks holds the second, by their names.
bool HoldsTrack(const std::wstring& mix, const std::wstring& track);

// Whether the second track is left out when both are played or added up, because the first has its sound already. That
// is what a mix holds, and the "Second microphone": the same voice again, for example with the noise around it. No mix
// holds that one. It is heard once "Microphone" is unticked.
bool CoversTrack(const std::wstring& track, const std::wstring& other);

// The ffmpeg filter for a volume, "" for 1. A track at 0.5 sounds half as loud (-10 dB), one at 2 twice as loud (+10 dB).
std::wstring VolumeFilter(double volume);

// Comes after volumes above 1: where the sound would get too loud for a file, it is held back instead of crackling.
inline const wchar_t kLimiter[] = L"alimiter=level=0";

// What a file calls a track. MP4 files have no titles, only a handler name, and that often says nothing
// ("SoundHandler"): then this is empty.
std::wstring TrackTitle(const std::wstring& title, const std::wstring& handler);

// Edit-mode settings, stored in fastplay.ini section [edit] (FastCut's settings.json fields).
struct EditSettings {
    std::wstring outDir;                     // empty = next to the input file
    std::wstring format = L"same";
    bool merge = false;
    std::wstring cutMode = L"keyframe";      // keyframe | exact | smart
    std::wstring nameTemplate = L"{name}-{n}-{label}";
    std::wstring mergeTemplate = L"{name}-cut";
    bool preserveMetadata = true, preserveChapters = true, chaptersFromSegments = true;
    bool avoidNegativeTs = true, fastStart = true, confirmExport = true, verifyOutputs = true;
    bool discordReady = true;
    int discordSizeMB = 0;
    int animWidth = 480;                     // GIF / WebP / APNG: width in px (0 = the video's own)
    int animFps = 15;                        // ... and frames per second
    bool copyToClipboard = true;             // exported files go on the clipboard (Ctrl+V in Discord / Explorer)
    bool clipboardOnly = false;              // ... and only there: written to a temporary folder, not the output folder
    bool mixAudio = false;                   // FastPlay's mix_audio_tracks (not stored in [edit]; set per job)
    bool overwriteSource = false;            // per job, never stored: write one file next to the source (it replaces it)
    bool sameDiskTipAnswered = false;
    std::wstring batchMode = L"same";        // same | saved | trim
    double batchTrimStart = 0, batchTrimEnd = 0;
    std::wstring snapshotFormat = L"jpg";
    bool showThumbs = true, showWave = true, showKeyframes = true;
    bool autoSaveProject = true;
    int sidePanelWidth = 420;
    double seekSmall = 1, seekLarge = 10;
    int frameJump = 10, nudgeFrames = 1;

    void Load(const Ini& ini);
    void Save(Ini& ini) const;
};

// Progress from worker threads: frac in [0,1] (or < 0 = indeterminate) and a message. Must be thread-safe.
using ProgressFn = std::function<void(double frac, const std::wstring& msg)>;

// Cooperative cancellation; ff::Run kills the running tool and throws Cancelled when it is set.
struct Cancel {
    std::atomic<bool> flag{false};
    bool Cancelled() const { return flag.load(); }
};

// Errors carry a user-facing (wide) message.
struct EditError : std::runtime_error {
    std::wstring msg;
    explicit EditError(std::wstring m) : std::runtime_error("edit error"), msg(std::move(m)) {}
};
struct Cancelled : std::exception {};

// Util.cs
std::wstring Fmt(double seconds, bool millis = true);  // "1:02:03.456" / "02:03.456" like FastCut
std::wstring Num(double v);                            // invariant, up to 6 decimals ("0.######")
bool TryParseTime(const std::wstring& text, double* seconds);  // "1:02:03.5", "62.5", "1:02"
std::wstring SafeFileName(const std::wstring& s);
std::wstring UniquePath(const std::wstring& path);     // appends " (2)" etc. when taken
void TryDelete(const std::wstring& path);
std::wstring Ext(const std::wstring& path);            // lower-case extension with the dot, "" if none
std::wstring BaseName(const std::wstring& path);       // file name without extension
const std::vector<uint32_t>& Palette();                // segment colors (Timeline.Palette), COLORREF

}  // namespace edit
