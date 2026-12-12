/* SPDX-License-Identifier: GPL-3.0-only
 * Queue/memory sequence adapted from XCloud4 h264_demo.c. See NOTICE.txt.
 * One queue attempt per fresh process. No media input or decoder integration.
 */
#include "diag.h"
#include "videodec2_abi.h"
#ifdef HWDIAG_HOST_TEST
#include "host_native.h"
#else
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/VideoOut.h>
#endif
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { MAX_BLOCK = 64 * 1024 * 1024, STACK_BYTES = 8 * 1024 * 1024 };
#ifndef HWDIAG_DATA_DIR
#define HWDIAG_DATA_DIR "/data/V7HWDIAG"
#endif
static const char *data_dir = HWDIAG_DATA_DIR;
static int log_fd = -1, usb_fd = -1;
static char usb_root[160], log_name[128];
static int log_ok = 1;
static unsigned sequence;
static struct {
    int worker, native_worker, videoout, gnm, decoder, xcloud_modules;
} options;

/* Log transport itself is excluded from native-operation tracing to avoid
 * recursion. Partial writes and fsync failures are checked. No buffered FILE
 * writes, log rotation, truncation or replacement of an existing run.
 */
static int durable_write(int fd, const char *p, size_t n) {
    while (n) {
        int64_t count = (int64_t)sceKernelWrite(fd, p, n);
        if (count <= 0 || (uint64_t)count > n) return 0;
        p += count; n -= (size_t)count;
    }
    return sceKernelFsync(fd) == 0;
}

int diag_log(const char *format, ...) {
    char line[2048];
    int prefix = snprintf(line, sizeof(line), "%05u ", ++sequence);
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line + prefix, sizeof(line) - (size_t)prefix - 2, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof(line) - (size_t)prefix - 2) { log_ok = 0; return 0; }
    size_t length = (size_t)prefix + (size_t)n;
    line[length++] = '\n';
    if (log_fd < 0 || !durable_write(log_fd, line, length)) log_ok = 0;
    if (usb_fd >= 0 && !durable_write(usb_fd, line, length)) {
        sceKernelClose(usb_fd); usb_fd = -1;
        if (log_ok) diag_log("USB mirror failed; internal persistent log remains authoritative");
    }
    return log_ok;
}

int diag_before(const char *op) { return log_ok && diag_log("BEFORE %s", op); }
int diag_after(const char *op, int64_t rc) {
    return diag_log("AFTER %s rc=0x%016llx (%lld)", op, (unsigned long long)rc, (long long)rc);
}

/* Every direct native operation in the experiment uses a durable before/after
 * pair, including failures, lookup, allocation, mapping and teardown.
 */
#define NATIVE(result, label, expression) do { \
    if (!diag_before(label)) return -9000; \
    (result) = (expression); \
    if (!diag_after(label, (int64_t)(result))) return -9000; \
} while (0)

static int new_file(const char *path) {
    return sceKernelOpen(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
}

static void find_usb(void) {
    const char *word = sceKernelGetFsSandboxRandomWord();
    char base[160];
    for (int view = 0; view < 3; ++view) {
        for (int i = 0; i < 8; ++i) {
            if (view == 2) {
                if (!word || !*word || strlen(word) > 64 || strchr(word, '/')) continue;
                snprintf(base, sizeof(base), "/%s/usb%d", word, i);
            } else snprintf(base, sizeof(base), "%s%d", view ? "/mnt/usb" : "/usb", i);
            char path[320];
            snprintf(path, sizeof(path), "%s/%s", base, log_name);
            int fd = new_file(path);
            if (fd >= 0) { usb_fd = fd; strcpy(usb_root, base); return; }
        }
    }
}

/* Recover earlier runs even when USB was absent during the crash. Copies use
 * O_EXCL; logs already on the stick are never replaced. Native IO here is log
 * transport, not part of the queue experiment.
 */
static void export_history(void) {
    if (usb_fd < 0) return;
    DIR *dir = opendir(data_dir);
    if (!dir) { diag_log("history export: cannot enumerate internal logs"); return; }
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strncmp(name, "V7-HWDIAG-", 10) || strchr(name, '/') || !strstr(name, ".log") || !strcmp(name, log_name)) continue;
        char source[512], target[512];
        snprintf(source, sizeof(source), "%s/%s", data_dir, name);
        snprintf(target, sizeof(target), "%s/%s", usb_root, name);
        int in = sceKernelOpen(source, O_RDONLY, 0);
        if (in < 0) continue;
        int out = new_file(target);
        if (out >= 0) {
            char buf[4096]; int64_t got; int ok = 1;
            while ((got = (int64_t)sceKernelRead(in, buf, sizeof(buf))) > 0) {
                if (got > (int64_t)sizeof(buf) || !durable_write(out, buf, (size_t)got)) { ok = 0; break; }
            }
            if (got < 0) ok = 0;
            sceKernelClose(out);
            diag_log("history export %s: %s", name, ok ? "copied" : "FAILED (partial copy retained)");
        }
        sceKernelClose(in);
    }
    closedir(dir);
}

static int start_log(void) {
    /* mkdir/open/fsync bootstrap must precede the first traceable operation. */
    int rc = sceKernelMkdir(data_dir, 0777);
    (void)rc;  /* An existing directory is allowed; open+fsync proves writability. */
    char path[320];
    for (unsigned run = 1; run <= 100000; ++run) {
        snprintf(log_name, sizeof(log_name), "V7-HWDIAG-%s-run%06u.log", HWDIAG_TITLE_ID, run);
        snprintf(path, sizeof(path), "%s/%s", data_dir, log_name);
        log_fd = new_file(path);
        if (log_fd >= 0) break;
        /* Only an existing file justifies trying the next name. */
        int existing = sceKernelOpen(path, O_RDONLY, 0);
        if (existing < 0) return 0;
        sceKernelClose(existing);
    }
    if (log_fd < 0) return 0;
    find_usb();
    if (!diag_log("START standalone-1 title=%s built=%s %s; internal+USB logs are append-only", HWDIAG_TITLE_ID, __DATE__, __TIME__)) return 0;
    diag_log("USB mirror %s; default thread=main display=none modules=fix2 decoder=0", usb_fd >= 0 ? "active" : "unavailable");
    export_history();
    return log_ok;
}

static int read_options(void) {
    char path[320], buf[512];
    snprintf(path, sizeof(path), "%s/V7-HWDIAG-case.txt", usb_root[0] ? usb_root : data_dir);
    FILE *file = fopen(path, "rb");
    if (file) {
        size_t n = fread(buf, 1, sizeof(buf) - 1, file);
        int invalid = ferror(file) || !feof(file);
        fclose(file); buf[n] = 0;
        if (invalid) { diag_log("CONFIG ERROR: file must be less than 511 bytes"); return -1; }
        for (char *token = strtok(buf, " \t\r\n"); token; token = strtok(NULL, " \t\r\n")) {
            if (!strcmp(token, "thread=main")) options.worker = options.native_worker = 0;
            else if (!strcmp(token, "thread=pthread")) { options.worker = 1; options.native_worker = 0; }
            else if (!strcmp(token, "thread=native")) options.worker = options.native_worker = 1;
            else if (!strcmp(token, "display=none")) options.videoout = 0;
            else if (!strcmp(token, "display=videoout")) options.videoout = 1;
            else if (!strcmp(token, "gnm=0")) options.gnm = 0;
            else if (!strcmp(token, "gnm=1")) options.gnm = 1;
            else if (!strcmp(token, "decoder=0")) options.decoder = 0;
            else if (!strcmp(token, "decoder=1")) options.decoder = 1;
            else if (!strcmp(token, "modules=fix2")) options.xcloud_modules = 0;
            else if (!strcmp(token, "modules=xcloud")) options.xcloud_modules = 1;
            else { diag_log("CONFIG ERROR: unknown token (no queue attempt)"); return -1; }
        }
    }
#ifdef HWDIAG_PIGLET
    if (options.videoout) { diag_log("CONFIG ERROR: Piglet and direct VideoOut are separate controls"); return -1; }
#endif
    return diag_log("CASE thread=%s display=%s gnm=%d modules=%s decoder=%d pipe=0 queue=0 checkMemoryType=false",
        options.worker ? (options.native_worker ? "native" : "pthread") : "main",
#ifdef HWDIAG_PIGLET
        "piglet",
#else
        options.videoout ? "videoout" : "none",
#endif
        options.gnm, options.xcloud_modules ? "xcloud" : "fix2", options.decoder) ? 0 : -1;
}

static int dump_modules(const char *phase, const char *wanted) {
    OrbisKernelModule handles[256]; size_t count = 0;
    int rc, found = -1;
    diag_log("MODULES %s", phase);
    NATIVE(rc, "sceKernelGetModuleList", sceKernelGetModuleList(handles, 256, &count));
    if (rc) return -1;
    if (count > 256) { diag_log("module list truncated: %zu", count); count = 256; }
    for (size_t i = 0; i < count; ++i) {
        OrbisKernelModuleInfo info = { .size = sizeof(info) };
        if (!diag_log("module info handle=0x%x", handles[i])) return -9000;
        NATIVE(rc, "sceKernelGetModuleInfo", sceKernelGetModuleInfo(handles[i], &info));
        if (rc) continue;
        info.name[sizeof(info.name)-1] = 0;
        const char *base = strrchr(info.name, '/'); base = base ? base + 1 : info.name;
        diag_log("module h=0x%x name=%s segments=%u", handles[i], base, info.segmentCount);
        for (unsigned j = 0; j < info.segmentCount && j < 4; ++j)
            diag_log("segment %u address=%p size=0x%x prot=0x%x", j, info.segmentInfo[j].address, info.segmentInfo[j].size, info.segmentInfo[j].prot);
        char extended[128];
        snprintf(extended, sizeof(extended), "%s.sprx", wanted ? wanted : "");
        if (wanted && (!strcmp(base, wanted) || !strcmp(base, extended))) {
            if (found >= 0) { diag_log("ambiguous module identity"); return -1; }
            found = (int)handles[i];
        }
    }
    return found;
}

static int module_by_name(const char *name) {
    int handle = dump_modules("lookup", name);
    if (handle >= 0) return handle;
    const char *word; int64_t raw;
    NATIVE(raw, "sceKernelGetFsSandboxRandomWord", (intptr_t)(word = sceKernelGetFsSandboxRandomWord()));
    char path[240];
    if (!word || !*word || strlen(word) > 64 || strchr(word, '/')) return -1;
    snprintf(path, sizeof(path), "/%s/common/lib/%s.sprx", word, name);
    diag_log("load %s from sandbox common/lib (random word omitted)", name);
    NATIVE(handle, "sceKernelLoadStartModule", (int32_t)sceKernelLoadStartModule(path, 0, NULL, 0, NULL, NULL));
    return handle;
}

static int symbol(int handle, const char *name, void *target) {
    void *address = NULL; int rc;
    diag_log("resolve %s h=0x%x", name, handle);
    NATIVE(rc, "sceKernelDlsym", sceKernelDlsym(handle, name, &address));
    if (rc || !address) return -1;
    OrbisKernelModuleInfo info = { .size = sizeof(info) };
    NATIVE(rc, "sceKernelGetModuleInfo(symbol)", sceKernelGetModuleInfo(handle, &info));
    int executable = 0;
    for (unsigned i = 0; rc == 0 && i < info.segmentCount && i < 4; ++i) {
        uintptr_t start = (uintptr_t)info.segmentInfo[i].address;
        uintptr_t at = (uintptr_t)address;
        if (at >= start && at - start < info.segmentInfo[i].size && (info.segmentInfo[i].prot & 4)) executable = 1;
    }
    diag_log("symbol %s address=%p executable_in_owner=%d", name, address, executable);
    if (!executable || !log_ok) return -1;
    memcpy(target, &address, sizeof(address));
    return 0;
}

typedef struct { void *address; size_t size; off_t offset; } Block;
static int allocate(Block *b, size_t need, size_t align, int type) {
    if (!need || need > MAX_BLOCK || align > 0x200000 || (align && (align & (align - 1)))) return -1;
    if (align < 0x4000) align = 0x4000;
    b->size = (need + align - 1) & ~(align - 1);
    size_t end; int rc;
    NATIVE(end, "sceKernelGetDirectMemorySize", sceKernelGetDirectMemorySize());
    diag_log("allocate requested=%zu rounded=%zu align=%zu type=%d search=[0,0x%zx)", need, b->size, align, type, end);
    NATIVE(rc, "sceKernelAllocateDirectMemory", sceKernelAllocateDirectMemory(0, end, b->size, align, type, &b->offset));
    if (rc) return rc;
    diag_log("physical offset=0x%llx", (unsigned long long)b->offset);
    NATIVE(rc, "sceKernelMapDirectMemory", sceKernelMapDirectMemory(&b->address, b->size, 0x33, 0, b->offset, align));
    if (rc || !b->address || ((uintptr_t)b->address & (align - 1))) return -1;
    if (!diag_log("map address=%p size=%zu prot=0x33 flags=0 type=%d", b->address, b->size, type)) return -1;
    if (!diag_before("memset mapped memory")) return -1;
    memset(b->address, 0, b->size);
    if (!diag_after("memset mapped memory", 0)) return -1;
    return 0;
}

static int free_block(Block *b) {
    int rc;
    if (!b->address) return 0;
    NATIVE(rc, "sceKernelMunmap", sceKernelMunmap(b->address, b->size));
    if (rc) return rc;
    NATIVE(rc, "sceKernelReleaseDirectMemory", sceKernelReleaseDirectMemory(b->offset, b->size));
    if (!rc) b->address = NULL;
    return rc;
}

static int videoout_control(void) {
    /* XCloud4/OpenOrbis sample sequence; independent of SDL, Piglet and V7. */
    int h = module_by_name("libSceVideoOut");
    if (h < 0) return h;
    int (*open_video)(int32_t,int32_t,int32_t,const void *);
    void (*set_attr)(void *,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);
    int (*register_buffers)(int32_t,int32_t,void *const *,int32_t,const OrbisVideoOutBufferAttribute *);
    int (*flip)(int32_t,int32_t,uint32_t,int64_t);
#define VSYM(field, name) if (symbol(h, name, &field)) return -1
    VSYM(open_video, "sceVideoOutOpen"); VSYM(set_attr, "sceVideoOutSetBufferAttribute");
    VSYM(register_buffers, "sceVideoOutRegisterBuffers"); VSYM(flip, "sceVideoOutSubmitFlip");
#undef VSYM
    int handle, rc;
    NATIVE(handle, "sceVideoOutOpen", open_video(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL));
    if (handle < 0) return handle;
    static Block scanout;
    const size_t bytes = ((1920 * 1080 * 4 + 0x1fffff) & ~(size_t)0x1fffff);
    if (allocate(&scanout, bytes * 2, 0x200000, 3)) return -1;
    void *buffers[] = {scanout.address, (char *)scanout.address + bytes};
    OrbisVideoOutBufferAttribute attr = {0};
    if (!diag_before("sceVideoOutSetBufferAttribute")) return -1;
    set_attr(&attr, ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB, ORBIS_VIDEO_OUT_TILING_MODE_LINEAR, ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9, 1920, 1080, 1920);
    if (!diag_after("sceVideoOutSetBufferAttribute", 0)) return -1;
    NATIVE(rc, "sceVideoOutRegisterBuffers", register_buffers(handle, 0, buffers, 2, &attr));
    if (rc) return rc;
    NATIVE(rc, "sceVideoOutSubmitFlip", flip(handle, 0, ORBIS_VIDEO_OUT_FLIP_VSYNC, 1));
    if (rc) return rc;
    h = module_by_name("libSceGnmDriver");
    int (*submit_done)(void);
    if (h < 0 || symbol(h, "sceGnmSubmitDone", &submit_done)) return -1;
    NATIVE(rc, "sceGnmSubmitDone(VideoOut control)", submit_done());
    /* No reuse or unmapping of scanout memory; retained until process exit. */
    return rc;
}

static int run_queue(void) {
    int rc;
    if (!options.xcloud_modules) {
        NATIVE(rc, "sceSysmoduleLoadModuleInternal(VdecCore 0x80000015)", (int32_t)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VDECCORE));
        if (rc) return rc;
        NATIVE(rc, "sceSysmoduleLoadModule(Vdecwrap 0xD0)", sceSysmoduleLoadModule(ORBIS_SYSMODULE_VDECWRAP));
        if (rc) return rc;
    }
    NATIVE(rc, "sceSysmoduleLoadModule(Videodec2 0xCF)", sceSysmoduleLoadModule(ORBIS_SYSMODULE_VIDEODEC2));
    if (rc) return rc;
    int handle = dump_modules("after decoder modules", "libSceVideodec2");
    if (handle < 0) return -1;
    int32_t (*query)(OrbisVideodec2ComputeMemoryInfo *);
    int32_t (*create_queue)(const OrbisVideodec2ComputeConfigInfo *, const OrbisVideodec2ComputeMemoryInfo *, void **);
    int32_t (*release_queue)(void *);
    if (symbol(handle, "sceVideodec2QueryComputeMemoryInfo", &query) ||
        symbol(handle, "sceVideodec2AllocateComputeQueue", &create_queue) ||
        symbol(handle, "sceVideodec2ReleaseComputeQueue", &release_queue)) return -1;
    OrbisVideodec2ComputeMemoryInfo mem = { .thisSize = sizeof(mem) };
    NATIVE(rc, "QueryComputeMemoryInfo", query(&mem));
    if (rc) return rc;
    diag_log("compute thisSize=%zu memorySize=%zu initialPointer=%p", mem.thisSize, mem.cpuGpuMemorySize, mem.pCpuGpuMemory);
    Block compute = {0};
    rc = allocate(&compute, mem.cpuGpuMemorySize, 0x4000, 0);
    if (rc) return rc;
    mem.pCpuGpuMemory = compute.address;
    OrbisVideodec2ComputeConfigInfo config = { .thisSize = sizeof(config), .computePipeId = 0, .computeQueueId = 0 };
    void *queue = NULL;
    diag_log("QUEUE ARGS cfg=%p size=%zu pipe=%u queue=%u check=%u mem=%p size=%zu bytes=%zu ptr=%p output=%p initial=%p",
        (void *)&config, config.thisSize, config.computePipeId, config.computeQueueId, config.checkMemoryType,
        (void *)&mem, mem.thisSize, mem.cpuGpuMemorySize, mem.pCpuGpuMemory, (void *)&queue, queue);
    NATIVE(rc, "AllocateComputeQueue", create_queue(&config, &mem, &queue));
    diag_log("QUEUE RESULT rc=0x%08x handle=%p", (unsigned)rc, queue);
    if (rc || !queue) return -1; /* Ownership uncertain: retain memory. */
    diag_log("QUEUE PASS: native queue created; this alone does not prove decoding");
    if (options.decoder) {
        int32_t (*query_decoder)(const OrbisVideodec2DecoderConfigInfo *, OrbisVideodec2DecoderMemoryInfo *);
        int32_t (*create_decoder)(const OrbisVideodec2DecoderConfigInfo *, const OrbisVideodec2DecoderMemoryInfo *, void **);
        int32_t (*delete_decoder)(void *);
        if (symbol(handle, "sceVideodec2QueryDecoderMemoryInfo", &query_decoder) ||
            symbol(handle, "sceVideodec2CreateDecoder", &create_decoder) ||
            symbol(handle, "sceVideodec2DeleteDecoder", &delete_decoder)) return -1;
        OrbisVideodec2DecoderConfigInfo dc = {.thisSize=sizeof(dc), .resourceType=1, .codecType=1,
            .profile=66, .maxLevel=30, .maxFrameWidth=640, .maxFrameHeight=368, .maxDpbFrameCount=4,
            .decodePipelineDepth=1, .computeQueue=queue, .cpuAffinityMask=0x3f, .cpuThreadPriority=700,
            .optimizeProgressiveVideo=true, .checkMemoryType=false};
        OrbisVideodec2DecoderMemoryInfo dm = {.thisSize=sizeof(dm)};
        diag_log("decoder control: Baseline level 3.0 640x368 DPB=4 pipeline=1 affinity=0x3f priority=700");
        NATIVE(rc, "QueryDecoderMemoryInfo(with queue)", query_decoder(&dc, &dm));
        if (rc) return rc;
        Block cpu={0}, gpu={0}, shared={0};
        diag_log("decoder bytes cpu=%zu gpu=%zu shared=%zu frame=%zu align=%u", dm.cpuMemorySize, dm.gpuMemorySize, dm.cpuGpuMemorySize, dm.maxFrameBufferSize, dm.frameBufferAlignment);
        if ((dm.cpuMemorySize && allocate(&cpu, dm.cpuMemorySize, 0x4000, 0)) ||
            (dm.gpuMemorySize && allocate(&gpu, dm.gpuMemorySize, 0x4000, 3)) ||
            (dm.cpuGpuMemorySize && allocate(&shared, dm.cpuGpuMemorySize, 0x4000, 0))) return -1;
        dm.pCpuMemory=cpu.address; dm.pGpuMemory=gpu.address; dm.pCpuGpuMemory=shared.address;
        void *decoder = NULL;
        NATIVE(rc, "CreateDecoder", create_decoder(&dc, &dm, &decoder));
        if (rc || !decoder) return -1;
        diag_log("DECODER CREATE PASS handle=%p; no Decode call or output buffers", decoder);
        NATIVE(rc, "DeleteDecoder", delete_decoder(decoder));
        if (rc) return rc;
        /* Keep decoder blocks until process exit, including after deletion. */
    }
    NATIVE(rc, "ReleaseComputeQueue", release_queue(queue));
    if (rc) return rc;
    return free_block(&compute);
}

static int start_gate, worker_result;
static void *worker(void *unused) {
    while (!__atomic_load_n(&start_gate, __ATOMIC_ACQUIRE)) { /* no native work before parent finishes logging */ }
    diag_log("THREAD entered worker with requested 8 MiB stack");
    worker_result = run_queue();
    diag_log("THREAD queue experiment finished rc=%d", worker_result);
    return NULL;
}

static int run_on_thread(void) {
    if (!options.worker) return run_queue();
    int rc;
    pthread_t thread;
    pthread_attr_t attr;
    memset(&attr, 0, sizeof(attr));
    if (options.native_worker) {
        NATIVE(rc, "scePthreadAttrInit", scePthreadAttrInit(&attr)); if (rc) return rc;
        NATIVE(rc, "scePthreadAttrSetstacksize(8 MiB)", scePthreadAttrSetstacksize(&attr, STACK_BYTES)); if (rc) return rc;
        NATIVE(rc, "scePthreadCreate", scePthreadCreate(&thread, &attr, worker, NULL, "v7hwdiag")); if (rc) return rc;
        /* Log join BEFORE opening the gate: one log writer at a time. */
        if (!diag_before("scePthreadJoin")) return -1;
        __atomic_store_n(&start_gate, 1, __ATOMIC_RELEASE);
        rc = scePthreadJoin(thread, NULL);
        if (!diag_after("scePthreadJoin", rc) || rc) return -1;
        NATIVE(rc, "scePthreadAttrDestroy", scePthreadAttrDestroy(&attr));
    } else {
        NATIVE(rc, "pthread_attr_init", pthread_attr_init(&attr)); if (rc) return rc;
        NATIVE(rc, "pthread_attr_setstacksize(8 MiB)", pthread_attr_setstacksize(&attr, STACK_BYTES)); if (rc) return rc;
        NATIVE(rc, "pthread_create", pthread_create(&thread, &attr, worker, NULL)); if (rc) return rc;
        if (!diag_before("pthread_join")) return -1;
        __atomic_store_n(&start_gate, 1, __ATOMIC_RELEASE);
        rc = pthread_join(thread, NULL);
        if (!diag_after("pthread_join", rc) || rc) return -1;
        NATIVE(rc, "pthread_attr_destroy", pthread_attr_destroy(&attr));
    }
    return rc ? rc : worker_result;
}

static int experiment(void) {
    int rc;
    OrbisKernelSwVersion version = { .Size = sizeof(version) };
    NATIVE(rc, "sceKernelGetSystemSwVersion", sceKernelGetSystemSwVersion(&version));
    diag_log("firmware raw=0x%08x query_rc=%d sizeof(void*)=%zu sizeof(size_t)=%zu sizeof(off_t)=%zu", version.Version, rc, sizeof(void *), sizeof(size_t), sizeof(off_t));
    dump_modules("process entry", NULL);
    if (!log_ok || read_options()) return -1;
#ifdef HWDIAG_PIGLET
    rc = piglet_control_open();
    if (rc) return rc;
#endif
    if (options.gnm) {
        rc = module_by_name("libSceGnmDriver");
        if (rc < 0) return rc;
    }
    if (options.videoout && (rc = videoout_control())) return rc;
    return run_on_thread();
}

int main(void) {
    if (start_log()) {
        int rc = experiment();
        diag_log("RESULT %s rc=%d; no media was decoded; no retry in this process", rc == 0 ? "PASS" : "FAIL", rc);
        /* Keep logs open for a returning exit request. Native process exit
         * owns any deliberately retained allocation or failed queue handle. */
        if (diag_before("sceSystemServiceLoadExec(exit)")) {
            rc = sceSystemServiceLoadExec("exit", NULL);
            diag_after("sceSystemServiceLoadExec(exit)", rc);
        }
    }
    /* Log failure is fail-closed. No risky native operation may follow it.
     * A hung queue or rejected exit is closed from the PS4 system menu. */
#ifdef HWDIAG_HOST_TEST
    _Exit(log_ok ? 99 : 98);
#endif
    for (;;) { __asm__ volatile("pause"); }
}
