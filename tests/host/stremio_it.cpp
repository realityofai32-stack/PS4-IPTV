// Stremio add-on integration test: the app's StremioService + HTTP client against the add-on of
// scripts/download-test-server.py: an add-on that needs configuration, a manifest with a search-only catalog, a movie
// catalog in pages ("skip"), a series catalog that ignores "skip" (no endless paging), details, episodes, the saved
// catalogs and the stream chosen when a title plays (the direct address, not the torrent before it, with the
// add-on's User-Agent). Run by scripts/test-download-integration.sh (in the mediaserver_it program).

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#include "check.h"
#include "../../src/app/stremio_service.h"
#include "../../src/app/subtitle_fetch.h"
#include "../../src/player/external_subtitles.h"
#include "../../src/network/http.h"
#include "../../src/platform/clock.h"
#include "../../src/platform/fs.h"

namespace {

    std::string server() {
        const char *s = std::getenv("PS4IPTV_TEST_SERVER");
        return s ? s : "";
    }

    double seconds() {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }

    template<typename Outcome, typename Start>
    std::shared_ptr<Outcome> wait(JobSystem &jobs, Start start) {
        auto out = std::make_shared<Outcome>();
        auto done = std::make_shared<bool>(false);
        start([out, done](const Outcome &o) {
            *out = o;
            *done = true;
        });
        double t0 = seconds();
        while (!*done && seconds() - t0 < 60) {
            jobs.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return *done ? out : nullptr;
    }

    int requests(const std::string &part) {
        http::Request r;
        r.url = server() + "/_log";
        std::string log = http::get(r).body;
        int n = 0;
        for (size_t at = log.find(part); at != std::string::npos; at = log.find(part, at + 1)) {
            n++;
        }
        return n;
    }
}

TEST(stremio_it_end_to_end) {
    if (server().empty()) {
        std::printf("  (skipped: PS4IPTV_TEST_SERVER not set)\n");
        return;
    }
    http::globalInit("", "PS4IPTV-test");
    JobSystem jobs;
    jobs.setWorkerExitHook(http::releaseThreadResources);
    jobs.start(4);
    StremioService svc(jobs);
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string dir = fs::join(base ? base : ".", "stremio-it/");
    fs::ensureDir(dir);

    iptv::Profile p;
    p.id = "addon-it-" + std::to_string(clockx::unixNow());
    p.type = iptv::SourceType::Stremio;
    p.playlistUrl = server() + "/addoncfg";   // ".../manifest.json" added
    auto cfg = wait<sources::AuthOutcome>(jobs, [&](std::function<void(const sources::AuthOutcome &)> cb) {
        svc.authenticate(p, cb);
    });
    CHECK(cfg && cfg->result.status == iptv::AuthStatus::Refused && cfg->message.find("configured") != std::string::npos);

    p.playlistUrl = server() + "/addon/manifest.json";
    auto ok = wait<sources::AuthOutcome>(jobs, [&](std::function<void(const sources::AuthOutcome &)> cb) {
        svc.authenticate(p, cb);
    });
    CHECK(ok && ok->result.status == iptv::AuthStatus::Ok && ok->result.account.message.find("Test add-on 1.0.0") == 0);

    int before = requests("/addon/catalog/series");
    auto movies = wait<sources::MoviesOutcome>(jobs, [&](std::function<void(const sources::MoviesOutcome &)> cb) {
        svc.loadMovies(p, dir, sources::Source::Network, cb);
    });
    // NG28: the first page of each catalog only; where the next one starts
    CHECK(movies && movies->ok && movies->catalog && movies->catalog->size() == 100);
    CHECK(movies && movies->more.size() == 1 && movies->more[0].skip == 100);
    if (movies && movies->catalog) {
        CHECK(movies->catalog->categories().size() == 1 && movies->catalog->categories()[0].name == "Top");
        CHECK(movies->catalog->find("tt1000150") == nullptr);   // on the second page
        const iptv::Movie *m = movies->catalog->find("tt1000050");
        CHECK(m != nullptr && m->title == "Film 50" && m->year == 2001);
    }
    // the next pages, one at a time: 200, then 237, then the end (an empty page)
    std::shared_ptr<const iptv::MovieCatalog> shown = movies ? movies->catalog : nullptr;
    sources::PageCursor cursor = movies && !movies->more.empty() ? movies->more[0] : sources::PageCursor();
    const size_t sizes[] = {200, 237};
    for (size_t want: sizes) {
        auto page = wait<sources::MoreOutcome<iptv::MovieCatalog>>(jobs,
                [&](std::function<void(const sources::MoreOutcome<iptv::MovieCatalog> &)> cb) {
                    svc.loadMoreMovies(p, shown, cursor, cb);
                });
        CHECK(page && page->ok && page->catalog && page->catalog->size() == want && page->more);
        if (!page || !page->catalog) {
            break;
        }
        // the titles shown keep their places (screens hold indices into the list)
        CHECK(page->catalog->indexOf("tt1000050") == shown->indexOf("tt1000050"));
        CHECK(page->catalog->inCategory(cursor.categoryId).size() == want);
        shown = page->catalog;
        cursor = page->next;
    }
    CHECK_EQ(cursor.skip, 237);
    auto end = wait<sources::MoreOutcome<iptv::MovieCatalog>>(jobs,
            [&](std::function<void(const sources::MoreOutcome<iptv::MovieCatalog> &)> cb) {
                svc.loadMoreMovies(p, shown, cursor, cb);
            });
    CHECK(end && end->ok && !end->catalog && !end->more && end->added == 0);
    const iptv::Movie *later = shown ? shown->find("tt1000150") : nullptr;
    CHECK(later != nullptr && later->title == "Film 150" && later->year == 2001);
    auto series = wait<sources::SeriesListOutcome>(jobs, [&](std::function<void(const sources::SeriesListOutcome &)> cb) {
        svc.loadSeriesList(p, dir, sources::Source::Network, cb);
    });
    CHECK(series && series->ok && series->catalog && series->catalog->size() == 2);
    CHECK_EQ(requests("/addon/catalog/series") - before, 1);   // the first page only
    // an add-on that ignores "skip" (the same page again): the paging ends there
    if (series && series->catalog && series->more.size() == 1) {
        auto again = wait<sources::MoreOutcome<iptv::SeriesCatalog>>(jobs,
                [&](std::function<void(const sources::MoreOutcome<iptv::SeriesCatalog> &)> cb) {
                    svc.loadMoreSeries(p, series->catalog, series->more[0], cb);
                });
        CHECK(again && again->ok && !again->more && !again->catalog);
    } else {
        CHECK(false);
    }
    CHECK_EQ(requests("/addon/catalog/series") - before, 2);
    CHECK_EQ(requests("/addon/catalog/movie/find"), 0);         // a search-only catalog is never listed
    auto saved = wait<sources::MoviesOutcome>(jobs, [&](std::function<void(const sources::MoviesOutcome &)> cb) {
        svc.loadMovies(p, dir, sources::Source::Cache, cb);
    });
    CHECK(saved && saved->ok && saved->catalog && saved->catalog->size() == 100 && saved->catalog->fromCache);
    // a saved list does not know where its catalogs ended: it may go on after its titles
    CHECK(saved && saved->more.size() == 1 && saved->more[0].skip == 100);

    auto info = wait<sources::InfoOutcome<iptv::MovieInfo>>(jobs,
            [&](std::function<void(const sources::InfoOutcome<iptv::MovieInfo> &)> cb) {
                svc.loadMovieInfo(p, "tt1000005", cb);
            });
    CHECK(info && info->ok && info->info.plot == "About." && info->info.durationSeconds == 5400);
    auto show = wait<sources::InfoOutcome<iptv::SeriesInfo>>(jobs,
            [&](std::function<void(const sources::InfoOutcome<iptv::SeriesInfo> &)> cb) {
                svc.loadSeriesInfo(p, "tt2000000", cb);
            });
    CHECK(show && show->ok && show->info.seasons.size() == 1 && show->info.seasons[0].episodes.size() == 2
          && show->info.seasons[0].episodes[0].id == "tt2000000:1:1");

    auto link = wait<sources::LinkOutcome>(jobs, [&](std::function<void(const sources::LinkOutcome &)> cb) {
        svc.resolve(p, true, "tt2000000:1:1", "", cb);
    });
    CHECK(link && link->ok && link->userAgent == "ExampleAddonAgent/1.0");
    CHECK(link && link->url.find("/plain/movie/") != std::string::npos
          && link->url.find("for=tt2000000%3A1%3A1") != std::string::npos);   // the id reached the add-on decoded

    // another add-on address on the same source: the old manifest does not count
    iptv::Profile moved = p;
    moved.playlistUrl = server() + "/elsewhere/manifest.json";
    auto none = wait<sources::LinkOutcome>(jobs, [&](std::function<void(const sources::LinkOutcome &)> cb) {
        svc.resolve(moved, false, "tt1000005", "", cb);
    });
    CHECK(none && !none->ok);
    jobs.stop();
}

// NG28: a catalog of 10000 titles read a page at a time (as the browser nears a category's end), with a page that fails
// once and is read again; a catalog without pages is complete at once; the list grows by one page per request
TEST(stremio_it_large_catalog_pages) {
    if (server().empty()) {
        std::printf("  (skipped: PS4IPTV_TEST_SERVER not set)\n");
        return;
    }
    http::globalInit("", "PS4IPTV-test");
    JobSystem jobs;
    jobs.setWorkerExitHook(http::releaseThreadResources);
    jobs.start(4);
    StremioService svc(jobs);
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string dir = fs::join(base ? base : ".", "stremio-it-big/");
    fs::ensureDir(dir);
    iptv::Profile p;
    p.id = "addon-big-" + std::to_string(clockx::unixNow());
    p.type = iptv::SourceType::Stremio;
    p.playlistUrl = server() + "/addonbig/manifest.json";
    auto ok = wait<sources::AuthOutcome>(jobs, [&](std::function<void(const sources::AuthOutcome &)> cb) {
        svc.authenticate(p, cb);
    });
    CHECK(ok && ok->result.status == iptv::AuthStatus::Ok);
    int before = requests("/addonbig/catalog/");
    double t0 = seconds();
    auto first = wait<sources::MoviesOutcome>(jobs, [&](std::function<void(const sources::MoviesOutcome &)> cb) {
        svc.loadMovies(p, dir, sources::Source::Network, cb);
    });
    const double firstSeconds = seconds() - t0;
    CHECK(first && first->ok && first->catalog && first->catalog->size() == 150);   // 100 + the 50 without pages
    CHECK_EQ(requests("/addonbig/catalog/") - before, 2);                           // never the whole catalog
    CHECK(first && first->more.size() == 1 && first->more[0].skip == 100);           // "news" has no pages
    if (!first || !first->catalog || first->more.size() != 1) {
        jobs.stop();
        return;
    }
    std::shared_ptr<const iptv::MovieCatalog> shown = first->catalog;
    sources::PageCursor cursor = first->more[0];
    int failures = 0, pages = 0;
    double slowest = 0;
    while (pages < 30 && shown->size() < 3050) {
        const int asked = requests("/addonbig/catalog/");
        double p0 = seconds();
        auto page = wait<sources::MoreOutcome<iptv::MovieCatalog>>(jobs,
                [&](std::function<void(const sources::MoreOutcome<iptv::MovieCatalog> &)> cb) {
                    svc.loadMoreMovies(p, shown, cursor, cb);
                });
        slowest = std::max(slowest, seconds() - p0);
        CHECK_EQ(requests("/addonbig/catalog/") - asked, 1);   // one request per page, never more
        if (!page) {
            CHECK(false);
            break;
        }
        if (!page->ok) {
            failures++;
            CHECK(page->more && !page->catalog && page->next.skip == cursor.skip);   // asked again later, same place
            continue;
        }
        pages++;
        CHECK(page->catalog && page->added == 100 && page->more);
        CHECK(page->catalog->size() == shown->size() + 100);
        CHECK(page->catalog->indexOf("tt3000000") == shown->indexOf("tt3000000"));
        CHECK(page->catalog->indexOf("tt4000049") == shown->indexOf("tt4000049"));
        shown = page->catalog;
        cursor = page->next;
    }
    CHECK_EQ(failures, 1);
    CHECK_EQ(pages, 29);
    CHECK_EQ((int) shown->size(), 3050);
    CHECK(shown->find("tt3002999") != nullptr && shown->find("tt3003000") == nullptr);
    CHECK_EQ((int) shown->inCategory(cursor.categoryId).size(), 3000);
    CHECK(shown->searchRanked("Big 2999", 5).total >= 1);   // the search index covers the pages read
    std::printf("     first list %.2f s (150 titles, 2 requests); slowest later page %.2f s (%d pages)\n",
                firstSeconds, slowest, pages);
    jobs.stop();
}

// Subtitles from add-ons: a subtitles-only add-on signs in as a helper; asked for a title together with an add-on that
// has no subtitles resource (never asked), with the playing file's name; the Turkish result ranked first and loaded
// (Windows-1254 -> UTF-8); a resolved stream carries its own subtitles and file hints
TEST(stremio_it_subtitles) {
    if (server().empty()) {
        std::printf("  (skipped: PS4IPTV_TEST_SERVER not set)\n");
        return;
    }
    http::globalInit("", "PS4IPTV-test");
    JobSystem jobs;
    jobs.setWorkerExitHook(http::releaseThreadResources);
    jobs.start(2);
    StremioService svc(jobs);
    iptv::Profile subsAddon;
    subsAddon.id = "subs-" + std::to_string(clockx::unixNow());
    subsAddon.type = iptv::SourceType::Stremio;
    subsAddon.name = "Subs";
    subsAddon.playlistUrl = server() + "/addonsubs";
    auto auth = wait<sources::AuthOutcome>(jobs, [&](std::function<void(const sources::AuthOutcome &)> cb) {
        svc.authenticate(subsAddon, cb);
    });
    CHECK(auth && auth->result.status == iptv::AuthStatus::Ok && auth->helper);

    iptv::Profile catalogAddon;
    catalogAddon.id = "cat-" + std::to_string(clockx::unixNow());
    catalogAddon.type = iptv::SourceType::Stremio;
    catalogAddon.name = "Catalog";
    catalogAddon.playlistUrl = server() + "/addon";
    int before = requests("/addon/subtitles");
    stremio::VideoInfo video{"Film.2001.1080p.WEB-DL.x264-GRP.mkv", 734003200, ""};
    using Found = std::vector<StremioService::AddonSubtitles>;
    // NG27-FIX1: the add-ons of the source playing (an old add-on source: the saved add-on sources together)
    svc.setCollection([catalogAddon, subsAddon]() { return std::vector<iptv::Profile>{catalogAddon, subsAddon}; });
    auto found = wait<Found>(jobs, [&](std::function<void(const Found &)> cb) {
        svc.subtitles(catalogAddon, "movie", "tt1000003", video, [cb](Found &f) { cb(f); });
    });
    CHECK(found && found->size() == 1);
    CHECK_EQ(requests("/addon/subtitles"), before);   // the catalog add-on offers no subtitles: never asked
    CHECK(requests("filename=Film.2001.1080p.WEB-DL.x264-GRP.mkv") >= 1);
    if (!found || found->size() != 1) {
        return;
    }
    CHECK_EQ((*found)[0].addon, std::string("Test subtitles"));
    CHECK_EQ((*found)[0].subtitles.size(), (size_t) 3);
    auto ranked = stremio::rankSubtitles((*found)[0].subtitles, {"tur", "eng"}, video.filename, 2, 8);
    CHECK(ranked.size() == 2 && ranked[0].lang == "tur" && ranked[1].lang == "eng");
    if (ranked.size() == 2) {
        extsubs::Candidate c;
        c.origin = extsubs::Origin::Addon;
        c.location = ranked[0].url;
        c.lang = ranked[0].lang;
        extsubs::Loaded loaded;
        std::string error;
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        CHECK(extsubs::load(c, fs::join(base ? base : ".", "stremio-it-subs"), subfetch::http(), CancelToken(), loaded,
                            error));
        std::string text;
        CHECK(loaded.converted && fs::readFile(loaded.path, text, 1 << 20));
        CHECK(text.find("Işıkları kapat, ağlamayı bırak.") != std::string::npos);
    }
    // a title the add-on does not answer for (another id prefix): nobody is asked
    int subsBefore = requests("/addonsubs/subtitles");
    auto none = wait<Found>(jobs, [&](std::function<void(const Found &)> cb) {
        svc.subtitles(subsAddon, "movie", "kitsu:1", video, [cb](Found &f) { cb(f); });
    });
    CHECK(none && none->empty());
    CHECK_EQ(requests("/addonsubs/subtitles"), subsBefore);

    // the stream's own subtitle and file hints come with the resolved link
    auto signedIn = wait<sources::AuthOutcome>(jobs, [&](std::function<void(const sources::AuthOutcome &)> cb) {
        svc.authenticate(catalogAddon, cb);
    });
    CHECK(signedIn && signedIn->result.status == iptv::AuthStatus::Ok && !signedIn->helper);
    auto link = wait<sources::LinkOutcome>(jobs, [&](std::function<void(const sources::LinkOutcome &)> cb) {
        svc.resolve(catalogAddon, false, "tt1000003", "", cb);
    });
    CHECK(link && link->ok && link->subtitles.size() == 1);
    CHECK(link && link->filename == "Film.2001.1080p.WEB-DL.x264-GRP.mkv" && link->videoSize == 734003200);
    // both direct streams are offered; the 4K Dolby Vision one listed first is not what the console plays by itself.
    // NG27 (by design; was 2 options): the torrent is offered too (V7's own engine), below the direct link chosen
    CHECK(link && link->options.size() == 3 && link->chosen == 2 && link->options[2].name == "Direct");
    CHECK(link && link->options.size() == 3 && link->options[0].isTorrent() && link->options[1].name == "4K DV HDR");
}

// Several add-ons together (the collection): a catalog add-on, a streams-only add-on, an add-on whose streams fail
// and a subtitles add-on. Every add-on answering "stream" is asked at once, a failing one never hides the others,
// the merged list keeps each add-on's name and binge groups, the automatic choice takes the preferred language from
// any add-on, the lists are merged (each title once, no empty categories) and the search reaches every catalog
// that answers one.
TEST(stremio_it_collection) {
    if (server().empty()) {
        std::printf("  (skipped: PS4IPTV_TEST_SERVER not set)\n");
        return;
    }
    http::globalInit("", "PS4IPTV-test");
    JobSystem jobs;
    jobs.setWorkerExitHook(http::releaseThreadResources);
    jobs.start(4);
    StremioService svc(jobs);
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string dir = fs::join(base ? base : ".", "stremio-it-collection/");
    fs::ensureDir(dir);
    std::string run = std::to_string(clockx::unixNow());
    auto addon = [&](const std::string &id, const std::string &path, const std::string &role) {
        iptv::Profile p;
        p.id = id + "-" + run;
        p.type = iptv::SourceType::Stremio;
        p.name = id;
        p.playlistUrl = server() + path;
        p.addonRole = role;
        return p;
    };
    iptv::Profile a = addon("a", "/addon", "");
    iptv::Profile b = addon("b", "/addonstreams", iptv::ADDON_ROLE_STREAMS);
    iptv::Profile c = addon("c", "/addonfail", "");
    iptv::Profile s = addon("s", "/addonsubs", iptv::ADDON_ROLE_SUBTITLES);
    std::vector<iptv::Profile> all = {a, b, c, s};
    svc.setCollection([all]() { return all; });

    // a streams-only add-on signs in as a helper
    auto auth = wait<sources::AuthOutcome>(jobs, [&](std::function<void(const sources::AuthOutcome &)> cb) {
        svc.authenticate(b, cb);
    });
    CHECK(auth && auth->result.status == iptv::AuthStatus::Ok && auth->helper
          && auth->role == iptv::ADDON_ROLE_STREAMS);
    std::vector<std::string> names = svc.addonNames(a);
    CHECK(names.size() == 4 && names.back() == "s");   // the subtitles add-on last

    // streams from every add-on, the failing one shown as failed
    using Update = StremioService::StreamsUpdate;
    int updates = 0;
    auto final = wait<Update>(jobs, [&](std::function<void(const Update &)> cb) {
        svc.streams(a, false, "tt1000005", [cb, &updates](const Update &u) {
            updates++;
            if (u.done) {
                cb(u);
            }
        });
    });
    CHECK(final && updates == 3);   // one update per add-on asked (the subtitles add-on is not)
    if (final) {
        CHECK_EQ(final->addons.size(), (size_t) 3);
        // NG27 (by design; was 2 streams, 1 skipped): its torrent is a stream now
        CHECK(final->addons[0].state == StremioService::AddonState::State::Streams && final->addons[0].streams == 3
              && final->addons[0].skipped == 0);
        CHECK(final->addons[1].state == StremioService::AddonState::State::Streams && final->addons[1].name == "Test streams");
        CHECK(final->addons[2].state == StremioService::AddonState::State::Failed && !final->addons[2].message.empty());
        CHECK_EQ(final->options.size(), (size_t) 5);   // NG27: 3 + 2 (was 2 + 2: the torrent)
        if (final->options.size() == 5) {
            CHECK(final->options[0].addon == "Test add-on" && final->options[0].addonId == "org.example.test");
            CHECK(final->options[3].addonId == "org.example.streams" && final->options[3].bingeGroup == "b-1080-dub");
        }
    }
    // the preferred audio language wins over the add-on order: the other add-on's Turkish dub
    auto link = wait<sources::LinkOutcome>(jobs, [&](std::function<void(const sources::LinkOutcome &)> cb) {
        svc.resolve(a, false, "tt1000005", "tur", cb);
    });
    CHECK(link && link->ok && link->url.find("dub=tt1000005") != std::string::npos);
    // an episode: the streams add-on answers series ids too
    auto episode = wait<sources::LinkOutcome>(jobs, [&](std::function<void(const sources::LinkOutcome &)> cb) {
        svc.resolve(a, true, "tt2000001:1:2", "", cb);
    });
    CHECK(episode && episode->ok && episode->options.size() == 5);   // NG27: 3 + 2 (the torrent of the first add-on)

    // the lists: each title once (both catalog add-ons list the same films: NG28, their first pages, 100), no empty
    // category
    auto movies = wait<sources::MoviesOutcome>(jobs, [&](std::function<void(const sources::MoviesOutcome &)> cb) {
        svc.loadMovies(a, dir, sources::Source::Network, [cb](sources::MoviesOutcome &o) { cb(o); });
    });
    CHECK(movies && movies->ok && movies->catalog && movies->catalog->size() == 100);
    if (movies && movies->catalog) {
        CHECK_EQ(movies->catalog->categories().size(), (size_t) 1);
        for (const auto &cat: movies->catalog->categories()) {
            CHECK(!movies->catalog->inCategory(cat.id).empty());
        }
    }
    // the saved copies of every add-on: the merged list without the network
    auto saved = wait<sources::MoviesOutcome>(jobs, [&](std::function<void(const sources::MoviesOutcome &)> cb) {
        svc.loadMovies(a, dir, sources::Source::Cache, [cb](sources::MoviesOutcome &o) { cb(o); });
    });
    CHECK(saved && saved->ok && saved->catalog && saved->catalog->size() == 100);

    // details: the first add-on answering "meta" (the failing one is never needed)
    auto info = wait<sources::InfoOutcome<iptv::MovieInfo>>(jobs,
            [&](std::function<void(const sources::InfoOutcome<iptv::MovieInfo> &)> cb) {
                svc.loadMovieInfo(a, "tt1000005", [cb](sources::InfoOutcome<iptv::MovieInfo> &o) { cb(o); });
            });
    CHECK(info && info->ok && info->info.plot == "About." && info->info.streamId == "tt1000005");

    // search: every catalog answering a search; the same title from two add-ons once
    using Search = StremioService::SearchUpdate;
    auto found = wait<Search>(jobs, [&](std::function<void(const Search &)> cb) {
        svc.search(a, "Film 12", [cb](const Search &u) {
            if (u.done) {
                cb(u);
            }
        });
    });
    CHECK(found && found->asked == 2 && found->answered == 2);
    CHECK(found && found->movies.size() == 11 && found->movies[0].streamId == "tt1000012");   // 12, 120..129
    jobs.stop();
}

// What NG1 added to the protocol, over real HTTP: a movie whose details name another video (also when its details were
// never opened), an episode whose details list its streams (exclusive, with a fresh link at every ask), request
// headers, and the check of a stream with its server (bounded even when the server ignores Range).
TEST(stremio_it_play_hints_and_checks) {
    if (server().empty()) {
        return;
    }
    http::globalInit("", "PS4IPTV-test");
    http::Request reset;
    reset.url = server() + "/_reset";
    http::get(reset);
    JobSystem jobs;
    jobs.setWorkerExitHook(http::releaseThreadResources);
    jobs.start(4);
    StremioService svc(jobs);
    iptv::Profile p;
    p.id = "play";
    p.type = iptv::SourceType::Stremio;
    p.playlistUrl = server() + "/addonplay/manifest.json";
    iptv::Profile other = p;   // a second add-on that answers every id
    other.id = "streams";
    other.playlistUrl = server() + "/addonmulti/manifest.json";
    std::vector<iptv::Profile> collection = {p};
    svc.setCollection([&collection]() { return collection; });
    auto ask = [&](bool episode, const std::string &id) {
        auto out = std::make_shared<StremioService::StreamsUpdate>();
        CancelToken token = svc.streams(p, episode, id, [out](const StremioService::StreamsUpdate &u) { *out = u; });
        double t0 = seconds();
        while (!out->done && seconds() - t0 < 30) {
            jobs.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(out->done);
        return *out;
    };

    // resumed without its details ever opened: nothing under its own id, the details name the video to ask for
    StremioService::StreamsUpdate u = ask(false, "other");
    CHECK_EQ(u.options.size(), (size_t) 1);
    CHECK_EQ(requests("/addonplay/stream/movie/other.json"), 1);
    CHECK_EQ(requests("/addonplay/stream/movie/other:main.json"), 1);
    ask(false, "other");   // known now: its own id is not asked again
    CHECK_EQ(requests("/addonplay/stream/movie/other.json"), 1);
    // nothing anywhere: one look at the details, no loop
    u = ask(false, "nothing");
    CHECK(u.options.empty() && requests("/addonplay/meta/movie/nothing.json") == 1);

    // the episode's details list its streams: only they count, read again for a fresh link
    auto show = wait<sources::InfoOutcome<iptv::SeriesInfo>>(jobs,
            [&](std::function<void(const sources::InfoOutcome<iptv::SeriesInfo> &)> cb) {
                svc.loadSeriesInfo(p, "show", cb);
            });
    CHECK(show && show->ok);
    collection.push_back(other);
    StremioService::StreamsUpdate one = ask(true, "show:1:1"), again = ask(true, "show:1:1");
    CHECK(one.options.size() == 1 && again.options.size() == 1 && one.addons.size() == 1);
    CHECK(one.options[0].name == "Inline" && one.options[0].url != again.options[0].url);
    CHECK_EQ(requests("/stream/series/show:1:1.json"), 0);
    CHECK(ask(true, "show:1:2").addons.size() == 2);   // its neighbour asks every add-on as usual

    auto check = [&](sources::StreamOption o) {
        auto c = wait<streamfacts::Check>(jobs, [&](std::function<void(const streamfacts::Check &)> cb) {
            svc.check(o, cb);
        });
        CHECK(c != nullptr);
        return c ? *c : streamfacts::Check();
    };
    using State = streamfacts::Check::State;
    sources::StreamOption o = u.options.empty() ? sources::StreamOption() : u.options[0];
    o.url = server() + "/addonplay/file/need";
    CHECK(check(o).state == State::Refused);             // without the headers it asks for
    o.headers = {{"Referer", "http://page.example.com/a, b"}, {"X-Test", "v"}};
    streamfacts::Check c = check(o);
    CHECK(c.state == State::Available && c.size == 5000000);
    o.headers.clear();
    o.url = server() + "/addonplay/file/gone";
    CHECK(check(o).state == State::Gone);
    o.url = server() + "/addonplay/file/master.m3u8";
    c = check(o);
    CHECK(c.hls && streamfacts::variantLimit(c.master, 0) == 8000000);
    double t0 = seconds();
    o.url = server() + "/addonplay/file/big";            // 1 GiB, Range ignored
    CHECK(check(o).state == State::Available && seconds() - t0 < 5);
    for (int i = 0; i < 100 && requests("/bigsent/") == 0; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK_EQ(requests("/bigsent/1"), 1);                 // the server noticed the stop early
    o.url = "http://127.0.0.1:9/x";
    CHECK(check(o).state == State::Unknown);
    jobs.stop();
}
