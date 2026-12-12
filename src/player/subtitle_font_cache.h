// NG26-FIX2: the default subtitle font served to FreeType from memory (host-testable).
//
// libass 0.14 (no font provider on the PS4) opens mpv's default font, <config-dir>/subfont.ttf, by its path with
// FT_New_Face the first time a text subtitle needs a glyph: inside ass_render_frame, inside mpv_render_context_render,
// on V7's main (drawing) thread. FreeType then reads the file, and later each new glyph, from disk on that thread.
// The NG26-FIX1 console Full run measured what that costs when the disk is slow: the file open took 27.8 to 57.4 ms
// (0.6 ms in the NG25 and NG26 runs), the first subtitle picture 44 to 73 ms of which only 9.2 to 9.8 ms were CPU
// time, one video render 78 ms and a 100 ms main-loop pass: play-sub-standby dropped 4 pictures.
//
// The fix: the font's bytes are read once, off the main thread, into a buffer that lives as long as the app; the link
// wrap of FT_New_Face (player/subtitle_probe.cpp) hands FreeType exactly those bytes (FT_New_Memory_Face) when libass
// asks for that file. Same bytes, same face index: the same glyphs, metrics and font choices; only where FreeType reads
// them changes. Until the bytes are there (or when reading them failed) libass opens the file as before.

#ifndef PS4IPTV_PLAYER_SUBTITLE_FONT_CACHE_H
#define PS4IPTV_PLAYER_SUBTITLE_FONT_CACHE_H

#include <cstddef>
#include <string>
#include <vector>

namespace subfontcache {

    struct Font {
        std::string path;                     // normalized (see normalize())
        const unsigned char *data = nullptr;  // never freed: FreeType faces made of it may live until the app ends
        size_t size = 0;
    };

    // The path as a comparable string: repeated '/' collapsed, "/./" removed, no trailing '/'. Nothing on disk is
    // looked at (this runs on the drawing thread).
    std::string normalize(const std::string &path);

    // Reads the whole file (at most maxBytes) and keeps it for the rest of the run. The first font kept stays: a later
    // call only returns whether one is kept. Any thread; false with `error` set when nothing was kept.
    bool preload(const std::string &path, size_t maxBytes, std::string *error = nullptr);

    // The kept font when `path` names it, else nullptr. Lock-free (the drawing thread calls it from FT_New_Face).
    const Font *find(const char *path);

    // The kept font, if any (for the log and the report)
    const Font *kept();

    // NG28-FIX1A (from NG28-FIX2; the owner's NG28-FIX1 Full Validation, play-sub-sami: a 317 ms freeze when a subtitle file was
    // chosen during playback). mpv 0.34.1 makes a new libass library for every text subtitle track it starts
    // (sub/sd_ass.c init, on mpv's core thread) and hands it <config-dir>/fonts (sub/ass_mp.c mp_ass_init:
    // ass_set_fonts_dir). libass 0.14 then reads every file of that folder from disk inside ass_set_fonts
    // (load_fonts_from_dir: fopen + fread, then ass_add_font(library, file name, bytes)) before the track can play:
    // V7's three style fonts, 1.2 MB, while video and sound wait for the core thread. Its console times grew with the
    // disk's state: 15-68 ms (NG22-NG26-FIX1), 199 ms (NG27), 330 ms (NG28-FIX1), always before libass's "can't find
    // selected font provider" message, with the fonts themselves parsed in 0.1 ms each.
    //
    // The folder's fonts are read once, off the core thread, and the link wrap of ass_set_fonts_dir
    // (player/subtitle_probe.cpp) gives each new library exactly what load_fonts_from_dir would: ass_add_font(library,
    // file name, the same bytes), with no folder for libass to read. Only when the whole folder was kept (every file
    // read, none too large); otherwise libass reads the folder as before. V7 writes the folder once, at start-up,
    // before it is read (subfont::install).
    struct FolderFont {
        std::string name;                     // the file's name, as libass's readdir gives it
        const unsigned char *data = nullptr;  // never freed (as Font::data)
        size_t size = 0;
    };

    struct Folder {
        std::string path;                     // normalized
        std::vector<FolderFont> fonts;        // by name; files whose name starts with '.' are left out, as libass does
        size_t bytes = 0;
    };

    // Reads every file of `dir` (each at most maxBytesEach, all together at most maxTotal) and keeps them for the rest
    // of the run; nothing is kept when one of them cannot be read whole. The first folder kept stays. Any thread.
    bool preloadFolder(const std::string &dir, size_t maxBytesEach, size_t maxTotal, std::string *error = nullptr);

    // The kept folder when `dir` names it, else nullptr. Lock-free.
    const Folder *findFolder(const char *dir);

    const Folder *keptFolder();

    // preload(fontPath) and preloadFolder(folderPath) on one thread of its own (detached). Logs the results.
    void preloadInBackground(const std::string &fontPath, size_t maxBytes, const std::string &folderPath,
                             size_t maxFolderBytes);
}

#endif // PS4IPTV_PLAYER_SUBTITLE_FONT_CACHE_H
