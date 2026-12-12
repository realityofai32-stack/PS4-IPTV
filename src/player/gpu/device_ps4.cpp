// The console's graphics driver for painter.cpp, opened like the GPU lab (tests/gpu-lab/platform_ps4.cpp), which ran on
// a base PS4 with firmware 13.02, the only kind this is used on. Unlike the lab it never calls sceGnmSubmitDone and
// shares the graphics queue with the app's own drawing while it runs; that has not been on a console yet.
//
// Nothing of the driver is linked: a program that imported it did not start. Like the hardware decoder
// (hwdec/validated/platform.c), this takes the module that is already loaded and loads it only if there is none, so
// either of them may come first.

#include "device.h"

#ifdef __PS4__

#include <chrono>
#include <cstring>
#include <emmintrin.h>
#include <thread>

#include <orbis/libkernel.h>

#include "../../platform/clock.h"
#include "../../platform/log.h"
#include "../../platform/system_info.h"

namespace gpu {

    namespace {

        constexpr size_t ALIGN = 2u << 20;
        constexpr int WB_ONION = 0, WC_GARLIC = 3, ALL_ACCESS = 0x33;   // both processors may read and write
        constexpr const char *FIRMWARE = "13.02";

        std::string failed(const char *what, int rc) { return diag::format("%s: 0x%08x", what, (unsigned) rc); }

        int loadedModule(const char *name) {
            OrbisKernelModule handles[256];
            size_t count = 0;
            if (sceKernelGetModuleList(handles, 256, &count) != 0) {
                return -1;
            }
            for (size_t i = 0; i < count && i < 256; i++) {
                OrbisKernelModuleInfo info;
                memset(&info, 0, sizeof(info));
                info.size = sizeof(info);
                if (sceKernelGetModuleInfo(handles[i], &info) == 0 && strstr(info.name, name) != nullptr) {
                    return (int) handles[i];
                }
            }
            return -1;
        }

        // its address, which must lie in an executable part of the module
        void *find(int module, const char *name) {
            void *address = nullptr;
            if (sceKernelDlsym(module, name, &address) != 0 || address == nullptr) {
                return nullptr;
            }
            OrbisKernelModuleInfo info;
            memset(&info, 0, sizeof(info));
            info.size = sizeof(info);
            if (sceKernelGetModuleInfo(module, &info) != 0) {
                return nullptr;
            }
            const auto at = (uintptr_t) address;
            for (uint32_t i = 0; i < info.segmentCount && i < 4; i++) {
                const auto start = (uintptr_t) info.segmentInfo[i].address;
                if (at >= start && at - start < info.segmentInfo[i].size && (info.segmentInfo[i].prot & 4) != 0) {
                    return address;
                }
            }
            return nullptr;
        }

        class Console : public Device {
        public:
            bool open(std::string &info, std::string &error) override {
                if (send != nullptr) {
                    info = "driver ready";
                    return true;
                }
                if (sysinfo::proConsole() || sysinfo::firmwareVersion() != FIRMWARE) {
                    error = "only tested on a base PS4 with firmware " + std::string(FIRMWARE);
                    return false;
                }
                const char *name = "libSceGnmDriver";
                int module = loadedModule(name);
                const bool before = module >= 0;
                if (!before) {
                    const char *word = sceKernelGetFsSandboxRandomWord();   // never logged
                    if (word == nullptr || word[0] == 0 || strlen(word) > 64 || strchr(word, '/') != nullptr) {
                        error = "no sandbox folder";
                        return false;
                    }
                    const std::string path = "/" + std::string(word) + "/common/lib/" + name + ".sprx";
                    module = (int) sceKernelLoadStartModule(path.c_str(), 0, nullptr, 0, nullptr, nullptr);
                    if (module < 0) {
                        error = failed("the driver was not loaded", module);
                        return false;
                    }
                }
                void *address = find(module, "sceGnmSubmitCommandBuffers");
                if (address == nullptr) {
                    error = "the driver has no sceGnmSubmitCommandBuffers";
                    return false;
                }
                memcpy(&send, &address, sizeof(send));
                info = before ? "the driver was loaded already" : "the driver was loaded now";
                return true;
            }

            bool map(bool fast, size_t bytes, Memory &memory, std::string &error) override {
                off_t physical = -1;
                int rc = sceKernelAllocateDirectMemory(0, (off_t) sceKernelGetDirectMemorySize(), bytes, ALIGN,
                                                       fast ? WC_GARLIC : WB_ONION, &physical);
                if (rc != 0) {
                    error = failed("sceKernelAllocateDirectMemory", rc);
                    return false;
                }
                void *address = nullptr;
                rc = sceKernelMapDirectMemory(&address, bytes, ALL_ACCESS, 0, physical, ALIGN);
                if (rc != 0 || address == nullptr) {
                    error = failed("sceKernelMapDirectMemory", rc);
                    sceKernelReleaseDirectMemory(physical, bytes);
                    return false;
                }
                memory.data = static_cast<uint8_t *>(address);
                memory.bytes = bytes;
                memory.physical = (int64_t) physical;
                mappedBytes += (long long) bytes;
                return true;
            }

            long long freeDirectBytes() override {
                const sysinfo::FreeMemory m = sysinfo::freeMemory();   // the query the console test uses (whole MB)
                return m.directMb < 0 ? -1 : m.directMb << 20;
            }

            bool unmap(Memory &memory) override {
                int rc = sceKernelMunmap(memory.data, memory.bytes);
                if (rc == 0) {
                    rc = sceKernelReleaseDirectMemory((off_t) memory.physical, memory.bytes);
                }
                if (rc != 0) {
                    LOG_E("gpu", "%s", failed("memory not given back", rc).c_str());
                } else {
                    mappedBytes -= (long long) memory.bytes;
                }
                return rc == 0;
            }

            // Without sceGnmSubmitDone(): it ends a picture of the app's own drawing, which calls it itself.
            int submit(const uint32_t *words, uint32_t bytes) override {
                void *lists[1] = {const_cast<uint32_t *>(words)};
                uint32_t sizes[1] = {bytes};
                return send != nullptr ? send(1, lists, sizes, nullptr, nullptr) : -1;
            }

            void fence() override { _mm_mfence(); }

            double seconds() override { return clockx::monotonic(); }

            void sleep(unsigned microseconds) override {
                std::this_thread::sleep_for(std::chrono::microseconds(microseconds));
            }

        private:
            int32_t (*send)(uint32_t, void **, uint32_t *, void **, uint32_t *) = nullptr;
        };

        Console console;
    }

    Device *systemDevice() { return &console; }
}

#else

namespace gpu {

    Device *systemDevice() { return nullptr; }
}

#endif
