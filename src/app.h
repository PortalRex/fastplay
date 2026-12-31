// The player: main window, libmpv instance, input, menus. One instance per process (single-instance by default).
#pragma once
#include "util.h"
#include "mpvapi.h"
#include "settings.h"
#include "keys.h"
#include "mp4index.h"
#include "thumbs.h"
#include "markers.h"
#include <thread>
#include <atomic>
#include <mutex>
#include <memory>

enum : UINT {
    WM_APP_MPV = WM_APP + 1,   // libmpv has events
    WM_APP_MPV_READY,          // init thread finished (wParam = 1 on success)
    WM_APP_INDEX,              // header index ready (lParam = MediaIndex*, wParam = load serial)
    WM_APP_THUMB,              // a thumbnail finished decoding
    WM_APP_TRAY,               // tray icon callback
    WM_APP_DISABLE_CHILD,      // mpv created its video window: make it mouse-transparent
    WM_APP_CLIP_DONE,          // lossless clip export finished (wParam = ok, lParam = std::wstring* message)
    WM_APP_RECYCLED,           // a file was deleted, or not (lParam = std::wstring* what to say)
    WM_APP_DCLIP_PROGRESS,     // Discord clip progress (lParam = std::wstring* text)
    WM_APP_DCLIP_DONE,         // Discord clip finished (lParam = DiscordClipResult*)
    WM_APP_AVSYNC_PROGRESS,    // Fix delay measurement progress (wParam = percent)
    WM_APP_AVSYNC_DONE,        // Fix delay measurement finished (lParam = AvSyncResult*)
};

// Menu / taskbar command ids shared by window.cpp and features.cpp.
enum : UINT {
    kCmdAction = 1000,  // + Act
    kCmdAudio = 2000,   // + track id
    kCmdSub = 3000,     // + track id (3000 = off)
    kCmdRecent = 4000,  // + index
    kCmdChapter = 5000, // + index
    kCmdTrayOpen = 6000, kCmdTrayShow, kCmdTrayExit, kCmdLoadSub, kCmdOpenFolder,
    kCmdSpeed = 6100,      // + index
    kCmdThumbPrev = 7001, kCmdThumbPlay, kCmdThumbNext,
    kCmdAudioDev = 7100,   // + index into the device list
    kCmdAspect = 7200,     // + index
    kCmdAfter = 7300,      // + after-playback mode
    kCmdAssocOn = 7400, kCmdAssocOff, kCmdAddFiles, kCmdClearPlaylist, kCmdAbout,
    kCmdVolMax = 7500,     // + index
    kCmdMarker = 8000,     // + marker index (Markers menu: go to it)
};

constexpr ULONG_PTR kCopyDataOpen = 0x464C5059;    // 'FPLY': WM_COPYDATA payload: UTF-16 paths separated by '\n'
constexpr ULONG_PTR kCopyDataEdit = 0x46504544;    // 'FPED': the same, to open in Edit mode
constexpr ULONG_PTR kCopyDataCommand = 0x46504143; // 'FPAC': "action <id>", "hover <sec>", "seek <sec>" (scripting/tests)

struct BarState {
    bool hasFile = false, paused = true, mute = false, remaining = false;
    double pos = 0, dur = 0, speed = 1, abA = -1, abB = -1;
    int volume = 100, volumeMax = 100;
    std::vector<double> chapters;
    bool operator==(const BarState& o) const {
        return hasFile == o.hasFile && paused == o.paused && mute == o.mute && remaining == o.remaining && pos == o.pos &&
               dur == o.dur && speed == o.speed && abA == o.abA && abB == o.abB && volume == o.volume &&
               volumeMax == o.volumeMax && chapters == o.chapters;
    }
    bool operator!=(const BarState& o) const { return !(*this == o); }
};

class ControlBar;
class ThumbPopup;
namespace edit { class Editor; struct Cancel; struct AvDelayMap; }
struct AvSyncResult;
constexpr UINT_PTR kTimerAvDelay = 10;  // Fix delay: follows a drifting delay during playback
struct DiscordClipResult;

class App {
    friend class edit::Editor;  // Edit mode drives the player directly

public:
    int Run(HINSTANCE inst, const std::vector<std::wstring>& args);

    // Used by the control bar.
    void SeekTo(double t, bool exact, bool osd = false);  // osd: show the position on the video, like key seeks
    void DoAction(Act a);
    void SetVolume(int v);
    void ShowContextMenu(POINT screen);
    void HoverSeek(double t, POINT anchorScreen, const std::wstring& label = L"");  // t < 0 hides the preview
    const std::vector<Marker>& Markers() const { return markers_.Items(); }
    void GoToMarker(int i);                     // exact seek + what the marker is on the OSD
    void MarkerMenu(int i, POINT screen);       // right-click on a marker in the seekbar
    const BarState& Bar() const { return bar_; }
    std::wstring ShortcutText(Act a) const { return keys_.ShortcutText(a); }
    void ToggleRemaining();
    int Dpi() const { return dpi_; }
    HWND Hwnd() const { return hwnd_; }
    void NoteMouseActivity();
    bool Fullscreen() const { return fullscreen_; }

private:
    static LRESULT CALLBACK MainProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK VideoProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT OnMain(UINT m, WPARAM w, LPARAM l);
    LRESULT OnVideo(HWND h, UINT m, WPARAM w, LPARAM l);

    // Start-up
    bool HandOffToRunningInstance(const std::wstring& file);
    bool OtherWindowRunning() const;
    void CreateWindows(bool startHidden);
    void InitThread();
    void SetMpvOptions(mpv_handle* h);
    void OnMpvReady(bool ok);

    // Files
    void Open(const std::wstring& path);
    double PrepareOpen(const std::wstring& path);  // UI-thread bookkeeping; returns the start position
    static void IssueLoad(mpv_handle* h, const std::wstring& path, double start);  // loadfile (any thread)
    void RetireThumbnails();
    void SaveResume();
    void CloseFile();
    void StepFile(int dir);
    void RecycleCurrent();
    void ZoomAutofitLarger();
    void StartPrefetch(const std::wstring& path, double start, unsigned serial);
    void OnIndex(void* msg, unsigned serial);
    void StartThumbnails();
    std::wstring OpenDialog();

    // mpv events
    void DrainEvents();
    void OnProperty(mpv_event_property* p);
    void UpdateTitle();
    void RefreshBar();
    void UpdateDurationObserver();

    // Window
    void Layout();
    void SetFullscreen(bool on);
    void SetCaption(bool on);
    void SetControls(bool on);
    void SetOnTop(bool on);
    void ResizeToVideo(double scale, bool fitOnly);
    int BarHeight() const;
    void ShowBarOverlay(bool show);
    void UpdateCursor();
    void HandleChord(uint32_t chord);
    void RunCommand(const std::wstring& cmd);
    void BuildMenu(HMENU m);
    void OnMenuCommand(UINT id);
    void AddTray();
    void RemoveTray();
    void HideToTray();
    void ShowFromTray();
    void Quit();
    void ReloadSettingsIfChanged();
    void ApplyLiveSettings();

    // Actions helpers
    void SeekRelative(double secs, const char* flags);
    void SeekBy(double secs);                   // the arrow-key jumps
    void CycleTrack(const char* type, int dir);
    void ToggleStats();
    void ShowProperties();
    void ScreenshotSaveAs();
    void GoToDialog();
    void PanZoom(double dx, double dy, double dz);
    void ChangeSpeed(int dir);

    // features.cpp: playlist, after playback, video/audio extras, taskbar, associations, clips, help
    void OpenFiles(const std::vector<std::wstring>& files, bool append);
    bool StepPlaylist(int dir);
    void OnEndOfFile();
    void SetAfterPlayback(int mode);
    void TogglePlaylistWindow();
    void RefreshPlaylistWindow();
    static LRESULT CALLBACK PlaylistProc(HWND, UINT, WPARAM, LPARAM);
    void PlaylistActivate(int index);
    void PlaylistRemove(int index);
    void OnTaskbarButtonCreated();
    void InitTaskbar();
    void UpdateTaskbar(bool force);
    void ToggleVideoFilter(const char* label, const char* filter, const wchar_t* name);
    void AdjustColor(const char* prop, int delta);
    std::vector<std::pair<std::string, std::wstring>> AudioDevices();
    void SetAssociations(bool on);
    void RefreshFileTypes();  // redo an older build's Explorer registration with the current type list
    void SaveClip();                                                  // asks for the output name
    std::wstring CutExt();                                            // extension for a cut of the open file
    void StartClip(const std::wstring& out, const std::wstring& ffmpeg); // runs ffmpeg -c copy on the A-B range
    std::wstring FindFfmpeg();
    void OnClipDone(bool ok, std::wstring* msg);
    void DiscordClip();                                               // A-B range -> small MP4, copied (Ctrl+Shift+C)
    void OnDiscordClipDone(DiscordClipResult* r);
    void ApplyAudioMix();                                             // which audio tracks play, or which one
    void ShowAudioMix();                                              // says so on the picture

    // avdelay.cpp: Audio > Fix delay (whole-file audio delay measured in the background, remembered per file)
    void FixAudioDelay();                     // starts the measurement / stops it / turns the fix off
    void OnAvSyncDone(AvSyncResult* r);
    void LoadAvDelay();                       // file loaded: the remembered fix, if any
    void ResetAvDelay();
    void ApplyAvDelay(bool force, bool exact = false);  // mpv's delay for the current position
    bool NudgeAvDelay(double step);           // Num+/Num- while the fix is on
    void AddFixDelayItem(HMENU audio, bool hasFile);
    void StopAvSync();                        // quitting: stop the measurement
    void ShowHelp();
    void OpenUrlDialog();
    bool ExtraAction(Act a);           // handles the actions added in features.cpp
    void BuildExtraMenus(HMENU m, HMENU play, HMENU video, HMENU audio, HMENU subs);
    bool ExtraMenuCommand(UINT id);

    // markerui.cpp: timeline markers
    bool MarkerAction(Act a);                   // false: not a marker action
    bool JumpMarker(int dir, bool quietAtEnd);  // next/previous marker or chapter; false when there's none that way
    void RenameMarker(int i);
    void DeleteMarker(int i);
    void ClearMarkers();
    void MarkersChanged();                      // repaint the seekbar and Edit mode's timeline
    void SeekToTime(double t);                  // exact seek through Edit mode when it's open
    double CurrentPos();                        // playhead (Edit mode's, or the seek target while one is pending)
    void BuildMarkerMenu(HMENU m);

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr, video_ = nullptr, mpvChild_ = nullptr;
    ControlBar* barWnd_ = nullptr;
    ThumbPopup* thumbWnd_ = nullptr;
    int dpi_ = 96;

    Ini ini_;
    std::wstring iniPath_;
    FILETIME iniTime_ = {};
    Settings s_;
    KeyMap keys_;
    ResumeStore resume_;

    mpv_handle* mpv_ = nullptr;
    std::thread initThread_;
    HANDLE hwndReady_ = nullptr;
    std::mutex pendingMu_;
    std::wstring pendingFile_;  // file to load once mpv is ready
    bool loadIssuedByInit_ = false;

    // Current file
    std::wstring path_;
    uint64_t fileSize_ = 0, fileMtime_ = 0;
    unsigned loadSerial_ = 0;
    bool firstFrameLogged_ = false;
    bool fitPending_ = false;
    MediaIndex index_;
    bool indexReady_ = false;
    bool durationObserved_ = true;  // see UpdateDurationObserver
    std::unique_ptr<Thumbnailer> thumbs_;
    std::vector<std::thread> retiring_;  // thumbnailers shutting down off the UI thread; joined at exit
    bool spinning_ = false;
    double hoverT_ = -1;
    POINT hoverAnchor_ = {};
    std::wstring hoverLabel_;           // marker label shown in the hover preview
    double startOverride_ = -1;          // --start=SECONDS
    bool startInEdit_ = false;           // --edit
    HWND over_ = nullptr;                // --over=WINDOW: this one covers that window, which may be another program's
    double pendingStart_ = 0;
    HANDLE instanceMutex_ = nullptr;

    BarState bar_;
    int64_t vidW_ = 0, vidH_ = 0;
    bool idle_ = true;
    bool statsOn_ = false;
    double panX_ = 0, panY_ = 0, zoom_ = 0;

    // Window state
    bool fullscreen_ = false, onTop_ = false, captionOn_ = true, controlsOn_ = true;
    WINDOWPLACEMENT savedPlacement_ = {sizeof(WINDOWPLACEMENT)};
    RECT savedRect_ = {};  // window rect before fullscreen (test copies go back off-screen exactly)
    bool barOverlayShown_ = false;
    DWORD lastMouseMove_ = 0;
    POINT lastMousePt_ = {-1, -1};
    bool cursorHidden_ = false;
    bool clickPending_ = false, dragging_ = false;
    POINT downPt_ = {};
    bool trayIcon_ = false, inTray_ = false;
    bool benchExit_ = false;
    bool quitting_ = false;
    UINT taskbarCreatedMsg_ = 0;

    // Playlist (several files opened/dropped at once); single files navigate their folder instead.
    std::vector<std::wstring> plist_;
    int plPos_ = -1;
    HWND plWnd_ = nullptr, plList_ = nullptr;
    HFONT plFont_ = nullptr;
    HBRUSH plBrush_ = nullptr;
    bool eofHandled_ = false;

    // Taskbar progress and thumbnail buttons
    UINT taskbarButtonMsg_ = 0;
    struct ITaskbarList3* taskbar_ = nullptr;
    bool taskbarWanted_ = false, thumbButtons_ = false, comInit_ = false;
    HICON tbIcons_[4] = {};  // prev, play, pause, next
    DWORD lastTaskbarTick_ = 0;
    int lastTaskbarState_ = -1, lastTaskbarStep_ = -1;

    // Video/audio extras
    int aspectIdx_ = 0, rotate_ = 0;
    double scaleX_ = 1, scaleY_ = 1;  // MPC-HC's "stretch" (Num4/6/8/2): mpv video-scale-x / -y
    bool osdTime_ = false;
    double exactSeekAfterOpen_ = -1;  // Reopen: exact seek once the file shows its first frame
    // The seekbar shows a seek's target until mpv gets there, so late time-pos values from earlier (keyframe) seeks
    // don't pull the playhead back while scrubbing.
    double seekHoldPos_ = -1;
    bool seekHoldExact_ = false;
    DWORD seekHoldUntil_ = 0;
    bool SeekHeld();
    void ReleaseSeekHold(double pos);
    std::vector<std::string> audioDevNames_;

    // Lossless clip export (ffmpeg -c copy)
    std::thread clipThread_;
    HANDLE clipProcess_ = nullptr;
    std::wstring clipOut_;
    bool clipBusy_ = false;

    // Discord clip (Edit mode's exporter on a worker thread, no Edit-mode UI)
    std::thread dclipThread_;
    std::shared_ptr<edit::Cancel> dclipCancel_;
    bool dclipBusy_ = false;

    std::string audioPlan_;  // what mpv was told to play for this file: a mix graph, one track, or "" (its own choice)
    int audioMixed_ = 0;     // how many tracks are added up (0 = one plays by itself)
    double switchedAt_ = -1; // where playback was when the tracks were switched last (-1: somebody has sought since) ...
    DWORD switchedTick_ = 0; // ... and when that was
    void NoteSwitch(double pos);
    double AfterSwitch() const;

    // Fix delay
    std::thread avsyncThread_;
    std::shared_ptr<edit::Cancel> avsyncCancel_;  // set while measuring
    int avsyncPct_ = -1;
    std::shared_ptr<edit::AvDelayMap> avDelay_;   // the open file's fix (null = none)
    double avDelayApplied_ = 0;                   // audio-delay last given to mpv
    double avDelayUser_ = 0;                      // Num+/Num- on top of the fix

    MarkerList markers_;       // timeline markers of the current file

    // Edit mode (src/edit), created the first time it is used
    edit::Editor* editor_ = nullptr;
    bool EditActive() const;
    void ToggleEditMode();

public:
    bool PreTranslateKey(MSG& msg);  // keys typed in edit-mode panels go to the actions
};

extern App* g_app;
