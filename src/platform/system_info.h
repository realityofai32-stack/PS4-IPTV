// Console facts for the log and Settings > Diagnostics (no user data), and the system notification used when the app
// cannot open its own window. Host builds return fixed placeholder values.

#ifndef PS4IPTV_PLATFORM_SYSTEM_INFO_H
#define PS4IPTV_PLATFORM_SYSTEM_INFO_H

#include <cstdint>
#include <string>

namespace sysinfo {

    // "13.52" from the kernel's version word 0x13520001 (BCD-like: major byte, minor byte); "" when unknown
    std::string formatFirmware(uint32_t version);

    // the system software version ("13.52"), "unknown" when the kernel does not tell
    std::string firmwareVersion();

    // a PS4 Pro (also when it runs the app in base mode); false on a PC
    bool proConsole();

    struct FreeMemory {
        long long directMb = -1;     // the largest free piece of direct memory (decoders, graphics); -1 = not known
        long long flexibleMb = -1;   // free flexible memory; -1 = not known
    };

    // Diagnostics only. Not known where the system does not have the functions (they are looked up at run time) and on
    // a PC.
    FreeMemory freeMemory();

    // which file system view the process has (booleans only, for the Local Media / startup diagnostics):
    // "/data yes, /mnt yes, /mnt/sandbox no, /system/common/lib no, sandbox word dir yes"
    std::string fileSystemView();

    // NG17-FIX3: whether the system's own interface has the user (sceSystemServiceGetStatus): the PS button's home
    // screen or quick menu is open over V7, or V7 runs in the background. A close from the system menu can only
    // happen in that state, so the lifecycle trace labels it (platform/termination.h SystemUi). known = false on the
    // PC or when the call fails.
    struct SystemUi {
        bool known = false;
        bool overlaid = false;     // isSystemUiOverlaid
        bool background = false;   // isInBackgroundExecution
        int events = 0;            // eventNum
        int rc = 0;
    };
    SystemUi systemUi();

    // a PS4 system notification (top-left pop-up); works without the app's renderer. Host: logged only.
    void notify(const std::string &text);
}

#endif // PS4IPTV_PLATFORM_SYSTEM_INFO_H
