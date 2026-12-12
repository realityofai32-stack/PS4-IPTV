// NG24 diagnostic: what the first subtitle picture of a film costs on the console, and how much heap the app uses.
//
// The NG23 console Validation (Full) failed play-sub-standby: one 46 ms video render at the moment the hidden track
// was shown. Within the same run the first text-subtitle render of each step grew 8.9 -> 26.4 -> 40.3 -> 46.4 -> 128.6
// ms (NG19 / NG20 Full runs: 30-47 ms, Quick runs 7-13 ms). On the PC the identical mpv / libass / FreeType / sd_ass
// code takes 0.4-1.7 ms for that picture and nothing accumulates over a dozen films (tests/v7-ng24/
// sub_render_timing.cpp). What is slow on the console is not known: this counts it.
//
// The link wraps (CMakeLists.txt) time these calls, which mpv and libass make inside mpv_render_context_render:
//   sub_get_bitmaps   mpv's subtitle picture for one frame (libass + packing the bitmaps)
//   ass_render_frame  libass alone, with the thread's CPU time when the kernel gives it (CPU work vs waiting)
//   FT_New_Face       a font file opened from disk (libass opens the default font, subfont.ttf, by its path when
//                     it first needs a glyph; the fonts folder is read into memory by mpv on its own thread)
//   FT_New_Memory_Face  a font opened from memory
//   ass_set_fonts_dir / ass_set_fonts  the fonts folder of a new track's library (served from memory when kept,
//                     subtitle_font_cache.h Folder) and the time libass's font set-up takes
// NG26-FIX2: the FT_New_Face wrap also serves the default font from memory (player/subtitle_font_cache.h): a request
// for <config-dir>/subfont.ttf whose bytes are kept is opened with FT_New_Memory_Face (counted as "default font from
// memory", not as a file); every other path, and that one before its bytes are kept, opens the file as before.
// and the libc heap's own figures (OpenOrbis malloc = one sceLibcMspace; its handle is taken when it is created).
// Two clock reads per call; nothing is written while it plays.

#ifndef PS4IPTV_PLAYER_SUBTITLE_PROBE_H
#define PS4IPTV_PLAYER_SUBTITLE_PROBE_H

#include <string>

namespace subprobe {

    struct Stats {
        unsigned long long gets = 0;        // sub_get_bitmaps calls
        double getMaxMs = 0;
        double getFirstMs = -1;             // the first call of the period
        unsigned long long renders = 0;     // ass_render_frame calls
        double renderMaxMs = 0;
        double renderMaxCpuMs = -1;         // the thread CPU time of that slowest call (-1: no thread clock)
        double renderFirstMs = -1;          // the first call that returned a picture (a line on screen)
        double renderSumMs = 0;
        unsigned long long fileFaces = 0;   // FT_New_Face
        double fileFaceMaxMs = 0;
        double fileFaceSumMs = 0;
        unsigned long long memoryFaces = 0; // FT_New_Memory_Face
        double memoryFaceMaxMs = 0;
        double memoryFaceSumMs = 0;
        unsigned long long keptFaces = 0;   // NG26-FIX2: FT_New_Face of the default font served from memory
        double keptFaceMaxMs = 0;
        unsigned long long fontSetups = 0;  // NG28-FIX1A: ass_set_fonts (a new track's fonts, the folder loaded in it)
        double fontSetupMaxMs = 0;
        unsigned long long folderFromMemory = 0, folderFromDisk = 0;   // NG28-FIX1A: ass_set_fonts_dir served / read
    };

    // a new period (Playback::open): the counters start again
    void reset();

    // the counters of this period (safe from any thread; values written by another thread may be one call behind)
    Stats peek();

    // one log line: "" when nothing was counted
    std::string describe(const Stats &s);

    struct Heap {
        bool known = false;          // false: not the console, or the heap's handle was not seen
        double inUseMb = 0;          // allocated now
        double maxInUseMb = 0;       // the most since the app started
        double systemMb = 0;         // taken from the system now
        double maxSystemMb = 0;
    };

    Heap heap();

    // "heap: in use 61.2 MB (most 90.4), from the system 96.0 MB (most 120.0)" or "heap: not known"
    std::string describe(const Heap &h);
}

#endif // PS4IPTV_PLAYER_SUBTITLE_PROBE_H
