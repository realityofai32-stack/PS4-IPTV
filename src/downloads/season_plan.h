// Whole-season downloads on top of the normal queue (download_manager.h): every episode stays its own download with
// its own file, state, retries and entry in Downloads. This only counts a season's episodes and applies one action
// to all of them. No second engine, no second queue: still one transfer at a time, paused during playback.

#ifndef PS4IPTV_DOWNLOADS_SEASON_PLAN_H
#define PS4IPTV_DOWNLOADS_SEASON_PLAN_H

#include <string>
#include <vector>

#include "download_manager.h"

namespace dl {

    struct SeasonStatus {
        int total = 0;            // the season's episodes (a repeated id counts once)
        int missing = 0;          // not in Downloads
        int completed = 0;
        int running = 0;          // queued, downloading or waiting for the network
        int paused = 0;           // includes the ones that can only start again from 0 (restartNeeded)
        int failed = 0;
        int restartNeeded = 0;    // the user decides about those per episode (confirmRestart)
        int64_t doneBytes = 0;    // on the disk, finished or not
        std::vector<std::string> unfinished;   // keys of everything in Downloads that is not completed
        std::vector<std::string> active;       // keys of `running`

        // something the "download" action would add or queue again
        bool canQueue() const { return missing + paused + failed - restartNeeded > 0; }
    };

    SeasonStatus seasonStatus(const std::vector<Item> &items, const LiveProgress &live, const std::string &profileId,
                              const std::vector<std::string> &episodeIds);

    struct SeasonQueued {
        int added = 0;
        int resumed = 0;          // paused / failed ones queued again
        bool noSpace = false;     // stopped there: the rest was not added
        bool noProfile = false;
    };

    // Queues the episodes in order. Completed, queued and running ones are left alone; ones that would have to start
    // again from 0 are left for the user. Stops at the first episode refused for space or a missing profile: what
    // was queued before it stays queued.
    SeasonQueued queueSeason(DownloadManager &manager, const std::vector<Item> &episodes);
}

#endif // PS4IPTV_DOWNLOADS_SEASON_PLAN_H
