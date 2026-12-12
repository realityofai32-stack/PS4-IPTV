// NG20: mpv / FFmpeg log lines as the player classifies them (src/player/mpv_messages.h). The lines are the ones the
// console's mpv 0.34.1 + FFmpeg 5.0 printed on the PC for each case (tests/v7-ng20/capture_messages.py), level and
// prefix included; the console itself never delivered one before NG20's libmpv.

#include "check.h"
#include "../../src/player/mpv_messages.h"

using mpvmsg::Kind;

namespace {
    struct Line {
        bool error;
        const char *prefix, *text;
        Kind kind;
        int status;
    };

    const Line CAPTURED[] = {
            // HTTP: a warning from FFmpeg's http, then mpv's own "Failed to open" (nothing to act on in that one)
            {false, "ffmpeg", "http: HTTP error 403 Forbidden", Kind::Http, 403},
            {false, "ffmpeg", "http: HTTP error 404 Not Found", Kind::Http, 404},
            {false, "ffmpeg", "http: HTTP error 500 Internal Server Error", Kind::Http, 500},
            {false, "ffmpeg", "http: HTTP error 503 Service Unavailable", Kind::Http, 503},
            {true, "stream", "Failed to open http://127.0.0.1:33533/status/403.", Kind::None, 0},
            // no such host / nobody listening: FFmpeg tries again by itself, said in warnings
            {true, "ffmpeg", "tcp: Failed to resolve hostname v7-ng20-no-such-host.invalid: Name or service not known",
             Kind::Network, 0},
            {true, "ffmpeg", "tcp: Connection to tcp://127.0.0.1:1 failed: Connection refused", Kind::Network, 0},
            {false, "ffmpeg", "http: Will reconnect at 0 in 1 second(s).", Kind::None, 0},
            // FFmpeg 5.0 network.c: only the last address is an error
            {false, "ffmpeg", "tcp: Connection to tcp://192.0.2.1:80 failed (Connection refused), trying next address",
             Kind::None, 0},
            // a live stream that drops: not the end yet (FFmpeg reconnects)
            {true, "ffmpeg", "http: Stream ends prematurely at 999120, should be 18446744073709551615", Kind::None, 0},
            {false, "ffmpeg", "http: Will reconnect at 999120 in 0 second(s), error=Input/output error.", Kind::None, 0},
            {true, "ffmpeg/audio", "aac: Input buffer exhausted before END element found", Kind::None, 0},
            {true, "ffmpeg/video", "h264: co located POCs unavailable", Kind::None, 0},
            // a subtitle file that cannot be read: the film plays on (only the subtitle is refused)
            {true, "cplayer", "Can not open external file build/v7-ng20-work/messages/media/bad.srt.", Kind::None, 0},
            // the renderer (PacBrew's ra_gl.c, verbose)
            {false, "libmpv_render",
             "compile_attach_shader: type: fragment, sha: 3656E3A040C0B5241A6B93FF03F59A793B0EF6F20D6F590F7C84D569BCB025EA",
             Kind::ShaderAttach, 0},
            {false, "libmpv_render", "compile_attach_shader: precompiled shader found, using it", Kind::None, 0},
            {false, "libmpv_render", "compile_attach_shader: precompiled shader not found", Kind::ShaderMissing, 0},
            // mpv 0.34.1 / FFmpeg 5.0 sources
            {true, "ao", "Could not open/initialize audio device -> no sound.", Kind::AudioDevice, 0},
            {true, "vd", "Could not open codec.", Kind::CodecOpen, 0},
            {true, "ffmpeg/video", "av1: Your platform doesn't suppport hardware accelerated AV1 decoding.",
             Kind::Av1Hardware, 0},
            {true, "cplayer", "Failed to recognize file format.", Kind::UnknownFormat, 0},
            {true, "ffmpeg", "Protocol not found", Kind::ProtocolMissing, 0},
            {true, "ffmpeg", "tls: mbedtls_ssl_handshake returned -0x2700", Kind::TlsCertificate, 0},
            {true, "ffmpeg", "tls: mbedtls_x509_crt_parse_file for CA cert returned -15616", Kind::TlsCaBundle, 0},
            {true, "ffmpeg", "tls: mbedtls_ssl_handshake returned -0x7780", Kind::TlsHandshake, 0},
    };
}

TEST(mpv_messages_captured_lines) {
    for (const Line &l: CAPTURED) {
        const mpvmsg::Message m = mpvmsg::classify(l.error, l.prefix, l.text);
        if (m.kind != l.kind || m.status != l.status) {
            fprintf(stderr, "  line: %s\n", l.text);
        }
        CHECK(m.kind == l.kind);
        CHECK_EQ(m.status, l.status);
    }
}

TEST(mpv_messages_levels_and_prefixes) {
    // the error-only kinds are not taken from warnings or verbose lines
    CHECK(mpvmsg::classify(false, "ffmpeg", "tcp: Failed to resolve hostname a.invalid").kind == Kind::None);
    CHECK(mpvmsg::classify(false, "vd", "Could not open codec.").kind == Kind::None);
    // network lines only from FFmpeg itself, the AV1 line only from its video decoder, codecs only from mpv's vd
    CHECK(mpvmsg::classify(true, "cplayer", "Connection to the server lost").kind == Kind::None);
    CHECK(mpvmsg::classify(true, "ffmpeg/audio", "Your platform doesn't suppport hardware accelerated AV1").kind
          == Kind::None);
    CHECK(mpvmsg::classify(true, "ad", "Could not open codec.").kind == Kind::None);
    // an HTTP status is read from any FFmpeg http line, at any level; not from other prefixes
    CHECK(mpvmsg::classify(true, "ffmpeg", "http: HTTP error 401 Unauthorized").status == 401);
    CHECK(mpvmsg::classify(false, "cplayer", "HTTP error 403 Forbidden").kind == Kind::None);
    // "Protocol not found" for https: the scheme is reported
    CHECK(mpvmsg::classify(true, "ffmpeg", "https: Protocol not found").https);
    CHECK(!mpvmsg::classify(true, "ffmpeg", "rtsp: Protocol not found").https);
}
