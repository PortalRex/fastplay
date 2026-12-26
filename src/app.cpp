// Start-up path, libmpv set-up, file loading and mpv events. Window/input code is in window.cpp.
#include "app.h"
#include "controls.h"
#include "edit/editor.h"
#include "edit/ffrun.h"
#include "mediatypes.h"
#include <algorithm>

App* g_app = nullptr;

namespace {

struct IndexMsg {
    MediaIndex idx;
    bool ok = false;
    bool spinning = false;
};

enum : uint64_t {
    kPropPause = 1, kPropDuration, kPropVolume, kPropMute, kPropSpeed, kPropAbA, kPropAbB,
    kPropChapters, kPropDWidth, kPropDHeight, kPropIdle, kPropEof,
};

void WakeupCallback(void* d) { PostMessageW((HWND)d, WM_APP_MPV, 0, 0); }

}  // namespace

// ------------------------------------------------------------------------------------------------ start-up

int App::Run(HINSTANCE inst, const std::vector<std::wstring>& args) {
    inst_ = inst;
    std::vector<std::wstring> files;
    bool startInTray = false;
    for (const auto& a : args) {
        if (a == L"--tray") startInTray = true;
        else if (a == L"--edit") startInEdit_ = true;
        else if (a == L"--bench-exit") benchExit_ = true;
        else if (a.rfind(L"--start=", 0) == 0) startOverride_ = _wtof(a.c_str() + 8);
        else if (a.rfind(L"--over=", 0) == 0) over_ = (HWND)(INT_PTR)_wtoi64(a.c_str() + 7);
        else if (!a.empty() && a[0] != L'-') files.push_back(a.find(L"://") != std::wstring::npos ? a : util::FullPath(a));
    }
    if (!IsWindow(over_) || IsIconic(over_)) over_ = nullptr;  // closed meanwhile, or nowhere on the screen
    files = mediatypes::ExpandPlaylists(files);  // an M3U / PLS / ASX / MPC-HC playlist plays as its entries
    std::wstring file = files.empty() ? L"" : files[0];

    iniPath_ = util::OwnDir() + L"\\fastplay.ini";
    ini_.Load(iniPath_);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(iniPath_.c_str(), GetFileExInfoStandard, &fa)) iniTime_ = fa.ftLastWriteTime;
    s_.Load(ini_);
    keys_.Load(ini_);
    edit::ff::SetFfmpegPath(s_.ffmpegPath);  // only remembered; nothing is searched until ffmpeg is first needed
    bar_.volume = s_.volume;
    bar_.volumeMax = s_.volumeMax;
    if (startInTray) s_.tray = true;  // started as the warm instance: closing goes back to the tray

    // Single instance: hand the file to the running player and leave. Test runs always get their own instance.
    if (s_.singleInstance && (!util::TestMode() || !util::InstanceSuffix().empty())) {
        std::wstring mutexName = L"Local\\" + std::wstring(util::kProgram) + L".SingleInstance" + util::InstanceSuffix();
        instanceMutex_ = CreateMutexW(nullptr, FALSE, mutexName.c_str());
        bool another = GetLastError() == ERROR_ALREADY_EXISTS;
        std::wstring all;  // several files go over as one newline-separated message (the receiver makes a playlist)
        for (const auto& f : files) all += (all.empty() ? L"" : L"\n") + f;
        if (another && HandOffToRunningInstance(all)) return 0;
    }
    util::TimingLog("start");

    if (!util::TestMode()) resume_.Load(util::OwnDir() + L"\\history.txt");
    hwndReady_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (files.size() > 1) {
        plist_ = files;
        plPos_ = 0;
    }
    if (!file.empty()) {
        pendingStart_ = PrepareOpen(file);  // also starts the header prefetch
        std::lock_guard<std::mutex> l(pendingMu_);
        pendingFile_ = file;
    }
    // Window first (~8 ms), then libmpv loads and initialises on its own thread. Loading the 120 MB DLL in parallel
    // with window creation measured slower for the window (loader-lock contention) and no faster for the first frame.
    const DWORD opened = GetTickCount();
    CreateWindows(startInTray);
    util::TimingLog("window shown");
    if (startInEdit_) ToggleEditMode();
    initThread_ = std::thread(&App::InitThread, this);
    SetEvent(hwndReady_);
    RefreshFileTypes();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // With --over, the second click of a double click that opened the video lands in this window: not a wish to pause.
        if (over_ && msg.message == WM_LBUTTONDOWN && msg.time - opened < GetDoubleClickTime()) continue;
        if (PreTranslateKey(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (instanceMutex_) CloseHandle(instanceMutex_);
    return 0;
}

// Every FastPlay main window except our own (z-order: the most recently used first).
static std::vector<HWND> OtherMainWindows() {
    struct Ctx { std::wstring cls; std::vector<HWND> found; } ctx{util::MainClassName(), {}};
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        auto* c = (Ctx*)l;
        wchar_t name[64];
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() && GetClassNameW(h, name, 64) && c->cls == name) c->found.push_back(h);
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.found;
}

bool App::HandOffToRunningInstance(const std::wstring& file) {
    // The first instance may still be creating its window; give it a moment.
    std::vector<HWND> others;
    for (int i = 0; i < 100 && others.empty(); i++) {
        others = OtherMainWindows();
        if (others.empty()) Sleep(20);
    }
    // A window takes the file only when it's idle (in the tray, or nothing open) unless open_in_same_window is set;
    // when every one is busy, this process becomes a new window.
    for (HWND other : others) {
        DWORD pid = 0;
        GetWindowThreadProcessId(other, &pid);
        AllowSetForegroundWindow(pid);  // we were started by the user, so we may pass the foreground on
        COPYDATASTRUCT cd = {startInEdit_ ? kCopyDataEdit : kCopyDataOpen, (DWORD)((file.size() + 1) * sizeof(wchar_t)),
                             (void*)file.c_str()};
        DWORD_PTR result = 0;
        if (SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 5000, &result) && result) return true;
    }
    return false;
}

bool App::OtherWindowRunning() const { return !OtherMainWindows().empty(); }

void App::SetMpvOptions(mpv_handle* h) {
    std::wstring cache = util::LocalCacheDir() + L"\\shaders";
    CreateDirectoryW(cache.c_str(), nullptr);
    std::string cache8 = util::Utf8(cache);
    std::string vol = std::to_string(s_.volume), volMax = std::to_string(s_.volumeMax);
    std::string hwdec = util::Utf8(s_.hwdec), vo = util::Utf8(s_.vo);
    std::wstring shotDir = s_.screenshotDir;
    if (shotDir.empty()) {
        wchar_t up[MAX_PATH];
        if (GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH)) shotDir = std::wstring(up) + L"\\Pictures\\FastPlay";
    }
    std::string shot8 = util::Utf8(shotDir), fmt8 = util::Utf8(s_.screenshotFormat), name8 = util::Utf8(util::kProgram);
    const char* opts[][2] = {
        // No config files, scripts, OSC, youtube-dl or built-in key bindings: we are the UI.
        {"config", "no"}, {"load-scripts", "no"}, {"osc", "no"}, {"ytdl", "no"}, {"terminal", "no"},
        {"input-default-bindings", "no"}, {"input-builtin-bindings", "no"}, {"input-vo-keyboard", "no"},
        {"input-cursor", "no"}, {"input-media-keys", "no"}, {"cursor-autohide", "no"},
        {"load-stats-overlay", "no"}, {"load-console", "no"}, {"load-auto-profiles", "no"}, {"load-select", "no"},
        {"load-positioning", "no"}, {"load-commands", "no"}, {"load-context-menu", "no"},
        // GPU path: d3d11 gpu-next with zero-copy d3d11va decoding; cached shaders.
        {"vo", vo.c_str()}, {"gpu-api", "d3d11"}, {"gpu-context", "d3d11"}, {"hwdec", hwdec.c_str()},
        {"gpu-shader-cache", "yes"}, {"gpu-shader-cache-dir", cache8.c_str()},
        {"force-window", s_.forceWindow ? "yes" : "no"},
        {"idle", "yes"}, {"keep-open", "yes"},
        // Lighter buffers than mpv's defaults (150 MiB ahead / 50 MiB back).
        {"demuxer-max-bytes", "64MiB"}, {"demuxer-max-back-bytes", "16MiB"},
        // Fragmented MP4 (OBS): take fragment times from the trailing mfra index instead of reading every moof
        // header at open (1254 seeks for a 32 GB / 87 min recording: ~10 s on a cold hard disk). "pts" keeps
        // timestamps identical to the default path for OBS files (checked packet by packet).
        {"demuxer-lavf-o", "use_mfra_for=pts"},
        {"audio-file-auto", "no"}, {"cover-art-auto", "no"}, {"sub-auto", "exact"},
        {"volume", vol.c_str()}, {"volume-max", volMax.c_str()}, {"loop-file", s_.afterPlayback == 2 ? "inf" : "no"}, {"mute", (s_.mute || util::TestMode()) ? "yes" : "no"},
        {"audio-pitch-correction", "yes"}, {"audio-client-name", name8.c_str()},
        {"osd-on-seek", "msg"}, {"osd-duration", "1200"}, {"osd-font-size", "30"}, {"osd-border-size", "2"},
        {"screenshot-directory", shot8.c_str()}, {"screenshot-format", fmt8.c_str()},
        {"screenshot-template", "%F-%wH.%wM.%wS.%wT"},
        {"taskbar-progress", "no"}, {"stop-screensaver", "yes"},
    };
    for (auto& o : opts) g_mpv.mpv_set_option_string(h, o[0], o[1]);
    // Extra options from fastplay.ini (mpv_options=name=value;name=value) and FASTPLAY_MPV_OPTS (experiments).
    std::wstring extra = s_.mpvOptions;
    wchar_t env[2048];
    if (GetEnvironmentVariableW(L"FASTPLAY_MPV_OPTS", env, 2048)) extra += L";" + std::wstring(env);
    size_t pos = 0;
    while (pos < extra.size()) {
        size_t semi = extra.find(L';', pos);
        if (semi == std::wstring::npos) semi = extra.size();
        std::wstring kv = util::Trim(extra.substr(pos, semi - pos));
        size_t eq = kv.find(L'=');
        if (eq != std::wstring::npos)
            g_mpv.mpv_set_option_string(h, util::Utf8(kv.substr(0, eq)).c_str(), util::Utf8(kv.substr(eq + 1)).c_str());
        pos = semi + 1;
    }
}

void App::InitThread() {
    util::TimingLog("init: begin");
    bool ok = g_mpv.Load(util::ExeDir() + L"\\libmpv-2.dll");
    util::TimingLog("init: libmpv loaded");
    mpv_handle* h = ok ? g_mpv.mpv_create() : nullptr;
    if (h) SetMpvOptions(h);
    WaitForSingleObject(hwndReady_, INFINITE);
    if (!h) {
        PostMessageW(hwnd_, WM_APP_MPV_READY, 0, 0);
        return;
    }
    int64_t wid = (int64_t)(intptr_t)video_;
    g_mpv.mpv_set_option(h, "wid", MPV_FORMAT_INT64, &wid);
    g_mpv.mpv_set_wakeup_callback(h, WakeupCallback, hwnd_);
    struct { uint64_t id; const char* name; mpv_format f; } props[] = {
        {kPropPause, "pause", MPV_FORMAT_FLAG}, {kPropDuration, "duration", MPV_FORMAT_DOUBLE},
        {kPropVolume, "volume", MPV_FORMAT_DOUBLE}, {kPropMute, "mute", MPV_FORMAT_FLAG},
        {kPropSpeed, "speed", MPV_FORMAT_DOUBLE}, {kPropAbA, "ab-loop-a", MPV_FORMAT_DOUBLE},
        {kPropAbB, "ab-loop-b", MPV_FORMAT_DOUBLE}, {kPropChapters, "chapter-list", MPV_FORMAT_NODE},
        {kPropDWidth, "dwidth", MPV_FORMAT_INT64}, {kPropDHeight, "dheight", MPV_FORMAT_INT64},
        {kPropIdle, "idle-active", MPV_FORMAT_FLAG}, {kPropEof, "eof-reached", MPV_FORMAT_FLAG},
    };
    for (auto& p : props) g_mpv.mpv_observe_property(h, p.id, p.name, p.f);
    g_mpv.mpv_hook_add(h, 0, "on_preloaded", 0);  // DrainEvents picks the audio tracks before anything is decoded
    if (g_mpv.mpv_initialize(h) < 0) {
        g_mpv.mpv_terminate_destroy(h);
        PostMessageW(hwnd_, WM_APP_MPV_READY, 0, 0);
        return;
    }
    util::TimingLog("init: mpv initialized");
    std::wstring file;
    double start;
    {
        std::lock_guard<std::mutex> l(pendingMu_);
        file.swap(pendingFile_);
        start = pendingStart_;
    }
    if (!file.empty()) {
        IssueLoad(h, file, start);
        if (startInEdit_) mpvx::SetFlag(h, "pause", true);  // Edit mode opens files paused
        util::TimingLog("init: loadfile issued");
    }
    PostMessageW(hwnd_, WM_APP_MPV_READY, 1, (LPARAM)h);
}

void App::OnMpvReady(bool ok) {
    if (initThread_.joinable()) initThread_.join();
    if (!ok) {
        const std::wstring problem = L"Could not load libmpv-2.dll (it must be in " + util::ExeDir() + L").";
        MessageBoxW(hwnd_, problem.c_str(), util::kProgram, MB_ICONERROR);
        return;
    }
    DrainEvents();
    UpdateDurationObserver();  // the header index may have arrived first
    std::wstring file;
    double start;
    {
        std::lock_guard<std::mutex> l(pendingMu_);
        file.swap(pendingFile_);
        start = pendingStart_;
    }
    if (!file.empty()) IssueLoad(mpv_, file, start);  // opened while libmpv was still starting
    if (!file.empty() && EditActive()) mpvx::SetFlag(mpv_, "pause", true);
}

// ------------------------------------------------------------------------------------------------ files

double App::PrepareOpen(const std::wstring& path) {
    SaveResume();
    RetireThumbnails();
    ResetAvDelay();  // the next file gets its own (LoadAvDelay once it's loaded)
    path_ = path;
    if (path.find(L"://") == std::wstring::npos) markers_.Load(path);
    else markers_.Clear();  // streams: markers only live until the next file
    fileSize_ = fileMtime_ = 0;
    ResumeStore::Stat(path, &fileSize_, &fileMtime_);
    loadSerial_++;
    firstFrameLogged_ = false;
    exactSeekAfterOpen_ = switchedAt_ = -1;
    fitPending_ = !over_;
    indexReady_ = false;
    index_ = MediaIndex{};
    UpdateDurationObserver();
    vidW_ = vidH_ = 0;
    bar_ = BarState{bar_.hasFile, true, bar_.mute, bar_.remaining, 0, 0, bar_.speed, -1, -1, bar_.volume, bar_.volumeMax, {}};
    bar_.hasFile = true;
    panX_ = panY_ = zoom_ = 0;

    double start = 0;
    if (startOverride_ >= 0) {
        start = startOverride_;
        startOverride_ = -1;
    } else if (s_.rememberPosition && !util::TestMode()) {
        double p = resume_.Lookup(path, fileSize_, fileMtime_);
        if (p > 0) start = p;
    }
    if (!util::TestMode()) resume_.Put(path, fileSize_, fileMtime_, start);  // shows up in Recent right away
    StartPrefetch(path, start, loadSerial_);
    if (EditActive()) editor_->OnFileOpened(path);
    if (editor_) editor_->MarkersChanged();
    if (hwnd_) {
        UpdateTitle();
        RefreshBar();
    }
    return start;
}

void App::IssueLoad(mpv_handle* h, const std::wstring& path, double start) {
    std::string p = util::Utf8(path), opts;
    // Resume at the keyframe before the saved position: an exact seek would first decode up to a whole GOP
    // (4 s / 250 frames in OBS recordings) before showing anything. hr-seek is back to normal after this file.
    if (start > 0) {
        char b[64];
        snprintf(b, sizeof b, "start=%.3f,hr-seek=no", start);
        opts = b;
    }
    // A Blu-ray playlist (<disc>\BDMV\PLAYLIST\00800.mpls) plays through libbluray as bd://mpls/800 on its disc folder.
    // (index.bdmv and DVD .ifo files libmpv opens by itself.)
    if (mediatypes::ExtOf(path) == L"mpls") {
        std::wstring dir = util::DirName(path), bdmv = util::DirName(dir);
        if (util::Lower(util::FileName(dir)) == L"playlist" && util::Lower(util::FileName(bdmv)) == L"bdmv") {
            std::string disc = util::Utf8(util::DirName(bdmv));
            p = "bd://mpls/" + std::to_string(_wtoi(util::FileName(path).c_str()));
            opts += (opts.empty() ? "" : ",") + std::string("bluray-device=%") + std::to_string(disc.size()) + "%" + disc;
        }
    }
    mpvx::Cmd(h, {"loadfile", p.c_str(), "replace", "-1", opts.c_str()});
    mpvx::SetFlag(h, "pause", false);  // after loadfile: keep-open pauses the old file once more if it is at its end
}

void App::Open(const std::wstring& rawPath) {
    std::wstring path = rawPath.find(L"://") != std::wstring::npos ? rawPath : util::FullPath(rawPath);
    // A file that's in the playlist plays as that entry; anything else replaces the playlist (single files then
    // navigate their folder, like MPC-HC).
    auto it = std::find_if(plist_.begin(), plist_.end(), [&](const std::wstring& p) { return util::Lower(p) == util::Lower(path); });
    if (it != plist_.end()) plPos_ = (int)(it - plist_.begin());
    else {
        plist_.clear();
        plPos_ = -1;
    }
    eofHandled_ = false;
    double start = PrepareOpen(path);
    RefreshPlaylistWindow();
    if (!mpv_) {
        std::lock_guard<std::mutex> l(pendingMu_);
        pendingFile_ = path;
        pendingStart_ = start;
        return;
    }
    if (!audioPlan_.empty()) {  // it names this file's tracks; the next one may have others
        mpvx::SetStr(mpv_, "lavfi-complex", "");
        mpvx::SetStr(mpv_, "aid", "auto");
        audioPlan_.clear();
        audioMixed_ = 0;
    }
    IssueLoad(mpv_, path, start);
    if (EditActive()) mpvx::SetFlag(mpv_, "pause", true);  // Edit mode opens files paused, like FastCut
}

void App::SaveResume() {
    if (path_.empty() || !mpv_ || util::TestMode()) return;
    if (s_.rememberPosition) {
        double pos = mpvx::GetDouble(mpv_, "time-pos", -1), dur = mpvx::GetDouble(mpv_, "duration", 0);
        if (pos >= 0) {
            // Near the start or the end means "watched from the beginning next time".
            if (pos < 5 || (dur > 0 && pos > dur - 10)) pos = 0;
            resume_.Put(path_, fileSize_, fileMtime_, pos);
        }
    }
    resume_.Save();
}

void App::CloseFile() {
    if (editor_) editor_->OnFileClosed();  // in View mode too: what it still holds doesn't fit an overwritten file
    SaveResume();
    RetireThumbnails();
    ResetAvDelay();
    mpvx::Cmd(mpv_, {"stop"});
    path_.clear();
    markers_.Clear();
    if (editor_) editor_->MarkersChanged();
    bar_ = BarState{false, true, bar_.mute, bar_.remaining, 0, 0, bar_.speed, -1, -1, bar_.volume, bar_.volumeMax, {}};
    UpdateTitle();
    RefreshBar();
}

void App::RetireThumbnails() {
    if (!thumbs_) return;
    // Stopping joins the decoder thread and destroys its mpv instance; do that off the UI thread.
    Thumbnailer* t = thumbs_.release();
    retiring_.emplace_back([t] { delete t; });
}

void App::StepFile(int dir) {
    if (path_.empty()) return;
    std::wstring folder = util::DirName(path_);
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            // ".fastcut-…" are an export's temporary pieces (written next to the output, deleted when it ends).
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && mediatypes::IsMedia(fd.cFileName) &&
                wcsncmp(fd.cFileName, L".fastcut-", 9) != 0)
                names.push_back(fd.cFileName);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), -1,
                               b.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    std::wstring cur = util::Lower(util::FileName(path_));
    int idx = -1;
    for (size_t i = 0; i < names.size(); i++)
        if (util::Lower(names[i]) == cur) idx = (int)i;
    int next = idx + dir;
    if (idx < 0 || next < 0 || next >= (int)names.size()) {
        mpvx::ShowText(mpv_, dir > 0 ? L"No next file" : L"No previous file");
        return;
    }
    Open(folder + L"\\" + names[next]);
}

void App::StartPrefetch(const std::wstring& path, double start, unsigned serial) {
    bool readAhead = s_.prefetch;
    HANDLE ready = hwndReady_;
    std::thread([this, path, start, serial, readAhead, ready] {
        auto* m = new IndexMsg;
        m->ok = ReadMediaIndex(path, &m->idx, false);
        util::TimingLog(m->ok ? "prefetch: index read" : "prefetch: no mp4 index");
        if (readAhead) {
            // Warm the OS cache for where playback starts, while libmpv is still loading and initialising.
            uint64_t off = 0;
            if (m->ok && !m->idx.keyOffsets.empty()) {
                auto it = std::upper_bound(m->idx.keyTimes.begin(), m->idx.keyTimes.end(), start);
                size_t i = it == m->idx.keyTimes.begin() ? 0 : (size_t)(it - m->idx.keyTimes.begin() - 1);
                off = m->idx.keyOffsets[i];
            }
            HANDLE fh = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (fh != INVALID_HANDLE_VALUE) {
                const DWORD chunk = 1 << 20;
                std::vector<uint8_t> buf(chunk);
                for (int i = 0; i < 2; i++) {
                    OVERLAPPED o = {};
                    uint64_t at = off + (uint64_t)i * chunk;
                    o.Offset = (DWORD)at;
                    o.OffsetHigh = (DWORD)(at >> 32);
                    DWORD got = 0;
                    if (!ReadFile(fh, buf.data(), chunk, &got, &o) || got < chunk) break;
                }
                CloseHandle(fh);
            }
            util::TimingLog("prefetch: start region read");
        }
        m->spinning = util::IsOnSpinningDisk(path);
        WaitForSingleObject(ready, INFINITE);
        if (!PostMessageW(hwnd_, WM_APP_INDEX, serial, (LPARAM)m)) delete m;
    }).detach();
}

void App::OnIndex(void* raw, unsigned serial) {
    std::unique_ptr<IndexMsg> m((IndexMsg*)raw);
    if (serial != loadSerial_) return;
    spinning_ = m->spinning;
    if (!m->ok) return;
    index_ = std::move(m->idx);
    indexReady_ = true;
    UpdateDurationObserver();
    if (index_.duration > bar_.dur) {
        bar_.dur = index_.duration;
        if (thumbs_) thumbs_->SetDuration(bar_.dur);
        RefreshBar();
    }
    if (vidW_ == 0 && index_.width > 0) {
        // Size the window from the header before libmpv has decoded anything.
        vidW_ = index_.width;
        vidH_ = index_.height;
        if (fitPending_ && s_.autofit && !EditActive()) ResizeToVideo(0, true);
    }
    if (thumbs_) thumbs_->SetKeyTimes(index_.keyTimes);
}

void App::StartThumbnails() {
    if (!s_.thumbnails || path_.empty() || !mpv_ || thumbs_) return;
    if (mpvx::GetInt(mpv_, "dwidth", 0) <= 0) return;  // audio only
    thumbs_ = std::make_unique<Thumbnailer>();
    int w = std::min(320, MulDiv(176, dpi_, 96));
    // Prefill only on SSDs: on a spinning disk the extra seeks would compete with playback.
    thumbs_->Start(hwnd_, WM_APP_THUMB, path_, indexReady_ ? index_.keyTimes : std::vector<double>{}, bar_.dur, w,
                   s_.thumbCache, !spinning_);
}

// ------------------------------------------------------------------------------------------------ mpv events

void App::DrainEvents() {
    if (!mpv_) return;
    while (true) {
        mpv_event* e = g_mpv.mpv_wait_event(mpv_, 0);
        if (e->event_id == MPV_EVENT_NONE) break;
        switch (e->event_id) {
        case MPV_EVENT_PROPERTY_CHANGE:
            OnProperty((mpv_event_property*)e->data);
            break;
        case MPV_EVENT_HOOK:  // on_preloaded: the tracks are known, and mpv waits
            ApplyAudioMix();
            g_mpv.mpv_hook_continue(mpv_, ((mpv_event_hook*)e->data)->id);
            break;
        case MPV_EVENT_FILE_LOADED:
            util::TimingLog("file loaded");
            UpdateTitle();
            if (audioMixed_) ShowAudioMix();
            LoadAvDelay();
            break;
        case MPV_EVENT_VIDEO_RECONFIG:
            break;
        case MPV_EVENT_PLAYBACK_RESTART:
            if (!firstFrameLogged_) {
                firstFrameLogged_ = true;
                util::TimingLog("first frame (playback-restart)");
                if (benchExit_) {
                    benchExit_ = false;
                    SetTimer(hwnd_, 9, 1500, nullptr);  // let an external frame grabber see it, then exit
                }
                SetTimer(hwnd_, 3, 1500, nullptr);  // start thumbnails once playback has settled
                mpvx::SetStr(mpv_, "hr-seek", "default");  // the resume seek used keyframes only
                if (exactSeekAfterOpen_ >= 0) {
                    std::string t = std::to_string(exactSeekAfterOpen_);
                    mpvx::CmdAsync(mpv_, {"seek", t.c_str(), "absolute+exact"});
                    exactSeekAfterOpen_ = -1;
                }
            }
            {
                double p = mpvx::GetDouble(mpv_, "time-pos", bar_.pos);
                if (const double due = AfterSwitch(); due >= 0 && p > due + 0.1) {
                    util::TimingLog("tracks switched: seeking again");
                    SeekTo(due, true);
                    NoteSwitch(due);
                }
                ReleaseSeekHold(p);
                if (!SeekHeld()) bar_.pos = p;
                char b[96];
                snprintf(b, sizeof b, "playback restart at %.3f", p);
                util::TimingLog(b);
            }
            RefreshBar();
            break;
        case MPV_EVENT_END_FILE: {
            auto* ef = (mpv_event_end_file*)e->data;
            if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                std::wstring msg = L"Could not open: " + util::FileName(path_) + L" (" +
                                   util::Wide(g_mpv.mpv_error_string(ef->error)) + L")";
                mpvx::ShowText(mpv_, msg, 4000);
                util::TimingLog("load error");
                if (benchExit_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            }
            break;
        }
        case MPV_EVENT_SHUTDOWN:
            return;
        default:
            break;
        }
    }
}

void App::OnProperty(mpv_event_property* p) {
    BarState before = bar_;
    auto dbl = [&](double def) { return p->format == MPV_FORMAT_DOUBLE && p->data ? *(double*)p->data : def; };
    auto flag = [&] { return p->format == MPV_FORMAT_FLAG && p->data && *(int*)p->data != 0; };
    auto i64 = [&] { return p->format == MPV_FORMAT_INT64 && p->data ? *(int64_t*)p->data : 0; };
    if (!strcmp(p->name, "pause") || !strcmp(p->name, "speed")) {
        if (const double due = AfterSwitch(); due >= 0) NoteSwitch(due);  // from here on it counts at the new pace
    }
    if (!strcmp(p->name, "pause")) bar_.paused = flag();
    else if (!strcmp(p->name, "duration")) {
        // Fragmented MP4 opened via mfra: libmpv only learns the length as it reads; the header index knows it.
        bar_.dur = std::max(dbl(0), indexReady_ ? index_.duration : 0.0);
        if (thumbs_) thumbs_->SetDuration(bar_.dur);
    } else if (!strcmp(p->name, "volume")) bar_.volume = (int)std::lround(dbl(bar_.volume));
    else if (!strcmp(p->name, "mute")) bar_.mute = flag();
    else if (!strcmp(p->name, "speed")) bar_.speed = dbl(1);
    else if (!strcmp(p->name, "ab-loop-a")) bar_.abA = dbl(-1);
    else if (!strcmp(p->name, "ab-loop-b")) bar_.abB = dbl(-1);
    else if (!strcmp(p->name, "chapter-list")) {
        bar_.chapters.clear();
        if (p->format == MPV_FORMAT_NODE && p->data) {
            auto* n = (mpv_node*)p->data;
            if (n->format == MPV_FORMAT_NODE_ARRAY)
                for (int i = 0; i < n->u.list->num; i++) {
                    mpv_node& c = n->u.list->values[i];
                    if (c.format != MPV_FORMAT_NODE_MAP) continue;
                    for (int k = 0; k < c.u.list->num; k++)
                        if (!strcmp(c.u.list->keys[k], "time") && c.u.list->values[k].format == MPV_FORMAT_DOUBLE)
                            bar_.chapters.push_back(c.u.list->values[k].u.double_);
                }
        }
    } else if (!strcmp(p->name, "dwidth") || !strcmp(p->name, "dheight")) {
        int64_t v = i64();
        if (!strcmp(p->name, "dwidth")) vidW_ = v ? v : vidW_;
        else vidH_ = v ? v : vidH_;
        if (fitPending_ && vidW_ > 0 && vidH_ > 0 && mpvx::GetInt(mpv_, "dwidth", 0) > 0) {
            if (s_.autofit && !EditActive()) ResizeToVideo(0, true);
            fitPending_ = false;
        }
    } else if (!strcmp(p->name, "idle-active")) {
        idle_ = flag();
        if (idle_) bar_.hasFile = false;
    } else if (!strcmp(p->name, "eof-reached")) {
        // keep-open stops on the last frame; then the playlist / "after playback" decides what happens.
        // libmpv also reports the end while no track is selected at all: sound only, and its last tick is gone.
        auto isSelected = [&](const char* track) { return mpvx::GetInt(mpv_, track, 0) != 0; };
        bool eof = flag() && (isSelected("current-tracks/video/id") || isSelected("current-tracks/audio/id"));
        if (eof && !eofHandled_ && bar_.hasFile) {
            eofHandled_ = true;
            OnEndOfFile();
        } else if (!eof) {
            eofHandled_ = false;
        }
    }
    if (!idle_ && !path_.empty()) bar_.hasFile = true;
    if (bar_ != before) RefreshBar();
}

void App::UpdateDurationObserver() {
    // A fragmented MP4 opened through its mfra: libmpv's "duration" grows as it reads (~35 changes a second while
    // playing), but the header index already has the real length. Each change woke the UI thread and repainted the
    // bar, a large part of FastPlay's own playback CPU, so it isn't observed for such files.
    if (!mpv_) return;
    bool want = !(indexReady_ && index_.fragmented && index_.duration > 0);
    if (want == durationObserved_) return;
    if (want) g_mpv.mpv_observe_property(mpv_, kPropDuration, "duration", MPV_FORMAT_DOUBLE);
    else g_mpv.mpv_unobserve_property(mpv_, kPropDuration);
    durationObserved_ = want;
}

void App::UpdateTitle() {
    std::wstring app = std::wstring(util::kProgram) + (EditActive() ? L" (Edit)" : L"");
    std::wstring t = path_.empty() ? app : util::FileName(path_) + L" - " + app;
    SetWindowTextW(hwnd_, t.c_str());
}

void App::RefreshBar() {
    if (barWnd_) barWnd_->Invalidate();
}
