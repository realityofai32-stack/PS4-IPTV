#include <SDL2/SDL.h>

#include <chrono>
#include <thread>

#include "app.h"
#include "edition.h"
#include "shutdown_screens.h"
#include "build_info.h"
#include "screens.h"
#include "../screens/common.h"
#include "user_groups.h"
#include "../i18n/i18n.h"
#include "../iptv/m3u.h"
#include "../iptv/xtream.h"
#include "../media/user_playlists.h"
#include "../network/http.h"
#include "../platform/clock.h"
#include "../ui/components.h"
#include "../platform/fs.h"
#include "../platform/input_actions.h"
#include "../platform/log.h"
#include "../platform/termination.h"
#include "../platform/startup_state.h"
#include "../platform/system_info.h"
#include "../player/hwdec/broker.h"
#include "../player/hwdec/crash_steps.h"
#include "../player/loop_watch.h"
#include "../player/hwdec/depth.h"
#ifdef PS4IPTV_HWDEC_VALIDATED
#include "../player/hwdec/validated/runtime.h"
#endif
#include "../player/subtitle_font.h"
#include "../player/subtitle_font_cache.h"
#include "torrent_download.h"
#include "../torrent/engine.h"
#include "../torrent/magnet.h"
#include "../torrent/mpv_bridge.h"
#include "../ui/text.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

namespace {
    // NG27: Settings' torrent rows as the engine's configuration (<data>/torrents/)
    torrent::EngineConfig torrentConfig(const Settings &s) {
        torrent::EngineConfig c;
        c.root = APP_DATA_DIR "torrents/";   // i18n-exempt: a folder
        c.cacheLimitBytes = (int64_t) s.torrentCacheGiB << 30;
        c.uploadLimitKiB = s.torrentUploadKiB;
        c.dht = s.torrentDht;
        c.keepSharing = s.torrentKeepSharing;
        c.userAgent = http::userAgent();
        return c;
    }
}

using namespace c2d;

namespace {
    const double KEEPALIVE_REDRAW = 1.0;   // idle screens are redrawn at most once per second
    const double IDLE_SLEEP_MS = 8;
    const double CLOCK_CHECK_AT = 10.0;    // seconds after startup: one clock comparison in the log
    const int SPLASH_LAYER = 100;          // the loading screen stays above the screens and the toast
    const double SPLASH_FADE = 0.3;        // s: the loading screen's fade over the first screen
}

Session::Session() {
    static unsigned next = 0;
    serial = ++next;
}

Screen::Screen(App &a, bool isModal) : RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H)),
                                       app(a), modal(isModal) {
    setFillColor(isModal ? theme::scrim() : theme::none());
}

Screen::~Screen() {
    *alive = false;
}

void Screen::redraw() {
    app.requestRedraw();
}

////////////////////////////////////////////////////////////////////////////////////////////////////

static std::string enhanceMarker() {
    return fs::join(APP_DATA_DIR, "video_processing.txt");   // i18n-exempt: a file name
}

static std::string gpuMarker() {
    return fs::join(APP_DATA_DIR, "gpu_drawing.txt");   // i18n-exempt: a file name
}

// Motion smoothing on the graphics processor. One for the whole run and never destroyed: the processing's threads may
// still use it while the app ends.
static gpu::Painter *gpuPainter() {
    static gpu::Painter *painter = [] {
        gpu::Painter *p = gpu::systemDevice() ? new gpu::Painter(*gpu::systemDevice()) : nullptr;
        if (p != nullptr) {   // NG11: frames the GPU uses where they are (enabled while the drawing is open)
            p->setFramePool(&gpu::FramePool::shared());
            gpu::useFramePoolForPictures();
            // NG13-FIX1: the decoder's log says what held direct memory when it found too little
            hwdec::memoryNote = [] { return gpu::FramePool::shared().memoryNote(gpu::systemDevice()); };
        }
        return p;
    }();
    return painter;
}

std::string App::depthFile() {
    return fs::join(APP_DATA_DIR, "decoder_depth.txt");   // i18n-exempt: a file name
}

App::App() : C2DRenderer({theme::SCREEN_W, theme::SCREEN_H}),
             profileStore(APP_DATA_DIR), settingsStore(APP_DATA_DIR), xtreamService(jobSystem),
             stalkerService(jobSystem, APP_DATA_DIR), xmltvService(jobSystem, APP_DATA_DIR),
             mediaService(jobSystem, APP_VERSION), stremioService(jobSystem),
             sourceService(xtreamService, stalkerService, xmltvService, mediaService, stremioService),
             m3uService(jobSystem),
             vodLibrary(sourceService, APP_DATA_DIR),
             libraryStore(APP_DATA_DIR), imageLoader(jobSystem, APP_DATA_DIR "cache/images") {
    startup::Tracker &st = startup::tracker();
    LOG_I("app", "renderer: %s", available ? "OK (SDL2 + OpenGL ES 2 / Piglet)" : "FAILED");
    if (!available) {
        // without a GL context every texture, shader and mpv render context would call into nothing: stop here,
        // tell the user through the system (it needs no renderer) and leave the details in the log
        st.stage(startup::RENDERER_FAILED);
        failed = true;
        running = false;
        LOG_E("app", "the video output could not start (SDL / OpenGL ES, see the sdl lines above): %s",
              SDL_GetError());
        // i18n-exempt-begin: the language setting is not loaded yet; the system notification is English
        sysinfo::notify("V7 Player could not start its video output. Details: /data/PS4IPTV/logs/log.txt");
        // i18n-exempt-end
        return;
    }
    romfsPath = getIo()->getRomFsPath();
    setClearColor(theme::background());
    getInput()->setRepeatDelay(0);  // repeat/acceleration is handled by InputManager

    // the settings first: the loading screen is drawn with the accent saved in them (V7 Blue when none is)
    st.stage(startup::STORAGE);
    std::string warning;
    std::string err;
    if (!fs::ensureDir(APP_DATA_DIR, &err)) {
        LOG_E("storage", "%s", err.c_str());
    }
    profileStore.load(&warning);
    if (!warning.empty()) {
        LOG_W("storage", "%s", warning.c_str());
    }
    warning.clear();
    // NG27-FIX1: builds before kept one source per Stremio add-on: they become the one Stremio source
    stremioAccount.migrate(profileStore);
    settingsStore.setBuild(BUILD_CHECKPOINT_ID);   // NG15: crash guards hold for this build only
    settingsStore.load(&warning);
    if (!warning.empty()) {
        LOG_W("storage", "%s", warning.c_str());
    }
    // the UI language is Settings > Language (English unless the user chose otherwise), before any screen exists
    i18n::setLanguage(i18n::fromCode(settingsStore.get().language));
    LOG_I("app", "UI language: %s", i18n::code(i18n::language()));
    applyAccent(false);   // before any screen exists: every shape is built with the saved accent
    LOG_I("storage", "%d profile(s), active '%s'", (int) profileStore.profiles().size(),
          profileStore.activeId().c_str());

    // the loading screen, until the first screen exists (ui/splash.h): above everything, no input, no text
    splash = new ui::Splash(theme::accentPreset());
    add(splash);
    splash->setLayer(SPLASH_LAYER);
    splashShownAt = now();
    splashFrame(true);

    st.stage(startup::FONTS);
    clockx::init();
    LOG_I("clock", "startup: %s", clockx::clockReport().c_str());
    if (!ui::loadFonts(romfsPath + "assets/fonts/")) {
        LOG_E("app", "UI fonts missing from the package");
    }
    splashFrame(false);
    st.stage(startup::NETWORK);
    http::globalInit(romfsPath + "assets/cacert.pem", std::string("PS4IPTV/") + APP_VERSION);
    splashFrame(false);
    st.stage(startup::JOBS);
    jobSystem.setWorkerExitHook(http::releaseThreadResources);
    // NG28: 6 (was 4): up to 3 image loads, and the first pages of several catalogs at once, never all blocked by one kind
    jobSystem.start(6);

    // media servers: a position the server keeps (another client, an earlier session) becomes this console's Resume
    // when the console has none of its own - a local position is never replaced
    vodLibrary.onMovieInfo = [this](const iptv::MovieInfo &mi) {
        const iptv::Movie *m = vodLibrary.movies().find(mi.streamId);
        if (!currentSession.profile.isMediaServer() || mi.resumeSeconds < 30 || m == nullptr
            || libraryStore.progressOf(iptv::ContentType::Movie, mi.streamId) != nullptr) {
            return;
        }
        HistoryEntry e;
        e.type = iptv::ContentType::Movie;
        e.id = mi.streamId;
        e.name = m->title;
        e.icon = m->icon;
        e.extension = m->extension;
        e.position = mi.resumeSeconds;
        e.duration = mi.durationSeconds;
        libraryStore.updateProgress(e);
        saveLibrary();
        LOG_I("mediaserver", "resume position taken from the server for a movie");
    };
    vodLibrary.onSeriesInfo = [this](const iptv::SeriesInfo &si) {
        if (!currentSession.profile.isMediaServer()) {
            return;
        }
        int taken = 0;
        for (const auto &season: si.seasons) {
            for (const auto &ep: season.episodes) {
                if (ep.resumeSeconds < 30 || libraryStore.progressOf(iptv::ContentType::Series, ep.id) != nullptr) {
                    continue;
                }
                HistoryEntry e;
                e.type = iptv::ContentType::Series;
                e.id = ep.id;
                e.name = ep.title;
                e.icon = si.series.cover;
                e.extension = ep.extension;
                e.position = ep.resumeSeconds;
                e.duration = ep.durationSeconds;
                e.seriesId = si.seriesId;
                e.seriesName = si.series.name;
                e.season = ep.season;
                e.episode = ep.number;
                libraryStore.updateProgress(e);
                taken++;
            }
        }
        if (taken > 0) {
            saveLibrary();
            LOG_I("mediaserver", "resume positions taken from the server for %d episode(s)", taken);
        }
    };

    // a USB / Bluetooth keyboard next to the controller (optional: without the module, controller only). A start
    // that crashed inside the system keyboard library skips it from then on (crash guard)
    splashFrame(false);
    st.stage(startup::KEYBOARD);
    if (!st.skipped(startup::KEYBOARD)) {
        keyboard.init();
    }
    applyKeyboardLayout();
    splashFrame(false);
    st.stage(startup::LIBRARY);
    warning.clear();
    libraryStore.load(&warning);
    if (!warning.empty()) {
        LOG_W("storage", "%s", warning.c_str());
    }
    streamPrefsStore.load();
    // NG16-FIX1: the crash guards (app/crash_guard.h). A marker found now means the previous run ended while that work
    // ran; how it ended (the previous run's lifecycle trace) decides what it means: nothing (another build's run, a
    // close, a fault that run had already handled), a point, a pause for this start and the next, or - after the
    // third pause of a build - off for the rest of the build. Nothing is ever held off by an earlier build.
    {
        Settings &set = settingsStore.get();
        const std::string build = settingsStore.currentBuild();
        if (set.guardBuild != build) {
            set.hwGuard = set.extGuard = set.gpuGuard = set.fxGuard = crashguard::Feature();
            set.guardBuild = build;
        }
        const crashguard::Feature hwBefore = set.hwGuard, extBefore = set.extGuard, gpuBefore = set.gpuGuard,
                fxBefore = set.fxGuard;
        crashguard::Trace previous;
        {
            std::vector<std::string> names;
            for (const fs::Entry &e: fs::listDir(APP_DATA_DIR "logs")) {   // i18n-exempt: log text
                names.push_back(e.name);
            }
            const unsigned run = exitflow::runNumber();
            const std::string name = crashguard::previousTrace(build, run == 0 ? 1000000u : run, names.data(),
                                                               names.size());
            if (!name.empty()) {
                std::string bytes;
                fs::readFile(fs::join(APP_DATA_DIR "logs", name), bytes, 8u * 1024 * 1024, nullptr);   // i18n-exempt: log text
                previous = crashguard::readTrace(bytes);
            }
            LOG_I("app", "crash guards: previous run of this build %s (%s, last label 0x%x)",
                  name.empty() ? "none" : name.c_str(),
                  previous.end == crashguard::End::OtherBuild ? "none" : previous.end == crashguard::End::Exited
                  ? "closed" : previous.end == crashguard::End::Crashed ? "crashed" : "ended without a record",
                  previous.context);
        }
        bool hwOn = crashguard::beginStart(set.hwGuard);
        bool extOn = crashguard::beginStart(set.extGuard);
        bool gpuOn = crashguard::beginStart(set.gpuGuard);
        fxAllowed = crashguard::beginStart(set.fxGuard);
        auto report = [](const char *what, const crashguard::Judgement &j, const crashguard::Feature &f) {
            LOG_W("app", "crash guard, %s: %s -> %s (points %d, quiet ends %d, pauses %d of %d)", what, j.reason.c_str(),
                  crashguard::verdictName(j.verdict), f.points, f.quiet, f.pauses, crashguard::MAX_PAUSES);
        };
        // video processing, and its drawing on the graphics processor (its own marker: if both are there only the
        // drawing is judged)
        if (fs::exists(gpuMarker())) {
            fs::removeFile(gpuMarker());
            fs::removeFile(enhanceMarker());
            const crashguard::Judgement j = crashguard::judge(set.gpuGuard, previous, crashguard::Work::Session,
                                                              {exitflow::GpuDrawing, exitflow::GpuSteady, 0});
            report("drawing on the graphics processor", j, set.gpuGuard);   // i18n-exempt: log text
            gpuVerdict = j.verdict;
            gpuOn = gpuOn && j.verdict != crashguard::Verdict::Paused && j.verdict != crashguard::Verdict::OffForBuild;
        } else if (fs::exists(enhanceMarker())) {
            fs::removeFile(enhanceMarker());
            const crashguard::Judgement j = crashguard::judge(set.fxGuard, previous, crashguard::Work::Session,
                                                              {exitflow::Processing, exitflow::ProcessingSteady, 0});
            report("video processing", j, set.fxGuard);   // i18n-exempt: log text
            fxVerdict = j.verdict;
            fxAllowed = fxAllowed && j.verdict != crashguard::Verdict::Paused
                        && j.verdict != crashguard::Verdict::OffForBuild;
        }
        // PS4 hardware decoding (PS4IPTV_HWDEC builds): its marker holds the native step (hwdec/validated/platform.c)
        hwdec::Broker &hw = hwdec::Broker::get();
#ifdef PS4IPTV_HWDEC
        hw.setBuilt(true);
#endif
        std::string marker = fs::join(APP_DATA_DIR, "hwdec_session.txt");
        hw.setMarkerPath(marker);
        const std::string extendedMarker = marker + ".extended";   // i18n-exempt: a file name
        const bool extendedWasOpen = fs::exists(extendedMarker);
        if (extendedWasOpen) {
            fs::removeFile(extendedMarker);
        }
        if (fs::exists(marker)) {
            std::string step;
            fs::readFile(marker, step, 4096, nullptr);
            while (!step.empty() && (step.back() == '\n' || step.back() == '\r')) {
                step.pop_back();
            }
            hwdecCrashStep = step.empty() ? "(no step recorded)" : step;   // i18n-exempt: diagnostic text
            fs::removeFile(marker);
            // that run's log is kept: two more starts would rotate it away (HWDEC-1-FIX1's crash log was lost so)
            std::string current = diag::fileStatus().path;
            size_t slash = current.find_last_of('/');
            std::string kept;
            if (slash != std::string::npos
                && fs::readFile(current.substr(0, slash + 1) + "log.prev.txt", kept, 32u * 1024 * 1024, nullptr)) {
                fs::writeFileReplace(current.substr(0, slash + 1) + "log.hwdec-crash.txt", kept, nullptr);   // i18n-exempt: a file name
            }
            const crashguard::Work work = crashguard::workOf(step, HWDEC_STEP_LOG_START, "HW3 active");   // i18n-exempt: marker text
            const crashguard::Bits bits{exitflow::HardwareSession, exitflow::HardwareSteady, exitflow::HardwareStopped};
            LOG_W("app", "the previous run ended during hardware decoder work, at: %s", hwdecCrashStep.c_str());
            const crashguard::Judgement j = crashguard::judge(set.hwGuard, previous, work, bits);
            report("hardware decoding", j, set.hwGuard);   // i18n-exempt: log text
            hwdecVerdict = j.verdict;
            hwOn = hwOn && j.verdict != crashguard::Verdict::Paused && j.verdict != crashguard::Verdict::OffForBuild;
            if (extendedWasOpen) {
                const crashguard::Judgement x = crashguard::judge(
                        set.extGuard, previous, work,
                        {exitflow::ExtendedSession, exitflow::HardwareSteady, exitflow::HardwareStopped});
                report("extended hardware decoding", x, set.extGuard);   // i18n-exempt: log text
                extOn = extOn && x.verdict != crashguard::Verdict::Paused
                        && x.verdict != crashguard::Verdict::OffForBuild;
            }
        }
        set.hwDecode = hwOn;
        set.hwDecodeExtended = extOn;
        set.gpuDrawing = gpuOn;
        if (set.hwGuard != hwBefore || set.extGuard != extBefore || set.gpuGuard != gpuBefore
            || set.fxGuard != fxBefore) {
            std::string err;
            if (!settingsStore.save(&err)) {
                LOG_E("storage", "settings not saved: %s", err.c_str());
            }
        }
        hw.setExtended(set.hwDecodeExtended);
        // more than one picture at once in the extended mode: only with this console's own test result
        std::string record;
        fs::readFile(depthFile(), record, 4096);
        const hwdec::DepthRecord parsed = hwdec::DepthRecord::parse(record);
        const unsigned depth = hwdec::provenDepth(parsed, sysinfo::firmwareVersion(), sysinfo::proConsole());
        const int references = hwdec::provenReferences(parsed, sysinfo::firmwareVersion(), sysinfo::proConsole());
        hw.setExtendedDepth(depth, references);
        // NG19-FIX1: below this depth the extended mode is slower than software (hwdec_core.h)
        hw.setExtendedFloor(hwdec::MIN_EXTENDED_DEPTH);
        LOG_I("app", "extended hardware decoding: depth %u for up to %d references (%s); below depth %u software decodes",
              depth, references,
              record.empty() ? "no test result on this console" : depth > 1 ? "proven by the console test"
                                                                           : "from the console test, or it is not valid",
              hwdec::MIN_EXTENDED_DEPTH);
        hw.setEnabled(set.hwDecode);
        screens::setHardwareGuardNote(set.hwDecode ? nullptr : set.hwGuard.off ? "hwdec.reason.off_for_version"
                                                                                : "hwdec.reason.paused");
        player.setHardwareDecoding(hw.usable());
        auto state = [](const crashguard::Feature &f, bool on) {
            return on ? "on" : f.off ? "off for this build (crash guard)" : "paused (crash guard)";   // i18n-exempt: log text
        };
        LOG_I("app", "hardware decoding: %s; extended mode %s; graphics processor drawing %s; video processing %s",
              !hw.status().built ? "not in this build" : state(set.hwGuard, set.hwDecode),
              state(set.extGuard, set.hwDecodeExtended), state(set.gpuGuard, set.gpuDrawing),
              state(set.fxGuard, fxAllowed));
    }
    // the Stremio add-ons work together: every saved one is asked (app/stremio_service.h)
    stremioService.setCollection([this]() { return profileStore.profiles(); });
    // NG27-FIX1: the Stremio source's add-ons, its account's library, the manifests it reads (app/stremio_account.h)
    stremioService.setSource([this](const iptv::Profile &source) {
        stremioAccount.open(source.id);
        std::vector<StremioService::Member> out;
        for (const hub::Addon *a: stremioAccount.data().activeAddons(StremioService::MAX_ADDONS)) {
            StremioService::Member m;
            m.profileId = source.id;
            m.name = a->name.empty() ? m3u::displayUrl(a->url) : a->name;
            m.manifestUrl = a->url;
            m.key = source.id + "-" + hub::addonKey(a->url);
            m.manifestJson = a->manifestJson;
            out.push_back(std::move(m));
        }
        return out;
    }, [this](std::vector<iptv::Movie> &movies, std::vector<iptv::Series> &series) {
        hub::libraryMovies(stremioAccount.data(), StremioService::libraryCategory("movie"), movies);   // i18n-exempt: a Stremio type
        hub::librarySeries(stremioAccount.data(), StremioService::libraryCategory("series"), series);   // i18n-exempt: a Stremio type
    }, [this](const std::string &url, const std::string &manifestJson) {
        if (stremioAccount.data().setManifest(url, manifestJson)) {
            stremioAccount.save();
        }
    });
    imageLoader.setEnabled(settingsStore.get().loadImages);
    ui::setSmoothScrolling(settingsStore.get().smoothScrolling);

    // offline downloads: libcurl transport (like the API), files under <data>/downloads/
    splashFrame(false);
    st.stage(startup::DOWNLOADS);
    downloadTransport.reset(new dl::CurlTransport(http::userAgent(), http::caBundle()));
    // NG27: the torrent engine: nothing starts (no socket, no thread) before the first torrent plays or downloads
    torrentEngine.reset(new torrent::Engine(torrentConfig(settingsStore.get())));
    torrent::bridge::setResolver([this](int id) { return torrentEngine->find(id); });
    {
        dl::ManagerConfig dc;
        dc.root = APP_DATA_DIR "downloads/";
        dc.transport = downloadTransport.get();
        dc.clock = [] { return clockx::monotonic(); };
        dc.wallClock = [] { return clockx::unixNow(); };
        dc.buildUrl = [](const dl::Credentials &c, dl::Kind kind, const std::string &id, const std::string &ext) {
            iptv::Profile p;
            p.id = c.profileId;
            p.server = c.server;
            p.username = c.username;
            p.password = c.password;
            return kind == dl::Kind::Episode ? xtream::seriesUrl(p, id, ext) : xtream::movieUrl(p, id, ext);
        };
#ifdef __PS4__
        dc.probeLargeFiles = true;
#endif
        // NG27: torrent downloads (app/torrent_download.h), in their own folder beside the partial files
        const std::string torrentRoot = APP_DATA_DIR "downloads/temp/torrents/";   // i18n-exempt: a folder
        dc.torrentTransfer = [this, torrentRoot](const dl::TorrentJob &job) {
            return torrentdl::run(*torrentEngine, torrentRoot, job, downloadManager->completedPath(job.item),
                                  [] { return clockx::monotonic(); },
                                  [](double s) { std::this_thread::sleep_for(std::chrono::milliseconds((int) (s * 1000))); });
        };
        dc.torrentDiscard = [this, torrentRoot](const dl::Item &it) {
            torrent::Ref r;
            if (torrent::parseMagnet(it.torrent, r) && r.valid()) {
                torrentEngine->discard(r, torrentRoot);
            }
        };
        downloadManager.reset(new dl::DownloadManager(dc));
        warning.clear();
        bool listRead = downloadManager->load(settingsStore.get().resumeDownloadsOnStart, &warning);
        if (!warning.empty()) {
            LOG_W("downloads", "%s", warning.c_str());
        }
        if (listRead && warning.empty()) {
            // torrent folders of downloads that are gone (a crash between a delete and its folder's removal)
            std::vector<std::string> hashes;
            for (const auto &it: downloadManager->items()) {
                torrent::Ref r;
                if (it.isTorrent() && torrent::parseMagnet(it.torrent, r)) {
                    hashes.push_back(torrent::torrentKey(r));
                }
            }
            torrentdl::sweepOrphans(torrentRoot, hashes);
        }
        downloadManager->setAutoRetry(settingsStore.get().retryDownloads);
        syncDownloadProfiles();
        int64_t free = downloadManager->freeBytes();
        LOG_I("downloads", "storage %s: %s free", dc.root.c_str(),
              free >= 0 ? (std::to_string(free / (1024 * 1024)) + " MiB").c_str() : "unknown");
        downloadManager->startWorker();
    }


    // the proven pPlay playback backend; created once, like pPlay's Player (needs the GL context)
    std::string mpvDir = std::string(APP_DATA_DIR) + "mpv";
    fs::ensureDir(mpvDir);
    // Text subtitles are drawn by libass, which has no system fonts on the PS4: mpv 0.34.1 passes
    // <config-dir>/subfont.ttf to libass as the default font (sub/ass_mp.c), like pPlay's data dir does.
    // The subtitle font (Inter SemiBold + Arabic / Persian / Hebrew, third_party/fonts-subtitles) is copied there:
    // libass 0.14 without fontconfig cannot fall back to a second font reliably (GitHub issue #1).
    splashFrame(false);
    st.stage(startup::SUBTITLE_FONT);
    if (!st.skipped(startup::SUBTITLE_FONT)) {
        subfont::Result sf = subfont::install(romfsPath + "assets/fonts/", mpvDir, APP_VERSION);
        if (sf.installed) {
            LOG_I("app", "subtitle font installed: %s", sf.source.c_str());
        } else if (!sf.ok) {
            LOG_W("app", "subtitle font not installed: %s", sf.error.c_str());
        }
        // NG26-FIX2: libass opens this file on the drawing thread when a text subtitle first shows; its bytes are
        // read now on a thread of their own and served to FreeType from memory (player/subtitle_font_cache.h).
        // So are the fonts folder's, which libass read from disk on mpv's core thread for every new track
        if (sf.ok) {
            subfontcache::preloadInBackground(fs::join(mpvDir, "subfont.ttf"), 8u * 1024 * 1024,   // i18n-exempt: a file name
                                              fs::join(mpvDir, "fonts"), 16u * 1024 * 1024);   // i18n-exempt: a folder name
        }
    }
    // mpv + FFmpeg + the mpv OpenGL render context. A start that crashed in here skips it from then on: the app
    // opens without playback (every player shows "Player initialization failed") instead of not opening at all
    splashFrame(false);
    st.stage(startup::PLAYER);
    if (st.skipped(startup::PLAYER)) {
        LOG_W("app", "playback backend not started (crash guard)");
    } else if (!player.init(mpvDir, http::caBundle())) {
        LOG_E("app", "%s", player.initError().c_str());
    }
    forceContinuousRedraw = fs::exists(std::string(APP_DATA_DIR) + "force_redraw");
    if (forceContinuousRedraw) {
        LOG_W("app", "force_redraw present: drawing every frame");
    }

    splashFrame(false);
    st.stage(startup::SCREENS);
    screenLayer = new RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H));
    screenLayer->setFillColor(theme::none());
    add(screenLayer);

    toastBox = ui::box(this, FloatRect(0, 0, 900, 76), theme::surfaceElevated(), theme::RADIUS_BUTTON);
    // at the top: the bottom belongs to the hints, and in the players to the progress bar
    toastBox->setOrigin(Origin::Top);
    toastBox->setPosition(theme::SCREEN_W / 2, layout::home::NAV_Y + layout::home::NAV_H + 8);
    toastText = ui::label(toastBox, "", theme::BODY, 0, ui::Label::centerOffset(theme::BODY, 76),
                          ui::Weight::SemiBold);
    toastText->setAlign(ui::Align::Center, 900);
    toastText->setMaxWidth(860);
    toastText->setMaxLines(3);   // NG16-FIX1: whole sentences, never cut with an ellipsis
    toastBox->setVisibility(Visibility::Hidden);

    // first screen: onboarding, or the active profile. The text rendering test never opens by itself in a
    // release: only a Debug build configured with PS4IPTV_TEXT_TEST_AT_START (CMake refuses it otherwise).
#if defined(PS4IPTV_DEBUG) && defined(PS4IPTV_TEXT_TEST_AT_START)
    push(screens::makeTextTest(*this, true));
#else
    push(firstScreen());
#endif
    applyNavigation();
    // NG16-FIX1: only what changed for the user is told: a pause (it comes back by itself) or off for this build
    // (repeated failures). A point counted, or a marker that meant nothing, is only in the log.
    auto tell = [this](crashguard::Verdict v, const char *paused, const char *off) {
        if (v == crashguard::Verdict::Paused) {
            toast(i18n::tr(paused), ToastKind::Info);
        } else if (v == crashguard::Verdict::OffForBuild) {
            toast(i18n::tr(off), ToastKind::Error);
        }
    };
    tell(fxVerdict, "enhance.paused_after_stop", "enhance.off_for_version");
    tell(gpuVerdict, "gpu.paused_after_stop", "gpu.off_for_version");
    tell(hwdecVerdict, "hwdec.paused_after_stop", "hwdec.off_for_version");   // last: the one shown if several
    // the first screen exists: the loading screen fades out over it (App::run), never held back for its own sake
    splash->fadeOut(now(), SPLASH_FADE);
    LOG_I("app", "startup took %.2f s after the settings (%s accent)", now() - splashShownAt,
          theme::accentPreset().key);
}

void App::splashFrame(bool force) {
    if (splash == nullptr) {
        return;
    }
    double t = now();
    if (!force && t - splashDrawnAt < 1.0 / 30) {
        return;
    }
    splash->tick(t);
    inDrawPass = true;   // no app logic inside this frame: the app is still being built
    C2DRenderer::flip(true, false);
    inDrawPass = false;
    splashDrawnAt = t;
}

Screen *App::firstScreen() {
    if (profileStore.profiles().empty()) {
        return screens::makeOnboarding(*this);
    } else if (profileStore.active() != nullptr) {
        return screens::makeConnect(*this, *profileStore.active());
    }
    return screens::makeProfiles(*this);
}

void App::applyTorrentSettings() {
    if (torrentEngine) {
        torrentEngine->configure(torrentConfig(settingsStore.get()));
    }
}

App::~App() {
    LOG_I("app", "shutting down");
    if (failed) {
        return;   // nothing was started (main.cpp does not delete a failed App; kept safe anyway)
    }
    exitflow::boundary(exitflow::Stage::StopMpv,true);
    player.stop();
    player.answerHooks();   // nothing reads mpv's events from here on: a film that was just opening ends now
#ifdef PS4IPTV_HWDEC_VALIDATED
    // Stop and reach idle BEFORE screens release their video FBOs. Keep the
    // Playback object/client alive for the screen destructors that reference it.
    if (player.backend() && player.backend()->getHandle()) v7hw::quiesce(player.backend()->getHandle());
#endif
    exitflow::boundary(exitflow::Stage::StopMpv,false);
    exitflow::boundary(exitflow::Stage::DestroyScreens,true);
    for (auto *s: appshutdown::takeScreens(stack,graveyard,pendingOps)) {
        screenLayer->remove(s);
        delete s;
    }
    exitflow::boundary(exitflow::Stage::DestroyScreens,false);
    player.shutdown();
    exitflow::boundary(exitflow::Stage::NativeCleanup,true);
    hwdec::Broker::get().shutdown();   // after mpv: no stream holds the hardware decoder any more
    exitflow::boundary(exitflow::Stage::NativeCleanup,false);
    exitflow::boundary(exitflow::Stage::StopDownloads,true);
    if (downloadManager) {
        downloadManager->shutdown();     // the active transfer stops where it is (resumed next start)
        downloadManager->stopWorker();   // a torrent download closes its torrent first (resume data)
    }
    if (torrentEngine) {
        torrentEngine->shutdown();   // resume data written; trackers told (1 s at most each)
    }
    exitflow::boundary(exitflow::Stage::StopDownloads,false);
    exitflow::boundary(exitflow::Stage::StopJobs,true);   // NG17-FIX3: a report copy that started ends first
    jobSystem.stop();
    exitflow::boundary(exitflow::Stage::StopJobs,false);
#ifdef PS4IPTV_HWDEC_VALIDATED
    exitflow::boundary(exitflow::Stage::JoinWorkers,true);
    v7hw::stopServices();
    exitflow::boundary(exitflow::Stage::JoinWorkers,false);
#endif
    for (auto *s: graveyard) {
        delete s;
    }
    graveyard.clear();
    exitflow::boundary(exitflow::Stage::NetworkShutdown,true);
    http::globalShutdown();
    exitflow::boundary(exitflow::Stage::NetworkShutdown,false);
}

void App::saveLibrary() {
    std::string err;
    if (!libraryStore.save(&err)) {
        LOG_E("storage", "library save failed: %s", err.c_str());
        toast(i18n::tr("library.save_failed"), ToastKind::Error);
    }
}

void App::saveLibraryInBackground() {
    auto snap = std::make_shared<LibraryStore::Snapshot>();
    if (!libraryStore.snapshot(*snap)) {
        return;   // nothing changed
    }
    auto failed = std::make_shared<std::string>();
    LibraryStore *store = &libraryStore;
    jobSystem.submit(JobPriority::High, "library-save", [store, snap, failed](const CancelToken &) {   // i18n-exempt
        std::string err;
        if (!store->write(*snap, &err)) {
            *failed = err.empty() ? "write failed" : err;   // i18n-exempt: log detail
        }
    }, [this, failed]() {
        if (!failed->empty()) {
            LOG_E("storage", "library save failed: %s", failed->c_str());
            toast(i18n::tr("library.save_failed"), ToastKind::Error);
        }
    });
}

void App::resetSession() {
    playlistToken.cancel();
    xmltvService.reset();
    currentSession = Session();
}

void App::setPlaylist(std::shared_ptr<iptv::LiveCatalog> catalog, const m3u::Info &info) {
    currentSession.pendingLive = std::move(catalog);
    currentSession.pendingPlaylist = info;
    applyPendingPlaylist();
}

void App::applyPendingPlaylist() {
    Session &s = currentSession;
    if (s.livePlayers > 0) {
        return;
    }
    if (!s.pendingLive) {
        if (s.userGroupsPending) {
            applyUserGroups();   // the playlists changed while a live player was open
        }
        return;
    }
    s.live = std::move(*s.pendingLive);
    s.pendingLive.reset();
    s.playlist = s.pendingPlaylist;
    s.categories[0] = s.live.categories();
    s.categoriesLoaded[0] = true;
    s.liveLoaded = true;
    s.liveGeneration++;
    applyUserGroups();   // the new list gets the user's playlists as groups again
    requestRedraw();
}

void App::applyUserGroups() {
    Session &s = currentSession;
    if (!s.liveLoaded || !s.profile.hasLive()) {
        return;
    }
    if (s.livePlayers > 0) {
        s.userGroupsPending = true;   // a live player holds indices into the list: after it closes
        return;
    }
    s.userGroupsPending = false;
    const Settings &st = settingsStore.get();
    std::vector<userpl::Summary> disk = userpl::list(m3u::LOCAL_PLAYLIST_DIR);
    std::vector<usergroups::Playlist> shown;
    for (const auto &file: usergroups::shownFiles(st.playlistOrder, st.hiddenPlaylists, disk)) {
        userpl::Playlist p;
        std::string err;
        if (userpl::load(fs::join(m3u::LOCAL_PLAYLIST_DIR, file), p, err)) {
            shown.push_back({file, p.title, std::move(p.entries)});
        }
    }
    bool had = s.live.categories().size() != s.live.providerCategories().size();
    if (shown.empty() && !had) {
        return;   // no group before, none now: the list (and every index into it) stays as it is
    }
    usergroups::Overlay o = usergroups::build(s.live, s.profile.id, shown);
    LOG_I("playlists", "Live TV groups: %zu playlist(s), %d channel(s) of the source, %d added, %d skipped",
          o.groups.size(), o.referenced, o.added, o.skipped);
    s.live.setUserGroups(std::move(o.extra), std::move(o.groups));
    s.liveGeneration++;
    requestRedraw();
}

void App::notePlaylistLoaded(const std::string &profileId, int channels) {
    const iptv::Profile *p = profileStore.find(profileId);
    if (p == nullptr) {
        return;
    }
    iptv::Profile copy = *p;
    copy.playlistChannels = channels;
    profileStore.upsert(copy, clockx::unixNow());
    profileStore.setLastStatus(profileId, i18n::count("m3u.status_channels", channels), clockx::unixNow());
    std::string err;
    if (!profileStore.save(&err)) {
        LOG_E("profiles", "save failed: %s", err.c_str());
    }
}

void App::refreshPlaylist(bool manual) {
    Session &s = currentSession;
    if (!s.profile.isPlaylist() || !s.connected) {
        return;
    }
    if (s.playlistRefreshing) {
        if (manual) {
            toast(i18n::tr("m3u.refresh_running"));
        }
        return;
    }
    s.playlistRefreshing = true;
    s.liveGeneration++;   // screens show that a refresh is running
    unsigned serial = s.serial;
    std::string profileId = s.profile.id;
    LOG_I("m3u", "refreshing the playlist (%s)", manual ? "requested" : "saved copy is old");
    playlistToken = m3uService.load(s.profile, APP_DATA_DIR, M3uService::Source::Network, true,
                                    [this, serial, profileId, manual](M3uService::Outcome &o) {
        Session &cur = currentSession;
        if (cur.serial != serial) {
            return;   // signed in to another source meanwhile
        }
        cur.playlistRefreshing = false;
        if (o.ok) {
            int n = (int) o.catalog->channels().size();
            cur.liveNotice.clear();
            setPlaylist(o.catalog, o.info);
            notePlaylistLoaded(profileId, n);
            if (manual) {
                toast(i18n::count("m3u.refreshed", n), ToastKind::Success);
            }
        } else {
            // the current list stays
            cur.liveNotice = i18n::tr("m3u.refresh_failed_notice", {o.message});
            cur.liveGeneration++;
            if (manual) {
                toast(i18n::tr("m3u.refresh_failed", {o.message}), ToastKind::Error);
            }
        }
        requestRedraw();
    });
}

void App::syncDownloadProfiles() {
    std::vector<dl::Credentials> creds;
    for (const auto &p: profileStore.profiles()) {
        if (!p.supportsDownloads()) {
            continue;   // downloads come from Xtream sources only (playlists have no movies, portals single-use links)
        }
        dl::Credentials c;
        c.profileId = p.id;
        c.name = p.name;
        c.server = p.server;
        c.username = p.username;
        c.password = p.password;
        creds.push_back(c);
    }
    downloadManager->setProfiles(creds);
}

void App::setPlaybackActive(bool active, bool live) {
    livePlayback = active && live;
    downloadManager->setPlaybackActive(active);
    applyEnhancement();
    applyAudio();
}

void App::applyAudio() {
    const Settings &s = settingsStore.get();
    // NG25: Lite plays without the Premium sound features (the saved choices stay as they are)
    const edition::Effective ed = edition::effective(s.pictureRestoration, s.motionSmoothing, s.dialogueEnhancement,
                                                     s.nightMode);
    audiofx::Options o;
    o.dialogue = ed.dialogue;
    o.night = ed.night;
    player.setAudioOptions(o, s.audioDelayMs);
}

void App::setDiagnosticPlayback(bool active, int picture, int smooth, bool live, bool gpu, bool gpuMotion,
                                 bool broadcast, bool capture) {
    downloadManager->setPlaybackActive(active);
    hwdec::Broker::get().setMarkerPath(fs::join(APP_DATA_DIR,
                                              active ? "hwdec_diagnostic.txt" : "hwdec_session.txt"));
    if (active) {
        // Console validation has its own durable journal, including when playback crashes.
        auto wanted = enhance::make(enhance::clampPicture(picture), enhance::clampSmooth(smooth));
        wanted.live = live;
        wanted.sports = broadcast;   // NG18: Validation steps measured with NG17's Picture Sports
        enhance::Control::get().setSettings(wanted);
        applyGpuDrawing(false);   // every test starts anew: compared first, with its own numbers
        gpuMotionWanted = gpuMotion;
        // only what is tested, never the setting (NG18: restoration needs it as well)
        applyGpuDrawing(gpu && (wanted.smooth != enhance::Smooth::Off || wanted.restore));
        // NG18-FIX2: a capture step with both off still goes through the processing (each picture passed on as
        // decoded), or there is nothing to capture ("0 pictures")
        player.setEnhancement(wanted.any() || capture);
        // NG21: no audio option of the user's in a test (its NG21 steps set their own); every other step plays its
        // sound as NG20-FIX2 did, apart from V7's limiter on a surround mixdown (the default for everyone)
        player.setAudioMeter(false);
        player.setAudioOptions(audiofx::Options(), 0);
    } else {
        gpuMotionWanted = true;   // from the next open (applyEnhancement() closes the drawing: no playback now)
        applyEnhancement();
        player.setAudioMeter(false);
        applyAudio();   // NG21: a test's audio options end with it
    }
}

void App::applyEnhancement() {
    const Settings &s = settingsStore.get();
    // NG25: Lite runs picture restoration and motion smoothing Off (the saved choices stay as they are)
    const edition::Effective ed = edition::effective(s.pictureRestoration, s.motionSmoothing, s.dialogueEnhancement,
                                                     s.nightMode);
    enhance::Settings e = enhance::make(enhance::clampPicture(ed.picture), enhance::clampSmooth(ed.smooth));
    e.live = livePlayback;
    enhance::Control::get().setSettings(e);
    // A marker left by a run that did not end normally turns the processing off at the next start. If it cannot be
    // written there is no such guard, so nothing is processed.
    bool wanted = e.any() && downloadManager->playbackActive() && fxAllowed;   // fxAllowed: NG16-FIX1 crash guard
    if (wanted && !enhanceMarked) {
        std::string what = diag::format("restoration %d, smoothing %d\n", ed.picture, ed.smooth);   // i18n-exempt: diagnostic text
        enhanceMarked = fs::writeFileReplace(enhanceMarker(), what, nullptr);
        enhanceMarkedAt = now();
        if (!enhanceMarked) {
            LOG_W("app", "video processing not used: its crash marker could not be written");
        }
    }
    // NG18: Picture Restoration runs on the graphics processor too: it opens the painter without motion smoothing
    applyGpuDrawing(wanted && enhanceMarked && s.gpuDrawing && (e.smooth != enhance::Smooth::Off || e.restore));
    player.setEnhancement(wanted && enhanceMarked);
    if (!wanted && enhanceMarked) {
        fs::removeFile(enhanceMarker());
        enhanceMarked = false;
        if (now() - enhanceMarkedAt >= 10) {
            guardSucceeded(settingsStore.get().fxGuard, "video processing");   // i18n-exempt: log text
        }
    }
}

gpu::PainterStats App::gpuDrawing() const {
    const gpu::Painter *painter = gpuPainter();
    return painter ? painter->stats() : gpu::PainterStats();
}

gpu::MotionStats App::gpuMotion() const {
    const gpu::Painter *painter = gpuPainter();
    return painter ? painter->motionStats() : gpu::MotionStats();
}

gpu::RestoreStats App::gpuRestore() const {
    const gpu::Painter *painter = gpuPainter();
    return painter ? painter->restoreStats() : gpu::RestoreStats();
}

// Before the processing starts. Again: nothing happens.
void App::applyGpuDrawing(bool wanted) {
    gpu::Painter *painter = gpuPainter();
    if (painter == nullptr || wanted == gpuMarked) {
        return;
    }
    enhance::Control &control = enhance::Control::get();
    if (wanted) {
        // the marker first: without it nothing is sent
        if (!fs::writeFileAtomic(gpuMarker(), "the graphics processor draws pictures\n", nullptr)) {   // i18n-exempt: diagnostic text
            LOG_W("gpu", "not used: its crash marker could not be written");
            return;
        }
        std::string error;
        painter->setMotionSearch(gpuMotionWanted);
        if (!painter->open(error)) {
            LOG_W("gpu", "not used: %s", error.c_str());
            fs::removeFile(gpuMarker());
            return;
        }
        gpuMarked = true;
        gpuMarkedAt = now();
        control.setMaker(painter);
        control.setRestorer(painter);   // NG18
        gpu::warmup::start(*painter);   // NG17-FIX2: its first comparisons while the file opens
        return;
    }
    gpu::warmup::stop();
    control.setRestorer(nullptr);   // NG18: the feeder sees it at its next picture; a restoration under way ends first
    control.setMaker(nullptr);   // pictures that were begun end first
    const bool closed = painter->close();
    const gpu::PainterStats s = painter->stats();
    auto times = [](const enhance::Timings &t) {
        return diag::format("p50 %.2f p95 %.2f worst %.2f", t.percentile(0.5), t.percentile(0.95), t.worst());   // i18n-exempt: log text
    };
    LOG_I("gpu", "drawing ended (%s%s%s): %llu shown, %llu compared, %llu left to the processor, %llu not possible, "
                 "%llu stopped; sources %llu copied, %llu reused; ms: whole %s; work %s; copy in %s; copy out %s; "
                 "NG17-FIX1 ends seen late %s, %llu waited for a place %s; NG18-FIX4 the GPU's own clock %s",
          closed ? "closed" : "memory kept", s.reason.empty() ? "" : ": ", s.reason.c_str(),
          (unsigned long long) s.drawn, (unsigned long long) s.compared, (unsigned long long) s.busy,
          (unsigned long long) s.unsupported, (unsigned long long) s.stopped, (unsigned long long) s.copied,
          (unsigned long long) s.reused, times(s.whole).c_str(), times(s.work).c_str(), times(s.upload).c_str(),
          times(s.download).c_str(), times(s.notice).c_str(), (unsigned long long) s.queued.count(),
          times(s.queued).c_str(), times(s.gpu).c_str());
    const gpu::RestoreStats r = painter->restoreStats();
    if (r.restored > 0 || r.state == gpu::RestoreState::Broken) {
        LOG_I("gpu", "restoration ended (%s%s%s): %llu restored, %llu compared; sources %llu in place, %llu copied; "
                     "%llu written into their frame; %llu stopped, %llu not possible; ms: work %s; whole %s; waited %s; "
                     "the GPU's own clock %s (NG18-FIX2: fine stage %s; colour blotch stage %s)",
              gpu::restoreStateName(r.state), r.reason.empty() ? "" : ": ", r.reason.c_str(),
              (unsigned long long) r.restored, (unsigned long long) r.compared, (unsigned long long) r.inPlace,
              (unsigned long long) r.copied, (unsigned long long) r.direct, (unsigned long long) r.stopped,
              (unsigned long long) r.unsupported, times(r.work).c_str(), times(r.whole).c_str(),
              times(r.queued).c_str(), r.gpu.count() > 0 ? times(r.gpu).c_str() : "not known (no motion search)",
              r.gpuFine.count() > 0 ? times(r.gpuFine).c_str() : "-",
              r.gpuCoarse.count() > 0 ? times(r.gpuCoarse).c_str() : "-");
    }
    const gpu::MotionStats m = painter->motionStats();
    if (painter->motion() != nullptr) {
        LOG_I("gpu", "motion search ended: %s", gpu::motionSummary(m).c_str());
        LOG_I("gpu", "motion search: %s", gpu::motionStages(m).c_str());
    }
    // work that never ended: the marker stays, so the next start leaves the graphics processor alone
    if (closed) {
        fs::removeFile(gpuMarker());
        gpuMarked = false;
        if (s.drawn > 0) {
            guardSucceeded(settingsStore.get().gpuGuard, "drawing on the graphics processor");   // i18n-exempt: log text
        }
    }
}

void App::guardSucceeded(crashguard::Feature &f, const char *what) {
    if (crashguard::succeeded(f)) {
        LOG_I("app", "crash guard, %s: ended normally, its points are cleared", what);
        std::string err;
        if (!settingsStore.save(&err)) {
            LOG_E("storage", "settings not saved: %s", err.c_str());
        }
    }
}

void App::applyKeyboardLayout() {
    keyboard.setLayout(kbd::layoutFor(settingsStore.get().keyboardLayout, settingsStore.get().language));
}

void App::applyLanguage(bool rebuildScreens) {
    i18n::setLanguage(i18n::fromCode(settingsStore.get().language));
    applyKeyboardLayout();   // "auto" follows the language
    LOG_I("app", "UI language changed to %s", i18n::code(i18n::language()));
    if (rebuildScreens) {
        // every screen builds its labels when it is created: start over at the root, back in Settings
        replaceAll(currentSession.connected || currentSession.offline ? screens::makeHome(*this) : firstScreen());
        push(screens::makeSettings(*this));
    }
}

void App::applyAccent(bool rebuildScreens) {
    theme::setAccent(palette::accentIndex(settingsStore.get().accentColor.c_str()));
    LOG_I("app", "accent color: %s", theme::accentPreset().key);
    if (rebuildScreens) {
        replaceAll(currentSession.connected || currentSession.offline ? screens::makeHome(*this) : firstScreen());
        push(screens::makeSettings(*this, screens::SettingsPage::Appearance));
    }
}

double App::now() const {
    return clockx::monotonic();
}

void App::requestRedrawAt(double when) {
    if (redrawAt <= 0 || when < redrawAt) {
        redrawAt = when;
    }
}

void App::toast(const std::string &message, ToastKind kind) {
    toastText->setText(message);
    const float w = std::round(std::max(280.0f, toastText->width() + 2 * 40));   // as wide as its text
    // one line: the box of 76 px; more: as tall as the text with the same margins
    const float textH = toastText->height();
    const float oneLine = toastText->lineHeight();
    const float h = textH <= oneLine * 1.5f ? 76.0f : std::round(textH + 2 * 20);
    toastText->setPosition(toastText->getPosition().x,
                           h == 76.0f ? ui::Label::centerOffset(theme::BODY, 76) : 20.0f);
    toastBox->setSize(w, h);
    toastBox->setOrigin(Origin::Top);
    toastBox->setPosition(theme::SCREEN_W / 2, layout::home::NAV_Y + layout::home::NAV_H + 8);
    toastText->setAlign(ui::Align::Center, w);
    toastBox->setFillColor(kind == ToastKind::Error ? theme::dangerSurface() : kind == ToastKind::Success
                                                                         ? theme::successSurface()
                                                                         : theme::surfaceElevated());
    toastBox->setVisibility(Visibility::Visible);
    toastUntil = now() + 3.5;
    requestRedraw();
}

void App::push(Screen *screen) {
    pendingOps.emplace_back(0, screen);
    requestRedraw();
}

void App::pop() {
    pendingOps.emplace_back(1, nullptr);
    requestRedraw();
}

void App::replaceAll(Screen *screen) {
    pendingOps.emplace_back(2, screen);
    requestRedraw();
}

void App::applyNavigation() {
    std::vector<std::pair<int, Screen *>> ops;
    ops.swap(pendingOps);
    for (auto &op: ops) {
        if (op.first == 0) {
            if (top()) {
                top()->onPause();
            }
            screenLayer->add(op.second);
            stack.push_back(op.second);
            LOG_V("nav", "push %s", op.second->name());
            op.second->onEnter();
        } else if (op.first == 1) {
            if (stack.empty()) {
                continue;
            }
            Screen *s = stack.back();
            stack.pop_back();
            screenLayer->remove(s);
            graveyard.push_back(s);
            LOG_V("nav", "pop %s", s->name());
            if (top()) {
                top()->onResume();
            }
        } else {
            for (auto *s: stack) {
                screenLayer->remove(s);
                graveyard.push_back(s);
            }
            stack.clear();
            screenLayer->add(op.second);
            stack.push_back(op.second);
            LOG_V("nav", "replace all with %s", op.second->name());
            op.second->onEnter();
        }
    }
    if (!ops.empty()) {
        updateVisibility();
    }
}

void App::updateVisibility() {
    bool visible = true;
    for (int i = (int) stack.size() - 1; i >= 0; i--) {
        stack[(size_t) i]->setVisibility(visible ? Visibility::Visible : Visibility::Hidden);
        if (visible && !stack[(size_t) i]->isModal()) {
            visible = false;  // screens below an opaque screen are not drawn
        }
    }
}

void App::onUpdate() {
    C2DRenderer::onUpdate();  // libcross2d input polling + children updates (text geometry)
    if (!inDrawPass) {
        logic();
    }
}

void App::logic() {
    loopwatch::mark(loopwatch::INPUT);   // NG13-FIX2: libcross2d's update before this
    double t = now();

    // screens popped during the previous frame are deleted here, outside any of their callbacks
    for (auto *s: graveyard) {
        delete s;
    }
    graveyard.clear();

    if (getInput()->getKeys(0) & EV_QUIT) {
        LOG_I("app", "quit event");
        running = false;
        return;
    }

    // libcross2d opens pads only at startup: pick up a controller connected later
    void *joystick = getInput()->getPlayer(0)->data;
    if (joystick == nullptr) {
        if (ownPad == nullptr && t >= nextPadProbe) {
            nextPadProbe = t + 2.0;
            SDL_JoystickUpdate();
            if (SDL_NumJoysticks() > 0) {
                ownPad = SDL_JoystickOpen(0);
                LOG_I("input", "controller connected after startup: %s", ownPad ? "opened" : SDL_GetError());
            }
        }
        joystick = ownPad;
    }
    if (!clockChecked && t >= CLOCK_CHECK_AT) {
        // on the console the UI clock must follow the process time (wall clock), not the CPU clock
        clockChecked = true;
        LOG_I("clock", "after %.0f s: %s", CLOCK_CHECK_AT, clockx::clockReport().c_str());
    }
    input.update(joystick, t);
    actions::DeviceTracker &device = actions::tracker();
    const unsigned deviceGen = device.generation();
    for (const auto &e: input.events()) {
        device.controllerInput();   // a real press / repeat: the hints follow the controller
        if (top()) {
            top()->handleInput(e);
        }
        requestRedraw();
    }
    // the physical keyboard after the controller; both always work. A key that opens / closes a screen (typing on
    // a source field opens its keyboard) holds the keys after it until that screen is on top: they belong to it.
    if (!startup::tracker().started()) {
        startup::tracker().stage(startup::KEYBOARD);   // the first reads of the keyboard library: still its stage
    }
    const std::vector<kbd::Event> &keys = keyboard.poll(t);
    if (!startup::tracker().started()) {
        startup::tracker().stage(startup::MAIN_LOOP);
    }
    for (const auto &k: keys) {
        device.keyboardInput();     // a real key: the hints follow the keyboard
        if (heldKeys.size() < 64) {   // bounded: a screen that never settles cannot make it grow
            heldKeys.push_back(k);
        }
    }
    device.keyboardConnected(keyboard.connected());   // unplugged: back to the controller's hints
    if (device.generation() != deviceGen) {
        LOG_I("input", "hints follow the %s", device.active() == actions::Device::Keyboard ? "keyboard" : "controller");
        ui::HintBar::refreshAll();
        for (auto *s: stack) {
            s->onInputDeviceChanged();
        }
        requestRedraw();
    }
    size_t used = 0;
    while (used < heldKeys.size() && pendingOps.empty()) {
        onKey(heldKeys[used++]);
        requestRedraw();
    }
    heldKeys.erase(heldKeys.begin(), heldKeys.begin() + (long) used);

    loopwatch::mark(loopwatch::SCREENS);
    if (jobSystem.pump() > 0) {
        requestRedraw();
    }
    applyPendingPlaylist();   // a refreshed playlist waiting for the live player to close
    // NG25: a subtitle check reads a film's file only while no stream is open and no download transfers
    subtitleCheck.update(player.state() != PlaybackState::Idle || (downloadManager && downloadManager->playbackActive()),
                         downloadManager && !downloadManager->live().key.empty(), t);
    loopwatch::mark(loopwatch::JOBS);
    if (imageLoader.update(t)) {
        requestRedraw();  // logos became available (at most two new textures per frame)
    }
    loopwatch::mark(loopwatch::IMAGES);
#ifdef PS4IPTV_HWDEC_VALIDATED
    v7hw::pump();
#endif
    loopwatch::mark(loopwatch::NATIVE);
    player.update(t);  // mpv events are drained every frame, whichever screen is on top
    loopwatch::mark(loopwatch::PLAYER);
    if (top()) {
        top()->tick(t);
        // screens visible under modal screens that need their frame logic (the player under the choice picker)
        for (int i = (int) stack.size() - 2; i >= 0 && stack[(size_t) i + 1]->isModal(); i--) {
            if (stack[(size_t) i]->ticksUnderModal()) {
                stack[(size_t) i]->tick(t);
            }
        }
    }
    if (toastBox->isVisible() && t > toastUntil) {
        toastBox->setVisibility(Visibility::Hidden);
        requestRedraw();
    }
    if (t >= nextClockTick) {
        nextClockTick = t + 1.0;   // the navigation's clock on every page (drawn at the next redraw, at most 1 s later)
        ui::TopNav::setClocks(clockx::localTime());
    }
    applyNavigation();
    loopwatch::mark(loopwatch::SCREENS);
}

void App::onKey(const kbd::Event &k) {
    Screen *s = top();
    if (s == nullptr || s->handleKey(k)) {
        return;
    }
    // not taken by the screen: the controller button that means the same - a universal key (navigation everywhere)
    // or a shortcut of an action this screen offers (its hint bars), never a hidden one (platform/input_actions.h)
    InputEvent e;
    if (actions::route(k, ui::HintBar::declared(s), e)) {
        s->handleInput(e);
    }
}

static_assert(crashguard::SYSTEM_UI == exitflow::SystemUi, "one label");   // i18n-exempt: a compile-time check

// NG17-FIX3: the system's interface over V7 (PS button: home screen, quick menu; or V7 in the background). Its
// changes are logged; the lifecycle trace carries it as exitflow::SystemUi, so the next start can tell a close from
// the system menu (the process is ended without any signal) from an unexpected end (app/crash_guard.h).
bool App::systemUiNow(double t) {
    const sysinfo::SystemUi ui = sysinfo::systemUi();
    const bool on = ui.known && (ui.overlaid || ui.background);
    if (ui.known != systemUiKnown || on != systemUiOn) {
        LOG_I("lifecycle", "system interface: %s (status rc 0x%08x, overlaid %d, background %d, events %d) at %.1f s",
              !ui.known ? "unknown" : on ? "over V7" : "V7 in front", (unsigned) ui.rc, ui.overlaid, ui.background,
              ui.events, t);
        systemUiKnown = ui.known;
        systemUiOn = on;
    }
    return on;
}

void App::run() {
    double nextLifecycleContext = 0;
    LOG_I("app", "main loop running");
    startup::tracker().stage(startup::MAIN_LOOP);
    while (running) {
        if (exitflow::requested()) {
            LOG_I("lifecycle","system close request signal=%d; main owns teardown",exitflow::requestedSignal());
            running=false; break;
        }
        loopwatch::beginPass();   // NG13-FIX2: where a long pass spends its time (player/loop_watch.h)
        c2d::Renderer::flip(false, true);  // input + logic only, no GPU work
        if (!running) {
            break;
        }
        double t = now();
        if (t >= nextLifecycleContext) {
            nextLifecycleContext = t + 0.25;   // labels the lifecycle trace (platform/termination.h); written on change
            // NG16-FIX1: and the work the crash guards judge at the next start (app/crash_guard.h)
            const hwdec::Status hs = hwdec::Broker::get().status();
            const bool stopped = hs.lastReason == hwdec::Reason::Disabled && settingsStore.get().hwDecode;
            const bool session = hs.active && !stopped;
            if (hwSessionSeen && !hs.active && !stopped && hs.sessionPictures > 0) {
                guardSucceeded(settingsStore.get().hwGuard, "hardware decoding");   // i18n-exempt: log text
                if (hwSessionExtended) {
                    guardSucceeded(settingsStore.get().extGuard, "extended hardware decoding");   // i18n-exempt: log text
                }
            }
            hwSessionSeen = session;
            hwSessionExtended = session && hs.extended;
            exitflow::context((settingsStore.get().hwDecode ? exitflow::HardwareSetting : 0u)
                              | (hs.loaded ? exitflow::NativeModules : 0u)
                              | (downloadManager->playbackActive() ? exitflow::VideoPlayer : 0u)
                              | (session ? exitflow::HardwareSession : 0u)
                              | (session && hs.sessionPictures >= 300 ? exitflow::HardwareSteady : 0u)
                              | (stopped ? exitflow::HardwareStopped : 0u)
                              | (session && hs.extended ? exitflow::ExtendedSession : 0u)
                              | (enhanceMarked ? exitflow::Processing : 0u)
                              | (enhanceMarked && t - enhanceMarkedAt >= 10 ? exitflow::ProcessingSteady : 0u)
                              | (gpuMarked ? exitflow::GpuDrawing : 0u)
                              | (gpuMarked && t - gpuMarkedAt >= 10 ? exitflow::GpuSteady : 0u)
                              | (systemUiNow(t) ? exitflow::SystemUi : 0u));
        }
        if (splash != nullptr) {
            splash->tick(t);
            if (splash->finished()) {
                delete splash;   // leaves the renderer's children
                splash = nullptr;
                requestRedraw();
            }
        }
        bool timed = redrawAt > 0 && t >= redrawAt;
        bool animating = splash != nullptr || ui::scrolling(t);
        for (int i = (int) stack.size() - 1; i >= 0 && !animating; i--) {
            animating = stack[(size_t) i]->animating();   // the top screen and those visible under modal ones
            if (!stack[(size_t) i]->isModal()) {
                break;
            }
        }
        if (dirty || timed || animating || forceContinuousRedraw || t - lastDraw > KEEPALIVE_REDRAW) {
            dirty = false;
            if (timed) {
                redrawAt = 0;
            }
            inDrawPass = true;
            C2DRenderer::flip(true, false);  // draw + swap
#ifdef PS4IPTV_HWDEC_VALIDATED
            v7hw::afterSwap();
#endif
            if (refreshMeter.swapped(now())) {
                LOG_I("app", "screen refresh rate (measured): %.2f Hz", refreshMeter.hz());
                enhance::Control::get().setScreenHz(refreshMeter.hz());
#ifdef PS4IPTV_HWDEC_VALIDATED
                v7hw::setRefreshHz(refreshMeter.hz());
#endif
            }
            inDrawPass = false;
            loopwatch::endPass();
            lastDraw = t;
            startup::tracker().firstFrame();   // once: startup complete (the crash guard's state file says so)
        } else {
            SDL_Delay((Uint32) IDLE_SLEEP_MS);
        }
    }
    LOG_I("app", "main loop ended");
    exitflow::boundary(exitflow::Stage::SaveProgress,true);
    // a movie / episode still open keeps its exact position (written synchronously)
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        (*it)->onAppExit();
    }
    saveLibrary();
    exitflow::boundary(exitflow::Stage::SaveProgress,false);
}

void App::favoriteChanged(iptv::ContentType type, const std::string &id, bool on) {
    if (!currentSession.profile.isStremioSource() || type == iptv::ContentType::Live) {
        return;
    }
    StremioAccount::Title t;
    t.id = id;
    t.videoId = id;
    if (type == iptv::ContentType::Movie) {
        t.type = "movie";   // i18n-exempt: Stremio types
        if (const iptv::Movie *m = vodLibrary.movies().find(id)) {
            t.name = m->title.empty() ? m->name : m->title;
            t.poster = m->icon;
        }
    } else {
        t.type = "series";   // i18n-exempt: Stremio types
        if (const iptv::Series *s = vodLibrary.series().find(id)) {
            t.name = s->name;
            t.poster = s->cover;
        }
    }
    stremioAccount.favorite(t, on);
}
