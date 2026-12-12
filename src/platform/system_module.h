// Finds functions of system libraries while the program runs, instead of linking them. A program that imports a
// function its system does not have may not start at all, without any trace: this is for functions that V7 can do
// without and that no version of V7 has proven on a console. PS4 only.

#ifndef PS4IPTV_PLATFORM_SYSTEM_MODULE_H
#define PS4IPTV_PLATFORM_SYSTEM_MODULE_H

#ifdef __PS4__

#include <cstring>
#include <orbis/libkernel.h>

namespace sysmodule {

    // the first loaded library whose file name contains `name` ("libkernel", "libSceAudioOut"), or -1
    inline int handle(const char *name) {
        OrbisKernelModule handles[256];
        size_t count = 0;
        const size_t capacity = sizeof(handles) / sizeof(handles[0]);
        if (sceKernelGetModuleList(handles, capacity, &count) != 0) {
            return -1;
        }
        for (size_t i = 0; i < count && i < capacity; i++) {
            OrbisKernelModuleInfo info;
            memset(&info, 0, sizeof(info));
            info.size = sizeof(info);
            if (sceKernelGetModuleInfo(handles[i], &info) != 0) {
                continue;
            }
            info.name[sizeof(info.name) - 1] = '\0';
            if (strstr(info.name, name) != nullptr) {
                return (int) handles[i];
            }
        }
        return -1;
    }

    // Function: the function's pointer type. nullptr when the library does not have it.
    template<typename Function>
    Function find(int module, const char *name) {
        void *address = nullptr;
        Function function = nullptr;
        if (module >= 0 && sceKernelDlsym(module, name, &address) == 0 && address != nullptr) {
            memcpy(&function, &address, sizeof(function));
        }
        return function;
    }
}

#endif // __PS4__

#endif // PS4IPTV_PLATFORM_SYSTEM_MODULE_H
