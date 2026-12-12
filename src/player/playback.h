// Thin adapter around the hardware-proven pPlay playback backend (player/pplay/mpv.*): same mpv options,
// same lifecycle (Mpv::load with "pause=yes,speed=1", resume on MPV_EVENT_FILE_LOADED, Mpv::stop), same
// render path (VideoTexture). Adds state tracking, stream information and user-facing errors.

#ifndef PS4IPTV_PLAYER_PLAYBACK_H
#define PS4IPTV_PLAYER_PLAYBACK_H

#include <set>
#include <string>
#include <vector>

#include <functional>

#include "hwdec/mpv_name.h"
#include "mpv_log_filter.h"
#include "render_timing.h"
#include "stability.h"
#include "request_failure.h"
#include "audio_fx.h"
#include "colour_plan.h"
#include "mpv_messages.h"
#include "subtitle_check.h"
#include "tracks.h"
#include "speed_watch.h"
#include "stat_poll.h"
#include "pplay/mpv.h"
#include "../platform/audio_watch.h"

enum class PlaybackState {
    Idle,
    Opening,      // loadfile sent, file not loaded yet
    Buffering,    // loaded, waiting for the first frame / cache
    Playing,
    Paused,
    Ended,        // end of stream / file
    Error
};

enum class PlaybackError {
    None,
    Http403,          // provider refused (often: previous connection still counted)
    HttpClient,       // 401 / 404: retrying does not help
    HttpOther,        // other HTTP errors (5xx...)
    HttpsUnsupported,     // https:// with a playback backend that has no TLS (not the case with the rebuilt FFmpeg)
    UnsupportedProtocol,  // rtsp://, mms://, srt://...: not in this FFmpeg build
    TlsCertificate,       // HTTPS: the server certificate could not be verified against the CA bundle
    Tls,                  // HTTPS: handshake failed (protocol version / cipher / alert / reset)
    Network,          // DNS / connect / timeout
    Demux,
    UnsupportedCodec,
    Renderer,         // incl. missing precompiled shader
    Audio,
    Other
};

struct StreamInfo {
    std::string format;        // "TS" / "HLS" / container extension
    std::string container;
    std::string videoCodec;
    std::string pixelFormat;
    // NG19 (experimental), once the picture was seen to be interlaced: 0 = not deinterlaced, DEINTERLACE_FRAMES (one
    // picture per frame), DEINTERLACE_FIELDS (one per field: 50 / 60 a second). NG19-FIX1: per field at every size;
    // per frame only after a step down (mpv dropped pictures in steady playback), which deinterlaceSteppedDown records
    static constexpr int DEINTERLACE_FRAMES = 1, DEINTERLACE_FIELDS = 2;
    int deinterlace = 0;
    bool deinterlaceSteppedDown = false;
    bool convertedForRenderer = false;   // NG19: shown as 8-bit 4:2:0 (the renderer had no shader for the format)
    std::string transfer;      // mpv video-params gamma: "pq" (HDR10 / DV), "hlg", "bt.1886" ...
    // NG20: how the picture's colours are drawn (player/colour_plan.h): its kind, what it came from ("BT.2020", "1000
    // nit", ...; for the technical information) and the log's summary
    int colourKind = 0;        // colourplan::Kind
    std::string colourFrom;
    std::string colourSummary;
    int width = 0;
    int height = 0;
    double fps = 0;
    double containerFps = 0;   // what the container says (fps falls back to mpv's estimate after the processing)
    std::string audioCodec;
    int sampleRate = 0;
    int channels = 0;
    std::string audioOutput;   // "sdl" when the PS4 audio output is open
    int outputRate = 0;        // what the audio output was opened with (mpv audio-out-params), 0 = not open
    int outputChannels = 0;
    double maxAvSyncMs = 0;
    double maxAvSyncPosition = 0;
    unsigned avSyncSamples = 0;
    unsigned avOver40Ms = 0;
    unsigned avOver80Ms = 0;
    bool audioClockAdvanced = false;
    double cacheSeconds = 0;
    long long cacheSpeed = 0;  // bytes/s arriving from the network (mpv cache-speed)
    long long droppedFrames = 0;
    long long decoderDrops = 0;   // mpv decoder-frame-drop-count (frames the decoder skipped to keep up)
    double videoBitrate = 0;      // bits/s (mpv video-bitrate; 0 = not known yet)
    std::string hwdec;            // mpv hwdec-current: MPV_HWDEC_PS4 while the PS4 hardware decoder decodes, else "no" / ""
    double position = 0;
    double duration = 0;       // 0 for live
    // NG28FIX1K2: media time against real time while the file plays (windows of Playback::REALTIME_WINDOW after a
    // calm start; 1 = real time, 0 = not measured yet). The owner's NG28FIX1K run played a 4K film at 0.88 of real
    // time with no drop and sound and picture together: no other counter showed it. A window under REALTIME_SLOW
    // (3 %: the position's own steps, one picture at each end, are under 1 % of a window) is slow
    static constexpr double REALTIME_SLOW = 0.97;
    double realtime = 0;          // the last window
    double realtimeAll = 0;       // every window of the file together
    double realtimeWorst = 0;     // the slowest window
    unsigned realtimeWindows = 0, realtimeSlow = 0;   // windows, and those under REALTIME_SLOW
    double audioFed = 0;          // the sound output's buffers against real time, the last window (0 = not known)
    bool seekable = false;

    // mpv decodes this video with the PS4 hardware decoder (it opened it; pictures: hwdec::Broker's status)
    bool ps4HardwareDecoder() const { return hwdec == MPV_HWDEC_PS4; }
};

class Playback {

public:

    // Creates pPlay's Mpv (needs the GL context). Returns false with initError() on failure.
    // caBundle: the packaged PEM bundle; HTTPS streams are verified against it (tls-verify, tls-ca-file).
    bool init(const std::string &configDir, const std::string &caBundle);

    void shutdown();

    bool available() const { return mpv != nullptr && mpv->isAvailable(); }

    std::string initError() const;

    Mpv *backend() { return mpv; }

    // Sets mpv options (stability preset) on the handle; each result is logged. Call before open().
    void applyOptions(const stability::Options &options);

    // Experimental PS4 hardware H.264 decoding (PS4IPTV_HWDEC builds, Settings > Playback): asked for every file opened
    // from now on (mpv hwdec=ps4, H.264 only; mpv decodes in software when it is not taken). Changed while a file
    // plays, mpv switches the decoder in place (the player's A/B test).
    // byUser: chosen in the player. V7 then does not switch to software by itself for the rest of this file
    // (speed_watch.h).
    void setHardwareDecoding(bool on, bool byUser = false);

    // 4K candidate, Validation only: play as NG28FIX1R did (mpv's default frame dropping for 4K too), the
    // "before" of the 4K steps; set before open(), cleared after the step
    void setNg28Fix1rFrameDrop(bool on) { ng28fix1rFrameDrop = on; }

    bool hardwareDecoding() const { return hwdecWanted; }

    // V7's own video processing (player/enhance; what it does is set in enhance::Control): its filter is in mpv's
    // chain only when something is asked for. Applied at once while a file plays, and to every later file.
    void setEnhancement(bool on);

    struct OpenOptions {
        // seconds (VOD resume), passed unchanged (millisecond precision) as mpv's per-file "start" option.
        // mpv 0.34.1 turns it into an absolute seek (loadfile.c: queue_seek(MPSEEK_ABSOLUTE, start,
        // MPSEEK_DEFAULT)); with hr-seek at its default an absolute seek is precise (playloop.c: demuxer seek
        // to the keyframe before the target, frames before it decoded and dropped), so playback starts at
        // the requested timestamp, not at the previous keyframe.
        double start = 0;
        // Movies / episodes: called before decoder initialization when mpv exposes its tracks at preload;
        // returns the audio track id (-1 = mpv's choice) and the subtitle track id (0 = none) to use.
        // Without a chooser (Live TV) subtitles stay off, exactly as pPlay does.
        std::function<std::pair<int, int>(const std::vector<tracks::Track> &)> chooseTracks;
        // NG22, movies / episodes: when chooseTracks turns subtitles off, the text subtitle track (in the file) the
        // viewer would most likely turn on (0 = none). It is selected at preload but hidden (mpv "sub-visibility"),
        // so turning subtitles on later shows it at once: selecting a track while the film plays makes mpv read
        // ~10 s of the film again (demux.c refresh seek), which stalled network playback on the console (NG21).
        std::function<int(const std::vector<tracks::Track> &)> chooseStandby;
        // Movies / episodes: called once the file is loaded and its tracks are chosen (external subtitles start
        // loading then)
        std::function<void()> onLoaded;
        // NG28: more per-file mpv options ("name=value,..."; values without commas), after the start
        std::string extraLoadOptions;
        bool diagnostic = false;   // measure fallback independently of earlier opens in this process
        bool allowDiagnosticDecoderSwitch = false;  // explicit diagnostic A/B trial
    };

    // `format` is shown in the info overlay ("TS", "HLS", "mkv"...). URL is never logged unredacted.
    void open(const std::string &address, const std::string &format, const OpenOptions &options);

    // Media protocols the linked FFmpeg 5.0 build can open (player/protocols.h: file, ftp, http, rtmp, rtp, tcp,
    // udp, and https when the build has TLS). Returns false with the user-facing reason otherwise.
    static bool protocolSupported(const std::string &url, std::string *why = nullptr);

    // HTTP User-Agent for the next open() (mpv's "user-agent" option). "" restores mpv's own default, which
    // Xtream playback has always used; a playlist's #EXTVLCOPT:http-user-agent / custom User-Agent sets it.
    // It also clears the request headers below: a header never reaches another stream.
    void setUserAgent(const std::string &userAgent);

    // Extra request headers for the next open() (a Stremio stream's proxyHeaders, already checked:
    // iptv/stream_facts.h), after setUserAgent(). FFmpeg sends them with every request of the stream (HLS playlists,
    // segments, redirects). Never logged.
    void setRequestHeaders(const std::vector<std::pair<std::string, std::string>> &headers);

    // The highest HLS variant bitrate mpv may take (bits/s) for the next open(); 0 = mpv's default (the highest).
    void setHlsLimit(int64_t bitsPerSecond);

    void open(const std::string &url, const std::string &format);   // Live TV: no start, no subtitles

    // The source resolves the address first (Stalker create_link): the current file stops and the state is
    // Opening (with the open timer running) until open() or failBeforeOpen().
    void prepare(const std::string &format);

    // the address could not be resolved: Error with a user-facing message (retryable: the recovery may try again)
    void failBeforeOpen(const std::string &message, const std::string &detail, bool retryable);

    void stop();

    void setPaused(bool paused);

    void seekRelative(double seconds);

    // keyframe seek to an absolute position (fast with software decoding)
    void seekTo(double seconds);

    // tracks of the current file (empty until it is loaded)
    const std::vector<tracks::Track> &trackList() const { return trackItems; }

    // An HLS film: mpv cannot change to another of its tracks while it plays (playback.cpp: onPreloaded). It has to be
    // opened again where it is; the chooser's tracks are there from the start then. Tracks outside of the film
    // (subtitle files) and "no subtitles" are fine.
    bool switchesByReopening() const { return hls; }

    // runtime switching through mpv's aid / sid properties (no reload); see switchesByReopening()
    // NG24: an audio track chosen while a network film plays is followed by an exact seek to the playing position
    // (playback.cpp: selectAudio)
    void selectAudio(int id);

    // 0 = off. NG22: a text subtitle track turned off stays selected in mpv, hidden, and is shown again at once
    void selectSubtitle(int id);

    // An external subtitle file for the playing file (mpv "sub-add <file> auto <title> <lang>": added, not selected).
    // `file` is a local path the caller prepared (UTF-8 text: player/external_subtitles.h). Returns the new track's
    // id, -1 when nothing plays or mpv refused the file. The track list is read again (selection unchanged).
    int addSubtitleFile(const std::string &file, const std::string &title, const std::string &lang);

    // NG19-FIX1: subtitle files added without the drawing thread waiting for mpv. mpv opens a subtitle file on a
    // thread of its own (sub-add is a "spawn_thread" command in mpv 0.34.1), but a synchronous mpv_command() holds the
    // caller until it is done: on the console 0.1 - 0.3 s at the start of a film, long enough to drop pictures. The
    // commands are queued (mpv_command_async); `done` runs on the drawing thread (update()) once mpv answered for
    // every file, with each file's new track id in the order given (-1: refused). Never called when another file
    // opens or playback stops first.
    struct SubtitleFile {
        std::string path, title, lang;
    };
    void addSubtitleFiles(const std::vector<SubtitleFile> &files, std::function<void(const std::vector<int> &)> done);

    // NG19-FIX1: selectSubtitle() without waiting for mpv (sid set asynchronously, for selections the player makes by
    // itself while a film plays); the track list shows it once mpv answered
    void selectSubtitleAsync(int id);

    // subtitle timing for this playback (mpv "sub-delay", seconds; positive = later). Every open starts at 0.
    void setSubtitleDelay(double seconds);

    double subtitleDelay() const { return subDelay; }

    // NG21: V7's audio processing (player/audio_fx.h) and the sound's timing against the picture (mpv "audio-delay",
    // milliseconds, positive = later). Applied to the playing file at once (its audio chain is rebuilt only when the
    // chain changes) and to every file after it. The chain follows the playing audio track's channels.
    void setAudioOptions(const audiofx::Options &options, int delayMs);
    const audiofx::Plan &audioPlan() const { return audioFx; }
    int audioDelayMs() const { return audioDelay; }
    // NG21 (Validation): level meters around the limiter (af-metadata), from the next file on. Peak / RMS in dBFS
    // since the file started; known = false while mpv has not reported them.
    struct AudioLevels {
        bool known = false, preKnown = false;
        double peakDb = 0, rmsDb = 0;          // what leaves V7's chain
        double prePeakDb = 0, preRmsDb = 0;    // before the limiter (surround: mpv's downmix as it would have been)
    };
    void setAudioMeter(bool on) { audioMeter = on; }
    AudioLevels audioLevels();

    // set when a subtitle could not be drawn (missing precompiled shader): subtitles were turned off
    bool subtitlesDisabledByRenderer() const { return subtitleRenderFailed; }
    // NG19 (Validation): seconds a subtitle text was on screen in this file (sampled from mpv's sub-text at 4 Hz;
    // picture subtitles have no text)
    double subtitleTextSeconds() const { return session.subsVisibleSeconds; }
    // NG25: the file just played, for the subtitle check after it stopped (subtitle_check.h). The address can carry
    // credentials: it is only handed to the check, never logged or stored.
    struct Played {
        std::string address;       // as opened ("" = nothing opened since the app started)
        bool local = false;        // a file on the console / a USB drive
        std::string fileFormat;    // mpv's file-format ("mkv", "mp4", "hls" ...)
        std::string userAgent;     // mpv's (the stream's own, else mpv's default)
        std::vector<std::string> headers;
        std::vector<subcheck::Watch> watched;
    };
    Played played() const;
    // NG19-FIX1 (Validation): while on, the distinct subtitle texts mpv showed in this file (mpv's sub-text, decoded
    // UTF-8, at most 16), to compare with the validation media's own lines; off again at every open. Only the
    // console test turns it on: the player never keeps or logs subtitle text.
    void probeSubtitleText(bool on);
    const std::vector<std::string> &subtitleTextsSeen() const { return subTexts; }
    // NG19-FIX1: mpv log messages received in this file (0 on the console so far: see playback.cpp, onLog)
    unsigned long long mpvLogMessages() const { return session.mpvMessages; }

    // NG20: mpv's "precompiled shader not found" for this file after its colour plan was in place (error blue)
    unsigned long rendererMisses() const { return colour.misses; }
    unsigned long earlierPictureMisses() const { return colour.earlier; }   // NG20-FIX2
    bool colourOnGpu() const { return colour.plan.gpu; }   // NG20-FIX1: the plan maps on the graphics processor

    double position() const { return si.position; }

    // NG28FIX1K2: when position() came from mpv (the drawing thread's clock; -1: not yet), for its pace over a time
    double positionTime() const { return positionAt; }

    // mpv's time-pos right now (not the last 0.25 s sample); -1 when no file is playing
    double queryPosition();

    double duration() const { return si.duration; }

    // call every frame: drains mpv events, polls stats (1 Hz), watchdog
    void update(double now);

    // Handles mpv's events once more after stop(), when nothing calls update() any more: a film that was just opening
    // gets its answer (onPreloaded) and ends before the player is taken down. Without it mpv does not get stuck
    // either, it only ends the film later (checked with mpv 0.34.1: tests/v7-ng3/test_tracks.cpp, "close").
    void answerHooks();

    // called by the video texture owner when frames are rendered
    void setFramesRendered(unsigned long frames);

    // NG20: may a picture drawn now be shown? No while this file's colours are not known yet (a short wait at the
    // start: the event follows the first picture) or while a colour plan's filters are on their way (the pictures
    // before them may be mpv's error blue). The video texture keeps the previous picture meanwhile (player/colour_plan.h)
    bool pictureReady() const { return !colour.waiting && colour.pendingSince < 0; }

    // the video texture's render timing (reset with its frame counter): summarised per session in the log
    void setRenderTiming(const RenderTiming &timing);

    PlaybackState state() const { return st; }

    PlaybackError error() const { return err; }

    const std::string &errorMessage() const { return errMsg; }

    const std::string &errorDetail() const { return errDetail; }

    const StreamInfo &info() const { return si; }

    // the first video frame was shown (audio-only streams: audio has been playing for half a second)
    bool started() const { return firstFrameAt >= 0; }

    bool hasAudio() const { return !si.audioOutput.empty(); }

    double openSeconds(double now) const { return openedAt < 0 ? 0 : now - openedAt; }

    // true when the run failed before any frame was shown (format fallback is possible)
    bool failedBeforeFirstFrame() const { return st == PlaybackState::Error && firstFrameAt < 0; }

    // seconds since playback last advanced (time-pos moved or a new video frame was rendered)
    double sinceProgress(double now) const { return lastProgress < 0 ? 0 : now - lastProgress; }

    bool pausedForCache() const { return cachePaused; }

    // how the recovery logic should treat the current error
    stability::FailKind failKind() const;

    // user-facing text for a state
    static const char *stateText(PlaybackState s);

private:

    bool hwdecWanted = false;
    bool hwdecRequested = false;
    bool diagnosticOpen = false;
    bool allowDiagnosticDecoderSwitch = false;
    SpeedWatch speedWatch;       // does the hardware decoder keep up?
    bool hwdecByUser = false;    // chosen for this file: not changed automatically
    size_t openUrl = 0;          // a hash of the open address
    std::set<size_t> tooSlowUrls;   // files (this run) software decodes because hardware could not keep up

    void watchHardwareSpeed();

    // NG28FIX1K2: media time against real time (StreamInfo::realtime), the sound output's feed (platform/audio_watch.h)
    static constexpr double REALTIME_WINDOW = 5.0;
    struct Realtime {
        double since = -1, from = 0;    // the window's start (now) and position; -1: no window
        double seen = -1;               // the last reply measured (none while paused: a gap starts a new window)
        double settled = -1;            // after a gap no window starts before this (mpv starts the sound again)
        double wall = 0, advance = 0;   // all windows of the file
        audiowatch::Feed feed;          // the sound output's counters at the window's start
        long threadStarts = 0;          // sound threads already told in this file
    } rt;
    void watchRealtime();
    void rememberSoftware();
    bool applyHardwareMode(bool on);

    // the local file of this session ("" for streams): its path and names are masked in mpv's log lines
    std::string localFile;

    void onLog(const mpv_event_log_message *msg);

    void onProperty(const mpv_event_property *prop);

    void onEndFile(const mpv_event_end_file *ef);

    void fail(PlaybackError e, const std::string &message, const std::string &detail);

    // a failed network request that may not matter (request_failure.h)
    requestfailure::Watch requests;

    void requestFailed(PlaybackError e, const std::string &message, const std::string &detail);

    void failWithRequest();

    void resetForOpen(const std::string &format);

    // the statistics: asked for every 0.25 s, used when the answers are here. Never waits for mpv (stat_poll.h)
    void applyStats();

    // one log line per playback session: render time on the main thread, with / without subtitles on screen, and
    // what the log filter held back (called when the next file opens and on stop)
    void endSessionDiagnostics();

    Mpv *mpv = nullptr;
    PlaybackState st = PlaybackState::Idle;
    PlaybackError err = PlaybackError::None;
    std::string errMsg;
    std::string errDetail;
    StreamInfo si;
    int64_t entryId = -1;
    bool stopRequested = false;
    double now = 0;
    double openedAt = -1;
    double firstFrameAt = -1;
    double lastStats = 0;
    StatPoll stats;
    double lastProgress = -1;
    double lastPos = -1;
    double positionAt = -1;   // NG28FIX1K2 (positionTime)
    unsigned long lastFrames = 0;
    unsigned long frameBase = 0;   // frames drawn before this file was loaded (the previous file's)
    bool cachePaused = false;
    std::string lastShader;
    std::string firstNetworkError;
    std::vector<tracks::Track> trackItems;
    std::function<std::pair<int, int>(const std::vector<tracks::Track> &)> chooser;
    std::function<void()> loadedCallback;
    double subDelay = 0;
    // NG21: audio processing
    audiofx::Options audioOpts;
    audiofx::Plan audioFx;          // the chain of the playing file
    std::string appliedAf;          // mpv's "af" as V7 last set it ("" = none, as mpv starts)
    int audioDelay = 0;             // ms
    bool audioMeter = false;
    bool audioFromDecoder = false;  // NG21: the chain was corrected once from the decoder's channels (this file)
    // the chain for the audio track `id` (0 = the one mpv will choose) is set when it differs from the applied one
    void applyAudioChain(int trackId, const char *why, int decodedChannels = 0);
    bool subtitleRenderFailed = false;
    // NG22: the subtitle track mpv has selected but hidden (sub-visibility no; 0 = none). The track list never
    // calls it selected: to the player and the viewer, subtitles are off
    int subStandby = 0;
    std::function<int(const std::vector<tracks::Track> &)> standbyChooser;
    std::string defaultUserAgent;   // mpv's value at init (restored after a playlist's own User-Agent)
    bool userAgentChanged = false;
    bool headersSet = false;
    int64_t hlsLimit = 0;

    // diagnostics (GitHub issue #1): what reaches the log, and the session's render time
    mpvlog::Filter logFilter;
    struct RenderSplit {
        RenderTiming withSubs;       // render calls while a subtitle line was on screen
        RenderTiming withoutSubs;
        RenderTiming last;           // the video texture's counters at the previous call
        double subsVisibleSeconds = 0;
        bool subsVisible = false;    // sampled with the stats (4 Hz) from mpv's sub-text
        bool rtlSeen = false;        // a right-to-left subtitle line was shown (never the text itself)
        int subtitleId = 0;          // the last subtitle track selected in this session
        std::string subtitleCodec;
        std::string subtitleLang;
        bool subtitleExternal = false;
        unsigned long long mpvMessages = 0;   // NG19-FIX1: mpv log messages that arrived (diagnostics)
        unsigned long shaderSourceLines = 0, shaderSourceTold = 0;   // NG20-FIX1: mpv's dumped shader source lines
#ifdef PS4IPTV_HWDEC_VALIDATED
        double nextTelemetry = 0, lastAudioPts = -1;
#endif
        std::string decoders;        // every decoder used, with its start: "PS4 hardware, software from 782.6 s"
        bool active = false;         // a file was opened since the last summary
    } session;

    // mpv's hwdec-current ("" = no video decoder). mpv sends no event when a stream moves from the hardware to the
    // software decoder without a format change, so pollStats() reads it as well.
    void setDecoder(const std::string &current);

    // NG19-FIX1: `async` while a film plays (the deinterlacer added on its own): the vf change is queued, the drawing
    // thread does not wait for mpv's core thread (it waited 0.2 - 0.25 s on the console, and pictures were dropped)
    void applyEnhancement(bool async = false);
    void applyFrameDrop();

    // NG19-FIX1: answers to queued requests (MPV_EVENT_COMMAND_REPLY / MPV_EVENT_SET_PROPERTY_REPLY)
    void onCommandReply(const mpv_event *ev);
    void onSetPropertyReply(const mpv_event *ev);
    void onTracksReply(const mpv_event *ev);
    static constexpr uint64_t REPLY_TRACKS = 1ULL << 62;   // | the batch: a track list asked for (stat_poll's are small)
    struct SubtitleBatch {
        uint64_t serial = 0;
        int before = 0;               // the highest subtitle track id when the files were queued
        std::vector<int> state;       // per file: 0 waiting, 1 added, -1 refused
        std::vector<std::string> paths;   // as given to mpv: its track list names each file's tracks by it
        size_t pending = 0;
        std::function<void(const std::vector<int> &)> done;
    };
    std::vector<SubtitleBatch> subtitleBatches;
    uint64_t subtitleBatchSerial = 0;
    static constexpr uint64_t REPLY_VF = 1, REPLY_SID = 2, REPLY_FRAMEDROP = 3;   // MPV_EVENT_SET_PROPERTY_REPLY userdata
    bool subTextProbe = false;
    std::vector<std::string> subTexts;
    // NG19-FIX1: per field on HD too (full motion of 1080i50 / 1080i60), stepped down to per frame once when mpv drops
    // pictures in steady playback (the console's processor cost is measured by Validation, play-1080i)
    double deinterlaceSince = -1, deinterlaceWindow = -1;
    long long deinterlaceDrops = 0;   // mpv's drop count at the start of the current window

    bool enhanceWanted = false, enhanceApplied = false, enhanceMissing = false;
    // 4K candidate: mpv's framedrop is "decoder+vo" (applyFrameDrop), not its default "vo"
    bool decoderFrameDrop = false;
    bool ng28fix1rFrameDrop = false;   // setNg28Fix1rFrameDrop
    // NG19: the console's mpv draws only the picture formats it has a precompiled shader for. When a file's format has
    // none (before its first picture), it is opened once more with the picture converted to 8-bit 4:2:0 on the
    // processor (FFmpeg's format filter ahead of the chain), the format that shader draws.
    bool convertVideo = false, convertNextOpen = false;
    // NG20: the colour plan of this file's picture (player/colour_plan.h)
    struct ColourState {
        colourplan::Params in;        // mpv's video-params as planned from
        colourplan::Plan plan;        // what the filter chain carries
        bool waiting = false;         // the file is loaded, its picture's description has not come yet
        double waitingSince = -1;
        double pendingSince = -1;     // a plan's filters were set; the renderer's input is not drawable yet
        bool escalated = false;       // a planned picture still had no shader: everything described as BT.709 SDR
        unsigned long misses = 0;     // missing shaders reported outside a plan's wait
        // NG20-FIX2: a miss after the plan whose shader source (the lines mpv dumps next) is read before it is judged:
        // a shader that converts primaries (cms_matrix) belongs to a picture from before the plan, never to its BT.709
        // output (the console's capture-colour-p3: the first, unconverted picture drawn after the output's description)
        double judgingSince = -1;
        mpvmsg::MissSource judged;    // its source
        std::string judgedShader;     // its "type: ..., sha: ..."
        unsigned long earlier = 0;    // misses of pictures from before the plan, not counted in `misses`
        bool gpuRefused = false;      // NG20-FIX1: the graphics processor's conversion was too slow / failed
        // NG28FIX1K2: ... too slow while video processing shared the graphics processor; tried again once after the
        // processing was removed (the owner's NG28FIX1K run stayed without it for the rest of the film)
        bool refusedWithProcessing = false, retried = false;
        double gpuLook = -1;          // when its state was read last
        long gpuSessions = 0;         // v7colour's sessions before this plan
        // NG22: the file is loaded and kept paused until its pictures can be shown (pictureReady), at most
        // COLOUR_HOLD_MAX. NG21 started the clock at once: while a plan's filters were set up after the first picture
        // (mpv rebuilds its chain), the pictures were held back as the sound played (play-colour-p3: 300 ms frozen).
        // Paused, mpv draws the picture again through the new chain (video.c mp_force_video_refresh) before it starts
        double holdSince = -1;
    } colour;
    static constexpr double COLOUR_WAIT_MAX = 1.5, COLOUR_PENDING_MAX = 3.0, COLOUR_GPU_LOOK = 0.25,
                            COLOUR_JUDGE_MAX = 0.5,   // NG20-FIX2: a miss's source not complete: judged without it
                            COLOUR_HOLD_MAX = 1.0;    // NG22
    void rendererMiss();                      // a missing shader that is the file's own (planned) picture's
    void judgeMiss();                         // NG20-FIX2: the miss being judged, once its source has been read
    void colourParams(const mpv_node *n);     // video-params
    void colourReplan(const char *why);
    void colourOutput(const mpv_node *n);     // video-out-params
    std::string appliedChain;   // mpv's vf as last set ("" = none)
    bool rendererReopenPending = false;   // until the reopened file starts: the old file's lines are not about it
    std::string reopenAddress, reopenFormat;
    OpenOptions reopenOptions;
    // NG25: what the subtitle check after a stop needs (subtitle_check.h): the file's format, the identity mpv read
    // it with, and per embedded text track how long it was on and how long a line of it was on screen
    std::string fileFormat;
    std::string customUserAgent;
    std::vector<std::string> customHeaders;   // "Name: value" (secrets: never logged)
    std::vector<subcheck::Watch> watched;
    void watchSubtitles(bool visible);
    double enhanceGoneSince = -1;   // playing calmly without the wanted filter since then
    double calmSince = 0;        // playing without a seek, pause, stall or filter change since then
    long long countedDrops = 0;

    void readTracks(bool logTracks = true);
    void parseTracks(const mpv_node &node);   // NG19-FIX1: readTracks() without the read (an asynchronous reply)
    void logTrackList();

    void markSelected(tracks::Kind kind, int id);

    void noteSubtitle();      // the diagnostics' fields about the selected subtitle track
    void subtitleCommand(int id, bool async);   // NG22: selectSubtitle / selectSubtitleAsync
    void setSubtitleCodepage(int id);           // NG22: for the track's text that is not UTF-8 (sd_ass-v7.patch)

    void handleEvents();      // all of mpv's events that are waiting

    void onPreloaded(uint64_t id);

    void seekToStart();

    // HLS (onPreloaded)
    bool hooked = false;          // mpv calls onPreloaded() for every file
    bool hls = false;             // this file is one
    bool tracksChosen = false;    // onPreloaded() chose this file's tracks
    double startAt = -1;          // the position this file was opened with, -1 = its start
    double startSeek = -1;        // opened at 0: where it has to go, -1 = it is there. The position shown and saved.
    bool startSeekRuns = false;   // mpv has begun with it
};

#endif // PS4IPTV_PLAYER_PLAYBACK_H
