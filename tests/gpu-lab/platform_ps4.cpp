// SPDX-License-Identifier: GPL-3.0-only
// The console's side of platform.h. It imports only functions that programs proven to start on this console
// (firmware 13.02) import as well (scripts/build-gpu-lab.sh checks this): HWDG00010, which imported the graphics driver
// and video output directly, left no log at all.

#include "platform.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <emmintrin.h>

#include <fcntl.h>
#include <unistd.h>

#include <orbis/libkernel.h>

#ifdef V7_GPU_RECOVERY
#include <orbis/Sysmodule.h>
#else
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengles2.h>
#include "ps4_shaders.h"
#endif

#include "../../src/platform/fs.h"
#include <sys/stat.h>

namespace platform {

    static std::string hex(int rc) {
        char text[16];
        snprintf(text, sizeof(text), "0x%08x", (unsigned) rc);
        return text;
    }

    // ---- memory --------------------------------------------------------------------------------------------------

    static constexpr size_t ALIGN = 2u << 20;
    static constexpr int WC_GARLIC = 3, WB_ONION = 0;
    static constexpr int ALL_ACCESS = 0x33;   // the processor and the GPU may read and write

    bool map(bool garlic, size_t bytes, Memory &memory, std::string &error) {
        off_t physical = -1;
        if (!trace("BEFORE sceKernelAllocateDirectMemory type=%d bytes=%zu align=%zu", garlic ? WC_GARLIC : WB_ONION,
                   bytes, ALIGN)) {
            error = "could not save the allocation boundary";
            return false;
        }
        const auto size = sceKernelGetDirectMemorySize();
        int rc = sceKernelAllocateDirectMemory(0, (off_t) size, bytes, ALIGN,
                                               garlic ? WC_GARLIC : WB_ONION, &physical);
        trace("AFTER sceKernelAllocateDirectMemory rc=0x%08x", (unsigned) rc);
        if (rc != 0) {
            error = "sceKernelAllocateDirectMemory: " + hex(rc);
            return false;
        }
        void *address = nullptr;
        trace("BEFORE sceKernelMapDirectMemory prot=0x%x", ALL_ACCESS);
        rc = sceKernelMapDirectMemory(&address, bytes, ALL_ACCESS, 0, physical, ALIGN);
        trace("AFTER sceKernelMapDirectMemory rc=0x%08x address=%p", (unsigned) rc, address);
        if (rc != 0 || address == nullptr) {
            error = "sceKernelMapDirectMemory: " + hex(rc);
            trace("BEFORE sceKernelReleaseDirectMemory (failed mapping)");
            const int release = sceKernelReleaseDirectMemory(physical, bytes);
            trace("AFTER sceKernelReleaseDirectMemory rc=0x%08x", (unsigned) release);
            return false;
        }
        memory.data = static_cast<uint8_t *>(address);
        memory.bytes = bytes;
        memory.physical = physical;
        return true;
    }

    bool unmap(Memory &memory) {
        if (memory.data == nullptr) {
            return true;
        }
        trace("BEFORE sceKernelMunmap");
        const int rc = sceKernelMunmap(memory.data, memory.bytes);
        trace("AFTER sceKernelMunmap rc=0x%08x", (unsigned) rc);
        if (rc != 0) {
            return false;
        }
        trace("BEFORE sceKernelReleaseDirectMemory");
        const int release = sceKernelReleaseDirectMemory((off_t) memory.physical, memory.bytes);
        trace("AFTER sceKernelReleaseDirectMemory rc=0x%08x", (unsigned) release);
        memory = Memory();
        return release == 0;
    }

    void fence() { _mm_mfence(); }

    void breadcrumb(const char *text) {
        mkdir("/data/V7GPULAB", 0777);
#ifdef V7_GPU_RECOVERY
        const char *path = "/data/V7GPULAB/start-" LAB_BUILD ".txt";
#else
        const char *path = "/data/V7GPULAB/started.txt";
#endif
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0) {
            if (write(fd, text, strlen(text)) > 0) {
                fsync(fd);
            }
            close(fd);
        }
    }

    // ---- the graphics driver -------------------------------------------------------------------------------------
    //
    // Nothing of it is linked. On this console (firmware 13.02, logs of HWDG00001 and HWDG00013) its functions do not
    // exist in a process until the module has been loaded from the sandbox's common/lib. A program that imports them
    // (HWDG00010) left no log at all. Loaded without Piglet (HWDG00001) and after it (HWDG00013) it worked.
    //
    // The arguments of the three queue functions (the SDK declares none) are the ones emulators that run PS4 programs
    // use. They are not proven.

    static struct {
        int32_t (*state)(uint32_t *, uint32_t);
        int32_t (*submit)(uint32_t, void **, uint32_t *, void **, uint32_t *);
        int32_t (*done)();
        int32_t (*map)(uint32_t, uint32_t, void *, uint32_t, uint32_t *);
        void (*doorbell)(uint32_t, uint32_t);
        int32_t (*unmap)(uint32_t);
    } driver = {};

    // the handle of a module that is already loaded, or -1
    static int loadedModule(const char *name) {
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

    static int loadFromSandbox(const char *name, std::string &error) {
        const char *word = sceKernelGetFsSandboxRandomWord();
        if (word == nullptr || word[0] == 0 || strlen(word) > 64 || strchr(word, '/') != nullptr) {
            error = "no sandbox folder";
            return -1;
        }
        char path[240];
        snprintf(path, sizeof(path), "/%s/common/lib/%s.sprx", word, name);
        if (!trace("BEFORE sceKernelLoadStartModule %s", name)) {
            error = "could not save the module-load boundary";
            return -1;
        }
        const int handle = (int) sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr);
        trace("AFTER sceKernelLoadStartModule %s rc=0x%08x", name, (unsigned) handle);
        if (handle < 0) {
            error = "sceKernelLoadStartModule(" + std::string(name) + "): " + hex(handle);   // (never the random word)
        }
        return handle;
    }

    // Its address, which must lie in an executable part of the module.
    static void *find(int module, const char *name) {
        void *address = nullptr;
        if (module < 0) {
            return nullptr;
        }
        trace("BEFORE sceKernelDlsym %s", name);
        const int rc = sceKernelDlsym(module, name, &address);
        trace("AFTER sceKernelDlsym %s rc=0x%08x address=%p", name, (unsigned) rc, address);
        if (rc != 0 || address == nullptr) {
            return nullptr;
        }
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(module, &info) != 0) {
            return nullptr;
        }
        for (uint32_t i = 0; i < info.segmentCount && i < 4; i++) {
            const auto start = (uintptr_t) info.segmentInfo[i].address;
            const auto at = (uintptr_t) address;
            if (at >= start && at - start < info.segmentInfo[i].size && (info.segmentInfo[i].prot & 4) != 0) {
                return address;
            }
        }
        return nullptr;
    }

    template<typename Function>
    static bool findInto(int module, const char *name, Function &function, std::string &missing) {
        void *address = find(module, name);
        memcpy(&function, &address, sizeof(function));
        if (address == nullptr) {
            missing += (missing.empty() ? "" : ", ") + std::string(name);
        }
        return address != nullptr;
    }

    bool openDriver(std::string &info, std::string &error) {
        if (driver.done != nullptr) {
            return true;
        }
        trace("BEFORE enumerate modules for GnmDriver");
        int module = loadedModule("libSceGnmDriver");
        trace("AFTER enumerate modules for GnmDriver handle=%d", module);
        const bool before = module >= 0;
        if (!before) {
            module = loadFromSandbox("libSceGnmDriver", error);
            if (module < 0) {
                return false;
            }
        }
        std::string missing, optional;
        findInto(module, "sceGnmDrawInitDefaultHardwareState350", driver.state, missing);
        findInto(module, "sceGnmSubmitCommandBuffers", driver.submit, missing);
        findInto(module, "sceGnmSubmitDone", driver.done, missing);
        findInto(module, "sceGnmMapComputeQueue", driver.map, optional);
        findInto(module, "sceGnmDingDong", driver.doorbell, optional);
        findInto(module, "sceGnmUnmapComputeQueue", driver.unmap, optional);
        char text[160];
        snprintf(text, sizeof(text), "libSceGnmDriver %s, handle 0x%x", before ? "was loaded already" : "loaded now",
                 (unsigned) module);
        info = text;
        if (!optional.empty()) {
            info += "; missing for the queue: " + optional;
        }
        if (!missing.empty()) {
            driver = {};
            error = info + "; missing: " + missing;
            return false;
        }
        return true;
    }

    bool hasQueueFunctions() {
        return driver.map != nullptr && driver.doorbell != nullptr && driver.unmap != nullptr;
    }

    int defaultState(uint32_t *words, uint32_t count) { return driver.state ? driver.state(words, count) : -1; }

    int submit(const uint32_t *words, uint32_t bytes) {
        void *lists[1] = {const_cast<uint32_t *>(words)};
        uint32_t sizes[1] = {bytes};
        return driver.submit ? driver.submit(1, lists, sizes, nullptr, nullptr) : -1;
    }

    int submitDone() { return driver.done ? driver.done() : -1; }

    int mapQueue(uint32_t pipe, uint32_t queue, void *ring, uint32_t ringWords, uint32_t *readPointer) {
        return driver.map ? driver.map(pipe, queue, ring, ringWords, readPointer) : -1;
    }

    void doorbell(uint32_t queue, uint32_t nextWord) {
        if (driver.doorbell) {
            driver.doorbell(queue, nextWord);
        }
    }

    int unmapQueue(uint32_t queue) { return driver.unmap ? driver.unmap(queue) : -1; }

    // ---- the system ----------------------------------------------------------------------------------------------

    double seconds() { return (double) sceKernelGetProcessTime() / 1e6; }   // real time, in microseconds

    void sleep(unsigned microseconds) { sceKernelUsleep(microseconds); }

    bool proConsole() { return sceKernelIsAuthenticNeo() != 0; }

    std::string system() {
        // a larger buffer than the structure: a firmware that writes more never writes past it
        alignas(8) unsigned char buffer[256] = {};
        auto *v = reinterpret_cast<OrbisKernelSwVersion *>(buffer);
        v->Size = sizeof(OrbisKernelSwVersion);
        char text[64];
        if (sceKernelGetSystemSwVersion(v) == 0) {
            snprintf(text, sizeof(text), "firmware %x.%02x", (v->Version >> 24) & 0xff, (v->Version >> 16) & 0xff);
        } else {
            snprintf(text, sizeof(text), "unknown firmware");
        }
        return std::string(text) + (proConsole() ? ", PS4 Pro" : ", base PS4");
    }

    std::string dataDir() {
        static const std::string dir = [] {
            fs::ensureDir("/data/V7GPULAB");
            return std::string("/data/V7GPULAB/");
        }();
        return dir;
    }

    std::vector<std::string> usbDrives() {
        std::vector<std::string> out;   // an app sees the drives here; an empty mount point is not one
        for (int i = 0; i < 8; i++) {
            for (const char *root: {"/usb", "/mnt/usb"}) {
                const std::string path = root + std::to_string(i) + "/";
                if (fs::isDir(path)) {
                    out.push_back(path);
                }
            }
        }
        return out;
    }

    bool notify(const std::string &text) {
        // Only a message. Looked up, not linked: no program that is known to have started on the console proves it.
        using Send = int32_t (*)(int32_t, OrbisNotificationRequest *, size_t, int32_t);
        static Send send = nullptr;
        static bool tried = false;
        if (!tried) {
            tried = true;
            void *address = find(loadedModule("libkernel"), "sceKernelSendNotificationRequest");
            memcpy(&send, &address, sizeof(send));
        }
        if (send == nullptr) {
            return false;
        }
        static OrbisNotificationRequest request;   // 3 KiB: not on the stack
        memset(&request, 0, sizeof(request));
        request.type = NotificationRequest;
        request.targetId = -1;
        request.useIconImageUri = 1;
        strncpy(request.iconUri, "cxml://psnotification/tex_icon_system", sizeof(request.iconUri) - 1);
        strncpy(request.message, text.c_str(), sizeof(request.message) - 1);
        const int rc = send(0, &request, sizeof(request), 0);
        trace("sceKernelSendNotificationRequest rc=0x%08x", static_cast<unsigned>(rc));
        return rc == 0;
    }

#ifdef V7_GPU_RECOVERY
    void exitToMenu() {
        trace("BEFORE locate SystemService");
        int module = loadedModule("libSceSystemService");
        trace("AFTER locate SystemService handle=%d", module);
        if (module < 0) {
            trace("BEFORE sceSysmoduleLoadModuleInternal(SYSTEM_SERVICE)");
            const auto rc = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
            trace("AFTER sceSysmoduleLoadModuleInternal(SYSTEM_SERVICE) rc=0x%08x", (unsigned) rc);
            module = loadedModule("libSceSystemService");
        }
        using LoadExec = int (*)(const char *, const char *[]);
        void *address = find(module, "sceSystemServiceLoadExec");
        LoadExec loadExec = nullptr;
        memcpy(&loadExec, &address, sizeof(loadExec));
        if (loadExec && trace("BEFORE sceSystemServiceLoadExec(exit)")) {
            const int rc = loadExec("exit", nullptr);
            trace("AFTER sceSystemServiceLoadExec(exit) returned rc=0x%08x", (unsigned) rc);
        }
        trace("RETURN from main through the runtime");
    }
#else
    // ---- the window ------------------------------------------------------------------------------------------------

    static constexpr int TEXTURE = 64;
    static SDL_Window *window = nullptr;
    static GLuint program = 0, texture = 0, vertices = 0;

    static std::string glError(const char *where) {
        const GLenum e = glGetError();
        if (e == GL_NO_ERROR) {
            return "";
        }
        char text[80];
        snprintf(text, sizeof(text), "OpenGL error 0x%04x %s", (unsigned) e, where);
        return text;
    }

    bool openWindow(std::string &error) {
        if (window != nullptr) {
            return true;
        }
        if (SDL_Init(SDL_INIT_VIDEO) < 0) {
            error = std::string("SDL_Init: ") + SDL_GetError();
            return false;
        }
        // like V7's own window (src/platform/sdl_renderer.cpp)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        SDL_Window *w = SDL_CreateWindow("V7 GPU lab", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1920, 1080,
                                         SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
        if (w == nullptr || SDL_GL_CreateContext(w) == nullptr) {
            error = std::string("SDL: ") + SDL_GetError();
            return false;
        }
        SDL_GL_SetSwapInterval(1);
        // the texture shader V7 draws with, set up the way libcross2d does it
        const GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderBinary(1, &v, 0, c2d_c2d_texture_v, c2d_c2d_texture_v_length);
        glShaderBinary(1, &f, 0, c2d_c2d_texture_f, c2d_c2d_texture_f_length);
        program = glCreateProgram();
        glAttachShader(program, v);
        glAttachShader(program, f);
        glBindAttribLocation(program, 0, "a_position");
        glBindAttribLocation(program, 1, "a_color");
        glBindAttribLocation(program, 2, "a_texCoord");
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            error = "the shader does not link";
            return false;
        }
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEXTURE, TEXTURE, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenBuffers(1, &vertices);
        error = glError("in the set-up");
        if (!error.empty()) {
            return false;
        }
        window = w;
        return true;
    }

    bool windowOpen() { return window != nullptr; }

    struct Vertex {
        float x, y;
        unsigned char color[4];
        float u, v;
    };

    // a square around (x, 0) in the screen's -1..1 coordinates, 0.6 wide and 1.0 high
    static void drawSquare(float x) {
        static const float MATRIX[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const unsigned char white[4] = {255, 255, 255, 255};
        Vertex q[4];
        for (int i = 0; i < 4; i++) {
            q[i].x = x + (i & 1 ? 0.3f : -0.3f);
            q[i].y = i & 2 ? 0.5f : -0.5f;
            q[i].u = i & 1 ? 1.f : 0.f;
            q[i].v = i & 2 ? 1.f : 0.f;
            memcpy(q[i].color, white, 4);
        }
        glUseProgram(program);
        const GLint matrix = glGetUniformLocation(program, "MVPMatrix");
        if (matrix >= 0) {
            glUniformMatrix4fv(matrix, 1, GL_FALSE, MATRIX);
        }
        glBindTexture(GL_TEXTURE_2D, texture);
        glBindBuffer(GL_ARRAY_BUFFER, vertices);
        glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_DYNAMIC_DRAW);
        for (GLuint i = 0; i < 3; i++) {
            glEnableVertexAttribArray(i);
        }
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void *>(offsetof(Vertex, x)));
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex),
                              reinterpret_cast<void *>(offsetof(Vertex, color)));
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void *>(offsetof(Vertex, u)));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    static std::string checkPixel(const char *what, float x, const unsigned char *want) {
        unsigned char got[4] = {};
        glReadPixels((int) ((x + 1) * 960), 540, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
        for (int i = 0; i < 3; i++) {
            if (abs((int) got[i] - (int) want[i]) > 2) {
                char text[120];
                snprintf(text, sizeof(text), "the pixels are wrong: %s is %d %d %d, not %d %d %d", what, got[0], got[1],
                         got[2], want[0], want[1], want[2]);
                return text;
            }
        }
        return "";
    }

    bool drawPicture(int number, void (*beforeShow)(void *), void *user, std::string &error) {
        if (window == nullptr) {
            error = "no window";
            return false;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
        }
        // a new texture for every picture, like a video's; the colours change so that a kept old one shows
        static unsigned char pixels[TEXTURE * TEXTURE * 4];
        const auto third = (unsigned char) (number * 5);
        for (int y = 0; y < TEXTURE; y++) {
            for (int x = 0; x < TEXTURE; x++) {
                unsigned char *p = pixels + 4 * (y * TEXTURE + x);
                p[0] = (unsigned char) (x * 4);
                p[1] = (unsigned char) (y * 4);
                p[2] = third;
                p[3] = 255;
            }
        }
        const unsigned char back[3] = {(unsigned char) (40 + number % 160), 60, 90};
        glViewport(0, 0, 1920, 1080);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glClearColor((float) back[0] / 255, (float) back[1] / 255, (float) back[2] / 255, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, TEXTURE, TEXTURE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        drawSquare(-0.5f);
        if (beforeShow != nullptr) {
            beforeShow(user);
        }
        drawSquare(0.5f);   // Piglet's shader, texture and buffers must still be as they were
        error = glError("while drawing");
        if (error.empty() && number % 30 == 0) {
            // the middle of both squares and the space between them
            const unsigned char middle[3] = {128, 128, third};
            error = checkPixel("the first square", -0.5f, middle);
            error = error.empty() ? checkPixel("the second square", 0.5f, middle) : error;
            error = error.empty() ? checkPixel("the background", 0, back) : error;
            error = error.empty() ? glError("reading the pixels") : error;
        }
        if (!error.empty()) {
            return false;
        }
        SDL_GL_SwapWindow(window);
        return true;
    }
#endif
}
