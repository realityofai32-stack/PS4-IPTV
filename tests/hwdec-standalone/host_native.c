/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "host_native.h"
#include "videodec2_abi.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int mode(const char *value) { const char *s = getenv("HWDIAG_FAULT"); return s && !strcmp(s, value); }
int sceKernelOpen(const char *path, int flags, mode_t bits) {
    char mapped[1024];
    const char *usb = getenv("HWDIAG_USB");
    if (usb && !strncmp(path, "/usb0/", 6)) {
        snprintf(mapped, sizeof(mapped), "%s/%s", usb, path + 6); path = mapped;
    } else if (strncmp(path, HWDIAG_DATA_DIR "/", sizeof(HWDIAG_DATA_DIR))) return -1;
    return open(path, flags, bits);
}
int sceKernelClose(int fd) { return close(fd); }
ssize_t sceKernelRead(int fd, void *p, size_t n) { return read(fd, p, n); }
ssize_t sceKernelWrite(int fd, const void *p, size_t n) {
    /* Force partial-write handling in every run. */
    if (n > 19) n = 19;
    return write(fd, p, n);
}
int sceKernelFsync(int fd) { return mode("log-fsync") ? -1 : fsync(fd); }
int sceKernelMkdir(const char *path, mode_t bits) { return mkdir(path, bits); }
const char *sceKernelGetFsSandboxRandomWord(void) { return "test-sandbox"; }
int sceKernelGetModuleList(OrbisKernelModule *p, size_t n, size_t *count) { if (n < 1) return -1; p[0]=1; *count=1; return 0; }
int sceKernelGetModuleInfo(OrbisKernelModule h, OrbisKernelModuleInfo *info) {
    if (h != 1) return -1;
    strcpy(info->name, mode("sprx-name") ? "libSceVideodec2.sprx" : "libSceVideodec2");
    info->segmentCount=1; info->segmentInfo[0].address=NULL;
    info->segmentInfo[0].size=UINT32_MAX;
    info->segmentInfo[0].prot=mode("non-executable-symbol") ? 3 : 5;
    return 0;
}
static int query(OrbisVideodec2ComputeMemoryInfo *m) {
    if (m->thisSize != 24) return -31;
    m->cpuGpuMemorySize=mode("oversized-query") ? 128u*1024*1024 : 65536;
    return 0;
}
static int queue_create(const OrbisVideodec2ComputeConfigInfo *c, const OrbisVideodec2ComputeMemoryInfo *m, void **q) {
    if (mode("queue-crash")) _Exit(77);
    if (mode("queue-error")) return -42;
    if (c->thisSize!=16 || c->computePipeId || c->computeQueueId || c->checkMemoryType ||
        !m->pCpuGpuMemory || (uintptr_t)m->pCpuGpuMemory % 0x4000 || m->cpuGpuMemorySize!=65536 || *q) return -32;
    *q=(void *)0x12345678; return 0;
}
static int queue_release(void *q) { return mode("release-error") ? -43 : (q == (void *)0x12345678 ? 0 : -1); }
int sceKernelDlsym(int h, const char *name, void **out) {
    (void)h;
    if (!strcmp(name,"sceVideodec2QueryComputeMemoryInfo")) *out=(void *)&query;
    else if (!strcmp(name,"sceVideodec2AllocateComputeQueue")) *out=(void *)&queue_create;
    else if (!strcmp(name,"sceVideodec2ReleaseComputeQueue")) *out=(void *)&queue_release;
    else return -1;
    return 0;
}
int sceKernelLoadStartModule(const char *a,size_t b,const void *c,unsigned d,const void *e,int *f) { return -1; }
size_t sceKernelGetDirectMemorySize(void) { return 1024u*1024*1024; }
int sceKernelAllocateDirectMemory(off_t start,off_t end,size_t n,size_t align,int type,off_t *offset) {
    if (mode("allocate-error")) return -44;
    if (start || end != (off_t)sceKernelGetDirectMemorySize() || align != 0x4000 || type || n != 65536) return -33;
    *offset=0x20000000; return 0;
}
int sceKernelMapDirectMemory(void **p,size_t n,int prot,int flags,off_t offset,size_t align) {
    if (prot!=0x33 || flags || offset!=0x20000000) return -34;
    return posix_memalign(p,align,n);
}
int sceKernelMunmap(void *p,size_t n) { free(p); return 0; }
int sceKernelReleaseDirectMemory(off_t o,size_t n) { return 0; }
int sceSysmoduleLoadModuleInternal(uint32_t m) { return mode("core-load-error") ? -45 : 0; }
int sceSysmoduleLoadModule(uint32_t m) { return 0; }
int sceKernelGetSystemSwVersion(OrbisKernelSwVersion *v) { v->Version=0x13020000; return 0; }
int sceSystemServiceLoadExec(const char *p,const char **a) { _Exit(0); }
int scePthreadCreate(pthread_t *t,const pthread_attr_t *a,void *(*f)(void *),void *v,const char *name) { return pthread_create(t,a,f,v); }
