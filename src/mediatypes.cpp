#include "mediatypes.h"
#include "util.h"
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <map>
#include <sstream>

namespace mediatypes {

// MPC-HC's list (src/mpc-hc/MediaFormats.cpp, CMediaFormats::UpdateData), less what libmpv can't play: MIDI, Audio CD
// tracks (.cda), DirectShow Media (.dsm .dsv .dsa .dss) and OptimFROG (.ofr .ofs). Plus a few raw streams FastPlay
// already stepped through (hevc h264 y4m), GIF, tracker music (libopenmpt) and JVC / Panasonic / Canon camcorder files.
// .mod is both of the last two; libmpv tells them apart by content.
const std::vector<Category>& Categories() {
    static const std::vector<Category> list = {
        {L"AVI", L"avi", Kind::Video, true},
        {L"MPEG", L"mpg mpeg mpe m1v m2v mpv2 mp2v pva evo m2p", Kind::Video, true},
        {L"MPEG-TS", L"ts tp trp m2t m2ts mts rec ssif", Kind::Video, true},
        {L"DVD-Video", L"vob ifo", Kind::Video, true},
        {L"Matroska", L"mkv mk3d", Kind::Video, true},
        {L"WebM", L"webm", Kind::Video, true},
        {L"MP4", L"mp4 m4v mp4v mpv4 hdmov", Kind::Video, true},
        {L"QuickTime", L"mov", Kind::Video, true},
        {L"3GP", L"3gp 3gpp 3g2 3gp2", Kind::Video, true},
        {L"Flash Video", L"flv f4v", Kind::Video, true},
        {L"Ogg Media", L"ogm ogv", Kind::Video, true},
        {L"Real Media", L"rm rmvb ram", Kind::Video, true},
        {L"Windows Media Video", L"wmv wmp wm asf", Kind::Video, true},
        {L"Smacker/Bink Video", L"smk bik", Kind::Video, true},
        {L"FLIC Animation", L"fli flc flic", Kind::Video, true},
        {L"Indeo Video Format", L"ivf", Kind::Video, true},
        {L"Other", L"divx amv mxf dv dav", Kind::Video, true},
        {L"Raw video streams", L"hevc h264 y4m", Kind::Video, true},
        {L"GIF", L"gif", Kind::Video, false},
        {L"Blu-ray playlist", L"mpls bdmv", Kind::Video, true},
        {L"3GPP Audio", L"3ga", Kind::Audio, true},
        {L"AC-3", L"ac3", Kind::Audio, true},
        {L"DTS/DTS-HD", L"dts dtshd dtsma", Kind::Audio, true},
        {L"AIFF", L"aif aifc aiff", Kind::Audio, true},
        {L"Apple Lossless", L"alac", Kind::Audio, true},
        {L"AMR", L"amr", Kind::Audio, true},
        {L"Monkey's Audio", L"ape apl", Kind::Audio, true},
        {L"AU/SND", L"au snd", Kind::Audio, true},
        {L"FLAC", L"flac", Kind::Audio, true},
        {L"MPEG-4 Audio", L"m4a m4b m4r aac", Kind::Audio, true},
        {L"Matroska audio", L"mka", Kind::Audio, true},
        {L"MP3", L"mp3", Kind::Audio, true},
        {L"MPEG audio", L"mpa mp2 m1a m2a", Kind::Audio, true},
        {L"Musepack", L"mpc", Kind::Audio, true},
        {L"Ogg Vorbis", L"ogg oga", Kind::Audio, true},
        {L"Opus", L"opus", Kind::Audio, true},
        {L"Real Audio", L"ra", Kind::Audio, true},
        {L"TAK", L"tak", Kind::Audio, true},
        {L"True Audio", L"tta", Kind::Audio, true},
        {L"WAV", L"wav", Kind::Audio, true},
        {L"Windows Media Audio", L"wma", Kind::Audio, true},
        {L"WavPack", L"wv", Kind::Audio, true},
        {L"WebM audio", L"weba", Kind::Audio, true},
        {L"Other audio", L"aob mlp thd mpl spx caf dsf eac3", Kind::Audio, true},
        {L"Tracker music",
         L"mod xm s3m it mptm mo3 mtm stm med okt 669 far ult umx amf ams dbm dmf gdm imf j2b mdl mt2 nst plm psm ptm stk",
         Kind::Audio, true},
        {L"Camcorder video", L"mod tod", Kind::Video, true},
        {L"Playlist", L"asx m3u m3u8 pls wvx wax wmx mpcpl", Kind::Playlist, true},
        {L"Cue sheet", L"cue", Kind::Playlist, true},
        {L"Shockwave Flash", L"swf", Kind::Video, true},
        {L"RAR archive", L"rar", Kind::Archive, false},
        {L"AviSynth script", L"avs", Kind::Video, false},
    };
    return list;
}

namespace {

std::vector<std::wstring> Split(const wchar_t* exts) {
    std::vector<std::wstring> out;
    std::wistringstream in(exts);
    for (std::wstring e; in >> e;) out.push_back(e);
    return out;
}

const Category* Find(const std::wstring& ext) {
    if (ext.empty()) return nullptr;
    static const std::map<std::wstring, const Category*> byExt = [] {
        std::map<std::wstring, const Category*> m;
        for (const auto& c : Categories())
            for (const auto& e : Split(c.exts)) m.emplace(e, &c);
        return m;
    }();
    auto it = byExt.find(ext);
    return it == byExt.end() ? nullptr : it->second;
}

std::wstring Patterns(const wchar_t* exts) {
    std::wstring p;
    for (const auto& e : Split(exts)) p += (p.empty() ? L"*." : L";*.") + e;
    return p;
}

bool IsUrl(const std::wstring& s) { return s.find(L"://") != std::wstring::npos; }

// Playlist text: UTF-16 or UTF-8 by byte-order mark, else UTF-8 when it is valid UTF-8, else the ANSI code page
// (old M3U files from Winamp days).
std::wstring Decode(const std::string& b) {
    auto convert = [](UINT cp, const char* p, int n, DWORD flags) {
        std::wstring w;
        int len = MultiByteToWideChar(cp, flags, p, n, nullptr, 0);
        if (len <= 0) return w;
        w.resize(len);
        MultiByteToWideChar(cp, flags, p, n, w.data(), len);
        return w;
    };
    if (b.size() >= 2 && (uint8_t)b[0] == 0xFF && (uint8_t)b[1] == 0xFE)
        return std::wstring((const wchar_t*)(b.data() + 2), (b.size() - 2) / 2);
    if (b.size() >= 2 && (uint8_t)b[0] == 0xFE && (uint8_t)b[1] == 0xFF) {
        std::wstring w;
        for (size_t i = 2; i + 1 < b.size(); i += 2) w.push_back((wchar_t)(((uint8_t)b[i] << 8) | (uint8_t)b[i + 1]));
        return w;
    }
    size_t skip = b.size() >= 3 && (uint8_t)b[0] == 0xEF && (uint8_t)b[1] == 0xBB && (uint8_t)b[2] == 0xBF ? 3 : 0;
    const char* p = b.data() + skip;
    int n = (int)(b.size() - skip);
    if (n <= 0) return L"";
    std::wstring w = convert(CP_UTF8, p, n, MB_ERR_INVALID_CHARS);
    return w.empty() ? convert(CP_ACP, p, n, 0) : w;
}

std::vector<std::wstring> Lines(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::wistringstream in(text);
    for (std::wstring l; std::getline(in, l);) {
        l = util::Trim(l);  // also drops the \r of CRLF files
        if (!l.empty()) out.push_back(l);
    }
    return out;
}

int HexDigit(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    c = (wchar_t)std::towlower(c);
    return c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
}

// file:///C:/a%20b.mp4 -> C:\a b.mp4 (percent escapes are UTF-8 bytes).
std::wstring FileUrlToPath(const std::wstring& url) {
    std::wstring rest = url.substr(7);  // after "file://"
    if (rest.size() > 2 && rest[0] == L'/' && rest[2] == L':') rest.erase(0, 1);  // /C:/... -> C:/...
    else if (!rest.empty() && rest[0] != L'/') rest = L"//" + rest;              // file://server/share -> \\server\share
    std::string bytes;
    for (size_t i = 0; i < rest.size(); i++) {
        if (rest[i] == L'%' && i + 2 < rest.size() && HexDigit(rest[i + 1]) >= 0 && HexDigit(rest[i + 2]) >= 0) {
            bytes.push_back((char)(HexDigit(rest[i + 1]) * 16 + HexDigit(rest[i + 2])));
            i += 2;
        } else {
            bytes += util::Utf8(std::wstring(1, rest[i] == L'/' ? L'\\' : rest[i]));
        }
    }
    return util::Wide(bytes);
}

std::wstring Resolve(const std::wstring& base, std::wstring entry) {
    entry = util::Trim(entry);
    if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"') entry = entry.substr(1, entry.size() - 2);
    if (entry.empty()) return entry;
    if (util::Lower(entry.substr(0, 7)) == L"file://") return FileUrlToPath(entry);
    if (IsUrl(entry)) return entry;
    std::replace(entry.begin(), entry.end(), L'/', L'\\');
    bool absolute = (entry.size() > 1 && entry[1] == L':') || entry.rfind(L"\\\\", 0) == 0;
    if (!absolute && !entry.empty() && entry[0] == L'\\') return util::FullPath(base.substr(0, 2) + entry);  // drive root
    return util::FullPath(absolute ? entry : base + L"\\" + entry);
}

std::wstring XmlUnescape(std::wstring s) {
    static const std::pair<const wchar_t*, const wchar_t*> kRefs[] = {
        {L"&lt;", L"<"}, {L"&gt;", L">"}, {L"&quot;", L"\""}, {L"&apos;", L"'"}, {L"&amp;", L"&"}};
    for (const auto& [from, to] : kRefs)
        for (size_t p = 0; (p = s.find(from, p)) != std::wstring::npos; p += wcslen(to)) s.replace(p, wcslen(from), to);
    return s;
}

// M3U / M3U8: one entry per line, # lines are comments or #EXTINF details.
std::vector<std::wstring> ParseM3u(const std::wstring& text, const std::wstring& base) {
    std::vector<std::wstring> out;
    for (const auto& l : Lines(text))
        if (l[0] != L'#') out.push_back(Resolve(base, l));
    return out;
}

// PLS: File1=..., File2=... (in number order).
std::vector<std::wstring> ParsePls(const std::wstring& text, const std::wstring& base) {
    std::map<int, std::wstring> byIndex;
    for (const auto& l : Lines(text)) {
        if (util::Lower(l.substr(0, 4)) != L"file") continue;
        size_t eq = l.find(L'=');
        if (eq == std::wstring::npos) continue;
        int n = _wtoi(l.substr(4, eq - 4).c_str());
        if (n > 0) byIndex[n] = Resolve(base, l.substr(eq + 1));
    }
    std::vector<std::wstring> out;
    for (auto& [n, p] : byIndex) out.push_back(p);
    return out;
}

// ASX / WVX / WAX / WMX (Windows Media metafiles): every <ref href="..."> in order.
std::vector<std::wstring> ParseAsx(const std::wstring& text, const std::wstring& base) {
    std::vector<std::wstring> out;
    std::wstring lower = util::Lower(text);
    for (size_t p = 0; (p = lower.find(L"<ref", p)) != std::wstring::npos; p += 4) {
        size_t end = lower.find(L'>', p);
        if (end == std::wstring::npos) break;
        size_t h = lower.find(L"href", p);
        if (h == std::wstring::npos || h > end) continue;
        size_t q = lower.find_first_of(L"\"'", h);
        if (q == std::wstring::npos || q > end) continue;
        size_t close = lower.find(lower[q], q + 1);
        if (close == std::wstring::npos) break;
        out.push_back(Resolve(base, XmlUnescape(text.substr(q + 1, close - q - 1))));
    }
    return out;
}

// MPC-HC playlist: "MPCPLAYLIST", then "N,key,value" lines; items in the order their "type" line first appears,
// each playing its first "filename".
std::vector<std::wstring> ParseMpcpl(const std::wstring& text, const std::wstring& base) {
    auto lines = Lines(text);
    if (lines.empty() || lines[0] != L"MPCPLAYLIST") return {};
    std::vector<int> order;
    std::map<int, std::wstring> file;
    for (size_t i = 1; i < lines.size(); i++) {
        size_t a = lines[i].find(L','), b = a == std::wstring::npos ? a : lines[i].find(L',', a + 1);
        if (b == std::wstring::npos) continue;
        int n = _wtoi(lines[i].substr(0, a).c_str());
        if (n <= 0) continue;
        std::wstring key = lines[i].substr(a + 1, b - a - 1), value = lines[i].substr(b + 1);
        if (key == L"type" && std::find(order.begin(), order.end(), n) == order.end()) order.push_back(n);
        if (key == L"filename" && !file.count(n)) file[n] = Resolve(base, value);
    }
    std::vector<std::wstring> out;
    for (int n : order)
        if (file.count(n)) out.push_back(file[n]);
    return out;
}

std::vector<std::wstring> Read(const std::wstring& path, int depth) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::string bytes;
    char buf[64 * 1024];
    while (bytes.size() < (16u << 20) && f.read(buf, sizeof buf).gcount() > 0) bytes.append(buf, (size_t)f.gcount());
    std::wstring text = Decode(bytes), base = util::DirName(util::FullPath(path)), ext = ExtOf(path);
    std::vector<std::wstring> entries;
    if (ext == L"pls") entries = ParsePls(text, base);
    else if (ext == L"asx" || ext == L"wvx" || ext == L"wax" || ext == L"wmx") entries = ParseAsx(text, base);
    else if (ext == L"mpcpl") entries = ParseMpcpl(text, base);
    else entries = ParseM3u(text, base);
    std::vector<std::wstring> out;
    for (auto& e : entries) {
        if (e.empty()) continue;
        if (depth < 4 && !IsUrl(e) && IsPlaylistFile(e)) {
            auto inner = Read(e, depth + 1);
            out.insert(out.end(), inner.begin(), inner.end());
        } else {
            out.push_back(std::move(e));
        }
    }
    return out;
}

}  // namespace

std::wstring ExtOf(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.'), slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    return util::Lower(path.substr(dot + 1));
}

bool IsMedia(const std::wstring& path) {
    const Category* c = Find(ExtOf(path));
    return c && (c->kind == Kind::Video || c->kind == Kind::Audio);
}

bool IsPlaylistFile(const std::wstring& path) {
    std::wstring e = ExtOf(path);
    const Category* c = Find(e);
    return c && c->kind == Kind::Playlist && e != L"cue";
}

std::vector<std::wstring> Exts(Kind kind, bool associableOnly) {
    std::vector<std::wstring> out;
    for (const auto& c : Categories())
        if (c.kind == kind && (c.associate || !associableOnly))
            for (auto& e : Split(c.exts))
                if (Find(e) == &c) out.push_back(e);
    return out;
}

CutFormat FormatForCut(const std::wstring& path, const std::string& demuxer, bool hasVideo) {
    // Every extension in the table that ffmpeg has no writer for (checked against ffmpeg 7.0), tracker music aside.
    static const std::vector<std::wstring> unknown = Split(
        L"3ga 3gp2 3gpp alac aob ape apl bdmv bik dav divx dsf dtshd dtsma evo flc fli flic hdmov ifo m1a m2p m4r mk3d "
        L"mod mp2v mp4v mpc mpe mpl mpls mpv2 mpv4 ogm pva ram rec rmvb smk snd ssif tak tod tp trp weba wm wmp");
    std::wstring ext = ExtOf(path);
    auto from = [&](const char* name) { return demuxer.find(name) != std::string::npos; };
    if (from("openmpt")) return {L"flac", false};
    if (std::find(unknown.begin(), unknown.end(), ext) == unknown.end()) return {ext, true};
    if (from("mpegts")) return {L"ts", true};
    if (from("mpegvideo")) return {L"m2v", true};
    if (from("mpeg")) return {L"mpg", true};
    if (from("matroska") || from("mkv")) return {hasVideo ? L"mkv" : L"mka", true};
    if (from("mp4")) return {hasVideo ? L"mp4" : L"m4a", true};
    if (from("asf")) return {hasVideo ? L"wmv" : L"wma", true};
    if (from("ogg")) return {hasVideo ? L"ogv" : L"ogg", true};
    if (from("avi")) return {L"avi", true};
    if (from("mp3")) return {L"mpa", true};
    if (from("dts")) return {L"dts", true};
    if (demuxer == "au") return {L"au", true};
    return {hasVideo ? L"mkv" : L"flac", false};
}

const wchar_t* OpenFilter() {
    static const std::wstring filter = [] {
        std::wstring all, video, audio, lists, each;
        auto add = [](std::wstring& to, const std::wstring& p) { to += (to.empty() ? L"" : L";") + p; };
        for (const auto& c : Categories()) {
            std::wstring p = Patterns(c.exts);
            add(all, p);
            if (c.kind == Kind::Video) add(video, p);
            if (c.kind == Kind::Audio) add(audio, p);
            if (c.kind == Kind::Playlist) add(lists, p);
            each += std::wstring(c.name) + L" (" + p + L")" + L'\0' + p + L'\0';
        }
        std::wstring f;
        f += std::wstring(L"Media files (all types)") + L'\0' + all + L'\0';
        f += std::wstring(L"Video files") + L'\0' + video + L'\0';
        f += std::wstring(L"Audio files") + L'\0' + audio + L'\0';
        f += std::wstring(L"Playlists") + L'\0' + lists + L'\0';
        f += each;
        f += std::wstring(L"All files (*.*)") + L'\0' + L"*.*" + L'\0';
        return f;  // the string's own terminator ends the list (double NUL)
    }();
    return filter.c_str();
}

std::vector<std::wstring> ReadPlaylist(const std::wstring& path) { return Read(path, 0); }

std::vector<std::wstring> ExpandPlaylists(const std::vector<std::wstring>& files) {
    std::vector<std::wstring> out;
    for (const auto& f : files) {
        if (IsUrl(f) || !IsPlaylistFile(f)) {
            out.push_back(f);
            continue;
        }
        auto entries = ReadPlaylist(f);
        out.insert(out.end(), entries.begin(), entries.end());
    }
    return out;
}

}  // namespace mediatypes
