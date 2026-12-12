// Which file of a torrent plays (host-testable). A torrent can hold one film, a film with extras and samples, or a
// whole season. In this order:
//   1. the file the source names (Stremio's fileIdx), when it exists and is a video
//   2. the file the source names by name (behaviorHints.filename), when exactly one file has that name
//   3. an episode: the video files whose names / folders say that season and episode ("S01E02", "s1.e2", "1x02",
//      "Season 1/…E02…", "S01E01E02" and "S01E01-E03" cover several); the largest of them
//   4. a film: the largest video file, samples and extras excluded when a larger video exists
// Nothing chosen (no video file): index -1, with the reason. Subtitle files next to the video are listed too: a
// torrent's own subtitles are offered as subtitle tracks.

#ifndef PS4IPTV_TORRENT_FILE_PICK_H
#define PS4IPTV_TORRENT_FILE_PICK_H

#include <cstdint>
#include <string>
#include <vector>

namespace torrent {

    struct FileEntry {
        std::string path;        // inside the torrent, '/' separated
        int64_t size = 0;
        bool pad = false;        // a BEP 47 padding file (never chosen)
    };

    struct Want {
        int fileIdx = -1;        // the source's index (-1 = none)
        std::string filename;    // the source's file name ("" = none)
        int season = 0;          // an episode (season 0 = specials when episode > 0)
        int episode = 0;         // 0 = a film
    };

    struct Choice {
        enum class Reason {
            SourceIndex,         // 1
            SourceName,          // 2
            Episode,             // 3
            Largest,             // 4
            NoVideo,             // nothing to play in it
            EpisodeMissing       // an episode was wanted and no file says it (the largest video is NOT played)
        };
        int index = -1;
        Reason reason = Reason::NoVideo;
    };

    // .mkv .mp4 .m4v .avi .mov .ts .m2ts .mts .webm .wmv .mpg .mpeg .flv .ogv .vob .3gp .divx
    bool isVideo(const std::string &path);

    // .srt .ass .ssa .vtt .sub .idx .smi
    bool isSubtitle(const std::string &path);

    // a sample / trailer / extra by its name or folder ("sample", "trailer", "featurette", "extras", "behind the scenes")
    bool isExtra(const std::string &path);

    // the episodes a name says: S01E02, s1e2, S01.E02, 1x02 (not 1920x1080), "Season 1 Episode 2", a season folder
    // ("Season 01/", "S01/") with "E02" / "Episode 2" / " - 02 " in the file name; ranges and lists (S01E01-E03,
    // S01E01E02) give every episode. Returns pairs (season, episode); empty when it says none.
    std::vector<std::pair<int, int>> episodesIn(const std::string &path);

    Choice choose(const std::vector<FileEntry> &files, const Want &want);

    // the subtitle files that belong to the video file `index`: in its folder or a "Subs" / "Subtitles" folder below,
    // and for a season, only those whose name says the same episode (or no episode at all when the folder holds one
    // video). In the torrent's order.
    std::vector<int> subtitlesFor(const std::vector<FileEntry> &files, int index);
}

#endif // PS4IPTV_TORRENT_FILE_PICK_H
