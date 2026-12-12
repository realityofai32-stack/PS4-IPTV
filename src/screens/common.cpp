#include "common.h"
#include "../app/edition.h"
#include "../app/source_info.h"
#include "../app/auto_next.h"
#include "../app/offline.h"
#include "../app/stream_choice.h"
#include "../downloads/download_model.h"
#include "../torrent/magnet.h"
#include "../player/enhance/presets.h"
#include "../player/hwdec/broker.h"
#include "../iptv/stream_quality.h"
#include "../core/utf8.h"
#include "../iptv/m3u.h"
#include "../platform/clock.h"
#include "../platform/log.h"

using namespace c2d;

namespace screens {

    namespace {
        std::vector<Section> &sectionsNow() {
            static std::vector<Section> v;
            return v;
        }

        bool isTab(Section s) {
            return s == Section::Home || s == Section::Discover || s == Section::Live || s == Section::Movies
                   || s == Section::Series || s == Section::Local;
        }

        // the page line's title: 34 px semibold; context and status sit on its baseline
        const unsigned PAGE = theme::PAGE_TITLE;

        float onTitleBaseline(unsigned size) {
            return layout::HEADER_Y + std::round(0.99f * (float) (PAGE - size));
        }
    }

    void setNavSections(const std::vector<Section> &sections) {
        sectionsNow() = sections;
    }

    const std::vector<Section> &navSections() {
        return sectionsNow();
    }

    ui::NavSection navEntry(Section s) {
        switch (s) {
            case Section::Home:
                return {tr("nav.home"), ui::Pict::Home};
            case Section::Discover:
                return {tr("nav.discover"), ui::Pict::Discover};
            case Section::Live:
                return {tr("home.live_tv"), ui::Pict::LiveTv};
            case Section::Movies:
                return {tr("home.movies"), ui::Pict::Movies};
            case Section::Series:
                return {tr("home.series"), ui::Pict::Series};
            case Section::Local:
                return {tr("home.local_media"), ui::Pict::Folder};
            default:
                return {"", ui::Pict::None};
        }
    }

    ui::TopNav *pageNav(C2DObject *parent, Section section) {
        const std::vector<Section> &all = sectionsNow();
        if (section == Section::None || all.empty()) {
            // outside a source: the V7 symbol and the hairline
            namespace H = layout::home;
            auto *m = new ui::BrandMark(H::BRAND_MARK_H);
            m->setPosition(theme::SAFE_X, H::NAV_Y + std::round((H::NAV_H - H::BRAND_MARK_H) / 2));
            parent->add(m);
            ui::box(parent, FloatRect(theme::SAFE_X, H::HAIRLINE_Y, theme::CONTENT_W, 1), theme::divider(), 0);
            return nullptr;
        }
        std::vector<ui::NavSection> tabs;
        int current = -1;
        for (Section s: all) {
            if (isTab(s)) {
                if (s == section) {
                    current = (int) tabs.size();
                }
                tabs.push_back(navEntry(s));
            }
        }
        auto *nav = new ui::TopNav(tabs, tr("home.search"));
        const int n = (int) tabs.size();
        if (current < 0) {
            // Search, Favorites, Downloads, Settings follow the sections
            current = section == Section::Search ? n : section == Section::Favorites ? n + 1
                    : section == Section::Downloads ? n + 2 : section == Section::Settings ? n + 3 : -1;
        }
        nav->setCurrent(current);
        nav->setClock(clockx::localTime());
        parent->add(nav);
        return nav;
    }

    ui::Label *header(C2DObject *parent, const std::string &title, const std::string &subtitle, Section section) {
        pageNav(parent, section);
        const float x = theme::SAFE_X;
        const bool tab = isTab(section) && !sectionsNow().empty();
        auto *t = ui::label(parent, tab ? "" : title, PAGE, x, layout::HEADER_Y, ui::Weight::SemiBold);
        t->setMaxWidth(theme::CONTENT_W);
        if (!subtitle.empty()) {
            const float sx = tab ? x : x + t->width() + layout::HEADER_CONTEXT_GAP;
            auto *sub = ui::label(parent, subtitle, theme::LABEL, sx, onTitleBaseline(theme::LABEL), ui::Weight::Regular,
                                  theme::textSecondary());
            sub->setMaxWidth(std::max(0.0f, layout::SAFE_RIGHT - sx));
        }
        return t;
    }

    HeaderContext::HeaderContext(C2DObject *parent, ui::Label *t) : title(t) {
        lead = ui::label(parent, "", PAGE, 0, layout::HEADER_Y, ui::Weight::SemiBold, theme::textPrimary());
        rest = ui::label(parent, "", theme::LABEL, 0, onTitleBaseline(theme::LABEL), ui::Weight::Regular,
                         theme::textSecondary());
    }

    void HeaderContext::set(const std::string &l, const std::string &r) {
        lead->setText(l);
        rest->setText(r);
        // after the page's title; where the navigation names the page (no title), the context leads the line
        const bool titled = !title->getText().empty();
        const bool asTitle = !titled;
        lead->setCharSize(asTitle ? PAGE : theme::BODY);
        lead->setPosition(0, asTitle ? layout::HEADER_Y : onTitleBaseline(theme::BODY));
        float x = titled ? title->getPosition().x + title->width() + layout::HEADER_CONTEXT_GAP : theme::SAFE_X;
        // leaves room for a status at the right end of the line
        const float limit = layout::SAFE_RIGHT - 340;
        lead->setPosition(std::round(x), lead->getPosition().y);
        lead->setMaxWidth(std::max(0.0f, limit - x));
        float rx = l.empty() ? x : x + lead->width() + layout::HEADER_CONTEXT_GAP;
        rest->setPosition(std::round(rx), onTitleBaseline(theme::LABEL));
        rest->setMaxWidth(std::max(0.0f, limit - rx));
    }

    ui::Label *headerStatus(C2DObject *parent) {
        auto *l = ui::label(parent, "", theme::LABEL, 0, onTitleBaseline(theme::LABEL), ui::Weight::Regular,
                            theme::textMuted());
        l->setAlign(ui::Align::Right, layout::SAFE_RIGHT);
        l->setMaxWidth(320);
        return l;
    }

    void breadcrumb(C2DObject *parent, Section section) {
        pageNav(parent, section);
    }

    void bottomFade(C2DObject *parent) {
        const float solidY = layout::BOTTOM_SOLID_Y;
        ui::fade(parent, FloatRect(0, layout::BOTTOM_FADE_Y, theme::SCREEN_W, solidY - layout::BOTTOM_FADE_Y),
                 theme::background(), ui::Edge::Bottom);
        ui::box(parent, FloatRect(0, solidY, theme::SCREEN_W, theme::SCREEN_H - solidY), theme::background(), 0);
    }

    std::shared_ptr<const iptv::SeriesInfo> episodeCatalog(App &app, const VodItem &episode) {
        if (episode.type != iptv::ContentType::Series || episode.seriesId.empty()) {
            return nullptr;
        }
        if (!episode.profileId.empty() && episode.profileId != app.session().profile.id) {
            return nullptr;   // another profile's download: the signed-in provider's ids mean something else
        }
        return app.vod().seriesInfo(episode.seriesId);
    }

    std::vector<VodItem> seriesEpisodeQueue(App &app, const VodItem &episode, int &position) {
        const std::string owner = episode.profileId.empty() ? app.session().profile.id : episode.profileId;
        std::vector<VodItem> downloaded;
        for (const dl::Item &d: offline::seriesEpisodes(app.downloads(), owner, episode.seriesId)) {
            downloaded.push_back(offline::itemFor(app.downloads(), d));
        }
        std::shared_ptr<const iptv::SeriesInfo> info = episodeCatalog(app, episode);
        std::vector<VodItem> q = autonext::episodeQueue(episode, info.get(), downloaded, app.session().offline, position);
        for (size_t i = 0; i < q.size(); i++) {
            if ((int) i != position && q[i].localPath.empty()) {
                offline::preferLocal(app.downloads(), q[i], owner);   // a downloaded copy plays from the disk
            }
        }
        return q;
    }

    Screen *playSeriesEpisode(App &app, const VodItem &episode, bool resume,
                              std::function<void(const std::string &)> onExit) {
        int position = 0;
        std::vector<VodItem> q = seriesEpisodeQueue(app, episode, position);
        return makeVodPlayer(app, q, position, resume, std::move(onExit));
    }

    void layoutButtons(ui::Button *const *buttons, int count, float x, float y, float room) {
        namespace D = layout::detail;
        float total = 0;
        for (int i = 0; i < count; i++) {
            total += buttons[i]->fitWidth(D::BUTTON_MIN_W, D::BUTTON_MAX_W) + (i > 0 ? D::BUTTON_GAP : 0);
        }
        const float gaps = D::BUTTON_GAP * (float) std::max(0, count - 1);
        // too wide together (long translations): each gives up its share and its caption gets smaller
        const float scale = total > room ? (room - gaps) / (total - gaps) : 1;
        for (int i = 0; i < count; i++) {
            if (scale < 1) {
                buttons[i]->setWidth(std::floor(buttons[i]->getSize().x * scale));
            }
            buttons[i]->setPosition(x, y);
            x += buttons[i]->getSize().x + D::BUTTON_GAP;
        }
    }

    void posterFrame(C2DObject *parent, const FloatRect &r) {
        auto *frame = ui::box(parent, r, theme::none(), theme::RADIUS);
        frame->setOutlineColor(theme::divider());
        frame->setOutlineThickness(1.5f);
    }

    void hudShade(C2DObject *parent, float height, float solid, bool top) {
        const Color c = theme::overlay();
        const float w = theme::SCREEN_W;
        if (top) {
            ui::box(parent, FloatRect(0, 0, w, solid), c, 0);
            ui::fade(parent, FloatRect(0, solid, w, height - solid), c, ui::Edge::Top);
        } else {
            ui::fade(parent, FloatRect(0, 0, w, height - solid), c, ui::Edge::Bottom);
            ui::box(parent, FloatRect(0, height - solid, w, solid), c, 0);
        }
    }

    ui::HintBar *hintBar(C2DObject *parent, const Hints &hints, bool rule) {
        if (rule) {
            // the hairline above the hints (pages; not over video)
            ui::box(parent, FloatRect(theme::SAFE_X, layout::HINTS_RULE_Y, theme::CONTENT_W, 1), theme::divider(), 0);
        }
        auto *bar = new ui::HintBar();
        bar->setOwner(parent);   // screens pass themselves: the bar's actions are the screen's keyboard shortcuts
        bar->setHints(hints);
        parent->add(bar);
        return bar;
    }

    std::string keyName(actions::Action action) {
        const actions::Binding &b = actions::binding(action);
        if (actions::tracker().active() == actions::Device::Keyboard && actions::hasKeyboard(action)) {
            return actions::keyLabel(b.keys[0], tr("keys.space"));
        }
        if (b.dpad) {
            return tr("buttons.dpad");
        }
        switch (b.pad) {
            case PadButton::Cross:
                return tr("buttons.cross");
            case PadButton::Circle:
                return tr("buttons.circle");
            case PadButton::Square:
                return tr("buttons.square");
            case PadButton::Triangle:
                return tr("buttons.triangle");
            case PadButton::Options:
                return tr("buttons.options");
            case PadButton::L1:
                return b.pad2 == PadButton::R1 ? "L1 / R1" : "L1";
            case PadButton::R1:
                return "R1";
            case PadButton::L2:
                return b.pad2 == PadButton::R2 ? "L2 / R2" : "L2";
            case PadButton::R2:
                return "R2";
            default:
                return "";
        }
    }

    std::string aspectName(display::Aspect aspect) {
        return aspect == display::Aspect::Source ? tr("geometry.aspect_source") : display::aspectLabel(aspect);
    }

    std::string cropName(display::Crop crop) {
        return crop == display::Crop::None ? tr("geometry.crop_none")
                                           : crop == display::Crop::Fill ? tr("geometry.crop_fill")
                                                                         : display::cropLabel(crop);
    }

    std::string zoomName(int percent) {
        return tr("geometry.zoom_value", {std::to_string(display::clampZoom(percent))});
    }

    std::string positionName(int step, bool horizontal) {
        step = display::clampPosition(step);
        if (step == 0) {
            return tr("geometry.centered");
        }
        std::string amount = std::to_string(std::abs(step) * 100 / display::POSITION_STEPS);
        const char *key = horizontal ? (step < 0 ? "geometry.left" : "geometry.right")
                                     : (step < 0 ? "geometry.up" : "geometry.down");
        return tr(key, {amount});
    }

    std::string geometrySummary(const display::Geometry &g) {
        const std::string sep = "  \xC2\xB7  ";
        return aspectName(g.aspect) + sep + cropName(g.crop) + sep + zoomName(g.zoom);
    }

    std::string hostOf(const std::string &server) {
        size_t s = server.find("://");
        return s == std::string::npos ? server : server.substr(s + 3);
    }

    std::string sourceTypeName(iptv::SourceType type) {
        return tr(type == iptv::SourceType::M3u ? "source.type_m3u_short"
                  : type == iptv::SourceType::Stalker ? "source.type_stalker_short"
                  : type == iptv::SourceType::Jellyfin ? "source.type_jellyfin_short"
                  : type == iptv::SourceType::Stremio ? "source.type_stremio_short" : "source.type_xtream");
    }

    std::string sourceLocation(const iptv::Profile &p) {
        if (p.isStremioSource()) {   // NG27-FIX1: the account (its add-ons are in the source's own file)
            return p.stremioSignedIn() ? tr("stremio.signed_in_as", {p.username}) : tr("stremio.no_account");
        }
        return p.isPlaylist() || p.isAddon() ? m3u::displayUrl(p.playlistUrl) : hostOf(p.server);
    }

    std::string mask(const std::string &secret) {
        std::string out;
        size_t n = utf8::length(secret);
        for (size_t i = 0; i < n; i++) {
            out += "\xE2\x80\xA2";  // bullet
        }
        return out;
    }

    std::string accountSummary(const iptv::AccountInfo &a) {
        // the provider's status word is shown as sent; only the app's own words are translated
        std::string s = a.status.empty() ? i18n::tr("account.active") : a.status;
        if (a.trial) {
            s = i18n::tr("account.trial", {s});
        }
        s += "  \xE2\x80\xA2  " + (a.expiresAt > 0 ? i18n::tr("account.expires", {clockx::localDate(a.expiresAt)})
                                                   : i18n::tr("account.no_expiry"));
        if (a.maxConnections > 0) {
            s += "  \xE2\x80\xA2  " + i18n::tr("account.connections", {std::to_string(a.activeConnections),
                                                                        std::to_string(a.maxConnections)});
        }
        return s;
    }

    FieldRow::FieldRow(const FloatRect &rect, const std::string &caption) : RectangleShape(rect) {
        setCornersRadius(theme::RADIUS_SMALL);
        setCornerPointCount(8);
        captionLabel = ui::label(this, caption, theme::BODY, 28, ui::Label::centerOffset(theme::BODY, rect.height),
                                 ui::Weight::SemiBold, theme::textSecondary());
        valueLabel = ui::label(this, "", theme::BODY, 360, ui::Label::centerOffset(theme::BODY, rect.height));
        valueLabel->setMaxWidth(rect.width - 360 - 28);
        setFocused(false);
    }

    void FieldRow::setValue(const std::string &value, bool placeholder) {
        valueLabel->setText(value);
        valueLabel->setColor(placeholder ? theme::textMuted() : theme::textPrimary());
    }

    void FieldRow::setCaption(const std::string &caption) {
        captionLabel->setText(caption);
    }

    void FieldRow::setFocused(bool focused) {
        setFillColor(focused ? theme::cardHover() : theme::surface());
        setOutlineColor(theme::accent());
        setOutlineThickness(focused ? theme::FOCUS_BORDER : 0);
        captionLabel->setColor(focused ? theme::textPrimary() : theme::textSecondary());
    }
}

namespace screens {

    std::string languageCode(const std::string &iso) {
        return sourceinfo::languageCode(iso);
    }

    streamchoice::Context sourceContext(App &app, double runtimeSeconds) {
        const Settings &st = app.settings().get();
        streamchoice::Context c;
        c.audioLanguage = st.audioLanguage;
        if (st.subtitleMode != tracks::SubtitleMode::Off) {
            c.subtitleLanguage = st.subtitleLanguage.empty() ? st.audioLanguage : st.subtitleLanguage;
        }
        c.runtimeSeconds = runtimeSeconds;
        c.preference = st.sourcePreference;
        c.reliability = &app.reliability();
        c.now = app.now();
        return c;
    }

    int bestTorrent(App &app, const std::vector<sources::StreamOption> &options, double runtimeSeconds) {
        for (size_t i: streamchoice::order(options, sourceContext(app, runtimeSeconds))) {
            if (i < options.size() && options[i].isTorrent()) {
                return (int) i;
            }
        }
        return -1;
    }

    dl::Item torrentDownload(App &app, dl::Item base, const sources::StreamOption &o) {
        base.profileId = iptv::ADDON_LIBRARY_ID;
        base.profileName = app.session().profile.name;
        base.torrent = torrent::canonicalMagnet(o.torrent, true);
        base.torrentFile = o.torrent.fileIdx;
        base.torrentName = !o.torrent.filename.empty() ? o.torrent.filename : o.filename;
        // the container the file name says (mpv reads the file's own format either way)
        std::string ext;
        size_t dot = base.torrentName.rfind('.');
        if (dot != std::string::npos) {
            ext = base.torrentName.substr(dot + 1);
        }
        base.extension = dl::sanitizeExtension(ext.empty() ? "mkv" : ext);
        return base;
    }

    void withTorrentConsent(App &app, std::function<void()> go) {
        if (app.settings().get().torrentsAllowed) {
            go();
            return;
        }
        App *a = &app;
        app.push(makeDialog(app, tr("torrent.notice.title"), tr("torrent.notice.text"),
                            {tr("common.cancel"), tr("torrent.notice.allow")}, [a, go](int c) {
            if (c != 1) {
                return;
            }
            a->settings().get().torrentsAllowed = true;
            std::string err;
            if (!a->settings().save(&err)) {
                LOG_W("ui", "settings not saved: %s", err.c_str());
            }
            LOG_I("ui", "torrents allowed by the viewer");   // i18n-exempt: log text
            go();
        }));
    }

    namespace {
        std::map<std::string, quality::Verified> &measuredStreams() {
            static std::map<std::string, quality::Verified> streams;   // this app run only
            return streams;
        }

        // per source and title: add-ons often give every title's streams the same names ("1080p"), and a value
        // measured for one title must never be shown for another
        std::string measuredKey(App &app, const std::string &itemId, const sources::StreamOption &o) {
            return app.session().profile.id + "\x1F" + itemId + "\x1F" + streamchoice::pickKey(o);
        }
    }

    const quality::Verified *measuredStream(App &app, const std::string &itemId, const sources::StreamOption &o) {
        auto it = measuredStreams().find(measuredKey(app, itemId, o));
        return it == measuredStreams().end() ? nullptr : &it->second;
    }

    void setMeasuredStream(App &app, const std::string &itemId, const sources::StreamOption &o,
                           const quality::Verified &v) {
        auto &known = measuredStreams();
        if (known.size() >= 200) {
            known.erase(known.begin());
        }
        known[measuredKey(app, itemId, o)] = v;
    }

    std::string sourcesSummary(App &app, const StremioService::StreamsUpdate &u, double runtimeSeconds) {
        if (u.options.empty()) {
            if (!u.done) {
                return tr("detail.sources_searching");
            }
            return u.addons.empty() ? tr("detail.sources_no_addon")
                                    : tr("detail.sources_none", {std::to_string(u.addons.size())});
        }
        const Settings &s = app.settings().get();
        std::string subPref = s.subtitleLanguage.empty() ? s.audioLanguage : s.subtitleLanguage;
        streamchoice::Context context = sourceContext(app, runtimeSeconds);
        std::vector<size_t> order = streamchoice::order(u.options, context);
        int withStreams = 0;
        for (const auto &a: u.addons) {
            withStreams += a.state == StremioService::AddonState::State::Streams ? 1 : 0;
        }
        std::vector<std::string> parts;
        parts.push_back(withStreams > 1 ? tr("detail.sources_from", {i18n::count("detail.sources_count",
                                                                                   (long long) u.options.size()),
                                                                      std::to_string(withStreams)})
                                        : i18n::count("detail.sources_count", (long long) u.options.size()));
        sourceinfo::Info best = sourceinfo::describe(u.options[order[0]], context, nullptr, false);
        std::string q = best.trust == streamfacts::Trust::Unknown ? std::string() : best.title;
        if (!q.empty()) {
            parts.push_back(tr("detail.sources_best", {q}));
        }
        // the preferred languages, when some stream has them (the Turkish dub / Turkish subtitles question)
        std::string audioPref = tracks::normalizeLanguage(s.audioLanguage);
        std::string subsPref = tracks::normalizeLanguage(subPref);
        bool dub = false, subs = false;
        for (const auto &o: u.options) {
            quality::Advertised a = quality::parse(o.name, o.description, o.filename);
            dub |= !audioPref.empty() && std::find(a.languages.begin(), a.languages.end(), audioPref) != a.languages.end();
            subs |= !subsPref.empty() && std::find(a.subtitleLanguages.begin(), a.subtitleLanguages.end(), subsPref)
                                         != a.subtitleLanguages.end();
            for (const auto &sl: o.subtitles) {
                subs |= !subsPref.empty() && tracks::normalizeLanguage(sl.lang) == subsPref;
            }
        }
        if (dub) {
            parts.push_back(tr("source.dub", {languageCode(audioPref)}));
        }
        if (subs) {
            parts.push_back(tr("source.subs", {languageCode(subsPref)}));
        }
        if (!u.done) {
            parts.push_back(tr("detail.sources_more"));
        }
        std::string line;
        for (const auto &p: parts) {
            line += (line.empty() ? "" : "  \xC2\xB7  ") + p;
        }
        return line;
    }

}

namespace screens {

    // of the video itself: motion smoothing raises mpv's own estimate
    static double sourceFps(const StreamInfo &si) {
        return si.containerFps > 0 ? si.containerFps : enhance::Control::get().stats().sourceFps;
    }

    static const char *hardwareGuardNote = nullptr;

    void setHardwareGuardNote(const char *key) {
        hardwareGuardNote = key;
    }

    std::string colourInfo(const StreamInfo &si) {
        if (si.colourSummary.empty()) {
            return "-";
        }
        const std::string from = si.colourFrom;
        std::string text;
        switch ((colourplan::Kind) si.colourKind) {
            case colourplan::Kind::Native:
                text = si.transfer == "pq" ? tr("colour.hdr10") : tr("colour.sdr");   // i18n-exempt: mpv's transfer names
                break;
            case colourplan::Kind::Convert:
                text = tr("colour.sdr");
                break;
            case colourplan::Kind::Hdr10:
                text = tr("colour.hdr10") + (from.empty() ? "" : " (" + from + ")");
                break;
            case colourplan::Kind::Mapped:
                // NG20-FIX1: HDR10 with metadata is mapped as well (for its own peak)
                text = si.transfer == "hlg" ? tr("colour.hlg")   // i18n-exempt: mpv's transfer names
                     : si.transfer == "pq" ? tr("colour.hdr10") + (from.empty() ? "" : " (" + from + ")")   // i18n-exempt: as above
                     : from.empty() ? tr("colour.sdr") : tr("colour.mapped", {from});
                break;
            case colourplan::Kind::Approx:
                text = tr("colour.approx", {from.empty() ? "?" : from});
                break;
        }
        return text;
    }

    std::string decoderInfo(const StreamInfo &si) {
        hwdec::Status st = hwdec::Broker::get().status();
        if (si.ps4HardwareDecoder() && st.active && st.sessionPictures > 0) {
            // At depth 4 the call returns before the picture is decoded: its own time says nothing. How much of a
            // picture's time the decoder takes shows whether it keeps up (100 %: it cannot).
            const double fps = sourceFps(si);
            std::string text = fps > 0 ? tr("info.decoder_hw", {std::to_string(st.pipeline), diag::format("%.0f", st.recentMs * fps / 10)})
                                       : tr("info.decoder_hw_short", {std::to_string(st.pipeline), diag::format("%.1f", st.recentMs)});
            if (st.extended) {
                text += "  \xC2\xB7  " + tr("info.decoder_extended");
            }
            if (st.sessionErrors > 0) {
                text += "  \xC2\xB7  " + tr("info.decoder_errors", {std::to_string(st.sessionErrors)});
            }
            return text;
        }
        std::string text = tr("info.decoder_sw");
        if (st.built && !st.enabled && hardwareGuardNote != nullptr) {
            text += "  \xC2\xB7  " + tr(hardwareGuardNote);
        } else if (st.built && st.enabled && st.lastReason != hwdec::Reason::None) {
            text += "  \xC2\xB7  " + tr(hwdec::reasonKey(st.lastReason), {std::to_string(st.refs),
                                                                        diag::format("%d.%d", st.level / 10, st.level % 10)});
        }
        return text;
    }

    static std::string idleText(enhance::Idle idle) {
        switch (idle) {
            case enhance::Idle::Format: return tr("enhance.idle.format");
            case enhance::Idle::Interlaced: return tr("enhance.idle.interlaced");
            case enhance::Idle::AlreadySmooth: return tr("enhance.idle.smooth");
            case enhance::Idle::NeedsGpu: return tr("enhance.idle.needs_gpu");
            case enhance::Idle::Memory: return tr("enhance.idle.memory");
            case enhance::Idle::Unavailable: return tr("enhance.idle.unavailable");
            case enhance::Idle::Large: return tr("enhance.idle.large");
            case enhance::Idle::Paused: return tr("enhance.compare_on");
            case enhance::Idle::None: break;
        }
        return std::string();
    }

    static std::string qualityText(enhance::Quality q) {
        return tr(q == enhance::Quality::High ? "enhance.quality.high"
                                              : q == enhance::Quality::Medium ? "enhance.quality.medium"
                                                                              : "enhance.quality.low");
    }

    bool infoLineInEdition(const char *key) {
        const std::string k = key;
        if (k == "info.enhance") {
            return edition::has(edition::Feature::PictureRestoration);
        }
        if (k == "info.smooth" || k == "info.smooth_load") {
            return edition::has(edition::Feature::MotionSmoothing);
        }
        return true;
    }

    std::string processingInfo() {
        enhance::Stats e = enhance::Control::get().stats();
        if (e.wanted.any() && e.idle == enhance::Idle::Unavailable) {
            return tr("enhance.picture.original") + "  \xC2\xB7  " + idleText(e.idle);
        }
        if (!e.wanted.any() || !e.running) {
            return tr("enhance.picture.original");
        }
        if (e.idle == enhance::Idle::Paused || e.idle == enhance::Idle::Format) {
            return idleText(e.idle);
        }
        // NG18: what Picture Restoration really does now
        if (!e.wanted.restore) {
            return tr("enhance.picture.original");
        }
        if (e.restored == 0 && e.clean == 0 && e.unrestored > 0) {
            return tr("enhance.picture.original") + "  \xC2\xB7  " + tr("enhance.restore.needs_gpu");
        }
        if (e.clean > 0 && !e.strength.any()) {   // NG18-FIX1: measured clean now: shown as it is
            return tr("enhance.restore.clean");
        }
        std::string text = tr("enhance.restore.on");
        if (e.restore.count() > 0) {
            text += "  \xC2\xB7  " + tr("enhance.time", {diag::format("%.1f", e.restore.percentile(0.5)),
                                                         diag::format("%.1f", e.restore.percentile(0.95))});
        }
        return text;
    }

    std::string smoothingInfo(const StreamInfo &si) {
        enhance::Stats e = enhance::Control::get().stats();
        if (e.wanted.smooth == enhance::Smooth::Off) {
            return tr("enhance.smooth.off");
        }
        if (e.idle == enhance::Idle::Unavailable) {
            return tr("enhance.smooth.off") + "  \xC2\xB7  " + idleText(e.idle);
        }
        if (!e.running) {
            return "-";
        }
        if (e.idle != enhance::Idle::None) {
            return tr("enhance.smooth.off") + "  \xC2\xB7  " + idleText(e.idle);
        }
        // NG15: always what was asked for, at one quality: never reduced
        const std::string mode = tr(enhance::smoothKey(e.wanted.smooth));
        return mode + "  \xC2\xB7  "
               + tr("enhance.smooth.value", {diag::format("%.2f", e.sourceFps > 0 ? e.sourceFps : si.fps),
                                             diag::format("%.1f", e.outputFps), qualityText(e.quality),
                                             std::to_string(e.generated), std::to_string(e.repeated)});
    }

    std::string smoothingLoad() {
        enhance::Stats e = enhance::Control::get().stats();
        if (e.wanted.smooth == enhance::Smooth::Off || !e.running || e.pair.count() == 0) {
            return "-";
        }
        std::string text = tr("enhance.load", {diag::format("%.0f", e.load * 100), std::to_string(e.threads),
                                               diag::format("%.0f", e.pair.percentile(0.5)),
                                               diag::format("%.0f", e.pair.percentile(0.95)), std::to_string(e.waits)});
        if (e.lateReplaced > 0) {   // NG28-FIX1 (pull_clock.h)
            text += "  \xC2\xB7  " + tr("enhance.late_replaced", {std::to_string(e.lateReplaced)});
        }
        return text;
    }

    // NG28-FIX1: mpv's dropped pictures, with those that came soon after a wait for motion smoothing
    // NG28FIX1K2: and a film that plays slower than real time (StreamInfo::realtime), which drops alone never showed
    std::string droppedText(const StreamInfo &si) {
        const enhance::Stats e = enhance::Control::get().stats();
        std::string text = e.dropsAfterWait > 0
                ? tr("info.dropped_value_waits", {std::to_string(si.droppedFrames), std::to_string(si.decoderDrops),
                                                  std::to_string(e.dropsAfterWait)})
                : tr("info.dropped_value", {std::to_string(si.droppedFrames), std::to_string(si.decoderDrops)});
        if (si.realtimeWindows > 0 && si.realtime < StreamInfo::REALTIME_SLOW) {
            text += "  \xC2\xB7  " + tr("info.realtime_slow", {diag::format("%.0f", 100 * si.realtime)});
        }
        return text;
    }

    std::string audioDelayText(int ms) {
        if (ms == 0) {
            return tr("audio.delay_none");
        }
        return tr(ms > 0 ? "audio.delay_later" : "audio.delay_earlier",
                  {std::string(ms > 0 ? "+" : "\xE2\x88\x92") + std::to_string(ms > 0 ? ms : -ms)});
    }

    std::string audioOutputInfo(const StreamInfo &si, const audiofx::Plan &plan) {
        if (si.audioOutput.empty() || si.outputChannels <= 0) {
            return "-";
        }
        std::string text = tr("info.output_pcm", {tracks::channelsName(si.outputChannels), std::to_string(si.outputRate)});
        if (si.channels > si.outputChannels) {
            text += "  \xC2\xB7  " + tr(plan.downmix ? "info.output_downmix_safe" : "info.output_downmix",
                                         {tracks::channelsName(si.channels)});
        }
        // NG21: what V7 does to the sound (player/audio_fx.h)
        if (plan.dialogue) {
            text += "  \xC2\xB7  " + tr("settings.dialogue");
        }
        if (plan.night) {
            text += "  \xC2\xB7  " + tr("settings.night");
        }
        return text;
    }

    std::string bitrateText(double bps) {
        return bps > 0 ? diag::format("%.1f Mbit/s", bps / 1e6) : "-";   // i18n-exempt: a unit
    }

    // ---- NG26: the viewer's technical information

    static std::string fpsText(double fps) {
        std::string t = diag::format("%.3f", fps);
        while (!t.empty() && t.back() == '0') {
            t.pop_back();
        }
        if (!t.empty() && t.back() == '.') {
            t.pop_back();
        }
        return t + " fps";   // i18n-exempt: a unit
    }

    // i18n-exempt-begin: codec names are the same in every language
    static std::string videoCodecName(const std::string &c) {
        static const std::pair<const char *, const char *> names[] = {
                {"h264", "H.264"}, {"hevc", "HEVC"}, {"mpeg2video", "MPEG-2"}, {"mpeg1video", "MPEG-1"},
                {"mpeg4", "MPEG-4"}, {"vp8", "VP8"}, {"vp9", "VP9"}, {"av1", "AV1"}, {"vc1", "VC-1"}, {"wmv3", "WMV 9"}};
        for (const auto &n: names) {
            if (c == n.first) {
                return n.second;
            }
        }
        // newer mpv names the codec by its description ("H.264 / AVC / MPEG-4 AVC / ..."): its first part
        const size_t cut = c.find(" / ");
        return cut == std::string::npos ? c : c.substr(0, cut);
    }

    static std::string audioCodecName(const std::string &c) {
        static const std::pair<const char *, const char *> names[] = {
                {"aac", "AAC"}, {"ac3", "AC-3"}, {"eac3", "E-AC-3"}, {"dts", "DTS"}, {"truehd", "TrueHD"},
                {"mp3", "MP3"}, {"mp2", "MPEG audio"}, {"opus", "Opus"}, {"vorbis", "Vorbis"}, {"flac", "FLAC"},
                {"alac", "ALAC"}, {"pcm_s16le", "PCM"}, {"pcm_s24le", "PCM"}};
        // i18n-exempt-end
        for (const auto &n: names) {
            if (c == n.first) {
                return n.second;
            }
        }
        return c;
    }

    // 8-bit pictures say nothing: only a higher depth is worth a word ("yuv420p10" -> "10-bit")
    static std::string bitDepth(const std::string &pixelFormat) {
        for (const char *d: {"16", "12", "10"}) {
            if (pixelFormat.find(std::string("p") + d) != std::string::npos) {
                return tr("info.bit_depth", {d});
            }
        }
        return "";
    }

    std::vector<std::pair<std::string, std::string>> playbackSummary(const StreamInfo &si, const audiofx::Plan &plan) {
        const std::string dot = "  \xC2\xB7  ";
        const std::string none = tr("info.not_yet");
        std::vector<std::pair<std::string, std::string>> rows;
        // the picture: as decoded (exact)
        std::string video = none;
        if (si.width > 0 && si.height > 0) {
            video = std::to_string(si.width) + " \xC3\x97 " + std::to_string(si.height);
            if (!si.videoCodec.empty()) {
                video += dot + videoCodecName(si.videoCodec);
            }
            const std::string depth = bitDepth(si.pixelFormat);
            if (!depth.empty()) {
                video += dot + depth;
            }
        }
        rows.push_back({tr("info.video"), video});
        // the frame rate: as the file states it, or mpv's estimate; with motion smoothing, the measured output rate
        std::string rate = none;
        const enhance::Stats e = enhance::Control::get().stats();
        if (si.containerFps > 0) {
            rate = fpsText(si.containerFps);
        } else if (e.sourceFps > 0 || si.fps > 0) {
            rate = tr("info.estimated", {fpsText(e.sourceFps > 0 ? e.sourceFps : si.fps)});
        }
        if (edition::has(edition::Feature::MotionSmoothing) && e.running && e.idle == enhance::Idle::None
            && e.wanted.smooth != enhance::Smooth::Off && e.outputFps > 0) {
            rate += " \xE2\x86\x92 " + tr("info.measured", {fpsText(e.outputFps)});
        }
        rows.push_back({tr("info.frame_rate"), rate});
        // the bitrate: mpv measures it from the packets that arrive
        rows.push_back({tr("info.bitrate_short"), si.videoBitrate > 0 ? tr("info.measured", {bitrateText(si.videoBitrate)}) : none});
        // dynamic range and how it is shown
        const std::string colour = colourInfo(si);
        rows.push_back({tr("info.dynamic_range"), colour == "-" ? none : colour});
        // the sound: the source, then what the console receives when it differs
        std::string audio = none;
        if (!si.audioCodec.empty()) {
            audio = audioCodecName(si.audioCodec);
            if (si.channels > 0) {
                audio += dot + tracks::channelsName(si.channels);
            }
            if (si.sampleRate > 0) {
                audio += dot + diag::format("%g kHz", si.sampleRate / 1000.0);   // i18n-exempt: a unit (48 kHz, 44.1 kHz)
            }
            if (si.outputChannels > 0 && si.channels > si.outputChannels) {
                audio += " \xE2\x86\x92 " + tracks::channelsName(si.outputChannels);
            }
        }
        rows.push_back({tr("info.audio"), audio});
        // the decoder: only the kind (its timing is an engineering detail)
        hwdec::Status st = hwdec::Broker::get().status();
        std::string decoder = si.videoCodec.empty() ? none
                            : si.ps4HardwareDecoder() && st.active ? tr("info.decoder_hw_plain") : tr("info.decoder_sw");
        rows.push_back({tr("info.decoder"), decoder});
        // Premium: what its processing does now (not only what is set)
        if (edition::has(edition::Feature::PictureRestoration)) {
            std::string picture = tr("enhance.picture.original");
            if (e.wanted.restore && e.idle == enhance::Idle::Unavailable) {
                picture += dot + idleText(e.idle);
            } else if (e.wanted.restore && e.running) {
                picture = e.idle == enhance::Idle::Paused ? idleText(e.idle)
                        : e.restored == 0 && e.clean == 0 && e.unrestored > 0 ? picture + dot + tr("enhance.restore.needs_gpu")
                        : e.clean > 0 && !e.strength.any() ? tr("enhance.restore.clean") : tr("enhance.restore.on");
            }
            rows.push_back({tr("info.picture"), picture});
        }
        if (edition::has(edition::Feature::MotionSmoothing)) {
            std::string smooth = tr("enhance.smooth.off");
            if (e.wanted.smooth != enhance::Smooth::Off) {
                smooth = !e.running && e.idle != enhance::Idle::Unavailable ? tr(enhance::smoothKey(e.wanted.smooth))
                       : e.idle != enhance::Idle::None ? tr("enhance.smooth.off") + dot + idleText(e.idle)
                       : tr(enhance::smoothKey(e.wanted.smooth)) + dot + tr("info.smooth_active");
            }
            rows.push_back({tr("info.smooth"), smooth});
        }
        // the sound chain's own processing, when it is on
        if (plan.dialogue || plan.night) {
            std::string fx;
            if (plan.dialogue) {
                fx = tr("settings.dialogue");
            }
            if (plan.night) {
                fx += (fx.empty() ? "" : dot) + tr("settings.night");
            }
            rows.push_back({tr("info.sound"), fx});
        }
        return rows;
    }

    RectangleShape *InfoPanel::build(C2DObject *parent, float x, float y, bool rightEdge) {
        alignRight = rightEdge;
        right = x;
        box = ui::box(parent, FloatRect(rightEdge ? x - W : x, y, W, 200), theme::overlayPanel(), theme::RADIUS);
        ui::label(box, tr("info.title"), theme::HEADING, PAD, 28, ui::Weight::SemiBold);
        for (int i = 0; i < ROWS; i++) {
            names[i] = ui::label(box, "", theme::LABEL, PAD, TOP + PITCH * (float) i, ui::Weight::Regular, theme::textMuted());
            names[i]->setMaxWidth(NAME_W - 16);
            values[i] = ui::label(box, "", theme::LABEL, PAD + NAME_W, TOP + PITCH * (float) i, ui::Weight::SemiBold,
                                  theme::textPrimary());
            values[i]->setMaxWidth(W - PAD - NAME_W - PAD);
        }
#ifdef PS4IPTV_ENGINEERING
        // the detailed counters: a second column (engineering builds only)
        ui::label(box, tr("info.engineering"), theme::LABEL, W, 36, ui::Weight::SemiBold, theme::accentText());
        detail = ui::label(box, "", theme::LABEL - 2, W, TOP, ui::Weight::Regular, theme::textSecondary());
        detail->setMaxWidth(DETAIL_W - PAD);
        detail->setMaxLines(26);
#endif
        box->setVisibility(Visibility::Hidden);
        fit();
        return box;
    }

    void InfoPanel::set(const std::vector<std::pair<std::string, std::string>> &rows) {
        shown = std::min(ROWS, (int) rows.size());
        for (int i = 0; i < ROWS; i++) {
            names[i]->setText(i < shown ? rows[(size_t) i].first : "");
            values[i]->setText(i < shown ? rows[(size_t) i].second : "");
        }
        fit();
    }

#ifdef PS4IPTV_ENGINEERING
    void InfoPanel::setDetail(const std::string &text) {
        detail->setText(text);
        fit();
    }
#endif

    void InfoPanel::fit() {
        float h = TOP + PITCH * (float) shown + 12;
        float w = W;
        if (detail != nullptr) {
            h = std::max(h, TOP + detail->height() + 28);
            w = W + DETAIL_W;
        }
        box->setSize(w, h);
        if (alignRight) {
            box->setPosition(right - w, box->getPosition().y);
        }
    }
}
