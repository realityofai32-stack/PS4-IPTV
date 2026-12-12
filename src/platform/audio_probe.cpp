// Isolated raw AudioOut experiment. The watchdog belongs to the lab process.
#include "audio_probe.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef __PS4__
#include <orbis/AudioOut.h>
#include <orbis/Sysmodule.h>

#include "system_module.h"
#endif

namespace audioprobe {

    bool validFormat(unsigned id) {
        return id == 1 || id == 2 || (id >= 4 && id <= 7);
    }

#ifdef __PS4__
    namespace {
        template<typename... Args>
        std::string message(const char *format, Args... args) {
            char text[256];
            snprintf(text, sizeof(text), format, args...);
            return text;
        }
    }

    Result run(unsigned id, const std::function<bool(const std::string &)> &trace) {
        if (!validFormat(id)) return {false, "unknown AudioOut format"};
        if (!trace("BEFORE sceSysmoduleLoadModuleInternal(AUDIOOUT)")) return {false, "could not write trace"};
        const int moduleResult = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_AUDIOOUT);
        trace(message("AFTER sceSysmoduleLoadModuleInternal(AUDIOOUT) rc=0x%08x", (unsigned) moduleResult));

        const int module = sysmodule::handle("libSceAudioOut");
        if (module < 0) return {false, "AudioOut module unavailable"};
        if (!trace("BEFORE resolving AudioOut symbols")) return {false, "could not write trace"};
        const auto init = sysmodule::find<decltype(&sceAudioOutInit)>(module, "sceAudioOutInit");
        const auto openPort = sysmodule::find<decltype(&sceAudioOutOpen)>(module, "sceAudioOutOpen");
        const auto output = sysmodule::find<decltype(&sceAudioOutOutput)>(module, "sceAudioOutOutput");
        const auto state = sysmodule::find<decltype(&sceAudioOutGetPortState)>(module, "sceAudioOutGetPortState");
        const auto closePort = sysmodule::find<decltype(&sceAudioOutClose)>(module, "sceAudioOutClose");
        const bool ready = init && openPort && output && state && closePort;
        trace(message("AFTER resolving AudioOut symbols, complete=%d", ready));
        if (!ready) return {false, "required AudioOut symbols unavailable"};

        if (!trace("BEFORE sceAudioOutInit")) return {false, "could not write trace"};
        const int initialized = init();
        trace(message("AFTER sceAudioOutInit rc=0x%08x", (unsigned) initialized));
        if (initialized != 0) return {false, "AudioOut init failed"};
        constexpr int SYSTEM_USER = 0xff, SAMPLES = 256, RATE = 48000, BUFFERS = 40;
        const std::vector<uint8_t> silence(SAMPLES * 8 * 4, 0);
        if (!trace(message("BEFORE sceAudioOutOpen format=%u", id))) return {false, "could not write trace"};
        const int port = openPort(SYSTEM_USER, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, SAMPLES, RATE, id);
        trace(message("AFTER sceAudioOutOpen port=0x%08x", (unsigned) port));
        if (port <= 0) return {false, "format was refused"};

        int played = 0;
        for (; played < BUFFERS; ++played) {
            if (!trace(message("BEFORE sceAudioOutOutput buffer=%d/%d", played + 1, BUFFERS))) break;
            const int sent = output(port, silence.data());
            trace(message("AFTER sceAudioOutOutput rc=0x%08x", (unsigned) sent));
            if (sent < 0) break;
        }
        alignas(8) std::array<uint8_t, 256> info{};
        OrbisAudioOutPostState reported{};
        bool queried = false;
        if (trace("BEFORE sceAudioOutGetPortState")) {
            const int rc = state(port, info.data());
            trace(message("AFTER sceAudioOutGetPortState rc=0x%08x", (unsigned) rc));
            queried = rc == 0;
            if (queried) memcpy(&reported, info.data(), sizeof(reported));
        }
        int drained = -1;
        if (played == BUFFERS && trace("BEFORE sceAudioOutOutput(nullptr)")) {
            drained = output(port, nullptr);
            trace(message("AFTER sceAudioOutOutput(nullptr) rc=0x%08x", (unsigned) drained));
        }
        if (!trace("BEFORE sceAudioOutClose")) return {false, "trace unavailable, port left to process exit"};
        const int closed = closePort(port);
        trace(message("AFTER sceAudioOutClose rc=0x%08x", (unsigned) closed));
        return {played == BUFFERS && drained >= 0 && closed == 0,
                message("format %u: %d/%d buffers accepted, drain 0x%08x, close 0x%08x, "
                        "port state reported %d output channels%s",
                        id, played, BUFFERS, (unsigned) drained, (unsigned) closed,
                        queried ? (int) reported.channel : 0, queried ? "" : " (state unavailable)")};
    }
#else
    Result run(unsigned, const std::function<bool(const std::string &)> &) {
        return {false, "native AudioOut unavailable"};
    }
#endif
}
