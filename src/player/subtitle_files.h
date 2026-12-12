// Subtitle files next to a video file (host-testable): which folder entries belong to a video, and what their names
// say (language, forced, hearing impaired).
//
// Matching covers mpv's own "exact" rule (sub-auto=exact, mpv 0.34 player/external_files.c), which V7 replaces
// because mpv cannot convert the text of such files (see subtitle_text.h): the subtitle's base name equals the
// video's, or continues it with dot-separated tags. Case is ignored for ASCII letters.
//   Movie.mkv  <-  Movie.srt, Movie.tr.srt, Movie.Turkish.forced.srt, Movie.en.sdh.ass, MOVIE.EN.VTT
//   Movie.mkv  <-  Movie.sup (Blu-ray pictures), Movie.en.idx + Movie.en.sub (VobSub: the .idx is the entry),
//                  Movie.smi (SAMI), Movie.txt (MPL2 / VPlayer / TMPlayer text, checked when it is read)
//   Movie.mkv  <-  not: Movie 2.srt, Other.srt, Movie.srt.bak, Movie.idx without its .sub, Movie.nfo

#ifndef PS4IPTV_PLAYER_SUBTITLE_FILES_H
#define PS4IPTV_PLAYER_SUBTITLE_FILES_H

#include <cstdint>
#include <string>
#include <vector>

namespace subfiles {

    // most sidecar files taken per video (a folder with 40 languages loads the first 16, exact name first)
    constexpr size_t MAX_SIDECARS = 16;

    // srt, ass, ssa, vtt, sub (MicroDVD or SubViewer text; a binary VobSub .sub is refused when it is read), smi,
    // sami, txt, and the picture formats sup and idx
    bool isSubtitleName(const std::string &fileName);

    // sup (Blu-ray PGS) and idx (VobSub, with its .sub next to it): pictures, handed to mpv as they are (NG19)
    bool isPictureName(const std::string &fileName);

    // the language a file name tag names ("tr", "tur", "Turkish", "türkçe", "pt-BR") as an ISO 639-2/T code;
    // "" when the tag is not a language ("forced", "1080p", "2")
    std::string languageOfTag(const std::string &tag);

    struct Sidecar {
        std::string name;      // the file's name in the video's folder
        std::string lang;      // from the name's tags, "" when none names a language
        bool forced = false;   // tag "forced"
        bool sdh = false;      // tag "sdh", "hi", "cc" (hearing impaired)
        bool exact = false;    // named exactly like the video (no tags)
        bool picture = false;  // sup / idx (isPictureName)
    };

    // the subtitle files among a folder's entries that belong to the video file `videoName` (a name, not a path):
    // exact names first, then by name; at most MAX_SIDECARS. A VobSub pair counts once, as its .idx (and an .idx
    // whose .sub is missing not at all).
    std::vector<Sidecar> match(const std::string &videoName, const std::vector<std::string> &folderEntries);

    // NG25: subtitle files on the USB drives, for "Load from USB" in the player (when a film's own subtitles cannot be
    // shown): the files at each drive's top and in its "Subtitles" / "subtitles" / "Altyazilar" / "altyazilar" folder,
    // newest first (a file just copied there comes first), at most `limit`. roots: "/usb0/" ... (trailing slash),
    // numbered 1.. in `numbers`.
    struct DriveFile {
        std::string path;      // the file
        std::string name;      // its name
        int drive = 0;         // the drive's number (USB 1 ...)
        std::string lang;      // from the name's tags ("Film.tr.srt"), "" when none
        int64_t mtime = 0;
    };

    std::vector<DriveFile> onDrives(const std::vector<std::string> &roots, const std::vector<int> &numbers, size_t limit);

    // the language tag of a subtitle file name ("Film.2019.tr.srt" -> "tur"), "" when none
    std::string languageOfName(const std::string &fileName);
}

#endif // PS4IPTV_PLAYER_SUBTITLE_FILES_H
