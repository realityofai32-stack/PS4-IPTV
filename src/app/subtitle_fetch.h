// The downloader external subtitles use in the app (player/external_subtitles.h): network/http with the subtitle size
// cap, short timeouts and certificate verification. Kept out of the player module so its tests need no libcurl.

#ifndef PS4IPTV_APP_SUBTITLE_FETCH_H
#define PS4IPTV_APP_SUBTITLE_FETCH_H

#include "../player/external_subtitles.h"

namespace subfetch {

    // http(s) GET on the calling (worker) thread; errors are short technical texts without the address
    extsubs::Fetch http();
}

#endif // PS4IPTV_APP_SUBTITLE_FETCH_H
