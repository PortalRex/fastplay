// Audio > Fix delay: measures the whole file's audio delay in the background (capture cards that make the sound come
// seconds late, drifting over an hour), remembers it per file, and keeps mpv's audio delay on it during playback.
#include "app.h"
#include "edit/avsync.h"
#include "edit/ffrun.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

struct AvSyncResult {
    std::wstring path;
    uint64_t size = 0, mtime = 0;
    bool ok = false, cancelled = false;
    std::wstring error;
    edit::AvDelayMap map;
};

namespace {

// delays.txt next to history.txt, one line per file: path \t size \t mtime \t delay map. Test copies only use one
// when FASTPLAY_DELAYS names it.
std::wstring StorePath() {
    wchar_t env[MAX_PATH];
    if (GetEnvironmentVariableW(L"FASTPLAY_DELAYS", env, MAX_PATH)) return env;
    return util::TestMode() ? L"" : util::DataDir() + L"\\delays.txt";
}

std::vector<std::wstring> ReadStore() {
    std::vector<std::wstring> lines;
    std::wstring file = StorePath();
    FILE* f = file.empty() ? nullptr : _wfopen(file.c_str(), L"rb");
    if (!f) return lines;
    std::string data;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.append(buf, n);
    fclose(f);
    std::wistringstream in(util::Wide(data));
    std::wstring line;
    while (std::getline(in, line))
        if (!line.empty()) lines.push_back(line);
    return lines;
}

bool ParseLine(const std::wstring& line, std::wstring* path, uint64_t* size, uint64_t* mtime, std::wstring* map) {
    size_t a = line.find(L'\t'), b = a == std::wstring::npos ? a : line.find(L'\t', a + 1),
           c = b == std::wstring::npos ? b : line.find(L'\t', b + 1);
    if (c == std::wstring::npos) return false;
    *path = line.substr(0, a);
    *size = _wcstoui64(line.substr(a + 1, b - a - 1).c_str(), nullptr, 10);
    *mtime = _wcstoui64(line.substr(b + 1, c - b - 1).c_str(), nullptr, 10);
    *map = line.substr(c + 1);
    return true;
}

bool LookupDelay(const std::wstring& path, uint64_t size, uint64_t mtime, edit::AvDelayMap* out) {
    for (const auto& line : ReadStore()) {
        std::wstring p, map;
        uint64_t s, m;
        if (ParseLine(line, &p, &s, &m, &map) && _wcsicmp(p.c_str(), path.c_str()) == 0 && s == size && m == mtime) {
            *out = edit::AvDelayMap::Load(map);
            return !out->points.empty();
        }
    }
    return false;
}

// Replaces the file's line (map null: removes it). Keeps the newest 500 files.
void StoreDelay(const std::wstring& path, uint64_t size, uint64_t mtime, const edit::AvDelayMap* map) {
    std::wstring file = StorePath();
    if (file.empty()) return;
    std::vector<std::wstring> keep;
    for (const auto& line : ReadStore()) {
        std::wstring p, m;
        uint64_t s, t;
        if (ParseLine(line, &p, &s, &t, &m) && _wcsicmp(p.c_str(), path.c_str()) != 0) keep.push_back(line);
    }
    if (map) keep.push_back(path + L"\t" + std::to_wstring(size) + L"\t" + std::to_wstring(mtime) + L"\t" + map->Save());
    if (keep.size() > 500) keep.erase(keep.begin(), keep.end() - 500);
    std::wstring text;
    for (const auto& l : keep) text += l + L"\n";
    std::string utf8 = util::Utf8(text);
    std::wstring tmp = file + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return;
    bool ok = fwrite(utf8.data(), 1, utf8.size(), f) == utf8.size();
    ok = fclose(f) == 0 && ok;
    if (!ok || !MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
}

std::wstring Seconds(double s) {
    wchar_t b[32];
    swprintf(b, 32, L"%.1f s", std::abs(s));
    return b;
}

// "the sound was 11.0 s late" / "11.0 to 14.1 s late" / "0.4 s early".
std::wstring Describe(const edit::AvDelayMap& m) {
    double lo = 1e9, hi = -1e9;
    for (auto& p : m.points) lo = std::min(lo, p.second), hi = std::max(hi, p.second);
    std::wstring how = hi > 0 ? L" late" : L" early";
    if (hi - lo < 0.15) return L"the sound was " + Seconds((lo + hi) / 2) + how;
    wchar_t b[64];
    swprintf(b, 64, L"%.1f to %.1f s", std::abs(lo), std::abs(hi));
    return std::wstring(L"the sound was ") + b + how + L" (it drifts; the fix follows it)";
}

}  // namespace

void App::FixAudioDelay() {
    if (avsyncCancel_) {
        avsyncCancel_->flag = true;
        mpvx::ShowText(mpv_, L"Fix delay: stopping the measurement", 2000);
        return;
    }
    if (avDelay_) {  // on: turn it off for this file
        StoreDelay(path_, fileSize_, fileMtime_, nullptr);
        ResetAvDelay();
        mpvx::SetStr(mpv_, "file-local-options/audio-delay", "0");
        double pos = mpvx::GetDouble(mpv_, "time-pos", -1);
        if (pos >= 0) mpvx::CmdAsync(mpv_, {"seek", std::to_string(pos).c_str(), "absolute+exact"});  // resync now
        mpvx::ShowText(mpv_, L"Fix delay: off", 2000);
        return;
    }
    if (path_.empty() || path_.find(L"://") != std::wstring::npos) {
        mpvx::ShowText(mpv_, L"Fix delay works on files on this computer", 3000);
        return;
    }
    if (mpvx::GetStr(mpv_, "current-tracks/audio/id").empty()) {
        mpvx::ShowText(mpv_, L"Fix delay: this file has no sound", 3000);
        return;
    }
    if (mpvx::GetStr(mpv_, "current-tracks/video/id").empty() || mpvx::GetInt(mpv_, "current-tracks/video/image", 0)) {
        mpvx::ShowText(mpv_, L"Fix delay needs a video to compare the sound with", 3000);
        return;
    }
    if (bar_.dur < 90) {
        mpvx::ShowText(mpv_, L"Fix delay: the file is too short to measure (it needs a minute and a half)", 3000);
        return;
    }
    if (!edit::ff::Available()) {
        MessageBoxW(hwnd_, edit::ff::MissingToolsMessage().c_str(), L"Fix delay", MB_ICONINFORMATION);
        return;
    }
    if (avsyncThread_.joinable()) avsyncThread_.join();
    avsyncCancel_ = std::make_shared<edit::Cancel>();
    avsyncPct_ = 0;
    auto cancel = avsyncCancel_;
    HWND notify = hwnd_;
    std::wstring path = path_;
    uint64_t size = fileSize_, mtime = fileMtime_;
    double duration = bar_.dur;
    int stream = (int)mpvx::GetInt(mpv_, "current-tracks/audio/ff-index", -1);
    util::TimingLog(("fix delay: measuring, audio stream " + std::to_string(stream)).c_str());
    avsyncThread_ = std::thread([=] {
        auto* r = new AvSyncResult;
        r->path = path, r->size = size, r->mtime = mtime;
        try {
            int last = -1;
            edit::AvCurves curves = edit::ReadAvCurves(path, duration, stream, cancel.get(), [&](double f) {
                int pct = (int)(f * 100);
                if (pct != last && PostMessageW(notify, WM_APP_AVSYNC_PROGRESS, (WPARAM)pct, 0)) last = pct;
            });
            r->map = edit::AvDelayFromCurves(curves);
            r->ok = true;
        } catch (const edit::Cancelled&) {
            r->cancelled = true;
        } catch (const edit::EditError& e) {
            r->error = e.msg;
        } catch (const std::exception& e) {
            r->error = util::Wide(e.what());
        }
        if (!PostMessageW(notify, WM_APP_AVSYNC_DONE, 0, (LPARAM)r)) delete r;
    });
    mpvx::ShowText(mpv_, L"Fix delay: measuring the whole file in the background. Keep watching; the Audio menu shows "
                         L"how far it is.", 4000);
}

void App::OnAvSyncDone(AvSyncResult* raw) {
    std::unique_ptr<AvSyncResult> r(raw);
    if (avsyncThread_.joinable()) avsyncThread_.join();
    avsyncCancel_.reset();
    avsyncPct_ = -1;
    std::wstring name = util::FileName(r->path);
    util::TimingLog(("fix delay: " + std::string(r->ok ? "done " : r->cancelled ? "stopped " : "failed ") +
                     util::Utf8(r->ok ? r->map.Save().substr(0, 200) : r->error) + " backed " +
                     std::to_string(r->map.backed) + "/" + std::to_string(r->map.windows))
                        .c_str());
    if (r->cancelled) {
        mpvx::ShowText(mpv_, L"Fix delay: measurement stopped", 2000);
        return;
    }
    if (!r->ok) {
        std::wstring last = r->error;
        size_t nl = last.find_last_of(L'\n');
        if (nl != std::wstring::npos) last = last.substr(nl + 1);
        mpvx::ShowText(mpv_, L"Fix delay failed: " + last, 6000);
        return;
    }
    if (!r->map.found) {
        mpvx::ShowText(mpv_, L"Fix delay: no clear delay found in " + name +
                                 L" (too little of the sound goes with the picture)", 6000);
        return;
    }
    if (r->map.InSync()) {
        mpvx::ShowText(mpv_, L"Fix delay: the sound of " + name + L" is already in sync", 4000);
        return;
    }
    StoreDelay(r->path, r->size, r->mtime, &r->map);
    bool open = _wcsicmp(r->path.c_str(), path_.c_str()) == 0 && r->size == fileSize_ && r->mtime == fileMtime_;
    if (open) {
        avDelay_ = std::make_shared<edit::AvDelayMap>(r->map);
        avDelayUser_ = 0;
        ApplyAvDelay(true);
        SetTimer(hwnd_, kTimerAvDelay, 1000, nullptr);
        mpvx::ShowText(mpv_, L"Fix delay: " + Describe(r->map) + L". Fixed.", 5000);
    } else {
        mpvx::ShowText(mpv_, L"Fix delay: " + Describe(r->map) + L" in " + name + L". It's fixed when you open it.", 5000);
    }
}

void App::ResetAvDelay() {
    avDelay_.reset();
    avDelayUser_ = 0;
    avDelayApplied_ = 0;
    KillTimer(hwnd_, kTimerAvDelay);
}

void App::LoadAvDelay() {
    ResetAvDelay();
    edit::AvDelayMap m;
    if (path_.empty() || path_.find(L"://") != std::wstring::npos || !LookupDelay(path_, fileSize_, fileMtime_, &m))
        return;
    avDelay_ = std::make_shared<edit::AvDelayMap>(m);
    ApplyAvDelay(true);
    SetTimer(hwnd_, kTimerAvDelay, 1000, nullptr);
    util::TimingLog("fix delay: remembered map applied");
}

// Sets mpv's delay for the current position (changes under 30 ms wait, unless exact). A big change (first time,
// after a seek far along a drifting delay) is followed by a seek to where playback is: mpv would otherwise hold the
// picture until the sound caught up.
void App::ApplyAvDelay(bool force, bool exact) {
    if (!avDelay_ || !mpv_ || path_.empty()) return;
    double pos = mpvx::GetDouble(mpv_, "time-pos", -1);
    double want = -avDelay_->At(std::max(0.0, pos)) + avDelayUser_;
    bool big = force || std::abs(want - avDelayApplied_) > 0.3;
    if (!big && !exact && std::abs(want - avDelayApplied_) < 0.03) return;
    if (force) {
        // The sound plays ahead of the picture: the read-ahead must hold that many seconds of the file.
        double most = 0;
        for (auto& p : avDelay_->points) most = std::max(most, std::abs(p.second));
        double bytesPerSec = bar_.dur > 0 && fileSize_ > 0 ? fileSize_ / bar_.dur : 2e6;
        long long bytes = (long long)std::clamp(bytesPerSec * (most + 5) * 1.5 + 32.0 * (1 << 20), 64.0 * (1 << 20),
                                                1024.0 * (1 << 20));
        mpvx::SetStr(mpv_, "file-local-options/demuxer-max-bytes", std::to_string(bytes).c_str());
        mpvx::SetStr(mpv_, "file-local-options/demuxer-readahead-secs", std::to_string((int)most + 5).c_str());
    }
    char b[32];
    snprintf(b, sizeof b, "%.3f", want);
    mpvx::SetStr(mpv_, "file-local-options/audio-delay", b);
    avDelayApplied_ = want;
    if (big && pos >= 0) mpvx::CmdAsync(mpv_, {"seek", std::to_string(pos).c_str(), "absolute+exact"});
}

// Num+ / Num- while the fix is on: a correction on top of it (the fix would otherwise undo them).
bool App::NudgeAvDelay(double step) {
    if (!avDelay_) return false;
    avDelayUser_ += step;
    ApplyAvDelay(false, true);
    wchar_t b[96];
    swprintf(b, 96, L"Audio delay: %+.3f s (fixed %+.3f, yours %+.3f)", avDelayApplied_, avDelayApplied_ - avDelayUser_,
             avDelayUser_);
    mpvx::ShowText(mpv_, b, 1500);
    return true;
}

void App::AddFixDelayItem(HMENU audio, bool hasFile) {
    const ActionInfo* info = FindAction(Act::FixAudioDelay);
    std::wstring t = info->label;
    if (avsyncCancel_) t += L" (measuring " + std::to_wstring(std::max(0, avsyncPct_)) + L"%, click to stop)";
    std::wstring k = keys_.ShortcutText(Act::FixAudioDelay);
    if (!k.empty()) t += L"\t" + k;
    AppendMenuW(audio, MF_STRING | (avDelay_ ? MF_CHECKED : 0) | (hasFile || avsyncCancel_ ? 0 : MF_GRAYED),
                kCmdAction + (UINT)Act::FixAudioDelay, t.c_str());
}

void App::StopAvSync() {
    if (avsyncCancel_) avsyncCancel_->flag = true;  // kills its ffmpeg
    if (avsyncThread_.joinable()) avsyncThread_.join();
    MSG done;
    while (PeekMessageW(&done, hwnd_, WM_APP_AVSYNC_PROGRESS, WM_APP_AVSYNC_DONE, PM_REMOVE))
        if (done.message == WM_APP_AVSYNC_DONE) delete (AvSyncResult*)done.lParam;
    avsyncCancel_.reset();
}
