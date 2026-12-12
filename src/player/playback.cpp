#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <cstring>

extern "C" {
#include <libavformat/avio.h>
}

#include "../network/netguard.h"
#include "playback.h"
#include "mpv_messages.h"
#include "loop_watch.h"
#include "subtitle_probe.h"
#include "hwdec/broker.h"
#include "protocols.h"
#include "enhance/pipeline.h"
#include "enhance/session.h"
#include "colour/colour_bridge.h"
#include "../i18n/i18n.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../platform/termination.h"
#include "../platform/system_info.h"
#include "../platform/redact.h"
#include "../core/url.h"
#include "../core/utf8.h"
#include "../ui/font_fallback.h"
#ifdef PS4IPTV_HWDEC_VALIDATED
#include "hwdec/validated/client.h"
#include "hwdec/validated/runtime.h"
#endif

// NG23: V7's demux.c (scripts/mpv-ps4/demux-v7.patch); the weak stand-in is defined below with v7_sub_set_codepage's
extern "C" __attribute__((weak)) void v7_sub_keep_text_streams(int on);

namespace {

    // NG19-FIX1: deinterlacing per field steps down to per frame (applyStats)
    constexpr double DEINTERLACE_SETTLE = 5, DEINTERLACE_WINDOW = 10;
    constexpr long long DEINTERLACE_STEP_DOWN_DROPS = 3;

    // every live and movie open goes through setUserAgent(), which also clears the headers and the HLS limit
    const char *const OBSERVED[] = {
            "file-format", "video-codec", "video-params", "container-fps", "audio-codec-name", "audio-params",
            "current-ao", "paused-for-cache", "idle-active", "seekable", "duration", "pause", "hwdec-current",
            "video-out-params"};   // NG20: what the renderer gets (the colour plan's confirmation)

    std::string shortCodec(const std::string &codec) {
        size_t p = codec.find(" (");
        return p == std::string::npos ? codec : codec.substr(0, p);
    }

    const mpv_node *mapGet(const mpv_node *n, const char *key) {
        if (n == nullptr || n->format != MPV_FORMAT_NODE_MAP) {
            return nullptr;
        }
        for (int i = 0; i < n->u.list->num; i++) {
            if (strcmp(n->u.list->keys[i], key) == 0) {
                return &n->u.list->values[i];
            }
        }
        return nullptr;
    }

    int64_t mapInt(const mpv_node *n, const char *key) {
        const mpv_node *v = mapGet(n, key);
        return v && v->format == MPV_FORMAT_INT64 ? v->u.int64 : v && v->format == MPV_FORMAT_DOUBLE
                                                                  ? (int64_t) v->u.double_ : 0;
    }

    double mapDouble(const mpv_node *n, const char *key) {
        const mpv_node *v = mapGet(n, key);
        return v && v->format == MPV_FORMAT_DOUBLE ? v->u.double_ : v && v->format == MPV_FORMAT_INT64
                                                                    ? (double) v->u.int64 : 0;
    }

    bool mapFlag(const mpv_node *n, const char *key) {
        const mpv_node *v = mapGet(n, key);
        return v && v->format == MPV_FORMAT_FLAG && v->u.flag;
    }

    std::string mapStr(const mpv_node *n, const char *key) {
        const mpv_node *v = mapGet(n, key);
        return v && v->format == MPV_FORMAT_STRING && v->u.string ? v->u.string : "";
    }

    // NG20: mpv's picture description as the colour plan reads it (video-params / video-out-params)
    colourplan::Params colourOf(const mpv_node *n) {
        colourplan::Params p;
        p.pixfmt = mapStr(n, "pixelformat");
        p.matrix = mapStr(n, "colormatrix");
        p.levels = mapStr(n, "colorlevels");
        p.primaries = mapStr(n, "primaries");
        p.gamma = mapStr(n, "gamma");
        p.light = mapStr(n, "light");
        p.peak = mapDouble(n, "sig-peak");
        p.width = (int) mapInt(n, "w");
        p.height = (int) mapInt(n, "h");
        return p;
    }

    bool contains(const std::string &s, const char *p) {
        return s.find(p) != std::string::npos;
    }

    // mpv's choice of video decoder (vd_lavc.c: "Looking at hwdec ...", "Trying hardware decoding via ...", "Using
    // underlying hw-decoder ...", "No hardware decoding available ...", "Falling back to software decoding.") and the
    // PS4 decoder wrapper's own lines. Most are verbose in mpv 0.34.1 (and FFmpeg's AV_LOG_INFO arrives as verbose), so
    // the log filter dropped them: while hardware decoding is wanted they are written as information, so a console
    // log shows whether mpv tried the PS4 decoder and why it did not take it.
    bool hwdecSelectionLine(const std::string &prefix, const std::string &text) {
        return contains(text, "PS4 hardware decoder")
               || (prefix == "vd" && (contains(text, "hwdec") || contains(text, "hardware decoding")
                                      || contains(text, "software decoding") || contains(text, "hw-decoder")));
    }
}

const char *Playback::stateText(PlaybackState s) {
    switch (s) {
        case PlaybackState::Idle:
            return "";
        case PlaybackState::Opening:
            return i18n::tr("player.opening").c_str();
        case PlaybackState::Buffering:
            return i18n::tr("player.buffering").c_str();
        case PlaybackState::Playing:
            return i18n::tr("player.playing").c_str();
        case PlaybackState::Paused:
            return i18n::tr("player.paused").c_str();
        case PlaybackState::Ended:
            return i18n::tr("player.ended").c_str();
        default:
            return i18n::tr("player.error").c_str();
    }
}

bool Playback::init(const std::string &configDir, const std::string &caBundle) {
    // pPlay: Player() -> new Mpv(<data>/mpv, true)
    mpv = new Mpv(configDir, true);
    if (!mpv->isAvailable()) {
        LOG_E("player", "pPlay Mpv init failed at %s: %d (%s)", mpv->getInitErrorStep().c_str(), mpv->getInitError(),
              mpv_error_string(mpv->getInitError()));
        return false;
    }
    mpv_handle *h = mpv->getHandle();
    mpv_request_log_messages(h, "v");  // verbose lines are needed to detect a missing precompiled shader
    // VOD resume is handled by the app (progress store), not by mpv's watch-later files
    mpv_set_property_string(h, "resume-playback", "no");
    // subtitle files next to a local video are found and loaded by the app (player/subtitle_files.h): this mpv build
    // has no iconv, so its own loading (sub-auto=exact) would show non-UTF-8 files (Turkish Windows-1254) wrongly
    // and twice
    mpv_set_option_string(h, "sub-auto", "no");
    for (size_t i = 0; i < sizeof(OBSERVED) / sizeof(OBSERVED[0]); i++) {
        mpv_observe_property(h, i, OBSERVED[i], MPV_FORMAT_NODE);
    }
    hooked = mpv_hook_add(h, 0, "on_preloaded", 50) >= 0;
    if (!hooked) {
        LOG_W("player", "no on_preloaded hook: HLS films choose their tracks after loading");
    }
    char *v = mpv_get_property_string(h, "mpv-version");
    LOG_I("player", "pPlay playback backend ready: %s", v ? v : "?");
    mpv_free(v);
    char *ua = mpv_get_property_string(h, "user-agent");
    defaultUserAgent = ua ? ua : "";
    mpv_free(ua);

    // HTTPS: what the linked FFmpeg can open (scripts/build-ffmpeg-tls.sh adds https + tls over mbedTLS)
    std::vector<std::string> names;
    std::string list;
    void *opaque = nullptr;
    while (const char *name = avio_enum_protocols(&opaque, 0)) {
        names.emplace_back(name);
        list += (list.empty() ? "" : " ") + std::string(name);
    }
    protocols::setAvailable(names);
    // Certificates are verified for every HTTPS request FFmpeg makes for mpv: the stream, redirects, HLS playlists,
    // segments and keys (mpv 0.34.1 passes tls_verify / ca_file to nested opens: demuxer-lavf-propagate-opts).
    // Without a CA bundle nothing could be verified: HTTPS then fails with a certificate error, it is never
    // downgraded to an unverified connection.
    int verify = mpv_set_option_string(h, "tls-verify", "yes");
    int ca = caBundle.empty() ? -1 : mpv_set_option_string(h, "tls-ca-file", caBundle.c_str());
    LOG_I("player", "FFmpeg protocols: %s; HTTPS playback %s (certificate verification %s, CA bundle %s)",
          list.c_str(), protocols::httpsPlayable() ? "available" : "NOT available", verify >= 0 ? "on" : "not set",
          ca >= 0 ? "set" : "missing");
    return true;
}

bool Playback::protocolSupported(const std::string &url, std::string *why) {
    switch (protocols::check(url, protocols::httpsPlayable())) {
        case protocols::Verdict::Ok:
            return true;
        case protocols::Verdict::HttpsUnavailable:
            if (why) {
                *why = i18n::tr("player.https_unsupported");
            }
            return false;
        case protocols::Verdict::YouTubePage:
            if (why) {
                *why = i18n::tr("player.youtube_unsupported");
            }
            return false;
        default:
            if (why) {
                *why = i18n::tr("player.protocol_unsupported", {protocols::shownScheme(url)});
            }
            return false;
    }
}

void Playback::setRequestHeaders(const std::vector<std::pair<std::string, std::string>> &headers) {
    if (!available() || (headers.empty() && !headersSet)) {
        return;
    }
    // as a list node: a comma in a value is not a separator
    std::vector<std::string> lines;
    for (const auto &h: headers) {
        redact::addSecret(h.second);   // a token or cookie must never reach a log (mpv can log its options)
        lines.push_back(h.first + ": " + h.second);
    }
    std::vector<mpv_node> values(lines.size());
    for (size_t i = 0; i < lines.size(); i++) {
        values[i].format = MPV_FORMAT_STRING;
        values[i].u.string = const_cast<char *>(lines[i].c_str());
    }
    mpv_node_list list{};
    list.num = (int) values.size();
    list.values = values.data();
    mpv_node node{};
    node.format = MPV_FORMAT_NODE_ARRAY;
    node.u.list = &list;
    int res = mpv_set_property(mpv->getHandle(), "http-header-fields", MPV_FORMAT_NODE, &node);
    headersSet = !headers.empty();
    customHeaders = lines;   // NG25
    if (headersSet) {
        LOG_I("player", "%zu request header(s) for this stream%s", headers.size(), res < 0 ? ": not accepted by mpv" : "");
    }
}

void Playback::setHlsLimit(int64_t bitsPerSecond) {
    if (!available() || bitsPerSecond == hlsLimit) {
        return;
    }
    hlsLimit = bitsPerSecond;
    std::string value = bitsPerSecond > 0 ? std::to_string(bitsPerSecond) : "max";
    int res = mpv_set_option_string(mpv->getHandle(), "hls-bitrate", value.c_str());
    LOG_I("player", "HLS variant limit: %s%s", value.c_str(), res < 0 ? " (not accepted by mpv)" : "");
}

void Playback::setUserAgent(const std::string &userAgent) {
    if (!available()) {
        return;
    }
    setRequestHeaders({});
    customHeaders.clear();
    setHlsLimit(0);
    customUserAgent = userAgent;   // NG25
    if (userAgent.empty()) {
        if (userAgentChanged && !defaultUserAgent.empty()) {
            mpv_set_option_string(mpv->getHandle(), "user-agent", defaultUserAgent.c_str());
        }
        userAgentChanged = false;
        return;
    }
    int res = mpv_set_option_string(mpv->getHandle(), "user-agent", userAgent.c_str());
    userAgentChanged = true;
    LOG_I("player", "custom User-Agent for this stream%s", res < 0 ? " not accepted by mpv" : "");
}

void Playback::shutdown() {
#ifdef PS4IPTV_HWDEC_VALIDATED
    endSessionDiagnostics();
#endif
    if (mpv != nullptr) {
        answerHooks();
        delete mpv;  // mpv_render_context_free + mpv_terminate_destroy (GL context still alive)
        mpv = nullptr;
    }
}

std::string Playback::initError() const {
    if (mpv == nullptr) {
        return i18n::tr("player.not_initialized");
    }
    return i18n::tr("player.init_failed", {mpv->getInitErrorStep(), mpv_error_string(mpv->getInitError())});
}

void Playback::open(const std::string &url, const std::string &format) {
    open(url, format, OpenOptions());
}

void Playback::resetForOpen(const std::string &format) {
    endSessionDiagnostics();   // the previous file's (nothing is written when it rendered nothing)
    netguard::streamOpening(); // NG25: a subtitle check reading a file in the background stops before mpv connects
    subprobe::reset();         // NG24: this file's subtitle drawing from now on
    fileFormat.clear();
    watched.clear();
    session.active = true;
#ifdef PS4IPTV_HWDEC_VALIDATED
    v7hw::beginPlayback();
#endif
    enhance::Control::get().newVideo();
    loopwatch::stopRecording();   // NG13-FIX2: from this file's first picture
    calmSince = now;
    countedDrops = 0;
    enhanceMissing = false;
    enhanceGoneSince = -1;
    si = StreamInfo();
    rt = Realtime();
    si.format = format;
    err = PlaybackError::None;
    errMsg.clear();
    errDetail.clear();
    entryId = -1;
    stopRequested = false;
    openedAt = now;
    firstFrameAt = -1;
    frameBase = 0;
    lastStats = 0;
    stats.reset();   // answers still on their way are about the file before
    lastProgress = -1;
    lastPos = -1;
    lastFrames = 0;
    cachePaused = false;
    firstNetworkError.clear();
    requests.reset();
    trackItems.clear();
    subtitleRenderFailed = false;
    subtitleBatches.clear();   // NG19-FIX1: answers about the file before are ignored, their callbacks never run
    subTextProbe = false;
    subTexts.clear();
    deinterlaceSince = deinterlaceWindow = -1;
    deinterlaceDrops = 0;
    colour = ColourState();   // NG20: planned again from this file's picture
    applyFrameDrop();         // 4K candidate: mpv's default again until this file's plan asks otherwise
    hls = tracksChosen = startSeekRuns = false;
    startAt = startSeek = -1;
}

void Playback::prepare(const std::string &format) {
    if (!available()) {
        fail(PlaybackError::Other, i18n::tr("player.init_failed_short"), initError());
        return;
    }
    if (st != PlaybackState::Idle && st != PlaybackState::Error && st != PlaybackState::Ended) {
        stopRequested = true;
        mpv->stop();   // the previous file must not play on while the next address is resolved
    }
    resetForOpen(format);
    chooser = nullptr;
    loadedCallback = nullptr;
    st = PlaybackState::Opening;
}

void Playback::failBeforeOpen(const std::string &message, const std::string &detail, bool retryable) {
    if (st == PlaybackState::Error) {
        err = PlaybackError::None;   // a new attempt: report this one
    }
    fail(retryable ? PlaybackError::Network : PlaybackError::HttpClient, message, detail);
}

void Playback::open(const std::string &address, const std::string &format, const OpenOptions &options) {
    const std::string url = url::lowerScheme(address);   // FFmpeg does not know "HTTP://"
    if (!available()) {
        fail(PlaybackError::Other, i18n::tr("player.init_failed_short"), initError());
        return;
    }
    // NG20: mpv still has the previous file (a channel change, the renderer's second attempt): a change of its filters
    // rebuilds that file's video chain, and with a synchronous call the main thread (which draws mpv's pictures) waits
    // for it (PC preview: 0.23 s at every change away from an HDR channel)
    const bool fileLoaded = st == PlaybackState::Opening || st == PlaybackState::Buffering
                            || st == PlaybackState::Playing || st == PlaybackState::Paused;
    resetForOpen(format);
    v7_sub_keep_text_streams(0);   // NG23: off unless this file's on_preloaded hook finds a film (onPreloaded)
    chooser = options.chooseTracks;
    standbyChooser = options.chooseStandby;
    loadedCallback = options.onLoaded;
    reopenAddress = address;
    reopenFormat = format;
    reopenOptions = options;
    convertVideo = convertNextOpen;   // NG19: set only for the renderer's second attempt at this file
    convertNextOpen = false;
    redact::addUrl(url);
    localFile = url.find("://") == std::string::npos ? url : std::string();

    std::string why;
    if (!protocolSupported(url, &why)) {
        bool https = protocols::scheme(url) == "https";
        fail(https ? PlaybackError::HttpsUnsupported : PlaybackError::UnsupportedProtocol, why,
             https ? "https URL, no TLS in the playback backend" : "unsupported protocol");
        return;
    }
    // the origin only (scheme, host, port): never the path, query or user information
    LOG_I("player", "open %s stream at %s (%s)", protocols::scheme(url).c_str(), protocols::origin(url).c_str(),
          format.c_str());

    mpv_handle *h = mpv->getHandle();
    // Reset the previous file's track IDs before the new file's preload hook.
    mpv_set_option_string(h, "sid", "no");
    mpv_set_option_string(h, "aid", "auto");
    if (subStandby != 0) {
        mpv_set_property_string(h, "sub-visibility", "yes");   // NG22: the previous file's hidden track is gone
        subStandby = 0;
    }
    if (subDelay != 0) {
        mpv_set_property_string(h, "sub-delay", "0");   // the previous file's timing never carries over
        subDelay = 0;
    }

    openUrl = std::hash<std::string>()(address);   // never logged or stored: only compared in this run
    diagnosticOpen = options.diagnostic;
    allowDiagnosticDecoderSwitch = options.allowDiagnosticDecoderSwitch;
    hwdecByUser = false;
    speedWatch.reset();
    const bool rememberedFallback = !diagnosticOpen && hwdecRequested && tooSlowUrls.count(openUrl) > 0;
    if (rememberedFallback) {
        LOG_I("player", "software decoding: hardware could not keep up with this video before");
    }
    // the experimental PS4 hardware decoder for H.264 (mpv decodes in software when it is not taken)
    mpv_set_property_string(h, "hwdec-codecs", "h264");
    applyHardwareMode(hwdecRequested && !rememberedFallback);
    // NG20: when only the colour plan's, the conversion's or the deinterlacer's filters change (video processing stays
    // as it is), they are queued after the new file instead (below), and its pictures wait for them (pictureReady)
    const bool queueChain = fileLoaded && enhanceWanted == enhanceApplied
                            && colourplan::chain(colour.plan, convertVideo, enhanceWanted, std::string()) != appliedChain;
    if (!queueChain) {
        applyEnhancement();
    }

    st = PlaybackState::Opening;
    exitflow::step(exitflow::Step::PlaybackOpen);
    std::string loadOptions = "pause=yes,speed=1";   // pPlay: start paused, resume on MPV_EVENT_FILE_LOADED
    if (options.start > 0) {
        // exact saved position, no offset (see OpenOptions::start; an HLS film: onPreloaded)
        startAt = options.start;
        loadOptions += diag::format(",start=%.3f", options.start);
        LOG_I("player", "resuming at %.3fs", options.start);
    }
    if (!options.extraLoadOptions.empty()) {
        loadOptions += "," + options.extraLoadOptions;
    }
    int res = mpv->load(url, Mpv::LoadType::Replace, loadOptions);
    if (res != 0) {
        fail(PlaybackError::Other, i18n::tr("player.error"), diag::format("loadfile: %d (%s)", res, mpv_error_string(res)));
        return;
    }
    if (queueChain) {
        applyEnhancement(true);
        colour.pendingSince = now;   // until the renderer's input is one it draws (colourOutput) or 3 s
    }
}

void Playback::stop() {
    if (!available() || st == PlaybackState::Idle) {
        st = PlaybackState::Idle;
        return;
    }
    stopRequested = true;
    mpv->stop();
    st = PlaybackState::Idle;
    subtitleBatches.clear();
    endSessionDiagnostics();
}

void Playback::setPaused(bool paused) {
    if (!available() || (st != PlaybackState::Playing && st != PlaybackState::Paused)) {
        return;
    }
    if (paused) {
        mpv->pause();
        st = PlaybackState::Paused;
    } else {
        mpv->resume();
        st = PlaybackState::Playing;
        lastProgress = now;   // the pause was not a stall
    }
}

double Playback::queryPosition() {
    if (!available() || st == PlaybackState::Idle || st == PlaybackState::Opening || st == PlaybackState::Error) {
        return -1;
    }
    double d = 0;
    if (startSeek >= 0) {
        return startSeek;   // on its way there; the 0 it was opened with must never be saved as its position
    }
    if (mpv_get_property(mpv->getHandle(), "time-pos", MPV_FORMAT_DOUBLE, &d) < 0 || d < 0) {
        return -1;
    }
    si.position = d;
    return d;
}

void Playback::seekRelative(double seconds) {
    if (available() && si.seekable && (st == PlaybackState::Playing || st == PlaybackState::Paused)) {
        requests.reset();   // the requests after it show whether the source still answers
        mpv->seek(seconds);
    }
}

void Playback::setHardwareDecoding(bool on, bool byUser) {
    speedWatch.reset();
    hwdecByUser = byUser;
    if (byUser && on) {
        tooSlowUrls.erase(openUrl);
    }
    hwdecRequested = on;
    if (on != hwdecWanted && available() && session.active && applyHardwareMode(on)) {
        LOG_I("player", "hardware decoding %s for this playback", on ? "requested" : "off");
    } else if (!session.active) {
        hwdecWanted = on;
    }
}

bool Playback::applyHardwareMode(bool on) {
    const int rc = mpv_set_property_string(mpv->getHandle(), "hwdec", on ? MPV_HWDEC_PS4 : "no");
    if (rc < 0) {
        LOG_W("player", "mpv declined the %s decoder request: %s", on ? "hardware" : "software", mpv_error_string(rc));
        return false;
    }
    hwdecWanted = on;
    return true;
}

void Playback::setEnhancement(bool on) {
    enhanceWanted = on;
    if (session.active) {
        applyEnhancement();
    }
}

void Playback::applyEnhancement(bool async) {
    // Original means an empty chain: the decoder's frames go to the renderer as before. NG19 (experimental), only for
    // files that need them: a conversion to 8-bit 4:2:0 ahead of everything when the renderer cannot draw the decoder's
    // format, and a deinterlacer after V7's processing (which leaves interlaced pictures alone, as before) once the
    // picture was seen to be interlaced. bwdif with deint=interlaced: frames marked progressive pass unchanged.
    // NG20: and the colour plan's filters (player/colour_plan.h: the order and why)
    const std::string deint = si.deinterlace == 0 ? std::string()
            : std::string("@v7deint:lavfi=[bwdif=mode=")
              + (si.deinterlace == StreamInfo::DEINTERLACE_FIELDS ? "send_field" : "send_frame") + ":deint=interlaced]";
    const std::string chain = colourplan::chain(colour.plan, convertVideo, enhanceWanted, deint);
    if (!available() || (enhanceWanted == enhanceApplied && chain == appliedChain)) {
        return;
    }
    // Before mpv builds the filter: threads that start while the decoder, sound and the first picture start too are
    // what differed between switching it on before and during playback.
    if (enhanceWanted && !enhanceApplied && !enhance::prepareProcessing()) {
        LOG_W("player", "video processing: no threads could be started, it runs on mpv's thread");
    }
    int res;
    if (async) {
        // NG19-FIX1: queued; an answer that is an error is logged by onSetPropertyReply
        const char *value = chain.c_str();
        res = mpv_set_property_async(mpv->getHandle(), REPLY_VF, "vf", MPV_FORMAT_STRING, &value);
    } else {
        res = mpv_set_property_string(mpv->getHandle(), "vf", chain.c_str());
    }
    if (res < 0) {
        LOG_E("player", "video processing %s rejected: %d (%s)", enhanceWanted ? "on" : "off", res, mpv_error_string(res));
        if (enhanceWanted) {
            enhance::Control::get().update([](enhance::Stats &e) { e.idle = enhance::Idle::Unavailable; });
        }
        return;
    }
    const bool enhanceChanged = enhanceApplied != enhanceWanted;
    enhanceApplied = enhanceWanted;
    appliedChain = chain;
    applyFrameDrop();
    si.convertedForRenderer = convertVideo || colour.plan.convert;
    enhanceMissing = false;
    calmSince = now;
    if (enhanceChanged) {
        LOG_I("player", "video processing filter %s", enhanceApplied ? "in the chain" : "removed (original)");
    }
    LOG_V("player", "video filters: %s", chain.empty() ? "none" : chain.c_str());
    // NG28FIX1K2: judged too slow while the processing shared the graphics processor: tried again once without it
    if (enhanceChanged && !enhanceApplied && colour.gpuRefused && colour.refusedWithProcessing && !colour.retried) {
        colour.gpuRefused = false;
        colour.retried = true;
        LOG_I("player", "colour: video processing removed: the graphics processor's conversion is tried again");
        colourReplan("processing removed");
    }
}

// 4K candidate (docs/ng28fix1r-4k/): mpv's default frame dropping ("vo") decodes every picture and drops the late ones
// only when they are shown, so a decoder slightly slower than the film never catches up: every later picture is late as
// well. With "decoder+vo" mpv also asks the decoder to skip pictures that no other picture refers to while the video is
// behind (more than a picture and 10 ms after the sound), so more of the film is shown. Measured with this libmpv 0.34.1
// and FFmpeg 5.0 on the PC (tests/v7-ng3/test_framedrop.cpp, 2160p24 HEVC, the fit chain, a decoder too slow for the
// film): 255 instead of 127 of about 500 pictures shown, 436 instead of 119 of about 600; with the decoder fast
// enough, both show every picture (no cost when nothing is late). Only for a picture halved by the 4K fit
// with none of V7's processing in the chain (motion smoothing pairs consecutive pictures); 1080p and processed video
// keep mpv's default. Every picture skipped is counted (decoder-frame-drop-count) and judged as a drop.
void Playback::applyFrameDrop() {
    const bool wanted = colour.plan.fit && !enhanceApplied && !ng28fix1rFrameDrop;
    if (wanted == decoderFrameDrop || !available()) {
        return;
    }
    const char *value = wanted ? "decoder+vo" : "vo";   // i18n-exempt: mpv option values
    const int res = mpv_set_property_async(mpv->getHandle(), REPLY_FRAMEDROP, "framedrop", MPV_FORMAT_STRING, &value);
    if (res < 0) {
        LOG_W("player", "frame dropping %s rejected: %d (%s)", value, res, mpv_error_string(res));
        return;
    }
    decoderFrameDrop = wanted;
    LOG_I("player", "frame dropping: %s", wanted ? "decoder+vo (a halved 4K picture, no processing: the decoder may skip "
                                                   "pictures nothing refers to while the video is behind)"
                                                 : "vo (mpv's default)");
}

void Playback::colourParams(const mpv_node *n) {
    colourplan::Params p = colourOf(n);
    if (!p.known()) {
        return;
    }
    colour.waiting = false;
    const colourplan::Params &q = colour.in;
    if (q.known() && p.pixfmt == q.pixfmt && p.matrix == q.matrix && p.levels == q.levels && p.primaries == q.primaries
        && p.gamma == q.gamma && p.light == q.light && p.peak == q.peak && p.width == q.width && p.height == q.height) {
        return;
    }
    colour.in = p;
    colourReplan("picture");
}

void Playback::colourReplan(const char *why) {
    colour.in.fps = si.containerFps;
    // NG20-FIX1: mapped on the graphics processor unless it cannot (this run) or refused this file
    const bool gpu = colourbridge::usable() && !colour.gpuRefused;
    // NG28: and a picture larger than 1920x1088 halved there, when the FFmpeg linked in has the filter's modes
    const colourplan::Plan next = colour.escalated ? colourplan::safe(colour.in)
                                                   : colourplan::plan(colour.in, gpu, gpu && colourbridge::modesAvailable());
    si.colourKind = (int) next.kind;
    si.colourFrom = colourplan::fromText(colour.in);
    si.colourSummary = next.summary;
    if (next == colour.plan) {
        return;
    }
    const colourplan::Params &p = colour.in;
    LOG_I("player", "colour (%s): %s [%s %s/%s/%s/%s light %s peak %.3f, %dx%d %.2f fps]", why, next.summary.c_str(),
          p.pixfmt.c_str(), p.matrix.c_str(), p.levels.c_str(), p.primaries.c_str(), p.gamma.c_str(), p.light.c_str(),
          p.peak, p.width, p.height, p.fps);
    colour.plan = next;
    colour.gpuSessions = next.gpu ? colourbridge::status().sessions : 0;
    const std::string before = appliedChain;
    applyEnhancement(true);   // queued: the drawing thread does not wait for mpv's core thread
    if (appliedChain != before) {
        colour.pendingSince = now;   // until the renderer gets a picture it draws
    }
}

void Playback::colourOutput(const mpv_node *n) {
    if (colour.pendingSince < 0 || n == nullptr) {
        return;
    }
    if (colourplan::drawable(colourOf(n))) {
        LOG_V("player", "colour: the renderer draws the picture %.2f s after the plan", now - colour.pendingSince);
        colour.pendingSince = -1;
    }
}

void Playback::applyOptions(const stability::Options &options) {
    if (!available()) {
        return;
    }
    for (const auto &o: options) {
        int res = mpv_set_property_string(mpv->getHandle(), o.first.c_str(), o.second.c_str());
        if (res < 0) {
            LOG_E("player", "option %s=%s rejected: %d (%s)", o.first.c_str(), o.second.c_str(), res,
                  mpv_error_string(res));
        } else {
            LOG_V("player", "option %s=%s", o.first.c_str(), o.second.c_str());
        }
    }
}

stability::FailKind Playback::failKind() const {
    switch (err) {
        case PlaybackError::Http403:
            return stability::FailKind::Refused;
        case PlaybackError::HttpClient:
            // it played before: the answer can be temporary (a server that restarts, a piece that was removed)
            return started() ? stability::FailKind::Retryable : stability::FailKind::Fatal;
        case PlaybackError::HttpsUnsupported:
        case PlaybackError::UnsupportedProtocol:
        case PlaybackError::TlsCertificate:
        case PlaybackError::UnsupportedCodec:
        case PlaybackError::Renderer:
        case PlaybackError::Audio:
        case PlaybackError::Demux:
            return stability::FailKind::Fatal;
        default:
            return stability::FailKind::Retryable;   // network, HTTP 5xx, other
    }
}

void Playback::seekTo(double seconds) {
    if (!available() || !si.seekable || (st != PlaybackState::Playing && st != PlaybackState::Paused
                                         && st != PlaybackState::Buffering)) {
        return;
    }
    requests.reset();   // the requests after it show whether the source still answers
    std::string target = diag::format("%.1f", seconds < 0 ? 0.0 : seconds);
    const char *cmd[] = {"seek", target.c_str(), "absolute+keyframes", nullptr};
    int res = mpv_command(mpv->getHandle(), cmd);
    if (res < 0) {
        LOG_W("player", "seek to %s failed: %d (%s)", target.c_str(), res, mpv_error_string(res));
    }
    lastProgress = now;   // re-buffering after a seek starts the stall clock again
}

void Playback::readTracks(bool logTracks) {
    trackItems.clear();
    mpv_node node;
    if (mpv_get_property(mpv->getHandle(), "track-list", MPV_FORMAT_NODE, &node) < 0) {
        return;
    }
    parseTracks(node);
    mpv_free_node_contents(&node);
    if (logTracks) {
        logTrackList();
    }
}

void Playback::parseTracks(const mpv_node &node) {
    trackItems.clear();
    if (node.format == MPV_FORMAT_NODE_ARRAY) {
        for (int i = 0; i < node.u.list->num; i++) {
            const mpv_node *t = &node.u.list->values[i];
            std::string type = mapStr(t, "type");
            if (type != "audio" && type != "sub") {
                continue;
            }
            tracks::Track tr;
            tr.kind = type == "audio" ? tracks::Kind::Audio : tracks::Kind::Subtitle;
            tr.id = (int) mapInt(t, "id");
            tr.srcId = (int) mapInt(t, "src-id");   // NG25 (subtitle_check.h)
            tr.lang = mapStr(t, "lang");
            tr.title = mapStr(t, "title");
            tr.codec = mapStr(t, "codec");
            tr.channels = (int) mapInt(t, "demux-channel-count");
            tr.isDefault = mapFlag(t, "default");
            tr.forced = mapFlag(t, "forced");
            tr.external = mapFlag(t, "external");
            tr.selected = mapFlag(t, "selected");
            if (tr.kind == tracks::Kind::Subtitle && tr.id == subStandby) {
                tr.selected = false;   // NG22: hidden (sub-visibility no): subtitles are off
            }
            trackItems.push_back(tr);
        }
    }
}

void Playback::logTrackList() {
    int audio = 0;
    int subs = 0;
    for (const auto &t: trackItems) {
        (t.kind == tracks::Kind::Audio ? audio : subs)++;
        LOG_I("player", "track %s %d: lang '%s' codec %s ch %d%s%s%s", t.kind == tracks::Kind::Audio ? "audio" : "sub",
              t.id, t.lang.c_str(), t.codec.c_str(), t.channels, t.isDefault ? " default" : "",
              t.forced ? " forced" : "", t.selected ? " selected" : "");
    }
    LOG_I("player", "%d audio / %d subtitle track(s)", audio, subs);
}

void Playback::markSelected(tracks::Kind kind, int id) {
    for (auto &t: trackItems) {
        if (t.kind == kind) {
            t.selected = t.id == id;
        }
    }
}

void Playback::selectAudio(int id) {
    if (!available() || id <= 0) {
        return;
    }
    int res = mpv->setAid(id);   // pPlay wrapper: "no-osd set aid <id>"
    LOG_I("player", "audio track %d: %d (%s)", id, res, mpv_error_string(res));
    if (res >= 0) {
        markSelected(tracks::Kind::Audio, id);
        applyAudioChain(id, "track");
        // NG24. mpv 0.34.1 reads a track chosen while the film plays with a refresh seek (loadfile.c
        // reselect_demux_stream -> demux.c initiate_refresh_seek): every queue is cleared and the film is read again
        // from where the video was, while the video goes on from what it had decoded. Over the network the new
        // track's packets came late: the NG23 console log has "Audio/Video desynchronisation detected" after both
        // audio changes in Xtream films, A/V up to 360 and 700 ms and 33 / 40 dropped pictures. On the PC
        // (tests/v7-ng22/test_sub_mpv.cpp over a throttled HTTP server, docs/ng24/AUDIO_SWITCH.md) the same change
        // gave A/V 500 ms and a desync warning; followed by an exact seek to the playing position it gave none
        // (A/V at most 13 ms, MKV and HLS, 1.5 and 0.6 MB/s) and a wait no longer than before. A local file has no
        // such delay (41 ms, no warning) and is left as it was; HLS films change tracks by opening again
        // (switchesByReopening); the file's own first choice (Opening) is not a change while playing.
        const bool playing = st == PlaybackState::Playing || st == PlaybackState::Paused
                             || st == PlaybackState::Buffering;
        if (playing && localFile.empty() && !hls && si.seekable && si.duration > 0 && startSeek < 0) {
            requests.reset();   // the requests after it show whether the source still answers
            const char *cmd[] = {"seek", "0", "relative+exact", nullptr};
            const int seek = mpv_command(mpv->getHandle(), cmd);
            LOG_I("player", "audio track %d while playing over the network: exact seek to the playing position: %d (%s)",
                  id, seek, mpv_error_string(seek));
            lastProgress = now;   // re-buffering after a seek starts the stall clock again
            calmSince = now;      // NG28-FIX1A: a seek, as every other (the filter is judged again after it)
        }
    }
}

void Playback::applyAudioChain(int trackId, const char *why, int decodedChannels) {
    if (!available()) {
        return;
    }
    // the track that plays: the one given, else the selected one, else the one mpv's "auto" takes (default, first)
    int channels = 0;
    const tracks::Track *track = nullptr;
    if (trackId <= 0) {
        track = tracks::selected(trackItems, tracks::Kind::Audio);
        if (track == nullptr) {
            trackId = tracks::chooseAudio(trackItems, "");
        }
    }
    for (const auto &t: trackItems) {
        if (track == nullptr && t.kind == tracks::Kind::Audio && t.id == trackId) {
            track = &t;
        }
    }
    if (track != nullptr) {
        channels = track->channels;
    }
    if (channels <= 0) {
        channels = decodedChannels;   // the demuxer did not say (some live TS streams): the decoder's count
    }
    audiofx::Plan plan = audiofx::plan(channels, audioOpts, audioMeter);
    if (plan.af != appliedAf) {
        // at the preload hook no audio chain exists yet; while a file plays mpv rebuilds its audio chain (a short gap)
        const int res = mpv_set_property_string(mpv->getHandle(), "af", plan.af.c_str());
        LOG_I("player", "audio chain (%s, %d channels): %s: %d (%s)", why, channels,
              plan.af.empty() ? "none" : plan.graph.empty() ? "meter only" : plan.af.c_str(), res, mpv_error_string(res));
        if (res < 0) {
            plan = audiofx::Plan();   // mpv keeps the previous value: no V7 processing is claimed
            plan.sourceChannels = channels;
            const int none = mpv_set_property_string(mpv->getHandle(), "af", "");
            appliedAf.clear();
            LOG_W("player", "audio chain refused: none instead: %d", none);
        } else {
            appliedAf = plan.af;
        }
    }
    audioFx = plan;
}

void Playback::setAudioOptions(const audiofx::Options &options, int delayMs) {
    const bool changed = options.dialogue != audioOpts.dialogue || options.night != audioOpts.night;
    audioOpts = options;
    delayMs = audiofx::clampDelay(delayMs);
    if (available() && delayMs != audioDelay) {
        const std::string value = diag::format("%.3f", delayMs / 1000.0);
        const int res = mpv_set_property_string(mpv->getHandle(), "audio-delay", value.c_str());
        LOG_I("player", "audio delay %d ms: %d (%s)", delayMs, res, mpv_error_string(res));
        if (res >= 0) {
            audioDelay = delayMs;
        }
    }
    const bool fileLoaded = st == PlaybackState::Buffering || st == PlaybackState::Playing
                            || st == PlaybackState::Paused;
    if (changed && fileLoaded) {
        applyAudioChain(0, "setting");
    }
}

Playback::AudioLevels Playback::audioLevels() {
    AudioLevels out;
    if (!available()) {
        return out;
    }
    auto read = [this](const char *label, double &peak, double &rms) {
        mpv_node node;
        const std::string prop = std::string("af-metadata/") + label;
        if (mpv_get_property(mpv->getHandle(), prop.c_str(), MPV_FORMAT_NODE, &node) < 0) {
            return false;
        }
        bool havePeak = false, haveRms = false;
        if (node.format == MPV_FORMAT_NODE_MAP) {
            for (int i = 0; i < node.u.list->num; i++) {
                const char *key = node.u.list->keys[i];
                const mpv_node &v = node.u.list->values[i];
                if (v.format != MPV_FORMAT_STRING) {
                    continue;
                }
                if (strcmp(key, "lavfi.astats.Overall.Peak_level") == 0) {
                    peak = atof(v.u.string);
                    havePeak = true;
                } else if (strcmp(key, "lavfi.astats.Overall.RMS_level") == 0) {
                    rms = atof(v.u.string);
                    haveRms = true;
                }
            }
        }
        mpv_free_node_contents(&node);
        return havePeak && haveRms;
    };
    out.known = read("v7meter", out.peakDb, out.rmsDb);
    out.preKnown = read("v7premeter", out.prePeakDb, out.preRmsDb);
    return out;
}

void Playback::selectSubtitle(int id) {
    subtitleCommand(id, false);
}

// mpv's sd_ass.c reads the track's text that is not UTF-8 in this code page (scripts/mpv-ps4/sd_ass-v7.patch); it
// takes the value when the track is opened, which happens after this (on mpv's thread, in the order of the calls).
// Only the console checkpoint links that libmpv; its definition replaces this weak one (verify_package.py requires
// the strong one there). A build with PacBrew's libmpv as it is (scripts/build-ps4iptv.sh, the PC preview) keeps this
// one and reads the text as mpv does. (A weak reference without a definition is refused by create-fself.)
namespace {
    bool codepageMissing = false;
}

extern "C" __attribute__((weak)) void v7_sub_set_codepage(int) {
    codepageMissing = true;
}

// NG23: mpv's demux.c keeps a film's text subtitle tracks read (scripts/mpv-ps4/demux-v7.patch), so choosing another
// language needs no refresh seek (which cleared mpv's whole buffer and stalled network films). The same weak stand-in
// as above for a libmpv without the patch.
namespace {
    bool keepTextMissing = false;
}

extern "C" __attribute__((weak)) void v7_sub_keep_text_streams(int) {
    keepTextMissing = true;
}

void Playback::setSubtitleCodepage(int id) {
    for (const auto &t: trackItems) {
        if (t.kind == tracks::Kind::Subtitle && t.id == id) {
            const int cp = tracks::subtitleCodepage(tracks::effectiveLanguage(t),
                                                    i18n::language() == i18n::Language::Turkish);
            v7_sub_set_codepage(cp);
            if (codepageMissing) {
                LOG_I("player", "subtitle code page %d not set: this libmpv has no V7 sd_ass.c", cp);
            }
            return;
        }
    }
}

// NG22. A text track turned off is hidden, not deselected: selecting a track while the film plays makes mpv read the
// last ~10 s again (loadfile.c reselect_demux_stream: a refresh seek; demux.c drops what was buffered), which
// stalled network playback for seconds on the console (NG21 logs, tests/v7-ng22). Turning the same track on again
// is then only "sub-visibility". Another track still has to be selected (and read).
// NG23: with V7's libmpv a film's text tracks are all read from the start (demux-v7.patch), so selecting another one
// needs no refresh seek either: its packets are there, read from 10 s before the playing position.
void Playback::subtitleCommand(int id, bool async) {
    if (!available()) {
        return;
    }
    mpv_handle *h = mpv->getHandle();
    auto set = [&](const char *name, const std::string &value) {
        if (!async) {
            return mpv_set_property_string(h, name, value.c_str());
        }
        const char *text = value.c_str();   // mpv copies it before the call returns
        return mpv_set_property_async(h, REPLY_SID, name, MPV_FORMAT_STRING, &text);
    };
    const tracks::Track *current = tracks::selected(trackItems, tracks::Kind::Subtitle);
    int res;
    const char *how;
    if (id > 0 && id == subStandby) {
        res = set("sub-visibility", "yes");
        how = "shown (it was hidden)";
        if (res >= 0) {
            subStandby = 0;
        }
    } else if (id > 0) {
        setSubtitleCodepage(id);
        res = set("sid", std::to_string(id));
        how = "selected";
        if (res >= 0 && subStandby != 0) {
            set("sub-visibility", "yes");
            subStandby = 0;
        }
    } else if (current != nullptr && tracks::isTextSubtitle(current->codec) && !switchesByReopening()) {
        res = set("sub-visibility", "no");
        how = "hidden (kept selected)";
        if (res >= 0) {
            subStandby = current->id;
        }
    } else if (current == nullptr && subStandby != 0) {
        res = 0;
        how = "already off (hidden)";
    } else {
        res = set("sid", "no");
        how = "off";
    }
    LOG_I("player", "subtitle track %d: %s%s: %d (%s)", id > 0 ? id : current ? current->id : 0, how,
          async ? ", queued" : "", res, mpv_error_string(res));
    if (res >= 0) {
        // what the player shows and counts from now on; the track list follows when mpv answered
        markSelected(tracks::Kind::Subtitle, id);
        noteSubtitle();
        if (id <= 0) {
            session.subsVisible = false;
        }
    }
}

int Playback::addSubtitleFile(const std::string &file, const std::string &title, const std::string &lang) {
    if (!available() || st == PlaybackState::Idle || st == PlaybackState::Opening || st == PlaybackState::Error
        || st == PlaybackState::Ended) {
        return -1;
    }
    int before = 0;
    for (const auto &t: trackItems) {
        if (t.kind == tracks::Kind::Subtitle) {
            before = std::max(before, t.id);
        }
    }
    const char *cmd[] = {"sub-add", file.c_str(), "auto", title.c_str(), lang.c_str(), nullptr};
    int res = mpv_command(mpv->getHandle(), cmd);
    if (res < 0) {
        LOG_W("player", "external subtitle not accepted by mpv: %d (%s)", res, mpv_error_string(res));
        return -1;
    }
    readTracks(false);
    int added = -1;
    for (const auto &t: trackItems) {
        if (t.kind == tracks::Kind::Subtitle && t.external && t.id > before) {
            added = std::max(added, t.id);
        }
    }
    LOG_I("player", "external subtitle track %d added (lang '%s')", added, lang.c_str());
    return added;
}

void Playback::addSubtitleFiles(const std::vector<SubtitleFile> &files,
                                std::function<void(const std::vector<int> &)> done) {
    const std::vector<int> none(files.size(), -1);
    if (!available() || st == PlaybackState::Idle || st == PlaybackState::Opening || st == PlaybackState::Error
        || st == PlaybackState::Ended || files.empty()) {
        if (done) {
            done(none);
        }
        return;
    }
    SubtitleBatch b;
    b.serial = ++subtitleBatchSerial;
    b.state.assign(files.size(), -1);
    for (const auto &f: files) {
        b.paths.push_back(f.path);
    }
    b.done = std::move(done);
    for (const auto &t: trackItems) {
        if (t.kind == tracks::Kind::Subtitle) {
            b.before = std::max(b.before, t.id);
        }
    }
    for (size_t i = 0; i < files.size(); i++) {
        const char *cmd[] = {"sub-add", files[i].path.c_str(), "auto", files[i].title.c_str(), files[i].lang.c_str(),
                             nullptr};
        // the answer's userdata: the batch, then the file (mpv runs queued commands in order)
        const int res = mpv_command_async(mpv->getHandle(), b.serial << 16 | (uint64_t) i, cmd);
        if (res < 0) {
            LOG_W("player", "external subtitle not queued: %d (%s)", res, mpv_error_string(res));
            continue;
        }
        b.state[i] = 0;
        b.pending++;
    }
    if (b.pending == 0) {
        if (b.done) {
            b.done(none);
        }
        return;
    }
    subtitleBatches.push_back(std::move(b));
}

void Playback::onCommandReply(const mpv_event *ev) {
    const uint64_t serial = ev->reply_userdata >> 16;
    const size_t index = (size_t) (ev->reply_userdata & 0xffff);
    auto it = std::find_if(subtitleBatches.begin(), subtitleBatches.end(),
                           [serial](const SubtitleBatch &b) { return b.serial == serial; });
    if (it == subtitleBatches.end() || index >= it->state.size() || it->state[index] != 0) {
        return;   // about a file that is no longer playing
    }
    it->state[index] = ev->error >= 0 ? 1 : -1;
    if (ev->error < 0) {
        LOG_W("player", "external subtitle not accepted by mpv: %d (%s)", ev->error, mpv_error_string(ev->error));
    }
    if (--it->pending > 0) {
        return;
    }
    // every file answered: the track list, asked without waiting for it either (onTracksReply)
    const int res = mpv_get_property_async(mpv->getHandle(), REPLY_TRACKS | it->serial, "track-list", MPV_FORMAT_NODE);
    if (res < 0) {
        LOG_W("player", "track list not asked for: %d (%s)", res, mpv_error_string(res));
        SubtitleBatch batch = std::move(*it);
        subtitleBatches.erase(it);
        if (batch.done) {
            batch.done(std::vector<int>(batch.state.size(), -1));
        }
    }
}

void Playback::onTracksReply(const mpv_event *ev) {
    const uint64_t serial = ev->reply_userdata & ~REPLY_TRACKS;
    auto it = std::find_if(subtitleBatches.begin(), subtitleBatches.end(),
                           [serial](const SubtitleBatch &b) { return b.serial == serial && b.pending == 0; });
    if (it == subtitleBatches.end()) {
        return;   // about a file that is no longer playing
    }
    SubtitleBatch batch = std::move(*it);
    subtitleBatches.erase(it);
    const auto *p = static_cast<const mpv_event_property *>(ev->data);
    std::vector<int> ids(batch.state.size(), -1);
    if (ev->error >= 0 && p != nullptr && p->format == MPV_FORMAT_NODE && p->data != nullptr) {
        const mpv_node &node = *static_cast<const mpv_node *>(p->data);
        parseTracks(node);
        // a file's track: the first one mpv made of it (a VobSub .idx can hold several languages), by its file name
        for (int n = 0; node.format == MPV_FORMAT_NODE_ARRAY && n < node.u.list->num; n++) {
            const mpv_node *t = &node.u.list->values[n];
            const int id = (int) mapInt(t, "id");
            if (mapStr(t, "type") != "sub" || id <= batch.before) {
                continue;
            }
            const std::string file = mapStr(t, "external-filename");
            for (size_t i = 0; i < batch.paths.size(); i++) {
                if (batch.state[i] == 1 && file == batch.paths[i] && (ids[i] < 0 || id < ids[i])) {
                    ids[i] = id;
                }
            }
        }
    }
    for (size_t i = 0; i < ids.size(); i++) {
        if (ids[i] > 0) {
            const tracks::Track *t = nullptr;
            for (const auto &tr: trackItems) {
                if (tr.id == ids[i] && tr.kind == tracks::Kind::Subtitle) {
                    t = &tr;
                }
            }
            LOG_I("player", "external subtitle track %d added (lang '%s')", ids[i], t ? t->lang.c_str() : "");
        }
    }
    if (batch.done) {
        batch.done(ids);
    }
}

void Playback::selectSubtitleAsync(int id) {
    subtitleCommand(id, true);
}

void Playback::onSetPropertyReply(const mpv_event *ev) {
    if (ev->error >= 0) {
        return;
    }
    if (ev->reply_userdata == REPLY_VF) {
        LOG_E("player", "video filters rejected: %d (%s)", ev->error, mpv_error_string(ev->error));
        colour.pendingSince = -1;   // NG20: nothing is on its way
    } else if (ev->reply_userdata == REPLY_SID) {
        LOG_W("player", "subtitle selection rejected: %d (%s)", ev->error, mpv_error_string(ev->error));
    } else if (ev->reply_userdata == REPLY_FRAMEDROP) {
        LOG_W("player", "frame dropping rejected: %d (%s)", ev->error, mpv_error_string(ev->error));
    }
}

void Playback::probeSubtitleText(bool on) {
    subTextProbe = on;
    subTexts.clear();
}

void Playback::setSubtitleDelay(double seconds) {
    if (!available()) {
        return;
    }
    double v = std::max(-600.0, std::min(600.0, seconds));
    int res = mpv_set_property(mpv->getHandle(), "sub-delay", MPV_FORMAT_DOUBLE, &v);
    if (res >= 0) {
        subDelay = v;
    }
    LOG_I("player", "subtitle timing %+.2f s: %d (%s)", v, res, mpv_error_string(res));
}

void Playback::setFramesRendered(unsigned long frames) {
    if (frames > lastFrames && st != PlaybackState::Idle && st != PlaybackState::Error) {
        lastFrames = frames;
        lastProgress = now;   // a new video frame is progress
    }
    // until this file is loaded, what is drawn is still the previous file's picture: it is not a first frame (it
    // made a source that never showed a picture look as if it had played, which stopped the automatic fallback)
    // (the same for the first picture of an HLS film that is still on its way to its position)
    if (st == PlaybackState::Opening || startSeek >= 0 || frames < frameBase) {
        frameBase = frames;
    }
    // one more leftover can be drawn while mpv switches: the picture's format is only known once the new file has a
    // picture (or several frames have been drawn, whatever mpv reports)
    const bool picture = !si.pixelFormat.empty() || frames > frameBase + 3;
    if (frames > frameBase && picture && firstFrameAt < 0 && st != PlaybackState::Idle && st != PlaybackState::Error) {
        firstFrameAt = now;
        exitflow::step(exitflow::Step::FirstPicture);
        loopwatch::startRecording(enhance::Control::get().stats().screenHz);   // NG13-FIX2: not the opening
        LOG_I("player", "first video frame after %.2fs: %s %dx%d %s, audio %s %dHz %dch (ao %s)", now - openedAt,
              si.videoCodec.c_str(), si.width, si.height, si.pixelFormat.c_str(), si.audioCodec.c_str(),
              si.sampleRate, si.channels, si.audioOutput.empty() ? "-" : si.audioOutput.c_str());
    }
}

void Playback::fail(PlaybackError e, const std::string &message, const std::string &detail) {
    if (st == PlaybackState::Error && err != PlaybackError::None) {
        return;  // keep the first, most specific error
    }
    st = PlaybackState::Error;
    err = e;
    errMsg = message;
    errDetail = redact::urlsToOrigins(detail);
    if (!localFile.empty()) {
        errDetail = redact::maskLocalPath(errDetail, localFile);   // a local file's folder and name stay private
    }
    LOG_E("player", "%s (%s)", errMsg.c_str(), errDetail.c_str());
}

void Playback::requestFailed(PlaybackError e, const std::string &message, const std::string &detail) {
    if (!requests.open()) {
        LOG_W("player", "a request failed (%s): playback goes on while there is data",
              redact::urlsToOrigins(detail).c_str());
    }
    requests.failed({(int) e, message, detail}, now);
}

void Playback::failWithRequest() {
    const requestfailure::Failure f = requests.failure();
    requests.reset();
    fail((PlaybackError) f.kind, f.message, f.detail);
}

// NG25: per embedded text track, the seconds it was on while the film played and those with a line of it on screen
// (4 Hz, with the stats). External tracks are the app's own files; picture tracks have no text to see.
void Playback::watchSubtitles(bool visible) {
    if (st != PlaybackState::Playing || firstFrameAt < 0 || subStandby != 0) {
        return;
    }
    const tracks::Track *t = tracks::selected(trackItems, tracks::Kind::Subtitle);
    if (t == nullptr || t->external || t->srcId <= 0 || !tracks::isTextSubtitle(t->codec)) {
        return;
    }
    subcheck::Watch *w = nullptr;
    for (auto &x: watched) {
        if (x.srcId == t->srcId) {
            w = &x;
        }
    }
    if (w == nullptr) {
        if (watched.size() >= 16) {
            return;
        }
        watched.push_back({t->srcId, t->lang, t->codec, 0, 0});
        w = &watched.back();
    }
    w->shownSeconds += 0.25;
    if (visible) {
        w->textSeconds += 0.25;
    }
}

Playback::Played Playback::played() const {
    Played p;
    p.address = reopenAddress;
    p.local = !reopenAddress.empty() && reopenAddress.find("://") == std::string::npos;
    p.fileFormat = fileFormat;
    p.userAgent = customUserAgent.empty() ? defaultUserAgent : customUserAgent;
    p.headers = customHeaders;
    p.watched = watched;
    return p;
}

void Playback::noteSubtitle() {
    if (const tracks::Track *t = tracks::selected(trackItems, tracks::Kind::Subtitle)) {
        session.subtitleId = t->id;
        session.subtitleCodec = t->codec;
        session.subtitleLang = t->lang;
        session.subtitleExternal = t->external;
    }
}

// mpv's "on_preloaded" hook: the file is open, none of its tracks is selected and nothing was read for playback.
// Set VOD track preferences before mpv builds decoder chains or starts
// prefetching. A change after FILE_LOADED may rebuild audio and request a
// second demux seek while the initial resume is still being processed.
// fMP4 HLS also needs an explicit seek after FILE_LOADED (tests/v7-ng3/test_tracks.cpp).
void Playback::onPreloaded(uint64_t id) {
    mpv_handle *h = mpv->getHandle();
    if (st == PlaybackState::Opening && entryId >= 0) {   // not the file before this one
        char *format = mpv_get_property_string(h, "file-format");
        hls = format != nullptr && strstr(format, "hls") != nullptr;
        fileFormat = format != nullptr ? format : "";   // NG25
        mpv_free(format);
        audioFromDecoder = false;   // NG21
        // NG23: a film's text subtitle tracks are all read from the start (tracks are chosen after this hook); never
        // for HLS (every rendition would be fetched) or live TV (an unread track would grow for hours)
        v7_sub_keep_text_streams(chooser && !hls ? 1 : 0);
        if (chooser && !hls && keepTextMissing) {
            LOG_V("player", "subtitle tracks not kept read: this libmpv has no V7 demux.c");
        }
        if (chooser) {
            readTracks(false);
        }
        if (chooser && !trackItems.empty()) {
            const std::pair<int, int> pick = chooser(trackItems);
            // NG22: subtitles off: the text track the viewer would turn on, selected but hidden (OpenOptions)
            int standby = 0;
            if (pick.second <= 0 && standbyChooser && !hls) {
                standby = standbyChooser(trackItems);
                const tracks::Track *t = nullptr;
                for (const auto &tr: trackItems) {
                    if (tr.kind == tracks::Kind::Subtitle && tr.id == standby) {
                        t = &tr;
                    }
                }
                if (t == nullptr || !tracks::isTextSubtitle(t->codec) || t->external) {
                    standby = 0;
                }
            }
            const int sid = pick.second > 0 ? pick.second : standby;
            if (sid > 0) {
                setSubtitleCodepage(sid);
            }
            // both are always set: nothing of an earlier file may stay
            const int audio = mpv_set_property_string(h, "aid", pick.first > 0 ? std::to_string(pick.first).c_str() : "auto");
            const int sub = mpv_set_property_string(h, "sid", sid > 0 ? std::to_string(sid).c_str() : "no");
            if (standby > 0 && sub >= 0 && mpv_set_property_string(h, "sub-visibility", "no") >= 0) {
                subStandby = standby;
            }
            LOG_I("player", "preload tracks: audio %d: %d, subtitle %d: %d%s, hls=%d",
                  pick.first, audio, sid, sub, subStandby > 0 ? " (hidden until turned on)" : "", hls);
            tracksChosen = audio >= 0 && sub >= 0;
            applyAudioChain(pick.first, "file");
        } else {
            // NG21: no chooser (live TV): the tracks only tell the chain how many channels mpv's choice has
            if (!chooser) {
                readTracks(false);
            }
            applyAudioChain(0, "file");
        }
        if (hls && startAt > 0) {
            const int res = mpv_set_property_string(h, "start", "none");
            LOG_I("player", "HLS: opened at its start, %.3f s follows: %d (%s)", startAt, res, mpv_error_string(res));
            if (res >= 0) {
                startSeek = startAt;
            }
        }
    }
    const int res = mpv_hook_continue(h, id);
    if (res < 0) {
        LOG_E("player", "hook not answered: %d (%s)", res, mpv_error_string(res));
    }
}

void Playback::seekToStart() {
    const std::string at = diag::format("%.3f", startSeek);
    const char *cmd[] = {"seek", at.c_str(), "absolute+exact", nullptr};
    const int res = mpv_command(mpv->getHandle(), cmd);
    if (res < 0) {
        LOG_W("player", "seek to the start position failed: %d (%s)", res, mpv_error_string(res));
        startSeek = -1;   // it plays from its start
        return;
    }
    si.position = startSeek;
}

void Playback::answerHooks() {
    if (available() && hooked) {
        handleEvents();
    }
}

void Playback::update(double t) {
    now = t;
    if (!available()) {
        return;
    }
    handleEvents();

    // NG20: the picture is not held back for long (player/colour_plan.h)
    if (colour.waiting && now - colour.waitingSince >= COLOUR_WAIT_MAX) {
        colour.waiting = false;
        LOG_V("player", "colour: no picture description %.1f s after loading", COLOUR_WAIT_MAX);
    }
    if (colour.judgingSince >= 0 && now - colour.judgingSince >= COLOUR_JUDGE_MAX) {
        judgeMiss();   // NG20-FIX2: its source did not come (or not complete): judged on what came
    }
    if (colour.holdSince >= 0) {
        // NG22: started when its picture can be shown, or after COLOUR_HOLD_MAX as before (the clock runs then)
        const bool ready = pictureReady();
        if (st != PlaybackState::Buffering) {
            colour.holdSince = -1;   // closed, failed or ended meanwhile
        } else if (ready || now - colour.holdSince >= COLOUR_HOLD_MAX) {
            LOG_I("player", "colour: started %.2f s after loading%s", now - colour.holdSince,
                  ready ? ", its picture ready" : ": its picture not ready yet (started as before)");
            colour.holdSince = -1;
            mpv->resume();
        }
    }
    if (colour.pendingSince >= 0 && now - colour.pendingSince >= COLOUR_PENDING_MAX) {
        colour.pendingSince = -1;
        LOG_W("player", "colour: the renderer's input is still not one it draws %.1f s after the plan (%s)",
              COLOUR_PENDING_MAX, colour.plan.summary.c_str());
    }
    // NG20-FIX1: the graphics processor's conversion too slow for this file, or broken: planned without it (its
    // pictures are only described meanwhile, never the error blue)
    if (colour.plan.gpu && !colour.gpuRefused && now - colour.gpuLook >= COLOUR_GPU_LOOK) {
        colour.gpuLook = now;
        const colourbridge::Status cs = colourbridge::status();
        // slow, or not converting at all (no memory, ...): a verdict about a session opened after this plan (not the
        // file before's); broken: for the whole run
        const bool mine = cs.sessions > colour.gpuSessions;
        if (cs.broken || (mine && (cs.slow || !cs.refused.empty()))) {
            colour.gpuRefused = true;
            colour.refusedWithProcessing = cs.slow && !cs.broken && enhanceApplied;
            LOG_W("player", "colour: the graphics processor's conversion %s (%s): planned without it",
                  cs.slow ? "is too slow for this file" : cs.broken ? "failed" : "is not possible",
                  cs.refused.c_str());
            colourReplan(cs.slow ? "conversion too slow" : "conversion not possible");
        }
    }

    if ((st == PlaybackState::Opening || st == PlaybackState::Buffering || st == PlaybackState::Playing)
        && requests.giveUp(st != PlaybackState::Opening, started(), now)) {
        LOG_W("player", "nothing arrives after the failed request: stopped");
        failWithRequest();
    }

    std::string held = logFilter.takeSummary(now);
    if (!held.empty()) {
        LOG_W("player", "%s", held.c_str());
    }

    if (st == PlaybackState::Buffering || st == PlaybackState::Playing) {
        if (now - lastStats >= 0.25   // progress / cache state for stall detection
            && stats.request(mpv->getHandle(), tracks::selected(trackItems, tracks::Kind::Subtitle) != nullptr, now)) {
            lastStats = now;
        }
        if (st == PlaybackState::Buffering && firstFrameAt >= 0 && !cachePaused && lastProgress >= now - 1.5
            && colour.holdSince < 0) {
            st = PlaybackState::Playing;
        }
    }
}

void Playback::handleEvents() {
    for (int i = 0; i < 500; i++) {
        mpv_event *ev = mpv->getEvent();
        if (ev == nullptr || ev->event_id == MPV_EVENT_NONE) {
            break;
        }
        switch (ev->event_id) {
            case MPV_EVENT_LOG_MESSAGE:
                onLog((mpv_event_log_message *) ev->data);
                break;
            case MPV_EVENT_PROPERTY_CHANGE:
                onProperty((mpv_event_property *) ev->data);
                break;
            case MPV_EVENT_GET_PROPERTY_REPLY:
                if (ev->reply_userdata & REPLY_TRACKS) {
                    onTracksReply(ev);   // NG19-FIX1
                } else if (stats.reply(ev) && (st == PlaybackState::Buffering || st == PlaybackState::Playing)) {
                    applyStats();
                }
                break;
            case MPV_EVENT_COMMAND_REPLY:
                onCommandReply(ev);
                break;
            case MPV_EVENT_SET_PROPERTY_REPLY:
                onSetPropertyReply(ev);
                break;
            case MPV_EVENT_START_FILE:
                if (entryId < 0 && st != PlaybackState::Idle) {
                    entryId = ((mpv_event_start_file *) ev->data)->playlist_entry_id;
                    rendererReopenPending = false;
                }
                break;
            case MPV_EVENT_FILE_LOADED:
                exitflow::step(exitflow::Step::FileLoaded);
                if (st == PlaybackState::Opening) {
                    readTracks(!tracksChosen);
                    if (tracksChosen) {
                        noteSubtitle();
                    } else if (chooser) {
                        std::pair<int, int> pick = chooser(trackItems);
                        const auto *audio = tracks::selected(trackItems, tracks::Kind::Audio);
                        if (pick.first > 0 && (!audio || audio->id != pick.first)) {
                            selectAudio(pick.first);
                        }
                        const auto *subtitle = tracks::selected(trackItems, tracks::Kind::Subtitle);
                        if ((subtitle ? subtitle->id : 0) != pick.second) {
                            selectSubtitle(pick.second);
                        }
                    }
                    if (startSeek >= 0) {
                        seekToStart();
                    }
                    st = PlaybackState::Buffering;
                    if (!colour.in.known()) {
                        colour.waiting = true;   // NG20: its first picture comes next, its description with it
                        colour.waitingSince = now;
                    }
                    {
                        // NG22: a file with a picture starts once the picture can be shown (ColourState::holdSince)
                        char *vid = mpv_get_property_string(mpv->getHandle(), "vid");
                        const bool video = vid != nullptr && strcmp(vid, "no") != 0;
                        mpv_free(vid);
                        if (video && !pictureReady()) {
                            colour.holdSince = now;
                        } else {
                            mpv->resume();  // pPlay Player::onLoadEvent()
                        }
                    }
                    LOG_I("player", "file loaded after %.2fs", now - openedAt);
                    if (loadedCallback) {
                        loadedCallback();
                    }
                }
                break;
            case MPV_EVENT_HOOK:   // the only one is "on_preloaded"
                onPreloaded(((mpv_event_hook *) ev->data)->id);
                break;
            case MPV_EVENT_SEEK:
                startSeekRuns = startSeek >= 0 && st != PlaybackState::Opening;
                break;
            case MPV_EVENT_PLAYBACK_RESTART:
                if (startSeekRuns) {   // (the one before the seek is about the film's start)
                    LOG_I("player", "HLS: arrived at %.3f s", startSeek);
                    startSeek = -1;
                    startSeekRuns = false;
                }
                break;
            case MPV_EVENT_END_FILE:
                onEndFile((mpv_event_end_file *) ev->data);
                break;
            default:
                break;
        }
    }
}

void Playback::setDecoder(const std::string &current) {
    if (current.empty()) {
        return;   // no video decoder (between files, at the end of one): not evidence of software decoding
    }
    std::string was = si.hwdec;
    si.hwdec = current;
    if (current == was) {
        return;
    }
    const char *name = si.ps4HardwareDecoder() ? "PS4 hardware" : "software";   // i18n-exempt: log text
    if (session.decoders.empty()) {
        session.decoders = name;
    } else {
        session.decoders += diag::format(", %s from %.1f s", name, si.position);   // i18n-exempt: log text
    }
    if (!(was.empty() && current == "no")) {
        LOG_I("player", "video decoder: %s%s", name, was.empty() ? "" : " (switched during playback)");
    }
}

void Playback::applyStats() {
    const StatValues &v = stats.values();
    // mpv sends no change event for these when they change or stay the same across files (hwdec-current only with a
    // new video format, current-ao not at all while the output stays open), so they are asked for as well
    if (v.hwdec) {
        setDecoder(*v.hwdec);
    }
    si.audioOutput = v.audioOutput.value_or("");
    si.outputRate = (int) v.outputRate.value_or(0);
    si.outputChannels = (int) v.outputChannels.value_or(0);
    if (v.timePos) {
        const double d = startSeek >= 0 ? startSeek : *v.timePos;   // as in queryPosition()
        si.position = d;
        positionAt = now;
        if (lastPos < 0 || st != PlaybackState::Playing || d < lastPos || d > lastPos + 2) {
            calmSince = now;
        }
        if (lastPos < 0 || std::fabs(d - lastPos) > 0.01) {   // backwards too: a seek is progress
            lastProgress = now;
            lastPos = d;
        }
        // radio channels never render a video frame: audio playing counts as started
        if (firstFrameAt < 0 && d > 0.5 && si.videoCodec.empty() && !si.audioOutput.empty()) {
            firstFrameAt = now;
            LOG_I("player", "audio-only stream playing after %.2fs: %s %dHz %dch", now - openedAt,
                  si.audioCodec.c_str(), si.sampleRate, si.channels);
        }
    }
    // NG19: an interlaced picture on screen gets a deinterlacer for the rest of the file (after it, mpv reports the
    // picture as progressive). NG19-FIX1: one picture per field at every size, so 1080i50 / 1080i60 keep the motion of
    // their 50 / 60 fields a second (sports); NG19 halved HD to one per frame. The PC puts bwdif at under a quarter of
    // one Jaguar core for 1080i50 per field even on a single thread (build/v7-ng19fix1-work/deinterlace-pc.txt), but
    // the console has not measured it: should mpv drop pictures in steady playback (after 5 s with the deinterlacer),
    // it steps down to one picture per frame, once per file. The filter is queued (applyEnhancement(true)): waiting
    // for it held the drawing thread for 0.2 - 0.25 s on the console.
    if (v.interlaced && *v.interlaced && si.deinterlace == 0 && firstFrameAt >= 0 && !si.videoCodec.empty()) {
        si.deinterlace = StreamInfo::DEINTERLACE_FIELDS;
        deinterlaceSince = now;
        deinterlaceDrops = v.droppedFrames ? (long long) *v.droppedFrames : si.droppedFrames;
        LOG_I("player", "interlaced %dx%d picture: deinterlacing (bwdif, one picture per field)", si.width, si.height);
        applyEnhancement(true);
    } else if (si.deinterlace == StreamInfo::DEINTERLACE_FIELDS && !si.deinterlaceSteppedDown && deinterlaceSince >= 0
               && v.droppedFrames) {
        // judged in 10 s windows from 5 s after the filter came in: 3 drops in one window (0.3 a second, three times
        // what Validation allows a playback step in steady playback) step down; a single drop now and then does not
        const long long drops = (long long) *v.droppedFrames;
        if (now - deinterlaceSince < DEINTERLACE_SETTLE || now - deinterlaceWindow >= DEINTERLACE_WINDOW) {
            deinterlaceDrops = drops;   // the start of the filter (and of the film) is not judged
            deinterlaceWindow = now;
        } else if (drops - deinterlaceDrops >= DEINTERLACE_STEP_DOWN_DROPS) {
            si.deinterlace = StreamInfo::DEINTERLACE_FRAMES;
            si.deinterlaceSteppedDown = true;
            LOG_W("player", "deinterlacing per field dropped %lld pictures in steady playback: one picture per frame "
                            "from now on", drops - deinterlaceDrops);
            applyEnhancement(true);
        }
    }
    si.cacheSeconds = v.cacheSeconds.value_or(si.cacheSeconds);
    if (v.droppedFrames) {
        si.droppedFrames = (long long) *v.droppedFrames;
        // frames dropped in steady playback make the processing step back (not those of a start, seek or pause)
        if (now - calmSince > 4 && si.droppedFrames > countedDrops) {
            enhance::Control::get().addDropped((int) std::min(100LL, si.droppedFrames - countedDrops),
                                                clockx::monotonic());   // NG28-FIX1: the filter's clock
        }
        countedDrops = si.droppedFrames;
    }
    si.decoderDrops = (long long) v.decoderDrops.value_or(si.decoderDrops);
    si.videoBitrate = v.videoBitrate.value_or(si.videoBitrate);
    // A missing sample, for example during demuxer recovery, is no evidence
    // that bytes are still arriving. Keeping the old rate defeats the stall guard.
    si.cacheSpeed = (long long) v.cacheSpeed.value_or(0);
    requests.buffer({si.position + si.cacheSeconds, si.cacheSpeed > 0, cachePaused}, now);
    if (si.fps <= 0) {
        si.fps = v.filterFps.value_or(si.fps);
    }
    // mpv accepts the option even when it cannot create the filter (it only logs that): the filter itself says it runs.
    // Missing for a moment is normal (a seek, the end of a file, where it closes before the end is announced).
    // NG28-FIX1A: and judged only while pictures arrive. An audio track chosen while a film streams is followed by an
    // exact seek to the same position (no position jump, so no new calm period); over the network that seek can take
    // more than 1.5 s, and the owner's NG28-FIX1 log had this error on a 4K film while the filter was in place
    if (!enhanceApplied || enhanceMissing || firstFrameAt < 0 || si.videoCodec.empty() || now - calmSince <= 2
        || st != PlaybackState::Playing || sinceProgress(now) > 1.0 || enhance::Control::get().stats().running) {
        enhanceGoneSince = -1;
    } else if (enhanceGoneSince < 0) {
        enhanceGoneSince = now;
    } else if (now - enhanceGoneSince >= 1.5) {
        enhanceMissing = true;
        enhance::Control::get().update([](enhance::Stats &e) { e.idle = enhance::Idle::Unavailable; });
        LOG_E("player", "video processing: mpv did not create the filter, the original is shown");
    }
    // is a subtitle line on screen (diagnostics only: the text itself is never stored or logged)
    bool visible = subStandby == 0 && v.subText && !v.subText->empty();   // NG22: a hidden track's text is not shown
    if (visible && subTextProbe && subTexts.size() < 16
        && std::find(subTexts.begin(), subTexts.end(), *v.subText) == subTexts.end()) {
        subTexts.push_back(*v.subText);   // NG19-FIX1: Validation only (probeSubtitleText), never logged here
    }
    if (visible && !session.rtlSeen) {
        for (char32_t c: utf8::decode(v.subText->c_str())) {
            if (ui::isRtl(c)) {
                session.rtlSeen = true;
                break;
            }
        }
    }
    if (visible) {
        session.subsVisibleSeconds += 0.25;
    }
    watchSubtitles(visible);
    session.subsVisible = visible;
    watchHardwareSpeed();
    watchRealtime();
#ifdef PS4IPTV_HWDEC_VALIDATED
    if (v.avSync) {
        const double ms = std::fabs(*v.avSync) * 1000;
        if (std::isfinite(ms)) {
            if (ms > si.maxAvSyncMs) {
                si.maxAvSyncMs = ms;
                si.maxAvSyncPosition = si.position;
            }
            ++si.avSyncSamples;
            si.avOver40Ms += ms > 40;
            si.avOver80Ms += ms > 80;
        }
    }
    if (v.audioPts) {
        if (session.lastAudioPts >= 0 && *v.audioPts > session.lastAudioPts + 0.01) si.audioClockAdvanced = true;
        session.lastAudioPts = *v.audioPts;
    }
    if (now >= session.nextTelemetry) {
        session.nextTelemetry = now + 5;
        LOG_I("player", "HW1_PLAYBACK pos=%.3f hwdec=%s AO=%s drops=%lld decoder_drops=%lld AV_max_ms=%.3f AV_samples=%u audio_clock_advanced=%d subtitles_seen=%d",
          si.position, si.hwdec.empty()?"unknown":si.hwdec.c_str(), si.audioOutput.empty()?"unavailable":si.audioOutput.c_str(), si.droppedFrames, si.decoderDrops,
          si.maxAvSyncMs, si.avSyncSamples, si.audioClockAdvanced, session.subsVisibleSeconds>0);
        // NG28FIX1K2: media time and the sound output against real time (0 = not measured yet)
        const audiowatch::Feed f = audiowatch::feed();
        LOG_I("player", "HW1_REALTIME last=%.3f all=%.3f worst=%.3f windows=%u slow=%u audio_fed=%.3f audio_late=%llu "
                        "audio_late_ms=%.0f audio_worst_ms=%.1f audio_slow_fills=%llu audio_worst_fill_ms=%.1f",
              si.realtime, si.realtimeAll, si.realtimeWorst, si.realtimeWindows, si.realtimeSlow, si.audioFed, f.late,
              f.lateMs, f.worstMs, f.slowFills, f.worstFillMs);
    }
#endif
}

void Playback::watchRealtime() {
    // the sound thread of this output, once a file (platform/audio_watch.h)
    const audiowatch::Thread t = audiowatch::thread();
    if (t.starts != rt.threadStarts) {
        rt.threadStarts = t.starts;
        LOG_I("player", "sound thread: %s", audiowatch::describe(t).c_str());
    }
    // Windows of steady playback: playing, not waiting for the network, 3 s after a start, a seek or a jump (calmSince).
    // The position comes with this reply (applyStats), so both ends are read the same way.
    const bool gap = rt.seen < 0 || now - rt.seen > 1.0;   // replies come 4 times a second while it plays
    rt.seen = now;
    if (gap) {
        rt.settled = now + 2;
    }
    const bool steady = st == PlaybackState::Playing && !cachePaused && now - calmSince >= 3 && now >= rt.settled
                        && stats.values().timePos;
    if (!steady || rt.since < 0 || si.position < rt.from) {
        rt.since = steady ? now : -1;
        rt.from = si.position;
        rt.feed = audiowatch::feed();
        return;
    }
    const double wall = now - rt.since;
    if (wall < REALTIME_WINDOW) {
        return;
    }
    const double advance = si.position - rt.from;
    const double share = advance / wall;
    si.realtime = share;
    si.realtimeWorst = si.realtimeWindows == 0 ? share : std::min(si.realtimeWorst, share);
    si.realtimeWindows++;
    si.realtimeSlow += share < StreamInfo::REALTIME_SLOW;
    rt.wall += wall;
    rt.advance += advance;
    si.realtimeAll = rt.advance / rt.wall;
    const audiowatch::Feed feed = audiowatch::feed();
    const double fed = audiowatch::fedShare(rt.feed, feed);
    si.audioFed = fed < 0 ? 0 : fed;
    if (share < StreamInfo::REALTIME_SLOW && si.realtimeSlow == 1) {   // once a file; every window is in HW1_REALTIME
        LOG_W("player", "playing slower than real time: %.1f s of the file in %.1f s (%.1f %%), the sound output fed "
                        "%.1f %% of real time, %llu late buffer(s) so far",
              advance, wall, 100 * share, 100 * si.audioFed, feed.late);
    }
    rt.since = now;
    rt.from = si.position;
    rt.feed = feed;
}

void Playback::watchHardwareSpeed() {
    if (!hwdecRequested || hwdecByUser || (diagnosticOpen && !allowDiagnosticDecoderSwitch)
        || now - calmSince < 3 || st != PlaybackState::Playing || cachePaused) {
        speedWatch.reset();
        return;
    }
    // NG15: hardware decoding is the fixed choice; software takes over only when the decoder cannot keep up at all
    // (safe recovery). NG7-NG13's trial of software for 50 fps hardware playback is gone: the console never needed it
    // (play-50fps: 0 drops in hardware).
    const hwdec::Status hw = hwdec::Broker::get().status();
    const double fps = si.containerFps > 0 ? si.containerFps : enhance::Control::get().stats().sourceFps;
    if (!si.ps4HardwareDecoder() || !hw.active) return;
    if (!hw.extended || fps > 30.5
        || !speedWatch.check(hw.recentMs, fps, hw.sessionPictures, si.droppedFrames, stats.values().avSync.value_or(NAN))
        || !applyHardwareMode(false)) {
        return;
    }
    LOG_W("player", "extended decoder could not keep up (%.1f ms per picture of %.1f, depth %u); requested software",
          hw.recentMs, 1000 / fps, hw.pipeline);
    rememberSoftware();
}

void Playback::rememberSoftware() {
    if (!diagnosticOpen) {
        if (tooSlowUrls.size() >= 64) {
            tooSlowUrls.clear();
        }
        tooSlowUrls.insert(openUrl);
    }
    hwdec::Broker::get().noteTooSlow();
}

void Playback::setRenderTiming(const RenderTiming &t) {
    RenderTiming &last = session.last;
    if (t.frames < last.frames) {
        last = RenderTiming();   // the video texture's counters were reset (new file)
    }
    if (t.frames > last.frames) {
        double ms = (t.totalMs - last.totalMs) / (double) (t.frames - last.frames);
        RenderTiming &bucket = session.subsVisible ? session.withSubs : session.withoutSubs;
        for (unsigned long i = last.frames; i < t.frames; i++) {
            bucket.add(ms);
        }
        if (t.maxMs > last.maxMs) {
            bucket.maxMs = std::max(bucket.maxMs, t.maxMs);   // a new peak belongs to this frame
        }
    }
    last = t;
}

void Playback::endSessionDiagnostics() {
    std::string held = logFilter.endSession();
    if (!held.empty()) {
        LOG_W("player", "%s", held.c_str());
    }
    const RenderTiming &a = session.withSubs;
    const RenderTiming &b = session.withoutSubs;
    if (session.active && a.frames + b.frames > 0) {
        LOG_I("player", "session: video rendered %lu frame(s) on the main thread, %.2f ms mean / %.1f ms max, "
                        "%lu over %.0f ms; %lld frame(s) dropped by mpv, %lld by the decoder; decoder %s", a.frames + b.frames,
              (a.totalMs + b.totalMs) / (double) (a.frames + b.frames), std::max(a.maxMs, b.maxMs), a.slow + b.slow,
              RenderTiming::SLOW_MS, si.droppedFrames, si.decoderDrops,
              session.decoders.empty() ? "unknown" : session.decoders.c_str());   // i18n-exempt: log text
        LOG_I("player", "session: %llu mpv log message(s) received", session.mpvMessages);   // NG19-FIX1
        const std::string drawing = subprobe::describe(subprobe::peek());   // NG24
        if (!drawing.empty()) {
            LOG_I("player", "session %s", drawing.c_str());
        }
        LOG_I("player", "session %s", subprobe::describe(subprobe::heap()).c_str());   // NG24
        LOG_I("player", "%s", loopwatch::current().summary().c_str());   // NG13-FIX2
        LOG_I("player", "%s", loopwatch::logWriterSummary().c_str());    // NG13-FIX3
        if (session.subtitleId > 0) {
            LOG_I("player", "session subtitles: track %d (%s, lang '%s'%s) on screen %.0f s%s; render with subtitles "
                            "%.2f ms mean / %.1f ms max (%lu frames, %lu slow), without %.2f / %.1f ms (%lu, %lu slow)",
                  session.subtitleId, session.subtitleCodec.c_str(), session.subtitleLang.c_str(),
                  session.subtitleExternal ? ", external" : "", session.subsVisibleSeconds,
                  session.rtlSeen ? ", right-to-left text shown" : "",
                  a.frames ? a.totalMs / (double) a.frames : 0.0, a.maxMs, a.frames, a.slow,
                  b.frames ? b.totalMs / (double) b.frames : 0.0, b.maxMs, b.frames, b.slow);
        }
    }
    if (session.active) {
        enhance::Stats e = enhance::Control::get().stats();
        if (e.input > 0) {
            LOG_I("player", "session processing: wanted restoration %d smooth %d, at the end restoration %d smooth %d "
                            "(NG18: %llu restored, %llu clean, %llu shown without) quality %d (idle reason %d); source %.2f fps, to "
                            "mpv %.2f fps, screen %.2f Hz; %llu in, %llu out, %llu made, %llu repeated, %llu cuts, %llu "
                            "still pairs",
                  (int) e.wanted.restore, (int) e.wanted.smooth, (int) e.active.restore, (int) e.active.smooth,
                  (unsigned long long) e.restored, (unsigned long long) e.clean, (unsigned long long) e.unrestored, (int) e.quality, (int) e.idle, e.sourceFps, e.outputFps, e.screenHz,
                  (unsigned long long) e.input, (unsigned long long) e.output, (unsigned long long) e.generated,
                  (unsigned long long) e.repeated, (unsigned long long) e.cuts, (unsigned long long) e.stillPairs);
            auto times = [](const enhance::Timings &t) {
                return diag::format("p50 %.2f p95 %.2f p99 %.2f worst %.2f mean %.2f n=%llu", t.percentile(0.5),
                                    t.percentile(0.95), t.percentile(0.99), t.worst(), t.mean(),
                                    (unsigned long long) t.count());
            };
            LOG_I("player", "session processing ms: pair (one thread) %s; filters and small copies %s; mpv waited %s",
                  times(e.pair).c_str(), times(e.filter).c_str(), times(e.wait).c_str());
            if (e.wanted.live) {
                LOG_I("player", "live processing: up to %d source frames buffered, %.1f ms estimated lookahead, %llu deadline fallbacks",
                      e.maxBuffered, e.delayMs, (unsigned long long)e.liveMisses);
            }
            LOG_I("player", "session pacing (NG28-FIX1): %llu film picture(s) replaced at their time, %llu of %llu drop(s) "
                            "by mpv within %.0f s of a wait for the processing", (unsigned long long) e.lateReplaced,
                  (unsigned long long) e.dropsAfterWait, (unsigned long long) e.drops, enhance::Control::DROP_AFTER_WAIT);
            LOG_I("player", "session processing load %.0f %% of %d threads; %llu noticeable wait(s); queue %.1f, ready "
                            "%.1f; %llu drop(s) by mpv; pair steps ms: 1/16 %.2f, 1/8 %.2f, 1/4 %.2f, 1/2 "
                            "%.2f, second pass %.2f, full size %.2f, vectors %.2f, 8x8 %.2f, picture %.2f",
                  e.load * 100, e.threads, (unsigned long long) e.waits, e.queued, e.finished,
                  (unsigned long long) e.drops, e.stepMs[enhance::STEP_WIDE], e.stepMs[enhance::STEP_NEARBY],
                  e.stepMs[enhance::STEP_QUARTER], e.stepMs[enhance::STEP_HALF], e.stepMs[enhance::STEP_REVERSE],
                  e.stepMs[enhance::STEP_REFINE], e.stepMs[enhance::STEP_VECTORS], e.stepMs[enhance::STEP_BLOCKS],
                  e.stepMs[enhance::STEP_PICTURE]);
        }
    }
#ifdef PS4IPTV_HWDEC_VALIDATED
    if (session.active) {
        v7hw::endPlayback();
        LOG_I("player", "HW1_PLAYBACK_END AV_max_ms=%.3f AV_samples=%u audio_clock_advanced=%d; CPU observations, not HDMI scanout/lip-sync proof",
          si.maxAvSyncMs, si.avSyncSamples, si.audioClockAdvanced);
    }
#endif
    loopwatch::stopRecording();
    RenderTiming last = session.last;   // the video texture's counters: they reset on their own (new file)
    session = RenderSplit();
    session.last = last;
}

// NG20 (from onLog): a missing shader that is the file's own picture's
void Playback::rendererMiss() {
    colour.misses++;
    const tracks::Track *sub = tracks::selected(trackItems, tracks::Kind::Subtitle);
    if (sub != nullptr && firstFrameAt >= 0) {
        // the picture was fine until subtitles were drawn: keep playing, without subtitles
        LOG_W("player", "subtitle rendering not available (%s): subtitles turned off", lastShader.c_str());
        subtitleRenderFailed = true;
        selectSubtitle(0);
        return;
    }
    if (!colour.escalated && colour.in.known()) {
        // NG20: the planned picture still has no shader: described as BT.709 SDR, which the default one draws
        LOG_W("player", "no renderer for this picture (%s): shown as BT.709 SDR", lastShader.c_str());
        colour.escalated = true;
        colourReplan("no shader");
        return;
    }
    if (!convertVideo && firstFrameAt < 0 && !reopenAddress.empty()) {
        // NG19: no shader for this picture format: once more, converted to 8-bit 4:2:0 (the drawn format)
        LOG_W("player", "no renderer for this picture format (%s): opening it again, converted to 8-bit 4:2:0",
              lastShader.c_str());
        convertNextOpen = true;
        rendererReopenPending = true;
        const std::string address = reopenAddress, format = reopenFormat;
        const OpenOptions options = reopenOptions;
        open(address, format, options);
        return;
    }
    fail(PlaybackError::Renderer, i18n::tr("player.format_unsupported"),
         "precompiled mpv shader missing: " + lastShader);
    return;
}

// NG20-FIX2: the miss held back by onLog, now that its shader's source has been read (or COLOUR_JUDGE_MAX passed)
void Playback::judgeMiss() {
    if (colour.judgingSince < 0) {
        return;
    }
    colour.judgingSince = -1;
    if (st != PlaybackState::Opening && st != PlaybackState::Buffering && st != PlaybackState::Playing) {
        return;
    }
    const bool bt709Out = colour.plan.kind == colourplan::Kind::Mapped || colour.plan.kind == colourplan::Kind::Approx;
    if (colour.judged.primaries && bt709Out) {
        colour.earlier++;
        LOG_I("player", "no renderer for a picture from before the colour plan (%s: it converts primaries, the plan's "
              "output is BT.709): the plan is kept", colour.judgedShader.c_str());
        return;
    }
    lastShader = colour.judgedShader;
    rendererMiss();
}

void Playback::onLog(const mpv_event_log_message *msg) {
    // NG19-FIX1 found that no console log (NG8 ... NG19) held a single mpv line: PacBrew's libmpv replaced
    // write_msg_to_buffers() in common/msg.c with sceKernelDebugOutText() (its mpv.patch, kept in
    // build/ng2-investigation/mpv-ps4/). NG20's libmpv has mpv's own msg.c again (scripts/mpv-ps4/build-libmpv-v7.sh),
    // so the checks below act on the console too; what each one does now was reviewed for that (player/mpv_messages.h,
    // tests/v7-ng20/NG20.md). What arrives is counted per file (session summary).
    session.mpvMessages++;
    std::string prefix = msg->prefix ? msg->prefix : "?";
    std::string text = msg->text ? msg->text : "";
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    diag::Level level = msg->log_level <= MPV_LOG_LEVEL_ERROR ? diag::Level::Error
                        : msg->log_level == MPV_LOG_LEVEL_WARN ? diag::Level::Warn
                        : msg->log_level == MPV_LOG_LEVEL_INFO ? diag::Level::Info : diag::Level::Verbose;
    // the log filter limits what is written (font-search and other floods), never what is parsed below
    diag::Level written = level == diag::Level::Verbose && hwdecWanted && hwdecSelectionLine(prefix, text)
                          ? diag::Level::Info : level;
    // NG20-FIX1: the numbered lines of a shader's source mpv dumps after a failed one ("[ 12] ..."; the console
    // compiles none, the source is mpv's own) are counted, not written: the line before them and the miss say which
    const bool sourceLine = prefix == "libmpv_render" && mpvmsg::shaderSourceLine(text);
    if (colour.judgingSince >= 0 && colour.judged.feed(prefix, text)) {
        judgeMiss();   // NG20-FIX2: the miss's source is complete
    }
    if (sourceLine) {
        session.shaderSourceLines++;
    } else if (session.shaderSourceLines > session.shaderSourceTold) {
        LOG_I("player", "mpv's shader source: %lu lines not written", session.shaderSourceLines - session.shaderSourceTold);
        session.shaderSourceTold = session.shaderSourceLines;
    }
    if (!sourceLine && logFilter.admit(text, written != diag::Level::Verbose || diag::verbose(), now)) {
        // URLs in mpv / FFmpeg lines ("Playing: <url>", "Opening '<url>' for reading") keep only their origin; a local
        // file's path, folder and name never reach the log ("Playing: [local file]")
        std::string shown = text.find("://") == std::string::npos ? text : redact::urlsToOrigins(text);
        // NG20-FIX1: queued, also mpv's errors: the drawing thread never waits for the file (V7's own errors still do)
        diag::writeQueued(written, "mpv/" + prefix,
                          localFile.empty() ? shown : redact::maskLocalPath(shown, localFile));
    }

    const mpvmsg::Message m = mpvmsg::classify(msg->log_level <= MPV_LOG_LEVEL_ERROR, prefix, text);
    if (m.kind == mpvmsg::Kind::ShaderAttach) {
        lastShader = text.substr(text.find("type:"));
    }
    if (m.kind == mpvmsg::Kind::None || m.kind == mpvmsg::Kind::ShaderAttach
        || (st != PlaybackState::Opening && st != PlaybackState::Buffering && st != PlaybackState::Playing)) {
        return;
    }
    // message texts and levels verified against mpv 0.34.1 / FFmpeg 5.0 sources (player/mpv_messages.h)
    switch (m.kind) {
        case mpvmsg::Kind::ShaderMissing: {
            if (rendererReopenPending || colour.pendingSince >= 0 || colour.waiting) {
                // the file before the reopen (below) / the pictures before the colour plan's filters / a picture
                // drawn before its description arrived (the plan follows it)
                return;
            }
            if ((colour.plan.kind == colourplan::Kind::Mapped || colour.plan.kind == colourplan::Kind::Approx)
                && colour.judgingSince < 0) {
                // NG20-FIX2: the plan's output is described as BT.709 SDR. mpv's video-out-params is not tied to the
                // picture drawn (its changes come together): a picture from before the plan can still be drawn after
                // the output's description arrived, once (the failed shader is kept). Its source says which
                colour.judgingSince = now;
                colour.judged.start();
                colour.judgedShader = lastShader;
                return;
            }
            rendererMiss();
            return;
        }
        case mpvmsg::Kind::Http:
            if (firstNetworkError.empty()) {
                firstNetworkError = text;
            }
            if (m.status == 403) {
                requestFailed(PlaybackError::Http403, i18n::tr("player.http_403"), text);
            } else if (m.status == 404) {
                requestFailed(PlaybackError::HttpClient, i18n::tr("player.http_404"), text);
            } else if (m.status == 401) {
                requestFailed(PlaybackError::HttpClient, i18n::tr("player.http_401"), text);
            } else {
                requestFailed(PlaybackError::HttpOther,
                              i18n::tr("player.http_other", {text.substr(text.find("HTTP error"))}), text);
            }
            return;
        case mpvmsg::Kind::TlsCertificate:
        case mpvmsg::Kind::TlsCaBundle:
            // HTTPS: FFmpeg's mbedTLS layer explains a failed connection in one error line (no URL in it)
            LOG_W("player", "TLS: certificate check failed (%s)", m.kind == mpvmsg::Kind::TlsCaBundle
                                                                   ? "CA bundle unreadable" : "server certificate not trusted");
            fail(PlaybackError::TlsCertificate, i18n::tr("player.tls_certificate"), text);
            return;
        case mpvmsg::Kind::TlsHandshake:
        case mpvmsg::Kind::Network:
            // NG20: also before the first picture a failed connection is a request that failed, not yet the end:
            // FFmpeg tries again by itself (the stability presets ask it to: "Will reconnect at ..." follows), and
            // the file ends (END_FILE, with this reason) or nothing arrives (requestfailure::Watch). Until NG19-FIX1
            // these lines never reached the app on the console; stopping at the first one would have cut FFmpeg's
            // retries short (a short network hiccup at the start of a film would have become an error).
            if (m.kind == mpvmsg::Kind::TlsHandshake) {
                LOG_W("player", "TLS: secure connection failed during the handshake");
            }
            if (firstNetworkError.empty()) {
                firstNetworkError = text;
            }
            requestFailed(m.kind == mpvmsg::Kind::TlsHandshake ? PlaybackError::Tls : PlaybackError::Network,
                          i18n::tr(m.kind == mpvmsg::Kind::TlsHandshake ? "player.tls_failed" : "player.network"), text);
            return;
        case mpvmsg::Kind::ProtocolMissing:
            fail(m.https ? PlaybackError::HttpsUnsupported : PlaybackError::UnsupportedProtocol,
                 m.https ? i18n::tr("player.https_unsupported") : i18n::tr("player.protocol_unsupported", {"?"}), text);
            return;
        case mpvmsg::Kind::AudioDevice:
            // NG20: mpv plays on without sound (as it always did on the console, where this line never arrived):
            // the picture is not stopped for it
            LOG_W("player", "audio output could not be opened: playing without sound");
            return;
        case mpvmsg::Kind::CodecOpen:
#ifdef PS4IPTV_HWDEC_VALIDATED
            // vd_lavc emits this before trying software. END_FILE reports an
            // actual terminal failure; this intermediate message must not stop it.
            if (hwdecWanted) {
                LOG_W("player", "hardware codec open refused; allowing mpv software fallback");
                return;
            }
#endif
            fail(PlaybackError::UnsupportedCodec, i18n::tr("player.codec_unsupported"), text);
            return;
        case mpvmsg::Kind::Av1Hardware:
            if (firstFrameAt < 0) {
                // NG19: FFmpeg 5.0's own AV1 decoder only drives graphics hardware ("Your platform doesn't suppport
                // hardware accelerated AV1 decoding.", spelled so in FFmpeg) and the console build has no software
                // AV1 decoder (dav1d): the codec opens, then every frame fails
                fail(PlaybackError::UnsupportedCodec, i18n::tr("player.codec_unsupported_named", {"AV1"}), text);
            }
            return;
        case mpvmsg::Kind::UnknownFormat:
            fail(PlaybackError::Demux, i18n::tr("player.format_unknown"), text);
            return;
        default:
            return;
    }
}

void Playback::onProperty(const mpv_event_property *prop) {
    const std::string name = prop->name;
    const mpv_node *n = prop->format == MPV_FORMAT_NODE ? (const mpv_node *) prop->data : nullptr;
    auto str = [n]() {
        return n && n->format == MPV_FORMAT_STRING && n->u.string ? std::string(n->u.string) : std::string();
    };
    if (name == "file-format") {
        si.container = str();
    } else if (name == "video-codec") {
        si.videoCodec = shortCodec(str());
        // NG19-FIX1: AV1 is refused from the codec itself. FFmpeg 5.0's own AV1 decoder only drives graphics hardware
        // and the console build has no software one (dav1d), so no picture can ever come; NG19 waited for FFmpeg's
        // message, which never reaches the app on the console (onLog), and the player stayed on a black picture.
        // video-codec names the decoder mpv opened ("av1 (Alliance for Open Media AV1)"): a build with dav1d would
        // report "libdav1d" and play.
        if (si.videoCodec == "av1" && firstFrameAt < 0
            && (st == PlaybackState::Opening || st == PlaybackState::Buffering || st == PlaybackState::Playing)) {
            fail(PlaybackError::UnsupportedCodec, i18n::tr("player.codec_unsupported_named", {"AV1"}),
                 "av1: no decoder for this console (FFmpeg 5.0 decodes AV1 only with graphics hardware)");
            return;
        }
    } else if (name == "hwdec-current") {
        setDecoder(str());
    } else if (name == "video-params" && n) {
        si.width = (int) mapInt(n, "w");
        si.height = (int) mapInt(n, "h");
        si.pixelFormat = mapStr(n, "pixelformat");
        si.transfer = mapStr(n, "gamma");
        colourParams(n);
    } else if (name == "video-out-params") {
        colourOutput(n);
    } else if (name == "container-fps" && n && n->format == MPV_FORMAT_DOUBLE) {
        si.fps = si.containerFps = n->u.double_;
        if (colour.in.known() && colour.in.fps != si.containerFps) {
            colourReplan("frame rate");   // the conversion's cost depends on it
        }
    } else if (name == "audio-codec-name") {
        si.audioCodec = str();
    } else if (name == "audio-params" && n) {
        si.sampleRate = (int) mapInt(n, "samplerate");
        si.channels = (int) mapInt(n, "channel-count");
        // NG21: the chain was planned without the track's channels; the decoder's surround count corrects it once
        if (si.channels > 2 && audioFx.sourceChannels <= 0 && !audioFromDecoder
            && (st == PlaybackState::Buffering || st == PlaybackState::Playing || st == PlaybackState::Paused)) {
            audioFromDecoder = true;
            applyAudioChain(0, "decoder", si.channels);
        }
    } else if (name == "current-ao") {
        si.audioOutput = str();
    } else if (name == "paused-for-cache") {
        cachePaused = n && n->format == MPV_FORMAT_FLAG && n->u.flag;
        if (cachePaused && st == PlaybackState::Playing) {
            st = PlaybackState::Buffering;
        }
    } else if (name == "seekable") {
        si.seekable = n && n->format == MPV_FORMAT_FLAG && n->u.flag;
    } else if (name == "duration" && n && n->format == MPV_FORMAT_DOUBLE) {
        si.duration = n->u.double_;
    }
}

void Playback::onEndFile(const mpv_event_end_file *ef) {
    LOG_I("player", "END_FILE entry %lld reason %d error %d (%s)", (long long) ef->playlist_entry_id, ef->reason,
          ef->error, mpv_error_string(ef->error));
    if (entryId < 0 || ef->playlist_entry_id != entryId) {
        return;  // previous file, or a playlist redirect before this file started
    }
    if (stopRequested || st == PlaybackState::Idle) {
        return;
    }
    if (ef->reason == MPV_END_FILE_REASON_REDIRECT) {
        entryId = -1;  // mpv resolved a playlist: follow its first entry
        return;
    }
    if (ef->reason == MPV_END_FILE_REASON_ERROR) {
        // a failed request says more than "loading failed" or "unknown format"
        if (requests.open() && ef->error != MPV_ERROR_AO_INIT_FAILED && ef->error != MPV_ERROR_VO_INIT_FAILED) {
            failWithRequest();
            return;
        }
        switch (ef->error) {
            case MPV_ERROR_AO_INIT_FAILED:
                fail(PlaybackError::Audio, i18n::tr("player.audio_failed"), mpv_error_string(ef->error));
                break;
            case MPV_ERROR_VO_INIT_FAILED:
                fail(PlaybackError::Renderer, i18n::tr("player.video_failed"), mpv_error_string(ef->error));
                break;
            case MPV_ERROR_UNKNOWN_FORMAT:
                fail(PlaybackError::Demux, i18n::tr("player.format_unknown"), mpv_error_string(ef->error));
                break;
            case MPV_ERROR_LOADING_FAILED:
                fail(PlaybackError::Network, i18n::tr("player.unavailable"), firstNetworkError.empty()
                                                                  ? mpv_error_string(ef->error) : firstNetworkError);
                break;
            default:
                fail(PlaybackError::Other, i18n::tr("player.error"), mpv_error_string(ef->error));
                break;
        }
        return;
    }
    // nothing arrived after the failed request until the buffer was played
    if (ef->reason == MPV_END_FILE_REASON_EOF && requests.open()
        && !requestfailure::realEnd(si.position, si.duration)) {
        failWithRequest();
        return;
    }
    st = PlaybackState::Ended;
    LOG_I("player", "stream ended (%s) after %.1fs", ef->reason == MPV_END_FILE_REASON_EOF ? "EOF" : "stop",
          si.position);
}
