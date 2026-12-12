/* SPDX-License-Identifier: GPL-3.0-only
 * Queue/memory sequence adapted from XCloud4 h264_demo.c. See NOTICE.txt.
 * Helpers derived from standalone-1; the original source remains unchanged.
 */
#include "../hwdec-standalone/diag.h"
#include "../hwdec-standalone/videodec2_abi.h"
#ifdef HWDIAG_HOST_TEST
#include "../hwdec-standalone/host_native.h"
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

enum { MAX_BLOCK = 256 * 1024 * 1024, STACK_BYTES = 8 * 1024 * 1024 };
#ifndef HWDIAG_DATA_DIR
#define HWDIAG_DATA_DIR "/data/V7HWDIAG"
#endif
static const char *data_dir = HWDIAG_DATA_DIR;
static int log_fd = -1, usb_fd = -1;
static char usb_root[160], log_name[128];
static int log_ok = 1;
static unsigned sequence;
#ifdef HWDIAG_HOST_TEST
uint64_t sceKernelGetProcessTime(void);
#endif
static uint64_t log_io_us, log_write_batches;
static int64_t last_log_io_error;
static char pending_log[32768];
static size_t pending_log_size;
static int recovered_prior_summary, recovered_new_trace;
/* Only the sustained loop suppresses per-frame messages. Its explicit batch
 * and progress barriers are durable; setup, correctness, Flush and teardown
 * keep individual operation barriers. */
static int stream_quiet;
static int require_restart;

/* Log transport itself is excluded from native-operation tracing to avoid
 * recursion. Partial writes and fsync failures are checked. No buffered FILE
 * writes, log rotation, truncation or replacement of an existing run.
 */
static int durable_write(int fd, const char *p, size_t n) {
    uint64_t start=sceKernelGetProcessTime();
    int ok=1;log_write_batches++;
    while(n){
        int64_t count=(int64_t)sceKernelWrite(fd,p,n);
        if(count<=0 || (uint64_t)count>n){last_log_io_error=count;ok=0;break;}
        p+=count;n-=(size_t)count;
    }
    if(ok){int rc=sceKernelFsync(fd);if(rc){last_log_io_error=rc;ok=0;}}
    uint64_t end=sceKernelGetProcessTime();if(end>=start)log_io_us+=end-start;
    return ok;
}

/* Informational records may share a write/fsync. Every native BEFORE and AFTER
 * is still a hard durability barrier, as is each frame-verification completion.
 * No native operation starts if its BEFORE barrier fails. */
static int diag_flush(void){
    if(!pending_log_size)return log_ok;
    size_t n=pending_log_size;pending_log_size=0;
    int internal=log_fd>=0 && durable_write(log_fd,pending_log,n);
    int64_t error=last_log_io_error;
    int usb_ok=usb_fd<0 || durable_write(usb_fd,pending_log,n);
    if(!internal){
        log_ok=0;
        if(usb_fd>=0 && usb_ok){
            char fatal[256];int count=snprintf(fatal,sizeof(fatal),"%05u t_us=%llu FATAL LOG_IO rc=%lld; fail-closed process exit, no unsafe GPU unmapping\n",
                ++sequence,(unsigned long long)sceKernelGetProcessTime(),(long long)error);
            if(count>0 && (size_t)count<sizeof(fatal))durable_write(usb_fd,fatal,(size_t)count);
        }
        return 0;
    }
    if(!usb_ok){sceKernelClose(usb_fd);usb_fd=-1;diag_log("USB mirror failed; internal persistent log remains authoritative");}
    return log_ok;
}

int diag_log(const char *format, ...) {
    if(!log_ok)return 0;
    if(stream_quiet)return 1;
    char line[2048];
    if(sizeof(pending_log)-pending_log_size<sizeof(line) && !diag_flush())return 0;
    int prefix=snprintf(line,sizeof(line),"%05u t_us=%llu ",++sequence,(unsigned long long)sceKernelGetProcessTime());
    va_list args;va_start(args,format);
    int n=vsnprintf(line+prefix,sizeof(line)-(size_t)prefix-2,format,args);va_end(args);
    if(n<0 || (size_t)n>=sizeof(line)-(size_t)prefix-2){log_ok=0;return 0;}
    size_t length=(size_t)prefix+(size_t)n;line[length++]='\n';
    if(length>sizeof(pending_log)-pending_log_size && !diag_flush())return 0;
    memcpy(pending_log+pending_log_size,line,length);pending_log_size+=length;
    return log_ok;
}
int diag_before(const char *op){return stream_quiet ? log_ok : log_ok && diag_log("BEFORE %s",op) && diag_flush();}
int diag_after(const char *op,int64_t rc){return stream_quiet ? log_ok : diag_log("AFTER %s rc=0x%016llx (%lld)",op,(unsigned long long)rc,(long long)rc) && diag_flush();}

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

#ifndef HWDIAG_USB_MIRROR
#define HWDIAG_USB_MIRROR 1   /* the suite's own logs; V7 Player sets 0 (NG15: nothing goes to a drive by itself) */
#endif
#if HWDIAG_USB_MIRROR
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
#endif

/* V7 NG13-FIX2: a program may export the history itself, off its main thread
 * (src/player/hwdec/validated/platform.c defines this as 0). The suites keep
 * the synchronous export below. */
#ifndef HWDIAG_EXPORT_AT_START
#define HWDIAG_EXPORT_AT_START 1
#endif
#if HWDIAG_EXPORT_AT_START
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
#endif

/* Existing USB files may be shorter than their internal originals. Preserve
 * an additional O_EXCL copy instead of overwriting or silently skipping them. */
static void recover_stream2_history(void){
    if(usb_fd<0)return;
    DIR *dir=opendir(data_dir);if(!dir)return;
    const char *prefix="V7-HWDIAG-HWDG0000";size_t base=strlen(prefix);
    struct dirent *entry;
    while((entry=readdir(dir))){
        const char *name=entry->d_name;size_t len=strlen(name);
        if(strncmp(name,prefix,base) || (name[base]!='6' && name[base]!='7' && name[base]!='8') ||
           len!=base+1+4+6+4 || strncmp(name+base+1,"-run",4) || strcmp(name+len-4,".log"))continue;
        char source[512],target[512],mirror[512];
        snprintf(source,sizeof(source),"%s/%s",data_dir,name);
        snprintf(target,sizeof(target),"%s/%s.recovered-by-%s",usb_root,name,log_name);
        snprintf(mirror,sizeof(mirror),"%s/%s",usb_root,name);
        if(!diag_log("RECOVERY BEGIN source=%s target=%s",name,target) || !diag_flush())break;
        char scan[8449];long mirror_size=-1;int existing=sceKernelOpen(mirror,O_RDONLY,0);
        if(existing>=0){
            mirror_size=0;int64_t bytes;
            while((bytes=(int64_t)sceKernelRead(existing,scan,8192))>0){
                if(bytes>8192 || mirror_size+bytes>16*1024*1024){mirror_size=-1;break;}
                mirror_size+=(long)bytes;
            }
            if(bytes<0)mirror_size=-1;
            sceKernelClose(existing);
        }
        int in=sceKernelOpen(source,O_RDONLY,0);if(in<0)continue;
        int out=new_file(target);if(out<0){sceKernelClose(in);continue;}
        size_t carry=0,total=0;int ok=1,stream=0,cleanup=0,result=0;int64_t got;
        while((got=(int64_t)sceKernelRead(in,scan+carry,8192))>0){
            if(got>8192 || total+(size_t)got>16u*1024*1024){ok=0;break;}
            if(!durable_write(out,scan+carry,(size_t)got)){ok=0;break;}
            total+=(size_t)got;size_t n=carry+(size_t)got;scan[n]=0;
            if(strstr(scan,"STREAM PASS frames=1440 submitted=1440"))stream=1;
            if(strstr(scan,"CLEANUP PASS:"))cleanup=1;
            if(strstr(scan,"RESULT PASS rc=0"))result=1;
            carry=n<256?n:256;memmove(scan,scan+n-carry,carry);
        }
        if(got<0)ok=0;
        sceKernelClose(in);sceKernelClose(out);
        if(ok && stream && cleanup && result)recovered_prior_summary=1;
        if(ok && mirror_size>=0 && total>(size_t)mirror_size)recovered_new_trace=1;
        diag_log("RECOVERY END source=%s bytes=%zu copied=%d prior_complete_summary=%d original_USB_bytes=%ld (PC must independently verify all hashes)",name,total,ok,stream&&cleanup&&result,mirror_size);
        if(!diag_flush())break;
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
#if HWDIAG_USB_MIRROR
    find_usb();
#endif
    if (!diag_log("START suite-1 title=%s built=%s %s; internal+USB logs are append-only", HWDIAG_TITLE_ID, __DATE__, __TIME__)) return 0;
    diag_log("USB mirror %s; resumable suite with fixed main-thread decoder/FIX2 modules; legacy case file ignored", usb_fd >= 0 ? "active" : "unavailable");
#if HWDIAG_EXPORT_AT_START
    if(!diag_log("HISTORY EXPORT BEGIN") || !diag_flush())return 0;
    export_history();
    if(!diag_log("HISTORY EXPORT END") || !diag_flush())return 0;
#endif
    recover_stream2_history();
    return diag_flush();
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

typedef struct { void *address; size_t size; off_t offset; int allocated; } Block;
static int allocate(Block *b, size_t need, size_t align, int type) {
    if (!need || need > MAX_BLOCK || align > 0x200000 || (align && (align & (align - 1)))) return -1;
    if (align < 0x4000) align = 0x4000;
    b->size = (need + align - 1) & ~(align - 1);
    size_t end; int rc;
    NATIVE(end, "sceKernelGetDirectMemorySize", sceKernelGetDirectMemorySize());
    diag_log("allocate requested=%zu rounded=%zu align=%zu type=%d search=[0,0x%zx)", need, b->size, align, type, end);
    NATIVE(rc, "sceKernelAllocateDirectMemory", sceKernelAllocateDirectMemory(0, end, b->size, align, type, &b->offset));
    if (rc) return rc;
    b->allocated = 1;
    diag_log("physical offset=0x%llx", (unsigned long long)b->offset);
    NATIVE(rc, "sceKernelMapDirectMemory", sceKernelMapDirectMemory(&b->address, b->size, 0x33, 0, b->offset, align));
    if (rc || !b->address || ((uintptr_t)b->address & (align - 1))) {require_restart=1;return -1;}
    if (!diag_log("map address=%p size=%zu prot=0x33 flags=0 type=%d", b->address, b->size, type)) return -1;
    if (!diag_before("memset mapped memory")) return -1;
    memset(b->address, 0, b->size);
    if (!diag_after("memset mapped memory", 0)) return -1;
    return 0;
}

static int free_block(Block *b) {
    int rc;
    if (b->address) {
        NATIVE(rc, "sceKernelMunmap", sceKernelMunmap(b->address, b->size));
        if (rc) return rc;
        b->address = NULL;
    }
    if (b->allocated) {
        NATIVE(rc, "sceKernelReleaseDirectMemory", sceKernelReleaseDirectMemory(b->offset, b->size));
        if (rc) return rc;
        b->allocated = 0;
    }
    return 0;
}
