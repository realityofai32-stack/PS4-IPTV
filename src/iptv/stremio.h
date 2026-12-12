// Stremio add-ons (host-testable; no networking here). An add-on is a plain HTTP(S) JSON service
// (https://github.com/Stremio/stremio-addon-sdk/blob/master/docs/protocol.md); V7 uses one add-on per source, with
// no Stremio code, browser or runtime:
//
//   manifest   GET <addon>/manifest.json: name, resources, types, catalogs
//   catalog    GET <addon>/catalog/<type>/<id>[/skip=<n>].json -> {"metas":[...]}: Movies / Series lists; every
//              movie / series catalog is a category (catalogs that need a search word or another required value are
//              left out: there is nothing to list without it). At most MAX_PAGES pages per catalog, MAX_ITEMS titles.
//   meta       GET <addon>/meta/<type>/<id>.json -> {"meta":{...,"videos":[...]}}: details and a series' episodes
//   stream     GET <addon>/stream/<type>/<id>.json -> {"streams":[...]}: asked when a title plays. Only direct
//              http(s) addresses are used; torrents (infoHash), YouTube ids and "open in a browser" links are not
//              playable here and are skipped. proxyHeaders.request headers are sent with the stream's requests
//              (stream_facts.h); a stream asking for one that cannot be sent is skipped.
//   A movie's meta can name the video to ask streams for (behaviorHints.defaultVideoId), and a video can carry its
//   streams (videos[].streams): then no add-on is asked for that video, as the protocol says.
//
// A configured add-on carries its configuration (sometimes an API key) in its address: the address is never shown
// or logged in full (m3u::displayUrl: host and "manifest.json"). V7 bundles and suggests no add-on.

#ifndef PS4IPTV_IPTV_STREMIO_H
#define PS4IPTV_IPTV_STREMIO_H

#include <map>
#include <string>
#include <vector>

#include "models.h"
#include "stream_facts.h"
#include "../torrent/magnet.h"

namespace stremio {

    constexpr int MAX_CATALOGS = 20;     // catalogs listed per type
    constexpr int MAX_PAGES = 5;         // requests per catalog
    constexpr int MAX_ITEMS = 10000;     // titles per type

    // the protocol's content type of a movie / an episode ("movie" / "series")
    inline const char *contentType(bool episode) { return episode ? "series" : "movie"; }

    // the manifest address of what was entered: "stremio://" install links become https, a missing
    // "/manifest.json" is added. "" + error when it is not an http(s) address.
    std::string manifestUrl(const std::string &input, std::string &error);

    // the add-on's base address (the manifest address without "/manifest.json")
    std::string baseOf(const std::string &manifestUrl);

    struct Catalog {
        std::string type;      // "movie" / "series"
        std::string id;
        std::string name;
        bool pages = false;    // supports "skip"
        bool search = false;   // answers "search" (searchUrl)
    };

    constexpr size_t MAX_SEARCH_CATALOGS = 8;   // per add-on

    // a resource the manifest declares, with the types / id prefixes it answers for ("" lists: the manifest's own)
    struct Resource {
        std::string name;                       // "catalog", "meta", "stream", "subtitles" ...
        std::vector<std::string> types;
        std::vector<std::string> idPrefixes;
    };

    struct Manifest {
        std::string id;
        std::string name;
        std::string version;
        std::vector<Catalog> catalogs;   // movie / series catalogs that list without a required value
        std::vector<Catalog> searchCatalogs;   // movie / series catalogs that answer a search (search-only ones too)
        bool meta = false;               // offers details (meta)
        bool stream = false;             // offers streams
        bool subtitles = false;          // offers subtitles
        bool configurationRequired = false;
        std::vector<std::string> types;        // the manifest's own types / id prefixes (resources without lists use
        std::vector<std::string> idPrefixes;   // them; no prefixes = any id)
        std::vector<Resource> resources;
    };

    // false: not an add-on manifest
    bool parseManifest(const std::string &body, Manifest &out);

    // the add-on answers `resource` requests for this type and id (the resource's types / idPrefixes, else the
    // manifest's)
    bool answers(const Manifest &manifest, const std::string &resource, const std::string &type, const std::string &id);

    // a subtitles add-on with nothing to list or play (Stremio's OpenSubtitles v3, for example): it is never opened as
    // a source, its subtitles are asked for while a title from a Stremio source plays
    bool subtitlesOnly(const Manifest &manifest);

    // what is known about the file playing (a stream's behaviorHints), sent with subtitle requests
    struct VideoInfo {
        std::string filename;
        int64_t size = 0;
        std::string hash;
    };

    // GET <base>/subtitles/<type>/<videoId>[/<extra>].json; extra = filename / videoSize / videoHash when known
    std::string subtitlesUrl(const std::string &base, const std::string &type, const std::string &id,
                             const VideoInfo &video);

    // a result of a subtitles add-on ({id, url, lang, label?}; OpenSubtitles v3 also sends its release name, frame
    // rate and how it matched)
    struct Subtitle {
        std::string id;
        std::string url;          // http(s) only; never logged
        std::string lang;         // ISO 639-2 ("tur", "pob")
        std::string label;        // the add-on's label, else its release name ("" when neither)
        std::string release;      // release name (label or movieReleaseName): matched against the playing file
        int fpsMilli = 0;         // frame rate x1000 when the add-on says (0 = unknown)
        bool hashMatch = false;   // the add-on matched it by the file's hash
    };

    constexpr size_t MAX_SUBTITLES = 300;   // read per answer

    // an add-on's subtitles answer. NG28: an object without a list (or with "subtitles": null) is no subtitles for this
    // title, not a failure; why (when false): what the answer was instead (technical, for the log)
    bool parseSubtitles(const std::string &body, std::vector<Subtitle> &out, std::string *why = nullptr);

    // The add-on subtitles worth loading: by language (the order of `languages`; other languages are not loaded), in
    // a language a hash match first, then the most release-name tokens shared with the playing file ("1080p",
    // "web-dl", the group), then the add-on's order. At most `perLanguage` per language and `total` in all.
    std::vector<Subtitle> rankSubtitles(std::vector<Subtitle> list, const std::vector<std::string> &languages,
                                        const std::string &filename, size_t perLanguage, size_t total);

    std::string catalogUrl(const std::string &base, const Catalog &catalog, int skip);

    // GET <base>/catalog/<type>/<id>/search=<words>.json (the protocol's search: a catalog with the "search" extra)
    std::string searchUrl(const std::string &base, const Catalog &catalog, const std::string &query);

    std::string metaUrl(const std::string &base, const std::string &type, const std::string &id);

    std::string streamUrl(const std::string &base, const std::string &type, const std::string &id);

    // the category id of a catalog ("movie/top")
    std::string categoryId(const Catalog &catalog);

    // a meta's poster; NG28: none given and the id an IMDb title ("tt" + digits): Cinemeta's own poster address on
    // images.metahub.space (a still WebP or JPEG, decoded since NG28)
    std::string posterOf(const std::string &poster, const std::string &id);

    // a catalog page -> movies / series (titles without an id are skipped); count: titles on the page
    bool parseMovies(const std::string &body, const std::string &categoryId, std::vector<iptv::Movie> &out, int &count);

    bool parseSeries(const std::string &body, const std::string &categoryId, std::vector<iptv::Series> &out, int &count);

    bool parseMovieMeta(const std::string &body, iptv::MovieInfo &out);

    // a series' meta: details + episodes (videos) as seasons (season 0 = specials; sorted; videos without an id
    // skipped)
    bool parseSeriesMeta(const std::string &body, iptv::SeriesInfo &out);

    // a subtitle file listed with a stream (stream.subtitles[]: {id, url, lang, label?}); http(s) only
    struct SubtitleRef {
        std::string url;     // never logged
        std::string lang;    // ISO 639-2 as the add-on sends it ("tur"), or a free text
        std::string label;   // optional picker label ("Turkish [CC]")
    };

    constexpr size_t MAX_STREAM_SUBTITLES = 32;   // per stream

    struct Stream {
        std::string url;
        std::string userAgent;   // behaviorHints.proxyHeaders.request["User-Agent"]
        streamfacts::Headers headers;   // the other proxyHeaders.request headers: sent as they are, never logged
        std::string label;       // name / title, for the log (counts only) and the error text
        std::string name;        // the add-on's stream name (often the quality: "1080p")
        std::string description; // description / title (release name, size, languages)
        std::string filename;    // behaviorHints.filename: identifies the file for subtitle add-ons
        int64_t videoSize = 0;   // behaviorHints.videoSize (bytes)
        std::string videoHash;   // behaviorHints.videoHash (OpenSubtitles hash)
        std::string bingeGroup;  // behaviorHints.bingeGroup: streams of one release share it across episodes
        bool countryLimited = false;   // NG27: behaviorHints.countryWhitelist: only some countries may open it (the
                                       // console's country is not known: ranked a little lower, never hidden)
        std::vector<SubtitleRef> subtitles;
        // NG27: a torrent ({infoHash, fileIdx, sources} or a magnet link in url): url is then its canonical magnet
        // address (torrent/magnet.h: hash and file, no trackers), the trackers and peers are here
        torrent::Ref torrent;
        bool isTorrent() const { return torrent.valid(); }
    };

    struct Streams {
        std::vector<Stream> playable;   // direct http(s) addresses and torrents, in the add-on's order
        int skipped = 0;                // all of the ones below
        int skippedYouTube = 0;         // ytId: a YouTube video (YouTube's player is needed)
        int skippedExternal = 0;        // externalUrl: a page to open in a browser or another app
        int skippedOther = 0;           // Usenet (nzbUrl), archives (rar/zip/7z/tar), other schemes
        int skippedHeaders = 0;         // asks for request headers that cannot be sent safely
    };

    bool parseStreams(const std::string &body, Streams &out);

    // what a meta answer says about playing its videos
    struct MetaPlay {
        std::string defaultVideoId;                    // a movie: the video to ask streams for ("" = the movie's id)
        std::map<std::string, Streams> inlineStreams;  // video id -> the streams it lists itself (exclusive)
    };

    constexpr size_t MAX_INLINE_VIDEOS = 500;

    bool parseMetaPlay(const std::string &body, MetaPlay &out);

    // "120 min" / "1h 30min" / "2h" -> seconds (0 when unreadable)
    int runtimeSeconds(const std::string &runtime);

    // "2019", "2019-2021", "2019–" -> 2019 (0 when none)
    int yearOf(const std::string &releaseInfo);
}

#endif // PS4IPTV_IPTV_STREMIO_H
