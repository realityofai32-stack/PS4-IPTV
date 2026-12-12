// Internet Archive films as a built-in add-on (host-testable, no networking here): public-domain and
// Creative Commons films that play on the console without a subscription, a server or an account.
//
// The add-on lives in the app: its address is v7://archive.org/manifest.json and the Stremio service answers its
// requests by asking archive.org's documented public APIs and translating the answers into the add-on protocol, so
// the rest of the app (catalogs, details, streams, search, the player) treats it like any other add-on.
//
//   catalog   https://archive.org/advancedsearch.php (collection + "licenseurl:*": only items whose uploader
//             declared a licence - Public Domain Mark, CC0, CC BY... - sorted by downloads or date; 50 per page)
//   search    the same with title:(words)
//   meta      https://archive.org/metadata/<identifier>: title, year, description, run time, subjects, licence
//   stream    the item's H.264 MP4 / Matroska files (largest per resolution, at most 1080p and 4 files), each with the
//             item's subtitle files (.srt / .vtt; ".asr.srt" are automatic English transcripts)
//
// Every catalog item is playable by construction (an item without a playable file has no stream and says so). The
// licence is shown with the details. Most items are classic films in standard definition.

#ifndef PS4IPTV_IPTV_ARCHIVE_ORG_H
#define PS4IPTV_IPTV_ARCHIVE_ORG_H

#include <string>

namespace archive {

    constexpr const char *MANIFEST = "v7://archive.org/manifest.json";
    constexpr const char *BASE = "v7://archive.org";
    constexpr const char *ID_PREFIX = "ia:";
    constexpr int PAGE = 50;

    // the address belongs to the built-in add-on
    bool isInternal(const std::string &url);

    // the add-on's manifest (Stremio JSON)
    std::string manifestJson();

    // what an add-on request needs from archive.org
    struct Plan {
        enum class Kind {
            None,        // not a request this add-on answers
            Manifest,
            Catalog,     // fetch `url` (advanced search), then catalogJson
            Meta,        // fetch `url` (metadata), then metaJson
            Stream       // fetch `url` (metadata), then streamsJson
        };
        Kind kind = Kind::None;
        std::string url;
        std::string identifier;   // meta / stream: the archive item
    };

    // requestUrl: v7://archive.org/<resource>/<type>/<id>[/<extra>].json
    Plan plan(const std::string &requestUrl);

    // archive.org answers -> add-on answers; "" when the answer is not readable
    std::string catalogJson(const std::string &advancedSearchBody);

    std::string metaJson(const std::string &metadataBody, const std::string &identifier);

    std::string streamsJson(const std::string &metadataBody, const std::string &identifier);

    // "Public Domain Mark 1.0", "CC0 1.0", "CC BY-SA 3.0" ... ("" for other addresses)
    std::string licenceName(const std::string &licenceUrl);
}

#endif // PS4IPTV_IPTV_ARCHIVE_ORG_H
