// Shared screen building blocks.

#ifndef PS4IPTV_SCREENS_COMMON_H
#define PS4IPTV_SCREENS_COMMON_H

#include <string>
#include <utility>
#include <vector>

#include "../app/app.h"
#include "../app/screens.h"
#include "../downloads/download_model.h"
#include "../i18n/i18n.h"
#include "../ui/components.h"
#include "../ui/text.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

// every screen text comes from the localization tables (src/i18n): tr("key"), tr("key", {args})
using i18n::tr;

// hints and shortcuts name actions: {A::Confirm, tr("common.open")} (platform/input_actions.h)
using A = actions::Action;

namespace screens {

    // control hints name actions (platform/input_actions.h), drawn for the active device (DS4 glyphs / key caps)
    using Hints = std::vector<ui::Hint>;

    // ---- the V7 design's navigation on every page (design-references/)
    enum class Section {
        None,        // pages outside a source (profiles, source editors): the V7 symbol and the hairline only
        Home,
        Discover,
        Live,
        Movies,
        Series,
        Local,
        Search,
        Favorites,
        Downloads,
        Settings
    };

    // Home lists the sections the signed-in source has (in its navigation's order); every other page draws the same
    // navigation with its own section marked. Without a source (or Section::None): the V7 symbol and the hairline.
    void setNavSections(const std::vector<Section> &sections);

    const std::vector<Section> &navSections();

    // a section's tab caption and line icon
    ui::NavSection navEntry(Section section);

    // the navigation of a page (not focusable: Circle goes back to Home, whose navigation is): the section marked
    ui::TopNav *pageNav(c2d::C2DObject *parent, Section section);

    // the navigation, then the page line under its hairline: the title (+ optional subtitle after it) at the left. On
    // the pages of a navigation section (Live TV, Movies, Series, Local Media, Discover) the tab already names it: the
    // title is not repeated and the page line starts with headerContext's text. Returns the title.
    ui::Label *header(c2d::C2DObject *parent, const std::string &title, const std::string &subtitle = "",
                      Section section = Section::None);

    // the contextual part of the page line, on the title's baseline: "All movies   64 movies · Provider order" or
    // "0 B downloaded · 347 GB free". Call place() after changing its text.
    class HeaderContext {
    public:
        HeaderContext(c2d::C2DObject *parent, ui::Label *title);

        // lead: stronger part (the open category), rest: quieter part after it (counts, order)
        void set(const std::string &lead, const std::string &rest = "");

    private:
        ui::Label *title;
        ui::Label *lead;
        ui::Label *rest;
    };

    // a status on the page line, right-aligned at the safe edge ("Refreshing...", "Saved list")
    ui::Label *headerStatus(c2d::C2DObject *parent);

    // detail pages: the navigation with their section marked, nothing under the hairline (layout::DETAIL_TOP)
    void breadcrumb(c2d::C2DObject *parent, Section section);

    // scrolling pages: content slides under an eased fade and a solid band behind the controller hints
    void bottomFade(c2d::C2DObject *parent);

    // ---- series episode playback: the one setup every entry point uses (Series Detail, Continue Watching / the
    // Home hero, Downloads), so the player always has the same episode context (app/auto_next.h episodeQueue)

    // the series' catalog in memory (VodLibrary::seriesInfo), when it may describe this episode: it belongs to the
    // signed-in profile (a download of another profile has its own provider). nullptr otherwise.
    std::shared_ptr<const iptv::SeriesInfo> episodeCatalog(App &app, const VodItem &episode);

    // the player's queue for a series episode: the catalog order when the catalog is in memory (downloaded copies
    // play from the disk), else the series' downloads, else the episode alone. position: the episode's index.
    std::vector<VodItem> seriesEpisodeQueue(App &app, const VodItem &episode, int &position);

    // plays a series episode (resume: from its saved position) with that queue
    Screen *playSeriesEpisode(App &app, const VodItem &episode, bool resume,
                              std::function<void(const std::string &)> onExit = nullptr);

    // ---- the players' technical information

    // "Hardware (PS4, experimental) · decode 3.1 ms · copy 1.2 ms" only while mpv decodes with the PS4 decoder AND it
    // produced pictures; otherwise "Software", with why the hardware decoder is not used when it was asked for
    std::string decoderInfo(const StreamInfo &si);

    // NG20: how the picture's colours are drawn (player/colour_plan.h): "As decoded (SDR)", "HDR10 → SDR, tone mapped
    // (1000 nit)", "HLG → SDR (BT.709)", "BT.2020 → BT.709", "... → BT.709, approximate"; "-" before the picture
    std::string colourInfo(const StreamInfo &si);

    // NG16-FIX1: why hardware decoding is not used in this start when a crash guard holds it (an i18n key, nullptr:
    // it is not held); set by App at start, shown by decoderInfo
    void setHardwareGuardNote(const char *key);

    // V7's own video processing: what really runs now (not only what is set), its time per picture and its limit
    std::string processingInfo();

    // NG25: whether the technical details show this line in this edition (Lite: no picture / smoothing lines)
    bool infoLineInEdition(const char *key);

    // motion smoothing: the measured rates, the pictures really made and repeated, the delay, or why it does nothing
    std::string smoothingInfo(const StreamInfo &si);

    // how much work the motion smoothing is: the threads' load, the time of a pair, how often mpv had to wait
    std::string smoothingLoad();
    // NG28-FIX1: "Dropped" in Technical info: mpv's drops, the decoder's, and those soon after a wait for smoothing
    std::string droppedText(const StreamInfo &si);

    // what V7 Player sends to the console's audio output (not the source's channels): "Stereo PCM, 48000 Hz (from 5.1)"
    // NG21: "In sync", "+75 ms (sound later)", "−50 ms (sound earlier)"
    std::string audioDelayText(int ms);

    // NG21: with what V7's audio chain does (the plan of the playing file)
    std::string audioOutputInfo(const StreamInfo &si, const audiofx::Plan &plan);

    // "8.4 Mbit/s" ("-" when not known)
    std::string bitrateText(double bitsPerSecond);

    // NG26: the technical information a viewer reads (both players), as (name, value) rows: the picture, frame rate,
    // bitrate, dynamic range, audio and decoder; Premium adds what its processing does. A value that was measured or
    // estimated says so, one that is not known yet says that. The detailed counters are for engineering builds only.
    std::vector<std::pair<std::string, std::string>> playbackSummary(const StreamInfo &si, const audiofx::Plan &plan);

    // NG26: the players' technical information panel: a title, then rows of a muted name and its value; engineering
    // builds add a second column with the detailed lines (setDetail)
    class InfoPanel {
    public:
        // the panel's top left corner (rightEdge: x is where its right edge goes); it starts hidden
        c2d::RectangleShape *build(c2d::C2DObject *parent, float x, float y, bool rightEdge);

        void set(const std::vector<std::pair<std::string, std::string>> &rows);

#ifdef PS4IPTV_ENGINEERING
        void setDetail(const std::string &text);   // the engineering counters, a second column
#endif

        c2d::RectangleShape *box = nullptr;

    private:
        static constexpr int ROWS = 10;
        static constexpr float W = 760, DETAIL_W = 780, TOP = 92, PITCH = 40, NAME_W = 230, PAD = 36;
        ui::Label *names[ROWS] = {};
        ui::Label *values[ROWS] = {};
        ui::Label *detail = nullptr;
        float right = 0;
        bool alignRight = false;
        int shown = 0;

        void fit();
    };

    // ---- Stremio add-ons: what the add-ons offer for a title (app/stremio_service.h streams)

    // what the automatic order looks at: the language settings, the preferred sources, what went wrong lately
    // (runtimeSeconds: the title's, 0 = unknown)
    streamchoice::Context sourceContext(App &app, double runtimeSeconds);

    // NG27: the torrent among `options` a download takes: the first one in the automatic order (-1 = none)
    int bestTorrent(App &app, const std::vector<sources::StreamOption> &options, double runtimeSeconds);

    // NG27: a download of `base` (kind, content id, titles, poster, series fields) from the torrent `o`, kept in the
    // add-ons' library (their progress and history go on with it)
    dl::Item torrentDownload(App &app, dl::Item base, const sources::StreamOption &o);

    // NG27: runs `go` once torrents are allowed: at once, or after the peer-to-peer notice was accepted (Settings >
    // Storage > Torrents remembers it); nothing when the viewer declines
    void withTorrentConsent(App &app, std::function<void()> go);

    // what the player measured when this stream played in this app run (nullptr: it did not play yet)
    const quality::Verified *measuredStream(App &app, const std::string &itemId, const sources::StreamOption &o);

    void setMeasuredStream(App &app, const std::string &itemId, const sources::StreamOption &o,
                           const quality::Verified &v);

    // a short display code of a language: "tur" -> "TR", "eng" -> "EN", "mul" -> "MULTI"
    std::string languageCode(const std::string &iso);

    // the details page's line: "Looking for sources…", "6 sources from 2 add-ons · best 1080p H.264 · TR dub ·
    // TR subtitles", "No playable source (2 add-ons asked)"
    std::string sourcesSummary(App &app, const StremioService::StreamsUpdate &u, double runtimeSeconds = 0);

    // The source sheet (screens/source_sheet.cpp): Automatic, then every stream in the automatic order, with what is
    // known about each and where it comes from. onPick(key, address) with the chosen stream's key
    // (streamchoice::pickKey; streams can share one) and its address (exact, but only for this answer), "" and "" for
    // Automatic (the item's earlier hand pick is forgotten). playing: the key of the stream playing now (the
    // player; no Automatic row), "" on the details pages.
    void showSourceSheet(App &app, const std::string &title, const std::string &itemId,
                         const StremioService::StreamsUpdate &u, double runtimeSeconds,
                         std::function<void(const std::string &, const std::string &)> onPick,
                         const std::string &playing = "");

    // a row of buttons, each as wide as its caption, always inside `room`
    void layoutButtons(ui::Button *const *buttons, int count, float x, float y, float room);

    // a framed poster like Home's showcase: the edge light (ui::AmbientLight) below it, posterFrame() after it

    void posterFrame(c2d::C2DObject *parent, const c2d::FloatRect &rect);

    // the controller hints at the bottom; rule: the hairline above them (pages; false over video)
    ui::HintBar *hintBar(c2d::C2DObject *parent, const Hints &hints, bool rule = true);

    // the key / button that performs an action on the active device, for sentences ("Press {0} to try again"):
    // "X", "Square", "OPTIONS" on the controller; "Enter", "F", "Del" on the keyboard
    std::string keyName(actions::Action action);

    // playback HUD shade over the video, added to `parent` (a HUD band of `height`, at its top or bottom edge):
    // `solid` px of the overlay at the screen edge (behind the text), then an eased fade into the picture. The
    // smoothstep fade is flat at both ends, so neither the join nor the end shows a line over bright video.
    void hudShade(c2d::C2DObject *parent, float height, float solid, bool top);


    std::string hostOf(const std::string &server);

    // "Xtream Codes" / "M3U / M3U8"
    std::string sourceTypeName(iptv::SourceType type);

    // where a source is, safe to show: the Xtream host, or the playlist's host and file name (never the
    // credentials / tokens a playlist URL may contain)
    std::string sourceLocation(const iptv::Profile &profile);

    std::string mask(const std::string &secret);

    // "Active - expires 21 Sep 2027 - 0/1 connections"
    std::string accountSummary(const iptv::AccountInfo &account);

    // video geometry values as shown to the user (Playback Options, Settings, technical info)
    std::string aspectName(display::Aspect aspect);

    std::string cropName(display::Crop crop);

    std::string zoomName(int percent);

    // "Centered", "Left 50%", "Down 25%"
    std::string positionName(int step, bool horizontal);

    // "Auto / Source  ·  None  ·  100%"
    std::string geometrySummary(const display::Geometry &g);

    // a row with a caption on the left and a value on the right, used by forms and settings
    class FieldRow : public c2d::RectangleShape {
    public:
        FieldRow(const c2d::FloatRect &rect, const std::string &caption);

        void setValue(const std::string &value, bool placeholder = false);

        void setCaption(const std::string &caption);

        void setFocused(bool focused);

    private:
        ui::Label *captionLabel;
        ui::Label *valueLabel;
    };
}

#endif // PS4IPTV_SCREENS_COMMON_H
