# FastPlay

A small, fast Windows video player and lossless editor, built to replace MPC-HC for everyday playback and FastCut for
cutting, especially for huge OBS recordings (30+ GB, 1 h+, 1440p60). Native Win32 C++ around libmpv: no .NET, no Qt,
no scripts. One ~1.6 MB exe; libmpv-2.dll sits next to it; ffmpeg/ffprobe are only used by Edit mode and clips (the
release zip has them next to the exe; otherwise on PATH or `ffmpeg_path`, and FastPlay says plainly when they're missing).

Two modes:

- **View mode** (default): a fast MPC-HC-style player. Nothing of Edit mode is created or loaded.
- **Edit mode** (**E**, or the *Edit mode* menu item): FastCut's whole editor in the same window and the
  same libmpv instance: timeline with thumbnails / waveform / keyframes, segments, lossless keyframe / normal / smart
  cuts, merge, Discord-ready exports, tracks, batch export, merge files, snapshots, detection and segment import/export.
  **E** again (or *View mode* at the top right) goes back. See [Edit mode](#edit-mode-fastcut-built-in).

## Why it opens big recordings faster

These are measured, not assumed (see [Benchmarks](#benchmarks) and the notes per item):

- **Fragmented MP4 (OBS "fragmented_mp4" / hybrid MP4) opens without reading every fragment.** By default FFmpeg's
  MP4 demuxer, which both mpv and MPC-HC's LAV Splitter use, reads the header of *every* fragment when it opens the
  file: 1 254 seeks for an 87-minute 32 GB recording, about 10 s on a cold hard disk. FastPlay tells it to use the
  trailing `mfra` index instead (`use_mfra_for=pts`): 3 seeks. Timestamps were checked packet by packet against the
  default path (video identical, audio within 1.3 ms). mpv then learns the length only as it reads, so the duration
  comes from FastPlay's own header index (exact: last fragment's `tfdt` + sample durations).
- **Window first, libmpv second.** The window is up ~30 ms after launch; the 120 MB libmpv loads on a background
  thread (loading it in parallel with window creation measured slower for the window and no faster to first frame).
- **Header prefetch in parallel.** While libmpv starts, a thread reads the MP4 index (moov / mfra; ~1 ms) and the
  first 2 MB at the resume point, so the demuxer's first reads hit the OS cache.
- **Early video output** (`force-window`): the D3D11 device and swap chain are created while the file opens.
- **Resume on a keyframe.** An exact resume seek decodes up to a whole GOP (4 s / 250 frames in OBS files) before
  showing anything; FastPlay resumes at the keyframe before the saved position, like MPC-HC.
- **d3d11 gpu-next with zero-copy d3d11va**, shader cache in `%LOCALAPPDATA%\FastPlay\shaders`, no config files,
  no Lua, no OSC, no youtube-dl; smaller demuxer buffers than mpv's defaults (64 MiB ahead, 16 MiB back).
- **Single instance** (default): a second launch hands the file to the running player over `WM_COPYDATA` and exits;
  the handoff process never loads libmpv.
- **Optional warm tray instance** (`tray=1`): closing hides the window and keeps libmpv and the GPU device alive, so
  the next file skips the ~170-250 ms of process + D3D11 start-up.

Tried and dropped (measured no gain): creating a throwaway D3D11 device on a background thread to "pre-warm" the GPU
driver. A process's first D3D11 device costs ~160-200 ms on this machine's NVIDIA driver and later ones ~25 ms, but
the pre-warm itself takes as long as the device libmpv would have created.

## Features (MPC-HC parity)

- MPC-HC default keys (below), all remappable in `fastplay.ini` `[keys]` (two or more bindings per action, mouse
  buttons and wheel included).
- Frame step / step back, speed up/down/reset with pitch correction, A-B loop, Go To (Ctrl+G).
- Audio and subtitle track menus, libass subtitles, drag a subtitle file onto the window to load it, sub/audio delay.
- Zoom 50/100/200 % / auto-fit window, video zoom and pan (numpad), always on top, borderless (Ctrl+0), minimal view.
- Fullscreen on double-click / Alt+Enter, wheel volume, mute, next/previous file in the folder (natural sort),
  chapters, screenshot (Alt+I save as, F5 auto), drag and drop, right-click menu, recent files, statistics overlay,
  properties, auto-hiding controls and cursor in fullscreen, hidden cursor over the video after 2 s.
- Seekbar thumbnails: keyframe times come straight from the file's own index: the MP4 header (regular `stts`/`stss`
  tables, or the `mfra` of fragmented files) or the Matroska/WebM `Cues` (found through the SeekHead), and a second hidden libmpv instance decodes keyframes only, without audio, through the
  software render API on a below-normal-priority thread. Hover requests coalesce (only the latest waits). On SSDs it
  also pre-fills 64 evenly spread thumbnails; on spinning disks it only decodes what you hover, so playback isn't
  starved of seeks. At most `thumbnail_cache` (150) thumbnails stay in memory.
- Resume position per file, keyed by path + size + modification time (never a content hash), in
  `%APPDATA%\FastPlay\history.txt`; it doubles as the Recent list.
- Media keys (play/pause, stop, next/previous).
- **Timeline markers** (like Steam game recording's): **M** drops a marker at the playhead, shown as a green flag on
  the seekbar and in Edit mode's timeline. Hovering one shows its time and label; clicking near it lands exactly on
  it; right-click it to label or delete it. **Shift+PageDown / Shift+PageUp** jump to the next / previous marker (a
  highlight viewer), and PageDown / PageUp (mouse forward / back) step through markers before going to the next
  file. The file's own chapters (OBS chapter markers, for example) count as markers for jumping. Alt+M labels the
  marker at the playhead, Shift+M deletes it, and the right-click menu's *Markers* submenu lists them all. They are
  saved per file in `%APPDATA%\FastPlay\markers` (the same file naming as Edit mode's autosave), so they come back
  whenever the file is opened again.
- **Playlist** (Ctrl+7): open or drop several files (Shift+drop appends, dropping onto the playlist window appends),
  double-click / Enter plays, Delete removes; Next/Previous go markers and chapters → playlist → folder, as in
  MPC-HC.
  **After playback**: do nothing, play next file, repeat file, close, exit.
- **Video**: aspect ratio override (4:3, 16:9, 1.85, 2.35, 21:9, 1:1), rotate (Alt+Num4/6), mirror, flip,
  deinterlace (Ctrl+Shift+D), brightness / contrast / saturation. Mirror and flip are software filters, so while one
  is on the decoder switches to copy-back mode by itself and goes back to zero-copy when both are off.
- **Audio**: output device menu, volume boost up to 150 / 200 %, normalize (dynaudnorm), **mix all audio tracks**
  (on by default): files with two or more audio tracks (ShadowPlay game + mic, OBS multi-track) play them summed
  together through mpv's `lavfi-complex` (`amix`, no level change), and Discord-ready exports mix them into one track
  too, since Discord only plays the first. Lossless exports keep the tracks apart. Toggle in the Audio menu. The mix is
  chosen in mpv's `on_preloaded` hook, before anything is decoded: chosen later, playback went on at the next keyframe,
  half a second into ShadowPlay's recordings and four into other ones. Monitor Recorder's clips already hold mixes as
  tracks of their own ("Everything", "All programs"). Those are played and exported as they are instead of being added
  to the tracks in them, and mixed anew once a program is unticked or has another volume. Their "Second microphone" is
  the same voice again (the raw one next to NVIDIA Broadcast's, for example), so it is only heard, and only mixed in,
  once "Microphone" is unticked.
- **Fix delay** (Audio menu): for recordings whose sound comes seconds late (capture cards), drifting over time.
  FastPlay reads the whole file in the background (idle CPU, very low disk priority; about 5 s per minute of 1440p60
  on a hard disk), matches moments where the picture changes with moments where the sound changes, and finds the
  delay along the file (a slowly changing path, so stretches without matching sound don't throw it off). The result
  is remembered per file (`delays.txt` next to `history.txt`) and followed during playback; Num+/Num- still nudge it.
  Click it again to turn it off, or while it measures to stop. If too little of the sound goes with the picture it
  says so instead of guessing.
- **Subtitles**: bigger/smaller, up/down, load external file.
- **Taskbar**: progress on the taskbar button and Previous / Play-Pause / Next buttons in its thumbnail (set up after
  the first frame, so COM never touches start-up).
- **Open URL** (Ctrl+U) for direct media and stream URLs (no youtube-dl).
- **File types**: MPC-HC's list (its `MediaFormats.cpp`) plus tracker music and camcorder files, 147 extensions: video
  (AVI, MPEG/TS/M2TS, VOB, MKV/MK3D, WebM, MP4/MOV/3GP, FLV, OGM, RealMedia, WMV/ASF, Bink, FLIC, IVF, AMV, MXF, DV,
  ...), audio (WAV, FLAC, MP3, AAC/M4A/M4B, AIFF, AU, ALAC, APE, WavPack, TTA, TAK, Musepack, Opus, Ogg, WMA,
  AC-3/E-AC-3, DTS, AMR, CAF, DSF, ...), DVD (`VIDEO_TS.IFO`) and Blu-ray folders (`index.bdmv`, `.mpls`), RAR
  archives, AviSynth scripts and playlists. `.mod` is both tracker music (with XM, S3M, IT and 24 more, played by
  libopenmpt) and the MPEG-2 video of JVC / Panasonic / Canon camcorders (with `.tod`); the content decides. The Open
  dialog filters by group or format, and next/previous file steps through all of them. Left out because libmpv can't
  play them: MIDI, Audio CD tracks (`.cda`), DirectShow Media (`.dsm`) and OptimFROG (`.ofr`). Cuts in the source's
  own format get the container's plain extension where ffmpeg can't write the original one (a camcorder's `.mod`
  becomes `.mpg`, `.mk3d` becomes `.mkv`); sound it can't write back (tracker music, APE, ...) becomes FLAC, and such
  files can't be overwritten with their edit.
- **Playlists**: M3U/M3U8, PLS, ASX/WVX/WAX/WMX and MPC-HC's `.mpcpl` open as FastPlay's playlist (relative paths,
  `file://` URLs, ANSI/UTF-8/UTF-16 text, playlists inside playlists). A cue sheet plays its audio file with the tracks
  as chapters.
- **Register as video player** (Tools menu): per-user registration so FastPlay shows under *Open with* and in
  Windows' Default apps for video, audio and playlist files, where you can make it the default; *Remove file type
  registration* undoes it. A registration from an older version is updated to the current list when FastPlay starts
  (only for the copy it points at); new types still have to be picked as default in Default apps.
- **Help → Keyboard shortcuts** (Ctrl+F1) lists every action with its keys; control-bar buttons have tooltips.

## Edit mode (FastCut built in)

A C++ port of [FastCut](https://github.com/PortalRex/fastcut) (C# / WinForms) that lives in `src/edit` and is created
the first time you press **E**: View mode's start-up, memory and code paths don't change (first frame measured the same
before and after: 464 / 476 ms median). Entering Edit mode on the 32 GB recording: probe 284 ms, all 1254 keyframes
17 ms later (from the MP4 header, no packet scan). MKV/WebM read their `Cues` the same way: the 21 GB OBS MKV indexes
1469 keyframes in 24 ms (identical to ffprobe's packet scan, which took over a minute and made a 5 s export take 74 s;
now 1.7 s).

Layout as in FastCut: menu strip (File / Edit / Playback / View / Tools), video, side panel with **Segments** (cards with
include checkbox, cut warnings, drag to reorder), **Tracks** (which streams to export, and a volume slider for each sound
track; you hear what is ticked, as loud as it is set, so unticking one program's sound mutes it at once; with "Mix all
audio tracks" off you hear the first ticked track; rotation override, stream details, extract all) and **Files**
(FastPlay's playlist: open, reorder, merge files, export all), the timeline
(ruler, thumbnail strip, waveform, keyframe marks, segment bars: drag to create, move, resize with Shift snapping to
keyframes, wheel zoom, middle/Alt drag pan, timeline markers with their labels), the transport row (`[` start box, transport, time box, volume, end box
`]`) and the export bar (tracks, loading progress, status, progress + cancel, Discord toggle and size limit, format,
cut mode, separate/merge, Export).

Everything FastCut does, with FastCut's default keys (F1 in Edit mode lists them; keys that Edit mode doesn't bind fall
back to View mode's MPC-HC keys; remap in `fastplay.ini` `[edit_keys]`):

- **Segments**: I / O set start / end, + add at playhead, S split, Ctrl+D duplicate, Delete, nudge start/end
  (Alt+Left/Right, Alt+Shift+Left/Right), PageUp/PageDown select, F2 label, Enter edit, X include/exclude, Ctrl+A /
  Ctrl+Shift+A include/exclude all, Y invert, Shift+S snap starts to keyframes, Ctrl+Up/Down reorder, sort, divide
  the timeline (N parts or a length), shift all, segments from chapters, Ctrl+Z / Ctrl+Y undo/redo (200 steps).
- **Playback/navigation**: Space, K, J / L slower/faster, 1-4 speeds, P play segment, Ctrl+L loop segment, Ctrl+M mute
  (it was M; M now adds a timeline marker in both modes, and settings still on the old default follow), , / . frame
  step (mouse back/forward too), Shift+, / Shift+. N frames, Left/Right and Shift+Left/Right seek, Ctrl+Left/Right
  keyframes, Up/Down cut points, Home/End, Ctrl+G time box.
- **Export** (Ctrl+E, Ctrl+Shift+E selected only): separate files or merged (with chapters from segments), keyframe
  cut / normal cut / smart cut (re-encodes only up to the first keyframe, NVENC with CPU fallback), formats, name
  templates, output folder, speed change (audio sped up to match, pitch kept), rotation override, metadata/chapters,
  fast start, **Discord-ready** (H.264 stays lossless; HEVC/AV1/10-bit re-encoded to H.264, fitted under 10 / 50 /
  500 MB or a custom limit), output verification, and the one-time "export to an SSD instead" tip when source and output share a hard disk.
- **Volume of each sound track** (Tracks tab): the slider goes from 0 to 200 %, a double click on it is 100 % again.
  50 % sounds about half as loud (-10 dB), 200 % twice as loud (+10 dB). Your friends in a call can be louder than the
  game, or the only track of any video quieter. Every export has the volumes, also a lossless one: the picture and the
  tracks that stay as they were are copied, the others are written anew (AAC), and so is a mix that no longer fits what
  is ticked. With a track above 100 % a limiter keeps the sum from being distorted. The volumes count until the file is
  closed.
- **Export formats**: video containers (MP4, MKV, MOV, WebM, TS, AVI), animations (GIF, animated WebP, APNG) and
  sound-only files (M4A, MKA, MP3, FLAC, WAV, OGG, Opus). Streams are copied whenever the container takes them; what
  it can't take is converted: H.264 into WebM becomes AV1 on an NVIDIA GPU (VP9 without one, and always VP9 with
  Discord-ready, which Discord surely plays), AAC into MP3 becomes MP3, and so on. MP3, FLAC and WAV hold a single
  sound track, so several ticked ones are mixed into it. Sound-only files leave the picture
  out (cover art stays) and are cut exactly at the segment start. Animations are made from the picture alone at
  `anim_width` (480 px, 0 = the video's own) and `anim_fps` (15), both in the Export dialog; merged segments become
  one animation, GIF gets its own palette. WebP is usually about ten times smaller than GIF for gameplay. With
  Discord-ready and a size limit, animations are fitted like video: narrower (down to 320 px), then fewer frames
  (down to 8 fps), then narrower again, until they fit.
- **Overwrite the original** (File > *Export and overwrite the original...*, or the check box at the bottom of the
  Export dialog, which then shows a red warning): the included segments become one lossless file in the source's own
  format (no Discord re-encode or size limit, sound tracks kept apart), written next to the source and checked, and only then put
  in its place (same name and creation date); FastPlay closes the file for the swap and reopens the result. Asks
  once more before starting, never stays switched on, and there is no undo. Markers inside the kept parts move with
  them; the autosaved segments of the old cut are dropped. If the check finds a problem or another program has the
  file open, the original stays and the edit is kept as `<name>-edited.<ext>`.
- **Tools**: full-resolution snapshot (C), snapshots at segment starts or every N s, extract all tracks, merge files
  (lossless when they match, re-encoded otherwise), download URL / HLS, detect black / silence / scene changes, stream
  details, FFmpeg log (F12).
- **Projects**: segments auto-save per file in `%APPDATA%\FastPlay\projects` (FastCut's file format and names). Segments
  that FastCut saved (`%APPDATA%\FastCut\projects`) still load; that folder is only read. Ctrl+S saves
  `<name>-proj.llc` next to the file, and opening the file loads whichever of the two is newer. Two windows on one file
  share its segments: going to a window shows what the other one has changed;
  load `.llc` (also by dropping it); import / export segments as CSV, YouTube chapters, CUE, SRT, MPlayer EDL,
  FFmpeg metadata, LosslessCut projects.
- **Batch export** (Files tab): every file with the current segments, each file's saved segments, or a start/end trim.

Faster than FastCut where it matters for big recordings:

- Every ffmpeg / ffprobe call on an OBS fragmented MP4 gets `-use_mfra_for pts` (and ffconcat lists get the same per
  file), so nothing ever reads all 1254 fragment headers; durations and keyframes come from FastPlay's header index.
- Timeline thumbnails come from FastPlay's keyframe decoder (hidden libmpv, keyframes only) instead of one ffmpeg per
  thumbnail.
- The waveform reads the whole file, so it loads automatically only for files under 2 GB or on an SSD; for a big file
  on a hard disk the status bar says so and *View > Show waveform* loads it on request.
- Leaving Edit mode releases the thumbnail decoder (working set 309 → 268 MB on the 32 GB file; View mode alone ~185 MB).

Exported files go on the clipboard as files (like Explorer's Copy), so Ctrl+V attaches them in Discord or pastes them
in a folder (Export dialog or Edit-mode Settings: *Copy to the clipboard*, `copy_to_clipboard` in `[edit]`).
*Copy to the clipboard only* (`clipboard_only`) skips the output folder: the files are written to
`%TEMP%\FastPlay clipboard` instead, since Ctrl+V needs real files. Before each such export, files there that are no
longer on the clipboard and over an hour old are deleted.

AV1 sources (NVIDIA / AMD recordings) are decoded with dav1d when the ffmpeg build has it, else with ffmpeg's own AV1
decoder on the GPU: builds without dav1d otherwise pick libaom, which fails on NVENC AV1.

From View mode, without opening Edit mode:

- **Discord clip** (Ctrl+Shift+C, also in Tools): set the A-B loop (`[` and `]`) and press it. Edit mode's exporter
  makes a smart-cut MP4 under `discord_clip_mb` (10 MB): H.264 stays lossless except up to the first keyframe,
  HEVC / AV1 / 10-bit or anything too big is re-encoded (NVENC, scaled down when needed), audio tracks are mixed. The
  file lands in Edit mode's output folder (next to the source by default) and goes on the clipboard: Ctrl+V in
  Discord. Progress shows on screen; pressing the key again cancels.
- **Save clip (lossless)** (Ctrl+Shift+S) writes the A-B loop range with `ffmpeg -c copy`, starting on the keyframe
  at or before A, and copies it to the clipboard too.

Tested in the running app (off-screen, driven by `fpctl` commands) on the 32 GB recording: I/O marking, undo/redo,
include toggling, keyframe export (2 files), smart-cut merge, Discord ≤ 10 MB merge (8.6 MB, 720p H.264), all
"checked OK" by the output verification. The ported modules have their own tests in `tools\edit-tests` (core 80/80
checks, exporter all modes incl. the 32 GB file, timeline/cards render checks, dialogs OK-handler checks).

## Default keys (MPC-HC)

Every default from MPC-HC's built-in table (clsid2/mpc-hc `AppSettings.cpp` and its mouse defaults) for a command
FastPlay has. The rest are FastPlay's own and use keys MPC-HC leaves free.

| Key | Action | Key | Action |
|---|---|---|---|
| Space / click video | Play/Pause | . | Stop |
| Ctrl+Right / Ctrl+Left | Frame step / back | Right / Left | Jump 5 s |
| Ctrl+wheel (Alt+Right / Alt+Left) | Jump 20 s | Shift+Right / Shift+Left | Next / previous keyframe |
| Home | Go to start | Ctrl+G | Go to... |
| Ctrl+Up / Ctrl+Down / Ctrl+R | Faster / slower / normal speed | Num+ / Num- | Audio delay ±10 ms |
| PageDown / PageUp, Mouse X2 / X1 | Next / previous marker or chapter (or file) | Ctrl+PageDown / Ctrl+PageUp | Next / previous file |
| Ctrl+O, Ctrl+Q | Open | Ctrl+E | Reopen (same position) |
| Ctrl+C | Close | Alt+X | Exit |
| Delete | Move file to the Recycle Bin (asks first) | Ctrl+Shift+F10 | Open file location |
| Ctrl+L | Load subtitles | B | Boss key (pause, minimize) |
| Alt+Enter, F11, double-click | Fullscreen | Escape | Exit fullscreen |
| Ctrl+A | Always on top | Ctrl+0 | Hide caption |
| Ctrl+1 / Ctrl+2 / Ctrl+5 | Show/hide controls | 1 / 2 / 3 | Minimal / compact / normal view |
| Alt+\` / Alt+1 / Alt+2 / Alt+3 | Zoom 25 / 50 / 100 / 200 % | Alt+4 / Alt+5 | Auto-fit / auto-fit (larger only) |
| Num9 / Num1 | Video zoom in / out | Num6 / Num4, Num8 / Num2 | Stretch wider / narrower, taller / shorter |
| Ctrl+Num4/6/8/2, Ctrl+Num7/9/1/3 | Pan, diagonally | Num5 / Ctrl+Num5 | Reset zoom, pan, stretch, rotation / center |
| Alt+Num1 / Alt+Num3 | Rotate clockwise / counterclockwise | Alt+Num4/6 / Alt+Num8/2 | Mirror / flip |
| Up / Down, wheel | Volume | Ctrl+M | Mute |
| A / Shift+A | Next / previous audio track | S / Shift+S | Next / previous subtitle |
| W | Subtitles on/off | Y / U | Previous / next subtitle line |
| F2 / F1 | Subtitle delay ± | Alt+PageUp / Alt+PageDown | Shift subtitles to previous / next line |
| Ctrl+Num+ / Ctrl+Num- | Subtitles bigger / smaller | Ctrl+Shift+Num+ / Ctrl+Shift+Num- | Subtitles up / down |
| Alt+I | Save image... | F5 | Save image (auto) |
| [ / ] (\\) | A-B loop start / end (clear) | Ctrl+4, Ctrl+J (Tab) | Statistics |
| Ctrl+I | Keep the time on screen | N | Show the file name |
| Shift+F10 | Properties | O | Options (opens fastplay.ini) |
| Apps / right-click | Menu | Ctrl+7 | Playlist |
| E | Edit mode | Ctrl+Shift+S | Save A-B clip (lossless) |
| Ctrl+Shift+C | Discord clip of the A-B range (copied) | M | Add a timeline marker |
| Shift+PageDown / Shift+PageUp | Next / previous marker | Alt+M / Shift+M | Label / delete the marker at the playhead |
| Ctrl+U | Open URL | Ctrl+Shift+D | Deinterlace |
| Ctrl+F1 | Shortcut list | | |

MPC-HC defaults without a FastPlay command, so not bound: DVD / BD / device opening and DVD menus (Ctrl+D, Ctrl+V,
Alt+T, Alt+R, Ctrl+Shift+arrows), tuner scan (Shift+T), favorites (Shift+Q), saving and downloading subtitles
(Ctrl+S, D), the information / subresync / capture / navigation panels (Ctrl+3, Ctrl+6, Ctrl+8, Ctrl+9), shader
toggles (Ctrl+P, Ctrl+Alt+P) and the MPC renderer's V-sync and statistics keys (V, Ctrl+Alt+V, Ctrl+Alt+Up/Down,
Ctrl+Alt+R). Every binding can be changed in the `[keys]` section of fastplay.ini.

## Settings

`%APPDATA%\FastPlay\fastplay.ini` (or `fastplay.ini` next to the exe for a portable install), written on first exit
with every setting and key binding listed. **O** opens it in Notepad; changes apply when you switch back to FastPlay.

| Setting | Default | |
|---|---|---|
| `single_instance` | 1 | Hand new files to a running FastPlay that's idle (in the tray or with nothing open); when every window is busy the file opens in a new window |
| `open_in_same_window` | 0 | Hand new files to a running window even when it's playing something (replaces it) |
| `tray` | 0 | Closing hides to the tray and keeps libmpv warm: ~100 ms to first frame, ~125 MB working set while idle |
| `remember_position` | 1 | Resume where you left off |
| `autofit` / `autofit_percent` | 1 / 75 | Size the window to the video at 75 % of the screen (MPC-HC auto-fit) |
| `exact_seek` | 0 | Keyboard jumps land on exact frames instead of keyframes |
| `mix_audio_tracks` | 1 | Play (and Discord-export) all audio tracks of a file mixed together |
| `discord_clip_mb` | 10 | Size limit of the Ctrl+Shift+C Discord clip (0 = none) |
| `thumbnails` / `thumbnail_cache` | 1 / 150 | Seekbar previews |
| `early_video_output` | 1 | Create the GPU output while the file opens |
| `prefetch` | 1 | Read the start region in parallel with libmpv start-up |
| `seek_small` / `seek_medium` / `seek_large` | 1 / 5 / 20 | Jump sizes in seconds |
| `speed_step` | 0.25 | 0 = MPC-HC style doubling |
| `volume`, `volume_step`, `mute` | 100, 5, 0 | |
| `hwdec`, `vo` | d3d11va,auto-copy, gpu-next | d3d11va (zero-copy) first, a copy-back hardware decoder when it refuses a stream |
| `screenshot_dir`, `screenshot_format` | Pictures\FastPlay, png | |
| `mpv_options` | | Extra mpv options: `name=value;name=value` |
| `after_playback` | 0 | 0 nothing, 1 next file, 2 repeat, 3 close, 4 exit |
| `volume_max` | 100 | 150 or 200 for boost |
| `taskbar_progress` | 1 | Taskbar progress and thumbnail buttons |
| `ffmpeg_path` | | ffmpeg.exe to use (ffprobe.exe from the same folder); empty: next to the exe, then PATH |

## Build

Needs Visual Studio 2019 or newer (C++ workload) and the Windows 10/11 SDK.

1. Put the mpv dev package (shinchiro `mpv-dev-x86_64-*.7z`) in `third_party\mpv` (`include\mpv\*.h` and
   `libmpv-2.dll`).
2. Run `build.cmd`. Output: `dist\fastplay.exe` + `dist\libmpv-2.dll` (hard link), and `tools\bench\fpbench.exe`.

**As a part of another program:** compiled with `FASTPLAY_PART_OF` defined as that program's name (a wide string such as
`L"My Recorder"`), FastPlay goes by that name in titles, messages and the volume mixer, and the program brings its own icon
as resource 1. Such a copy shares what belongs to a video, such as segments and markers, with a FastPlay on the same PC. Its
settings and history are its own, in a folder with that name in `%APPDATA%\FastPlay`; they begin as a copy of FastPlay's
settings. Neither hands files to the other, and such a copy never stays in the tray and doesn't register file types. Monitor
Recorder is built like this: its `player` folder has this repository as a submodule and compiles it with its own CMake file.

Source map: `app.cpp` start-up, libmpv set-up, loading, events · `window.cpp` window, input, actions, menus,
fullscreen, tray · `controls.cpp` owner-drawn control bar and thumbnail popup · `mp4index.cpp` MP4 header index
(ported from FastCut's `Mp4Index.cs`, extended for fragmented MP4) · `mkvindex.cpp` Matroska/WebM Cues index ·
`thumbs.cpp` thumbnail decoder · `keys.cpp` actions and MPC-HC default bindings · `settings.cpp` ini, settings, resume store · `features.cpp` playlist,
after playback, video/audio extras, taskbar, file types, clip and Discord-clip export, help · `dialogs.cpp` small dialogs · `mediatypes.cpp`
file types and playlist files.
`src/edit/` (Edit mode): `editor.cpp` layout, loading, jobs · `editactions.cpp` actions, keys, menus, segments, export
 and tools · `panel.cpp` flat buttons/strips · `timeline.cpp`, `segcards.cpp`, `trackcards.cpp` (+ `cardlist.cpp`,
`uicanvas.h`) the big controls ·
`exporter.cpp` all cut modes, Discord, merge, verify, tools · `media.cpp` probe, keyframes, waveform · `ffrun.cpp`
process runner (job objects, cancellation) · `segio.cpp` projects, import/export, JSON5 · `eddialogs.cpp` dialogs ·
`common.cpp` settings and helpers.

## Testing and scripting

- `FASTPLAY_TEST=1`: the window opens off every screen (with `--over`: over that window), muted, never activated, with its
  own instance and no writes to settings or history. `FASTPLAY_TEST=visible` is the same but on screen, for hand-driven UI
  tests. `FASTPLAY_TIMING=<file>` appends start-up milestones (ms since process creation).
  `FASTPLAY_MPV_OPTS="name=value;..."` passes extra mpv options. `--start=SECONDS`, `--bench-exit`.
  `FASTPLAY_DATA=<folder>` gives a test copy a data folder of its own (settings, segments); only then it saves segments.
- `fastplay.exe <file> --edit` opens the file in Edit mode, paused at its start or where you left off. `--over=<window
  handle>` (a decimal number) puts the window exactly over that one, also when that is maximised; the size of the video
  doesn't matter then, and the window's own size is not remembered. Edit mode still makes a small window larger.
- `tools\fpctl.ps1 -ProcessId <pid> -Command "action <id>" | "seek <s>" | "hover <s>" | "open <path>" |
  "menu <id>" | "clip <out>" | "get <property>" | "state"` drives a running player over `WM_COPYDATA` (no simulated
  input; `get`/`state` write to the `FASTPLAY_TIMING` log). `-Shot <png> [-Class <window class>]` saves a PrintWindow
  image. `tools\run-test.ps1` and `tools\seektest.ps1` use it. `FASTPLAY_INSTANCE=<name>` gives a test run its own
  single-instance name (used to benchmark the warm tray instance).
- Edit mode in tests: `edit <action id>` runs an Edit-mode action, `editset cut_mode|merge|size_mb|discord|format
  <value>` changes export options, `editset tab <n>`, `editset track_on|track_off <row>` and
  `editset volume <row> <percent>` work the side panel, `editstate` logs the segments, the ticked tracks with their
  volumes and the status. In test mode jobs write only to
  `FASTPLAY_EDIT_OUT` (else FastPlay's cache folder), confirmation dialogs are skipped and message boxes are logged.
- `tools\media-test.ps1 -Files a.mov,b.mkv`: per file, first frame, libmpv's view against ffprobe (format, codecs,
  hwdec, length), a seek to the middle, Edit mode (probe + keyframes) and a 5 s keyframe-cut export into `-OutDir`.
- `tools\segments-test.ps1`: a clip's segments survive two windows on it (also while one of them has a dialog open), changes
  after Ctrl+S, and a saved file that is in use or was deleted, and stay deleted when all of them are deleted. Its two parts
  (`-Part windows` and `-Part files`) can run at the same time.
- `tools\edit-tests\build-export.cmd` builds `test_export.exe`, which exports in every mode and measures the results. Its
  groups (`modes`, `volumes`, `tracks`, `times`, `speeds`, `tools`, `big`) can run at the same time, one name per call.
- `tools\ui-mouse-test.ps1 -File <long video>`: 19 click/drag checks (seekbar click and drag, play button, volume
  slider, click/wheel/double-click on the video, Edit-mode timeline seek, drag-create, move, both edges, undo/redo,
  selection, wheel zoom, segment cards). It drives a hidden test copy with mouse window messages only
  (`tools\fpmouse.ps1`, never the real cursor) and kills it if it ever takes the foreground or moves on screen. In
  test mode a lost mouse capture doesn't cancel a drag, since there is no real button press behind these messages.
- `tools\bench\fpthreads.exe <pid> [seconds] [--no-samples]`: CPU per thread (names, start module) from cycle
  counts, plus an instruction-pointer sampling profile. Used for the playback CPU numbers below.
- `tools\edit-tests\build-*.cmd`: console/off-screen tests for the Edit-mode modules (core, export, ui, dialogs).
- `tools\bench\fpbench.exe`: player-agnostic time-to-first-frame (below). `--grab <pid> <class> <out.bmp>` saves a
  Windows.Graphics.Capture still of a window, off-screen ones included.

## Benchmarks

Measured 2026-11-22 with `tools\bench\run-bench.ps1` on the target machine (RTX 5090, 240 Hz 1440p monitor, 16
threads, 31 GB RAM). The files are OBS fragmented MP4s (H.264 2560x1440 60 fps, 49 Mbit/s, AAC) on a 12 TB 7200 rpm
hard disk (D:). "First frame" is from just before `CreateProcess` to the DWM composition time of the first captured
frame showing video in the sample region (Windows.Graphics.Capture), so both players are judged on what actually
reached the screen. MPC-HC is clsid2 MPC-HC x64 with the user's settings (MPC Video Renderer, internal LAV filters),
run as a portable copy. Both players start off-screen, muted, under the same no-focus launcher (adds ~10 ms).

| Scenario | FastPlay | MPC-HC | |
|---|---|---|---|
| **Warm**: 32 GB / 87 min file, cached, opened at 10:00 (5 runs each, interleaved, first run dropped) | **412 ms** median (374-448) | **1 489 ms** median (1 473-1 580) | 3.6x |
| **Cold**: never-opened ~5 GB parts of one recording, opened at 2:00 (one fresh file per run) | **405 ms** (404, 405, 456) | **8 802 / 8 994 ms**, third run no frame within 60 s | ~22x |
| **Warm tray instance** (`tray=1`): double-click → handoff → first frame, 32 GB file at 10:00 | **102 ms** median (96-116) | - | |
| Warm tray instance, never-opened parts at 2:00 | **98, 111 ms** | - | |
| Window on screen | 30-50 ms | ~500 ms | |
| Playing (steady, 15 s window, thread cycle counts): CPU, % of one core | 6.2 % | 3.8 % | MPC-HC lower |
| Playing: private / working set | 289 / 180 MB | 310 / 197 MB | |
| Idle tray instance (`tray=1`, nothing open) | 268 / 125 MB | - | |

Honest notes:

- MPC-HC's cold time is the fragment scan described above (its LAV Splitter uses FFmpeg's default). Twice more
  during set-up MPC-HC sat at "Opening..." for 15-40 s on the 32 GB file; that didn't repeat in the measured runs,
  so it is not in the table, and the cause wasn't investigated.
- FastPlay's cold and warm times are about the same because its open reads only three small regions; what's left
  is per-process start-up: ~25 ms to `main`, libmpv load ~20 ms, and the first D3D11 device ~170-250 ms (NVIDIA
  driver initialisation), then decoder set-up and the first frame. Only the warm tray instance avoids it.
- **Playback CPU is higher than MPC-HC's**: 6.2 % vs 3.8 % of one core (~0.4 % vs ~0.24 % of this 16-thread CPU),
  measured 2026-11-23 with `tools\bench\fpthreads.exe` (per-thread cycle counts; the older 7.0 % vs 2.2 % came from
  whole-process times, which Windows charges in 15.6 ms ticks). Where it goes, per thread:

  | FastPlay (libmpv) | % | MPC-HC | % |
  |---|---|---|---|
  | NVIDIA driver worker | 1.9 | NVIDIA driver worker | 1.25 |
  | mpv `vo` (render + present) | 1.6 | splitter → LAV → renderer delivery | 1.4 |
  | 4 FFmpeg frame threads (`av:h264:df0-3`) | 1.2 | presenter / other LAV threads | 0.6 |
  | mpv `core` (playback loop) | 0.75 | MPC-HC UI thread | 0.4 |
  | mpv `demux` | 0.45 | | |
  | FastPlay UI thread | 0.1 | | |

  FastPlay's own UI thread used to cost 1-3.75 % on top: in an OBS file opened through its mfra index libmpv's
  `duration` grows as it reads, ~35 times a second, and every change woke the UI and repainted the control bar,
  which also repainted on a 10 Hz timer whether or not anything visible moved. Both fixed (duration comes from the
  header index for those files; the bar repaints only when a pixel changes: ~1 a second).
  What is left is libmpv's architecture. With d3d11va mpv runs four FFmpeg frame threads (`vd-lavc-threads=1`
  didn't remove them) and hands every frame across demux → decoder → core → vo threads, where
  DirectShow pushes each sample through splitter, decoder and renderer on one thread. Options measured: `vo=gpu`
  5.4 %, `profile=fast` 5.6 %, `d3d11-flip=no` 5.4 %, `vo=gpu` + `d3d11-flip=no` 5.0 %, `gpu-dumb-mode` 6.0 %,
  `swapchain-depth=1` and `video-sync=desync` no change, `hwdec=nvdec` (zero-copy) is unavailable in this libmpv build
  and falls back to software decoding (99 %). None is the default: the old renderer and bitblt presentation save ~1 %
  of one core but cost quality (HDR) and GPU/DWM work.
  Put them in `mpv_options` in fastplay.ini if you want them.
- MPC-HC test copies took the foreground at start-up even with `/nofocus` and without inherited foreground rights
  (activating a hidden modeless dialog). fpbench therefore launches every player under a debugger and patches the
  user32/win32u focus and input exports before any player code runs (see `PatchFocusAndDetach`), with
  `_NO_DEBUG_HEAP=1` (otherwise the debug heap made start-up ~900 ms slower), and kills a player that still takes
  the foreground.

Re-run: `powershell -NoProfile -File tools\bench\run-bench.ps1 -WarmFile <big.mp4> -ColdFiles <a>,<b>,...`
(cold files must be ones nothing has read since boot; each is used once). Raw CSVs and the sample-region frames
of every detection go to `bench\results`.
