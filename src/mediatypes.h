// The file types FastPlay opens: one table (MPC-HC's MediaFormats.cpp list) behind the Open dialog filter, Explorer
// registration and previous/next file in a folder, plus reading playlist files into a list of entries.
#pragma once
#include <string>
#include <vector>

namespace mediatypes {

enum class Kind { Video, Audio, Playlist, Archive };

struct Category {
    const wchar_t* name;  // shown in the Open dialog's filter list
    const wchar_t* exts;  // space-separated, lower case, no dots (one listed twice belongs to the first)
    Kind kind;
    bool associate;       // offered to Explorer ("Open with", Default apps); MPC-HC leaves RAR and AviSynth out
};

const std::vector<Category>& Categories();

// Lower-case extension without the dot ("" when there is none).
std::wstring ExtOf(const std::wstring& path);
// Video or audio: what previous/next file steps through in a folder.
bool IsMedia(const std::wstring& path);
// A playlist FastPlay reads itself (M3U, PLS, ASX, MPC-HC playlist). Cue sheets go to mpv, which plays them with
// their tracks as chapters.
bool IsPlaylistFile(const std::wstring& path);
// Every extension of a kind (Explorer registration), only the associable ones when `associableOnly`.
std::vector<std::wstring> Exts(Kind kind, bool associableOnly);
// The extension (no dot) for a lossless cut of `path` that keeps its format. ffmpeg picks the container by extension
// and doesn't know every one FastPlay opens, so those get the plain one of the same container (.mod camcorder video ->
// mpg, .mk3d -> mkv). Audio ffmpeg has no writer for (tracker music, APE, ...) becomes FLAC. `demuxer` is ffprobe's
// format_name or mpv's file-format; `sameContainer` says whether the result may take the source's place.
struct CutFormat {
    std::wstring ext;
    bool sameContainer;
};
CutFormat FormatForCut(const std::wstring& path, const std::string& demuxer, bool hasVideo);
// GetOpenFileName filter: all media, video, audio, playlists, then each category, then all files.
const wchar_t* OpenFilter();

// The entries of a playlist file, in order: relative paths resolved against its folder, file:// URLs turned into
// paths, other URLs as they are. Playlists inside playlists are expanded too (a few levels deep). Empty when the
// file can't be read or lists nothing.
std::vector<std::wstring> ReadPlaylist(const std::wstring& path);
// `files` with every playlist file replaced by its entries (one that lists nothing is dropped).
std::vector<std::wstring> ExpandPlaylists(const std::vector<std::wstring>& files);

}  // namespace mediatypes
