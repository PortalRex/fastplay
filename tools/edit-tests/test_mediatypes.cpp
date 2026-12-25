// Console tests for src/mediatypes.cpp: the type table and the playlist readers.
//   tools\edit-tests\build-mediatypes.cmd   (builds and runs; temp files under bench\edit-tests\mediatypes, removed)
#include "../../src/mediatypes.h"
#include "../../src/util.h"
#include <algorithm>
#include <cstdio>
#include <fstream>

using namespace mediatypes;

static int g_fail = 0, g_pass = 0;
static std::wstring g_tmp;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (cond) g_pass++;                               \
        else {                                            \
            g_fail++;                                     \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

static std::string U(const std::wstring& w) { return util::Utf8(w); }

static std::wstring Write(const std::wstring& name, const std::string& bytes) {
    std::wstring p = g_tmp + L"\\" + name;
    std::ofstream(p, std::ios::binary) << bytes;
    return p;
}

static void Expect(const std::vector<std::wstring>& got, const std::vector<std::wstring>& want, const char* what) {
    bool same = got.size() == want.size();
    for (size_t i = 0; same && i < got.size(); i++) same = util::Lower(got[i]) == util::Lower(want[i]);
    CHECK(same, "%s: got %zu entries", what, got.size());
    if (!same)
        for (const auto& g : got) printf("    got: %s\n", U(g).c_str());
}

static void TestTable() {
    for (const wchar_t* f : {L"a.wav", L"A.WAV", L"x.flac", L"x.mkv", L"x.m2ts", L"x.aiff", L"x.aif", L"x.au", L"x.caf",
                             L"x.dsf", L"x.tak", L"x.mpc", L"x.ape", L"x.weba", L"x.m4b", L"x.bik", L"x.ivf", L"x.dav",
                             L"x.mk3d", L"x.evo", L"x.amr", L"x.eac3", L"x.vob", L"x.ifo", L"x.bdmv", L"x.y4m"})
        CHECK(IsMedia(f), "%s should be media", U(f).c_str());
    for (const wchar_t* f : {L"x.m3u", L"x.mpcpl", L"x.cue", L"x.rar", L"x.txt", L"x.srt", L"x.mid", L"x.cda", L"x.dsm",
                             L"noext", L"dir.mp4\\file"})
        CHECK(!IsMedia(f), "%s should not be media", U(f).c_str());
    for (const wchar_t* f : {L"x.m3u", L"x.M3U8", L"x.pls", L"x.asx", L"x.wvx", L"x.wax", L"x.wmx", L"x.mpcpl"})
        CHECK(IsPlaylistFile(f), "%s should be a playlist", U(f).c_str());
    CHECK(!IsPlaylistFile(L"x.cue") && !IsPlaylistFile(L"x.mp4"), "cue sheets go to mpv");
    auto audio = Exts(Kind::Audio, true), video = Exts(Kind::Video, true), video2 = Exts(Kind::Video, false);
    auto has = [](const std::vector<std::wstring>& v, const wchar_t* e) { return std::find(v.begin(), v.end(), e) != v.end(); };
    CHECK(has(audio, L"wav") && has(audio, L"flac") && has(audio, L"aiff") && !has(audio, L"mp4"), "audio exts");
    CHECK(has(video, L"mkv") && has(video, L"m2ts") && !has(video, L"avs") && !has(video, L"gif"), "associable video");
    CHECK(has(video2, L"avs") && has(video2, L"gif"), "all video");
    CHECK(Exts(Kind::Archive, true).empty() && Exts(Kind::Archive, false).size() == 1, "rar not associated");
    size_t total = 0;
    for (const auto& c : Categories()) total += std::count(c.exts, c.exts + wcslen(c.exts), L' ') + 1;
    CHECK(total == 124 - 10 + 4 + 28 + 2, "MPC-HC's 124 less 10 libmpv can't play, plus 4 raw/GIF, 28 tracker, 2 camcorder: %zu", total);
    // .mod is tracker music and camcorder video: in both filters, registered once.
    CHECK(IsMedia(L"X.MOD") && IsMedia(L"x.tod") && IsMedia(L"x.xm") && IsMedia(L"x.s3m"), "mod family");
    CHECK(has(audio, L"mod") && !has(video, L"mod") && has(video, L"tod"), "mod registered once");
    // The filter: pairs of NUL-terminated strings ending in an empty one.
    const wchar_t* f = OpenFilter();
    int parts = 0;
    bool wavInFirst = wcsstr(f + wcslen(f) + 1, L"*.wav") != nullptr;
    for (const wchar_t* p = f; *p; p += wcslen(p) + 1) parts++;
    CHECK(parts % 2 == 0 && parts == 2 * ((int)Categories().size() + 5), "filter parts %d", parts);
    CHECK(wcscmp(f, L"Media files (all types)") == 0 && wavInFirst, "filter starts with all media incl. wav");
}

static void TestPlaylists() {
    std::wstring a = g_tmp + L"\\a.mp4", sub = g_tmp + L"\\sub dir\\b.wav";
    // M3U: comments, relative, absolute, file URL with UTF-8 escapes, URL, CRLF, UTF-8 name.
    std::string m3u = "#EXTM3U\r\n#EXTINF:10,A\r\na.mp4\r\n\r\nsub dir/b.wav\r\n" + U(L"C:\\Media\\caf\u00e9.flac") +
                      "\r\nfile:///D:/My%20Videos/c%C3%A9.mkv\r\nhttps://example.com/live.m3u8\r\n";
    Expect(ReadPlaylist(Write(L"list.m3u8", m3u)),
           {a, sub, L"C:\\Media\\caf\u00e9.flac", L"D:\\My Videos\\c\u00e9.mkv", L"https://example.com/live.m3u8"}, "m3u8");
    // ANSI M3U (not valid UTF-8): falls back to the code page.
    std::string ansi = "Caf\xe9.mp3\n";
    auto an = ReadPlaylist(Write(L"ansi.m3u", ansi));
    CHECK(an.size() == 1 && an[0].find(L"Caf") != std::wstring::npos && an[0].back() == L'3', "ansi m3u");
    // UTF-16 with BOM.
    std::wstring w16 = L"\xFEFF" L"a.mp4\r\n";
    Expect(ReadPlaylist(Write(L"wide.m3u", std::string((const char*)w16.data() + 0, w16.size() * 2))), {a}, "utf-16 m3u");
    // PLS in number order.
    Expect(ReadPlaylist(Write(L"list.pls", "[playlist]\nFile2=sub dir\\b.wav\nTitle1=x\nFile1=a.mp4\nNumberOfEntries=2\n")),
           {a, sub}, "pls");
    // ASX with entities and both quote styles.
    Expect(ReadPlaylist(Write(L"list.asx",
                              "<ASX version=\"3.0\"><Entry><Ref HREF = 'a.mp4'/></Entry>"
                              "<entry><ref href=\"https://x.test/v?a=1&amp;b=2\" /></entry></ASX>")),
           {a, L"https://x.test/v?a=1&b=2"}, "asx");
    // MPC-HC playlist: items in "type" order, first filename each.
    Expect(ReadPlaylist(Write(L"list.mpcpl", "\xEF\xBB\xBFMPCPLAYLIST\r\n2,type,0\r\n2,filename,sub dir\\b.wav\r\n"
                                             "1,type,0\r\n1,filename,a.mp4\r\n1,label,A\r\n3,filename,orphan.mp4\r\n")),
           {sub, a}, "mpcpl");
    CHECK(ReadPlaylist(Write(L"bad.mpcpl", "not a playlist\n1,type,0\n1,filename,a.mp4\n")).empty(), "mpcpl header");
    // Nested playlists expand; a self-reference stops after a few levels.
    Write(L"inner.m3u", "a.mp4\n");
    Expect(ReadPlaylist(Write(L"outer.m3u", "inner.m3u\nsub dir\\b.wav\n")), {a, sub}, "nested");
    auto self = ReadPlaylist(Write(L"self.m3u", "self.m3u\na.mp4\n"));
    CHECK(!self.empty() && self.size() < 10, "self reference bounded (%zu)", self.size());
    // ExpandPlaylists keeps media and URLs, replaces playlists, drops empty ones.
    Write(L"empty.m3u", "#EXTM3U\n");
    Expect(ExpandPlaylists({L"C:\\x.mp4", g_tmp + L"\\list.pls", g_tmp + L"\\empty.m3u", L"https://h.test/a.m3u"}),
           {L"C:\\x.mp4", a, sub, L"https://h.test/a.m3u"}, "expand");
    CHECK(ReadPlaylist(g_tmp + L"\\missing.m3u").empty(), "missing file");
}

static void TestCutFormat() {
    struct Case { const wchar_t* path; const char* demuxer; bool video; const wchar_t* ext; bool same; };
    const Case cases[] = {
        {L"MOV001.MOD", "mpeg", true, L"mpg", true},        {L"MOV001.TOD", "mpegts", true, L"ts", true},
        {L"song.mod", "libopenmpt", false, L"flac", false}, {L"song.it", "libopenmpt", false, L"flac", false},
        {L"a.mk3d", "matroska,webm", true, L"mkv", true},   {L"a.mk3d", "mkv", true, L"mkv", true},
        {L"a.weba", "matroska,webm", false, L"mka", true},  {L"a.m4r", "mov,mp4,m4a,3gp,3g2,mj2", false, L"m4a", true},
        {L"a.hdmov", "mov,mp4,m4a,3gp,3g2,mj2", true, L"mp4", true},
        {L"a.mpv2", "mpegvideo", true, L"m2v", true},       {L"a.ape", "ape", false, L"flac", false},
        {L"a.bik", "bink", true, L"mkv", false},            {L"a.MP4", "mov,mp4,m4a,3gp,3g2,mj2", true, L"mp4", true},
        {L"a.wav", "wav", false, L"wav", true},             {L"noext", "matroska,webm", true, L"", true},
    };
    for (const auto& c : cases) {
        CutFormat f = FormatForCut(c.path, c.demuxer, c.video);
        CHECK(f.ext == c.ext && f.sameContainer == c.same, "%s (%s) -> %s", U(c.path).c_str(), c.demuxer, U(f.ext).c_str());
    }
}

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    g_tmp = L"H:\\Claude\\fastplay\\bench\\edit-tests\\mediatypes";
    CreateDirectoryW(L"H:\\Claude\\fastplay\\bench\\edit-tests", nullptr);
    CreateDirectoryW(g_tmp.c_str(), nullptr);
    TestTable();
    TestPlaylists();
    TestCutFormat();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_tmp + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((g_tmp + L"\\" + fd.cFileName).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(g_tmp.c_str());
    RemoveDirectoryW(L"H:\\Claude\\fastplay\\bench\\edit-tests");  // only when empty
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
