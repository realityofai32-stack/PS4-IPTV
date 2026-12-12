// NG20: what an mpv / FFmpeg log line tells the player. NG8 to NG19-FIX1 never received one on the console: PacBrew's
// libmpv sent mpv's messages to the kernel's debug output instead of the client (common/msg.c in its mpv.patch).
// NG20's libmpv has mpv's own msg.c again (scripts/mpv-ps4/build-libmpv-v7.sh), so these lines now arrive there too.
//
// Only the classification lives here (no mpv, no player state): Playback::onLog decides what a kind means in its state.
// The texts and levels are those of mpv 0.34.1 / FFmpeg 5.0, checked against their sources and against what the
// console's mpv build printed on the PC for every case (tests/v7-ng20/capture_messages.py; host test
// test_mpv_messages.cpp replays those lines).
#ifndef PS4IPTV_PLAYER_MPV_MESSAGES_H
#define PS4IPTV_PLAYER_MPV_MESSAGES_H

#include <cstdlib>
#include <string>

#include "protocols.h"

namespace mpvmsg {

    enum class Kind {
        None,
        ShaderAttach,      // ra_gl.c (PacBrew): "compile_attach_shader: type: <type>, sha: <hash>" (verbose)
        ShaderMissing,     // ra_gl.c (PacBrew): "... precompiled shader not found" (verbose): mpv will draw its error blue
        Http,              // FFmpeg http: "HTTP error <status> <reason>" (warning): status
        TlsCertificate,    // FFmpeg tls (mbedTLS): the server certificate was not trusted (error)
        TlsCaBundle,       // ... the CA bundle could not be read (error)
        TlsHandshake,      // ... the secure connection failed during the handshake (error)
        Network,           // FFmpeg tcp: "Failed to resolve hostname ..." / "Connection to ... failed: ..." (error)
        ProtocolMissing,   // FFmpeg: "Protocol not found" (error); https: the address is https / tls
        AudioDevice,       // mpv: "Could not open/initialize audio device -> no sound." (error): mpv plays on, mute
        CodecOpen,         // mpv vd: "Could not open codec." (error)
        Av1Hardware,       // FFmpeg's AV1 decoder: "... hardware accelerated AV1 decoding." (error)
        UnknownFormat      // mpv: "Failed to recognize file format." (error)
    };

    struct Message {
        Kind kind = Kind::None;
        int status = 0;       // Http: the status code
        bool https = false;   // ProtocolMissing
    };

    inline bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

    // NG20-FIX1: a numbered line of the shader source mpv dumps after a failed shader (mpv 0.34.1 mp_log_source():
    // "[%3d] %.*s"): "[  1] #version 100", "[123] }"
    inline bool shaderSourceLine(const std::string &text) {
        if (text.size() < 5 || text[0] != '[') {
            return false;
        }
        size_t i = 1;
        while (i < text.size() && text[i] == ' ') i++;
        const size_t digits = i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') i++;
        return i > digits && i < text.size() && text[i] == ']';
    }

    // NG20-FIX2: the source mpv dumps after a missing shader, read before the miss is judged (Playback::judgeMiss).
    // On the console the lines after "... precompiled shader not found" are the renderer's (prefix libmpv_render):
    // "fragment shader source:", "[  1] #version 100" ... "[ 60] }", "shader link log (status=0): ". Other threads'
    // lines can come in between; they are not part of it.
    struct MissSource {
        bool reading = false;
        bool primaries = false;   // the shader converts primaries (mpv's cms_matrix): a picture not described BT.709
        void start() {
            reading = true;
            primaries = false;
        }
        // a line while reading: true when the source is complete (the renderer's next line that is not part of it)
        bool feed(const std::string &prefix, const std::string &text) {
            if (!reading || prefix != "libmpv_render") {
                return false;
            }
            if (shaderSourceLine(text)) {
                primaries |= has(text, "cms_matrix");
                return false;
            }
            if (has(text, "shader source:")) {
                return false;
            }
            reading = false;
            return true;
        }
    };

    // `error`: mpv's level is error or fatal
    inline Message classify(bool error, const std::string &prefix, const std::string &text) {
        Message m;
        if (has(text, "compile_attach_shader: type:")) {
            m.kind = Kind::ShaderAttach;
        } else if (has(text, "precompiled shader not found")) {
            m.kind = Kind::ShaderMissing;
        } else if (prefix == "ffmpeg" && has(text, "HTTP error")) {
            m.kind = Kind::Http;
            m.status = std::atoi(text.c_str() + text.find("HTTP error") + 10);
        }
        if (m.kind != Kind::None || !error) {
            return m;
        }
        const bool ffmpeg = prefix.rfind("ffmpeg", 0) == 0;
        const protocols::TlsFailure tls = ffmpeg ? protocols::classifyTls(text) : protocols::TlsFailure::None;
        if (tls == protocols::TlsFailure::Certificate) {
            m.kind = Kind::TlsCertificate;
        } else if (tls == protocols::TlsFailure::CaBundle) {
            m.kind = Kind::TlsCaBundle;
        } else if (tls == protocols::TlsFailure::Handshake) {
            m.kind = Kind::TlsHandshake;
        } else if (prefix == "ffmpeg" && (has(text, "Failed to resolve hostname") || has(text, "Connection to"))) {
            // "Connection to <url> failed (...), trying next address" is a warning: only the last address is an error
            m.kind = Kind::Network;
        } else if (has(text, "Protocol not found")) {
            m.kind = Kind::ProtocolMissing;
            m.https = has(text, "https") || has(text, "tls");
        } else if (has(text, "Could not open/initialize audio device")) {
            m.kind = Kind::AudioDevice;
        } else if (prefix.rfind("vd", 0) == 0 && has(text, "Could not open codec")) {
            m.kind = Kind::CodecOpen;
        } else if (prefix == "ffmpeg/video" && has(text, "hardware accelerated AV1")) {
            m.kind = Kind::Av1Hardware;
        } else if (has(text, "Failed to recognize file format")) {
            m.kind = Kind::UnknownFormat;
        }
        return m;
    }
}

#endif // PS4IPTV_PLAYER_MPV_MESSAGES_H
