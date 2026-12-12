// A search for an episode (host-testable): the series name and the season / episode written after it, in the forms
// people type - "dark s01e03", "Dark S1 E3", "dark 1x03", "dark season 1 episode 3", "dark sezon 1 bölüm 3",
// "dark 1. sezon 3. bölüm", "dark s02" (a season). Without them the whole text is the title.

#ifndef PS4IPTV_IPTV_EPISODE_QUERY_H
#define PS4IPTV_IPTV_EPISODE_QUERY_H

#include <string>

namespace epquery {

    struct Query {
        std::string title;   // what to search for (the series name)
        int season = 0;      // 0 = not given
        int episode = 0;     // 0 = not given (a season alone: season > 0, episode 0)
    };

    Query parse(const std::string &text);
}

#endif // PS4IPTV_IPTV_EPISODE_QUERY_H
