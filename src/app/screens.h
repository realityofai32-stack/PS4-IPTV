// Screen factories (keeps screen classes private to their .cpp files).

#ifndef PS4IPTV_APP_SCREENS_H
#define PS4IPTV_APP_SCREENS_H

#include <functional>
#include <string>
#include <vector>

#include "live_nav.h"
#include "../iptv/models.h"
#include "../media/user_playlists.h"

class App;

class Screen;

namespace screens {

    Screen *makeOnboarding(App &app);

    Screen *makeProfiles(App &app);

    // Add Source: Xtream Codes / M3U / M3U8 Playlist, then the matching editor
    Screen *makeSourceChooser(App &app);

    // empty profile id = add a new profile; playlist profiles open the playlist editor
    Screen *makeProfileEdit(App &app, const iptv::Profile &profile);

    // NG27-FIX1 Stremio: the source chooser's card: the Stremio source's account and add-ons when it exists, the ways
    // to sign in (phone / e-mail) or to start without an account otherwise
    void openStremio(App &app);

    // the Stremio source's account (sign in / out, sync) and add-ons (on / off, add by address, remove)
    Screen *makeStremioManager(App &app);

    // signing in with a phone: Stremio's own link (QR code + short code); onKey(key) once signed in
    Screen *makeStremioLink(App &app, std::function<void(const std::string &key)> onKey);

    // M3U / M3U8 playlist source: name, playlist URL, optional User-Agent; tested before it is saved
    Screen *makePlaylistEdit(App &app, const iptv::Profile &profile);

    // counts of the playlist on screen (never URLs or credentials) + Refresh Playlist
    Screen *makePlaylistInfo(App &app);

    // previousId (NG28-FIX1, Home's source selector): when this source cannot be opened, Back offers that one
    Screen *makeConnect(App &app, const iptv::Profile &profile, const std::string &previousId = "");

    // NG28-FIX1: Home's source selector (the navigation's source chip): the saved sources, switch without a restart
    Screen *makeSourceSwitcher(App &app);

    Screen *makeHome(App &app);

    Screen *makeSection(App &app, const std::string &title, const std::string &message);

    // Live TV browser; startOnFavorites opens the Favorites category
    Screen *makeLive(App &app, bool startOnFavorites = false);

    // full-screen live playback; channels = indices into the live catalog used for zapping, group = what that list
    // is (the in-player channel list opens on it; Auto: one channel -> its category, a longer list -> Results).
    // onExit(streamId) runs when the user leaves, with the channel that was playing last (focus restore).
    Screen *makeLivePlayer(App &app, const std::vector<int> &channels, int index,
                           std::function<void(const std::string &)> onExit = nullptr,
                           livenav::Group group = livenav::Group());

    // ------------------------------------------------------------------ Movies / Series
    // One playable movie or episode (everything the player and the progress store need)
    struct VodItem {
        iptv::ContentType type = iptv::ContentType::Movie;   // Movie, or Series for an episode
        std::string id;               // stream id / episode id
        std::string extension;        // container_extension
        std::string title;            // movie title / episode title ("" = "Episode N")
        std::string image;            // poster / series cover
        int year = 0;
        std::string seriesId;
        std::string seriesName;
        int season = 0;
        int episode = 0;
        double durationHint = 0;      // from the provider metadata, until mpv knows better
        // offline playback: the downloaded file (played instead of the provider URL) and the profile the
        // download belongs to (its progress is kept there). Both "" when streaming in the signed-in profile.
        std::string localPath;
        std::string profileId;
        // Stalker episodes: the play command and its "series" number for create_link ("" / 0 otherwise; when an
        // entry point does not have them, the player takes them from the series' episode list)
        std::string cmd;
        int linkSeries = 0;
        // Local Media: a file from the console's storage, played with the same player and options but outside any
        // source (no progress, history, favorites or next episode); localPath holds the file
        bool localMedia = false;
        // Local Media .strm file (localmedia::parseStreamLink): the address it holds, played instead of localPath (the
        // .strm file stays the item; subtitle files named like it are loaded)
        std::string streamUrl;
        // Stremio add-ons: a stream picked on the details page (the player's stream key: add-on id + what the stream
        // says about itself); "" = the automatic choice
        std::string pickedStream;
    };

    // Discover: movies and series together as rows of posters (the add-ons' catalogs / the source's categories)
    Screen *makeDiscover(App &app);

    // categories + poster grid; opening loads the catalog lazily (saved copy first)
    Screen *makeMovies(App &app);

    Screen *makeSeries(App &app);

    Screen *makeMovieDetail(App &app, const iptv::Movie &movie);

    Screen *makeSeriesDetail(App &app, const iptv::Series &series);

    // opened on a season (number) and episode (number; 0 = its first) once the episode list arrived
    Screen *makeSeriesDetail(App &app, const iptv::Series &series, int season, int episode);

    // plays queue[index]; resume = continue from the saved position. Episodes: the rest of the queue
    // is offered as "next episode". onExit(id of the item playing last) runs when the user leaves.
    Screen *makeVodPlayer(App &app, const std::vector<VodItem> &queue, int index, bool resume,
                          std::function<void(const std::string &)> onExit = nullptr);

    // Local Media: folders and media files on the console's storage (/data, USB), played in the movie player
    Screen *makeLocalMedia(App &app);

    // My Playlists: the user's own M3U playlists (media/user_playlists.h): create, rename, delete, edit entries,
    // reorder, import / export over USB, open as a playlist source
    Screen *makeMyPlaylists(App &app);

    // adds one entry (a channel / an address) to a playlist the user picks, or to a new one; toasts the outcome
    void addToMyPlaylist(App &app, const userpl::Entry &entry);

    // favorites of all types (Live channels, Movies, Series)
    Screen *makeFavorites(App &app);

    // Search across Live TV, Movies and Series; filter: 0 All, 1 Movies, 2 Series, 3 Live TV
    Screen *makeSearch(App &app, int filter = 0);

    enum class SettingsPage {
        Main,
        Storage,        // Storage & downloads: sizes, free space, deleting downloads and caches
        Diagnostics,    // Advanced: technical settings, download diagnostics, log export, build information
        Appearance      // accent color (opened again after an accent change rebuilt the screens)
    };

    Screen *makeSettings(App &app, SettingsPage page = SettingsPage::Main);

#ifdef PS4IPTV_HWDEC_VALIDATED
    void showTestClips(App &app);   // the checkpoint's bundled clips (Settings > Advanced)
#endif

    Screen *makeAbout(App &app);

    // measurements of the download in progress / the last one (speeds, callbacks, flushes; no URL)
#ifdef PS4IPTV_ENGINEERING
    Screen *makeDownloadDiagnostics(App &app);   // NG26: engineering builds only
#endif

    // Downloads: in progress / downloaded movies and episodes (works offline, from the manifest)
    Screen *makeDownloads(App &app);

    // deterministic text rendering check; atStartup: Cross continues to App::firstScreen()
    Screen *makeTextTest(App &app, bool atStartup);

    // Settings > Diagnostics > Hardware decoder test (PS4IPTV_HWDEC builds): the decoder's native steps one at a time
    Screen *makeHwdecTest(App &app);

    // everything the console has to show, in one automatic run (HWDEC_VALIDATED builds)
    Screen *makeConsoleTest(App &app);

    // modal text entry; onDone(text) only when confirmed with OK
    Screen *makeKeyboard(App &app, const std::string &title, const std::string &initial, bool password,
                         std::function<void(const std::string &)> onDone);

    // modal message with buttons; onChoice(index) when a button is chosen, -1 on Circle (if cancellable)
    // modal list in a side panel (Options menus): onChoice(index) on X, -1 on Circle. checked: index shown
    // with a check mark (-1 = none); details: optional second line per option
    Screen *makeMenu(App &app, const std::string &title, const std::vector<std::string> &options, int checked,
                     std::function<void(int)> onChoice, const std::vector<std::string> &details = {});

    // THE choice picker for every setting with 3+ discrete values (Settings, Playback options): a compact list over
    // a darkened screen (the video stays visible behind it), the current value checked and selected first, Up / Down
    // to move, Cross / Enter to choose, Circle / Esc to cancel (ui/choice_model.h). onChoice(index) after it closed,
    // -1 when cancelled.
    Screen *makeChoicePicker(App &app, const std::string &title, const std::vector<std::string> &options, int current,
                             std::function<void(int)> onChoice);

    Screen *makeDialog(App &app, const std::string &title, const std::string &message,
                       const std::vector<std::string> &buttons, std::function<void(int)> onChoice,
                       bool destructive = false);
}

#endif // PS4IPTV_APP_SCREENS_H
