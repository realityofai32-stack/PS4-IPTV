#include <cstdio>
#include <cstring>

#include "system_info.h"
#include "fs.h"
#include "log.h"

#ifdef __PS4__
#include <orbis/libkernel.h>
extern "C" int sceSystemServiceGetStatus(void *status);   // the SDK header declares it without arguments

#include "system_module.h"
#endif

namespace sysinfo {

    std::string formatFirmware(uint32_t version) {
        unsigned major = (version >> 24) & 0xff;
        unsigned minor = (version >> 16) & 0xff;
        if (version == 0 || major == 0 || major > 0x99 || minor > 0x99) {
            return "";
        }
        char buf[16];
        snprintf(buf, sizeof(buf), "%x.%02x", major, minor);
        return buf;
    }

#ifdef __PS4__

    std::string firmwareVersion() {
        // a buffer larger than OpenOrbis' 0x28-byte structure: a firmware writing more never writes past it
        alignas(8) unsigned char buf[256];
        memset(buf, 0, sizeof(buf));
        auto *v = reinterpret_cast<OrbisKernelSwVersion *>(buf);
        v->Size = sizeof(OrbisKernelSwVersion);
        if (sceKernelGetSystemSwVersion(v) != 0) {
            return "unknown";
        }
        std::string s = formatFirmware(v->Version);
        return s.empty() ? "unknown" : s;
    }

    bool proConsole() {
        // looked up at run time: the software-only app did not import it before (system_module.h)
        using IsNeo = int32_t (*)();
        static const auto isNeo = sysmodule::find<IsNeo>(sysmodule::handle("libkernel"), "sceKernelIsAuthenticNeo");
        return isNeo != nullptr && isNeo() != 0;
    }

    FreeMemory freeMemory() {
        // Both give their results through pointers, although OpenOrbis declares them as values. The direct one ran like
        // this on a console (HWDEC-1-FIX1); garlic-llm, which runs on consoles, calls the other one like this.
        using Direct = int32_t (*)(off_t start, off_t end, size_t align, off_t *at, size_t *size);
        using Flexible = int32_t (*)(size_t *size);
        static const int kernel = sysmodule::handle("libkernel");
        static const auto direct = sysmodule::find<Direct>(kernel, "sceKernelAvailableDirectMemorySize");
        static const auto flexible = sysmodule::find<Flexible>(kernel, "sceKernelAvailableFlexibleMemorySize");
        FreeMemory m;
        off_t at = 0;
        size_t size = 0;
        if (direct != nullptr && direct(0, (off_t) sceKernelGetDirectMemorySize(), 0x4000, &at, &size) == 0) {
            m.directMb = (long long) (size >> 20);
        }
        size = 0;
        if (flexible != nullptr && flexible(&size) == 0) {
            m.flexibleMb = (long long) (size >> 20);
        }
        return m;
    }

    std::string fileSystemView() {
        auto yn = [](bool b) { return b ? "yes" : "no"; };
        const char *word = sceKernelGetFsSandboxRandomWord();
        bool wordDir = word != nullptr && word[0] != '\0' && strlen(word) < 64 && fs::isDir(std::string("/") + word);
        char buf[200];
        snprintf(buf, sizeof(buf), "/data %s, /mnt %s, /mnt/sandbox %s, /system/common/lib %s, sandbox word dir %s",
                 yn(fs::isDir("/data")), yn(fs::isDir("/mnt")), yn(fs::isDir("/mnt/sandbox")),
                 yn(fs::isDir("/system/common/lib")), yn(wordDir));
        return buf;
    }

    void notify(const std::string &text) {
        static OrbisNotificationRequest req;   // 3 KiB: not on the stack
        memset(&req, 0, sizeof(req));
        req.type = NotificationRequest;
        req.targetId = -1;
        req.useIconImageUri = 1;
        strncpy(req.iconUri, "cxml://psnotification/tex_icon_system", sizeof(req.iconUri) - 1);
        strncpy(req.message, text.c_str(), sizeof(req.message) - 1);
        int rc = sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
        LOG_I("platform", "system notification sent: 0x%08x", (unsigned) rc);
    }

#else

    FreeMemory freeMemory() { return FreeMemory(); }

    std::string firmwareVersion() {
        return "host";
    }

    bool proConsole() {
        return false;
    }

    std::string fileSystemView() {
        return "host";
    }

    void notify(const std::string &text) {
        LOG_I("platform", "system notification (host): %s", text.c_str());
    }

#endif

    SystemUi systemUi() {
        SystemUi ui;
#ifdef __PS4__
        // SceSystemServiceStatus: int32 eventNum; bool isSystemUiOverlaid, isInBackgroundExecution,
        // isCpuMode7CpuNormal, isGameLiveStreamingOnAir, isOutOfVrPlayArea; uint8 reserved[125]. A larger zeroed
        // buffer keeps a different reserved size harmless.
        alignas(8) unsigned char status[256] = {};
        ui.rc = sceSystemServiceGetStatus(status);
        if (ui.rc == 0) {
            int32_t events = 0;
            memcpy(&events, status, sizeof(events));
            ui.known = true;
            ui.events = events;
            ui.overlaid = status[4] != 0;
            ui.background = status[5] != 0;
        }
#endif
        return ui;
    }
}
