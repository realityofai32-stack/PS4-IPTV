// libFuzzer target: the parsers of the multimedia-platform phase that read untrusted bytes, with invariants:
//   - external subtitle text (player/subtitle_text): charset detection, conversion, format check - every conversion
//     is valid UTF-8 without a byte-order mark, bounded in size; NG19: the text from where a format's subtitles begin
//   - NG19: a picture subtitle's palette and pixels turned into layers (player/subtitle_layers, what mpv's thread runs
//     on every decoded PGS / DVB / DVD picture): at most V7_SUB_LAYERS_MAX layers, coverage only where it may be
//   - subtitle file names next to a video (player/subtitle_files) and the loader's language choice
//     (player/external_subtitles: languageOrder, preferred)
//   - a Stremio add-on's subtitle list and its ranking (iptv/stremio)
//   - a stream's advertised quality from its texts and the automatic choice (iptv/stream_quality)
//   - a Local Media .strm file (media/local_media)
//   - the built-in Internet Archive add-on: request plans and the translation of archive.org's answers
//     (iptv/archive_org), an add-on manifest's search catalogs, episode searches (iptv/episode_query)
// No crash / UB (sanitizers); bounded outputs.
#include <cstdint>
#include <string>
#include <vector>

#include "../../src/core/json.h"
#include "../../src/iptv/archive_org.h"
#include "../../src/iptv/episode_query.h"
#include "../../src/iptv/stream_quality.h"
#include "../../src/iptv/stremio.h"
#include "../../src/media/local_media.h"
#include "../../src/player/external_subtitles.h"
#include "../../src/player/subtitle_files.h"
#include "../../src/player/subtitle_layers.h"
#include "../../src/player/subtitle_text.h"

#define REQUIRE(c) do { if (!(c)) { __builtin_trap(); } } while (0)

namespace {
    const char *const HINTS[] = {"", "tr", "en", "pl", "ru", "el", "he", "ar", "lv", "fr", "und", "1080p"};

    std::vector<std::string> lines(const std::string &s, size_t max) {
        std::vector<std::string> out;
        size_t start = 0;
        while (start <= s.size() && out.size() < max) {
            size_t nl = s.find('\n', start);
            out.push_back(s.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
            if (nl == std::string::npos) {
                break;
            }
            start = nl + 1;
        }
        return out;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > 256 * 1024) {
        return 0;
    }
    const std::string in(reinterpret_cast<const char *>(data), size);
    const std::string hint = size > 0 ? HINTS[data[0] % (sizeof(HINTS) / sizeof(HINTS[0]))] : "";

    // subtitle text: the whole check, and every charset's conversion
    subtext::Result r = subtext::prepare(in, hint);
    if (r.ok) {
        REQUIRE(subtext::validUtf8(r.text));
        REQUIRE(r.text.find("\xEF\xBB\xBF") == std::string::npos);
        REQUIRE(r.format != subtext::Format::Unknown);
        REQUIRE(r.text.size() <= 3 * size + 16);
        std::string lang = subtext::guessLanguage(r.text);
        REQUIRE(lang.empty() || lang == "tur" || lang == "eng");
    } else {
        REQUIRE(!r.error.empty() && r.text.empty());
    }
    for (int c = 0; c <= (int) subtext::Charset::Cp1257; c++) {
        std::string t = subtext::toUtf8(in, (subtext::Charset) c, subtext::Charset::Cp1254);
        REQUIRE(subtext::validUtf8(t));
        REQUIRE(t.size() <= 3 * size + 16);
    }
    const subtext::Format format = subtext::detectFormat(in);
    const std::string start = subtext::fromStart(in, format);
    REQUIRE(start.size() <= in.size() + 8);   // at most "<SAMI>" for a shorter opening tag

    // NG19: a subtitle picture (FFmpeg's paletted rect): byte 1 the colours, 2 / 3 the size, then palette, pixels
    if (size >= 4) {
        const int colors = 1 + data[1];   // 1..256
        const int w = 1 + data[2] % 48, h = 1 + data[3] % 48, stride = w + data[2] % 3;
        std::vector<uint32_t> palette(256, 0);
        std::vector<uint8_t> pixels((size_t) stride * h, 0);
        size_t at = 4;
        for (int i = 0; i < colors && at + 4 <= size; i++, at += 4) {
            palette[i] = (uint32_t) data[at] << 24 | (uint32_t) data[at + 1] << 16 | (uint32_t) data[at + 2] << 8
                         | data[at + 3];
        }
        for (size_t i = 0; i < pixels.size() && at < size; i++, at++) {
            pixels[i] = data[at];
        }
        v7_sub_layer_plan plan;
        sublayers::Stats stats;
        REQUIRE(sublayers::plan(palette.data(), colors, pixels.data(), w, h, stride, (data[0] & 1) != 0, plan, &stats));
        REQUIRE(plan.count >= 0 && plan.count <= V7_SUB_LAYERS_MAX && plan.count == stats.layers);
        REQUIRE(stats.maxResidual >= 0 && stats.maxResidual <= 442 && stats.weightedResidual <= stats.maxResidual + 1e-6);
        for (int k = 0; k < plan.count; k++) {
            REQUIRE((plan.color[k] & 0xFF) == 0);
            for (int i = 0; i < 256; i++) {
                // a colour that is never drawn (index past the palette, or fully transparent) covers nothing
                REQUIRE(!(i >= colors || (palette[i] >> 24) == 0) || plan.mask[k][i] == 0);
            }
        }
    }

    // sidecar names: the first line is the video, the others the folder
    std::vector<std::string> names = lines(in, 64);
    if (!names.empty()) {
        std::string video = names[0];
        std::vector<std::string> folder(names.begin() + 1, names.end());
        std::vector<subfiles::Sidecar> found = subfiles::match(video, folder);
        REQUIRE(found.size() <= subfiles::MAX_SIDECARS);
        for (const auto &f: found) {
            bool listed = false;
            for (const auto &n: folder) {
                listed |= n == f.name;
            }
            REQUIRE(listed && f.name != video);
        }
        std::vector<extsubs::Candidate> candidates;
        for (const auto &n: names) {
            extsubs::Candidate c;
            c.location = n;
            c.lang = n.substr(0, 3);
            candidates.push_back(c);
        }
        std::vector<std::string> order = extsubs::languageOrder(names[0], hint, "tur", names.size() > 1 ? names[1] : "");
        REQUIRE(order.size() <= 5);
        REQUIRE(extsubs::preferred(candidates, order, 8).size() <= 8);
    }

    // an add-on's subtitle list and its ranking
    std::vector<stremio::Subtitle> subs;
    if (stremio::parseSubtitles(in, subs)) {
        REQUIRE(subs.size() <= stremio::MAX_SUBTITLES);
        for (const auto &s: subs) {
            std::string head = s.url.substr(0, 8);
            for (char &c: head) {
                c = (char) (c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            }
            REQUIRE(head.compare(0, 7, "http://") == 0 || head == "https://");
        }
        REQUIRE(stremio::rankSubtitles(subs, {"tur", "eng"}, hint, 2, 8).size() <= 8);
    }

    // a stream's texts (name / description / file name) and the automatic choice among them
    std::vector<quality::Advertised> streams;
    for (size_t i = 0; i + 2 < names.size() && streams.size() < 8; i += 3) {
        quality::Advertised a = quality::parse(names[i], names[i + 1], names[i + 2]);
        REQUIRE(a.height >= 0 && a.height < 100000);
        (void) quality::summary(a);
        (void) quality::ps4Fit(a);
        streams.push_back(a);
    }
    if (!streams.empty()) {
        REQUIRE(quality::chooseAuto(streams, hint) < streams.size());
    }
    quality::Verified v;
    v.videoCodec = names.empty() ? "" : names[0];
    v.bitDepth = quality::bitDepthOf(in.substr(0, 32));
    REQUIRE(v.bitDepth == 0 || v.bitDepth == 8 || v.bitDepth == 9 || v.bitDepth == 10 || v.bitDepth == 12
            || v.bitDepth == 14 || v.bitDepth == 16);
    (void) quality::summary(v);

    // the Internet Archive add-on: plans only for archive.org, translations are valid add-on JSON
    archive::Plan plan = archive::plan(std::string(archive::BASE) + "/" + in.substr(0, 300));
    REQUIRE(plan.kind == archive::Plan::Kind::None || plan.kind == archive::Plan::Kind::Manifest
            || plan.url.rfind("https://archive.org/", 0) == 0);
    if (!plan.identifier.empty()) {
        REQUIRE(plan.identifier.find_first_of("/?#% ") == std::string::npos && plan.identifier.size() <= 100);
    }
    for (const std::string &out: {archive::catalogJson(in), archive::metaJson(in, "item"), archive::streamsJson(in, "item")}) {
        json::Value v;
        REQUIRE(out.empty() || json::parse(out, v));
        REQUIRE(out.size() <= 8 * size + 4096);
    }
    stremio::Streams translated;
    if (stremio::parseStreams(archive::streamsJson(in, "item"), translated)) {
        REQUIRE(translated.playable.size() <= 4);
        for (const auto &st: translated.playable) {
            REQUIRE(st.url.rfind("https://archive.org/download/item/", 0) == 0);
        }
    }
    (void) archive::licenceName(in.substr(0, 200));
    stremio::Manifest manifest;
    if (stremio::parseManifest(in, manifest)) {
        REQUIRE(manifest.searchCatalogs.size() <= stremio::MAX_SEARCH_CATALOGS);
        for (const auto &c: manifest.searchCatalogs) {
            REQUIRE(c.search && (c.type == "movie" || c.type == "series"));
        }
    }
    epquery::Query eq = epquery::parse(in.substr(0, 512));
    REQUIRE(eq.season >= 0 && eq.season < 1000 && eq.episode >= 0 && eq.episode < 1000);
    REQUIRE(eq.season > 0 || eq.episode == 0);
    REQUIRE(eq.season == 0 || !eq.title.empty());

    // a .strm file
    std::string url, error;
    if (localmedia::parseStreamLink(in, url, error)) {
        REQUIRE(url.find_first_of(" \t\r\n") == std::string::npos && url.size() >= 10);
    } else {
        REQUIRE(!error.empty());
    }
    return 0;
}
