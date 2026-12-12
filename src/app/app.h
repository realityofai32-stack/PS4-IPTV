// Application: renderer, frame loop with on-demand redraw, navigation stack and services.

#ifndef PS4IPTV_APP_APP_H
#define PS4IPTV_APP_APP_H

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "cross2d/c2d.h"
#include "crash_guard.h"
#include "m3u_service.h"
#include "source_service.h"
#include "stremio_account.h"
#include "stalker_service.h"
#include "subtitle_check_service.h"
#include "screen.h"
#include "vod_library.h"
#include "xtream_service.h"
#include "../images/image_loader.h"
#include "../downloads/curl_transport.h"
#include "../downloads/download_manager.h"
#include "../iptv/catalog.h"
#include "../iptv/epg.h"
#include "../iptv/models.h"
#include "../network/jobs.h"
#include "../platform/input.h"
#include "../platform/keyboard.h"
#include "../platform/startup_state.h"
#include "../player/enhance/presets.h"
#include "../player/enhance/refresh.h"
#include "../player/gpu/painter.h"
#include "../player/gpu/warm_up.h"
#include "../player/playback.h"
#include "../storage/library_store.h"
#include "../storage/profile_store.h"
#include "../storage/settings_store.h"
#include "../storage/stream_prefs.h"
#include "../ui/splash.h"

#ifndef APP_DATA_DIR   // the PC preview build (tests/ui-preview) uses its own folder
#define APP_DATA_DIR "/data/PS4IPTV/"
#endif

namespace ui {
    class Label;
}

namespace torrent {
    class Engine;
}

// state of the signed-in profile (source)
struct Session {
    Session();

    unsigned serial;                             // differs for every sign-in: late callbacks check it
    bool connected = false;
    // the provider could not be reached at sign-in and the user continued with saved lists and downloads
    bool offline = false;
    iptv::Profile profile;
    iptv::AccountInfo account;
    bool httpsWarning = false;
    std::vector<iptv::Category> categories[3];   // indexed by iptv::ContentType
    bool categoriesLoaded[3] = {false, false, false};
    iptv::LiveCatalog live;
    bool liveLoaded = false;
    std::string liveNotice;                      // e.g. "showing the saved list"
    std::string learnedLiveFormat;               // Auto format: "ts"/"m3u8" that played after a fallback
    std::set<std::string> seenLanguages;         // track languages met in played files (offered in Settings)

    // the channel list changed (playlist refresh, the user playlists' groups): screens holding indices into `live`
    // rebuild
    unsigned liveGeneration = 0;
    // the user playlists changed while a live player held indices: their groups are rebuilt once it closes
    bool userGroupsPending = false;
    // live player screens open: they hold indices into `live`, so a refreshed playlist waits until they close
    int livePlayers = 0;
    // programme guide answers of this sign-in (the live player's guide panel asks one channel at a time)
    epg::Cache guide;
    // playlist sources
    m3u::Info playlist;                          // what the current list is (Playlist Info)
    bool playlistRefreshing = false;
    std::shared_ptr<iptv::LiveCatalog> pendingLive;   // refreshed list waiting for livePlayers == 0
    m3u::Info pendingPlaylist;
};

enum class ToastKind {
    Info,
    Success,
    Error
};

class App : public c2d::C2DRenderer {

public:

    App();

    // the hardware decoder step the previous run ended in ("" = none; hwdec/broker.h CRASH GUARD)
    const std::string &hwdecCrashStepAtStart() const { return hwdecCrashStep; }

    ~App() override;

    void run();

    void quit() { running = false; }

    // the renderer (SDL / OpenGL ES) could not start: the app shows nothing and exits (main.cpp)
    bool startupFailed() const { return failed; }

    // navigation (changes take effect between frames)
    void push(Screen *screen);

    void pop();

    void replaceAll(Screen *screen);

    Screen *top() const { return stack.empty() ? nullptr : stack.back(); }

    // onboarding, connect to the active profile, or the profile list
    Screen *firstScreen();

    // drawing
    void requestRedraw() { dirty = true; }

    void requestRedrawAt(double when);

    void toast(const std::string &message, ToastKind kind = ToastKind::Info);

    // services
    JobSystem &jobs() { return jobSystem; }

    ProfileStore &profiles() { return profileStore; }

    SettingsStore &settings() { return settingsStore; }

    XtreamService &xtream() { return xtreamService; }

    // sign-in, Live TV, Movies / Series of the source's type (Xtream or Stalker / MAG)
    SourceService &sources() { return sourceService; }

    StalkerService &stalker() { return stalkerService; }

    // NG27-FIX1: the Stremio source's account, add-ons and library (app/stremio_account.h)
    StremioAccount &stremio() { return stremioAccount; }

    // a movie / series was added to / removed from Favorites: with the Stremio source signed in, its account's
    // library follows (no-op otherwise)
    void favoriteChanged(iptv::ContentType type, const std::string &id, bool on);

    M3uService &m3u() { return m3uService; }

    // Movies / Series catalogs (lazy) and their detail caches
    VodLibrary &vod() { return vodLibrary; }

    Session &session() { return currentSession; }

    // a new sign-in starts: forgets the current source's session (pending playlist refreshes are dropped)
    void resetSession();

    // playlist sources: replaces the channel list now, or once no live player holds indices into it
    void setPlaylist(std::shared_ptr<iptv::LiveCatalog> catalog, const m3u::Info &info);

    // playlist sources: downloads the playlist again in the background. The list on screen is replaced only
    // by a valid new playlist; on failure it stays (manual: the outcome is toasted).
    void refreshPlaylist(bool manual);

    // stores a playlist source's channel count / status after a load (Profiles shows it)
    void notePlaylistLoaded(const std::string &profileId, int channels);

    // the user's playlists shown as Live TV groups (app/user_groups.h) are (re)built into the session's channel
    // list: after it loaded and after every change of a playlist / their order / visibility. Waits while a live
    // player holds indices into the list.
    void applyUserGroups();

    LibraryStore &library() { return libraryStore; }

    // the stream that played last per title / series (Stremio add-ons; app/stream_choice.h)
    StreamPrefs &streamPrefs() { return streamPrefsStore; }

    // what went wrong with the add-ons' streams lately (this app run only; app/stream_choice.h)
    streamchoice::Reliability &reliability() { return streamReliability; }

    Playback &playback() { return player; }

    // NG25: subtitle checks after a film stopped (app/subtitle_check_service.h)
    SubtitleCheckService &subtitleChecks() { return subtitleCheck; }

    ImageLoader &images() { return imageLoader; }

    // offline downloads (one transfer at a time on its own thread)
    dl::DownloadManager &downloads() { return *downloadManager; }

    // gives the download manager the current profiles (credentials stay in memory); call after every change
    // of the profile list
    void syncDownloadProfiles();

    // NG27: the torrent engine (torrent/engine.h; started by its first stream) and Settings' torrent rows applied to it
    torrent::Engine &torrents() { return *torrentEngine; }
    void applyTorrentSettings();

    // a video player opened / closed: active downloads pause meanwhile (playback stability first)
    void setPlaybackActive(bool active, bool live = false);

    // the video processing of the settings, now and for later videos; its crash marker while a player is open
    // the result of the console test's decoder pictures (player/hwdec/depth.h)
    static std::string depthFile();

    void applyEnhancement();

    // NG21: Settings' audio processing and audio delay, now and for later files (Playback::setAudioOptions)
    void applyAudio();

    void applyGpuDrawing(bool wanted);
    // gpu: motion smoothing draws on the graphics processor (the setting does not count here); gpuMotion: it searches
    // the motion there as well (NG9; as in playback, where it does whenever it draws)
    // NG18-FIX2: capture puts the processing in the chain even when nothing is processed (a capture step's "before")
    void setDiagnosticPlayback(bool active, int picture = 0, int smooth = 0, bool live = false, bool gpu = false,
                               bool gpuMotion = true, bool broadcast = false, bool capture = false);

    // of the drawing on the graphics processor that runs, or of the last one
    gpu::PainterStats gpuDrawing() const;

    // ... and of its motion search
    gpu::MotionStats gpuMotion() const;

    gpu::RestoreStats gpuRestore() const;   // NG18 Picture Restoration on the graphics processor

    // applies Settings > Language and rebuilds the screens, so every label is in the new language
    void applyLanguage(bool rebuildScreens);

    // applies Settings > Appearance > Accent color; rebuildScreens: every screen is built again (colours are read
    // when shapes are created), back in Settings > Appearance
    void applyAccent(bool rebuildScreens);

    // Settings > Language > Keyboard layout (physical keyboard); "auto" follows the UI language
    void applyKeyboardLayout();

    // persists favorites/history; logs and toasts on failure
    void saveLibrary();

    // periodic progress during playback: what changed is serialized now, written (with its fsync) by a worker so
    // the video never waits for the disk; a later saveLibrary() is never overtaken (LibraryStore::write)
    void saveLibraryInBackground();

    double now() const;

    const std::string &romfs() const { return romfsPath; }

private:

    void onUpdate() override;

    void logic();

    void applyNavigation();

    void updateVisibility();

    void applyPendingPlaylist();

    void onKey(const kbd::Event &event);

    // startup: one frame of the loading screen between startup stages (at most 30 per second, none when `force` is
    // false and the last one is recent); no app logic runs inside it
    void splashFrame(bool force);

    // first member: constructed right after the renderer base class (SDL / GL), before every other member
    bool membersStage = (startup::tracker().stage(startup::APP_MEMBERS), true);
    bool running = true;
    bool failed = false;
    // NG16-FIX1: what the crash guards decided at this start (app/crash_guard.h), told once the first screen is up
    crashguard::Verdict hwdecVerdict = crashguard::Verdict::Ignored;
    crashguard::Verdict gpuVerdict = crashguard::Verdict::Ignored;
    crashguard::Verdict fxVerdict = crashguard::Verdict::Ignored;
    bool fxAllowed = true;           // video processing may run in this start
    bool enhanceMarked = false;
    double enhanceMarkedAt = 0;
    bool gpuMarked = false;
    double gpuMarkedAt = 0;
    bool hwSessionSeen = false;      // a hardware session was running at the last look (guard: a good end clears points)
    bool hwSessionExtended = false;
    void guardSucceeded(crashguard::Feature &f, const char *what);   // a good end: points cleared, saved
    bool gpuMotionWanted = true;     // the drawing on the graphics processor searches motion as well
    bool livePlayback = false;
    enhance::RefreshMeter refreshMeter;
    std::string hwdecCrashStep;    // the native step the previous run ended in ("" = it did not end in such work)
    bool inDrawPass = false;
    bool dirty = true;
    double redrawAt = 0;
    double lastDraw = 0;
    double nextClockTick = 0;   // the navigation clocks (ui::TopNav::setClocks)
    bool forceContinuousRedraw = false;
    bool systemUiKnown = false, systemUiOn = false;   // NG17-FIX3: the last look (App::systemUiNow)
    bool systemUiNow(double t);

    std::string romfsPath;
    JobSystem jobSystem;
    ProfileStore profileStore;
    SettingsStore settingsStore;
    XtreamService xtreamService;
    StalkerService stalkerService;
    XmltvService xmltvService;
    MediaBrowserService mediaService;
    StremioService stremioService;
    StremioAccount stremioAccount{jobSystem, APP_DATA_DIR};
    SourceService sourceService;
    M3uService m3uService;
    CancelToken playlistToken;
    VodLibrary vodLibrary;
    LibraryStore libraryStore;
    StreamPrefs streamPrefsStore{APP_DATA_DIR};
    streamchoice::Reliability streamReliability;
    Playback player;
    SubtitleCheckService subtitleCheck{jobSystem, APP_DATA_DIR, [this](const std::string &m) { toast(m); }};
    ImageLoader imageLoader;
    std::unique_ptr<dl::CurlTransport> downloadTransport;
    std::unique_ptr<dl::DownloadManager> downloadManager;
    std::unique_ptr<torrent::Engine> torrentEngine;
    Session currentSession;
    InputManager input;
    PhysicalKeyboard keyboard;
    std::vector<kbd::Event> heldKeys;   // keys waiting for the screen a previous key opened
    void *ownPad = nullptr;          // pad opened by us when libcross2d had none at startup
    double nextPadProbe = 0;
    bool clockChecked = false;

    ui::Splash *splash = nullptr;       // the loading screen, from the settings until the first screen (ui/splash.h)
    double splashShownAt = 0;
    double splashDrawnAt = 0;

    c2d::RectangleShape *screenLayer = nullptr;
    c2d::RectangleShape *toastBox = nullptr;
    ui::Label *toastText = nullptr;
    double toastUntil = 0;

    std::vector<Screen *> stack;
    std::vector<std::pair<int, Screen *>> pendingOps;  // 0 push, 1 pop, 2 replaceAll
    std::vector<Screen *> graveyard;
};

#endif // PS4IPTV_APP_APP_H
