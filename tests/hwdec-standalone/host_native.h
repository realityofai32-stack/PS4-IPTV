/* SPDX-License-Identifier: GPL-3.0-only
 * Host-only fault-injection interface. Not compiled or packaged on PS4.
 * Real PS4 declarations/layouts are compiled separately by the PS4 build.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/types.h>
#include <pthread.h>
typedef uint32_t OrbisKernelModule;
typedef struct { void *address; uint32_t size; int32_t prot; } HostSegment;
typedef struct { size_t size; char name[256]; HostSegment segmentInfo[4]; uint32_t segmentCount; } OrbisKernelModuleInfo;
typedef struct { size_t Size; uint32_t Version; } OrbisKernelSwVersion;
typedef struct { uint64_t opaque[16]; } OrbisVideoOutBufferAttribute;
#define ORBIS_SYSMODULE_INTERNAL_VDECCORE 0x80000015u
#define ORBIS_SYSMODULE_VDECWRAP 0xd0u
#define ORBIS_SYSMODULE_VIDEODEC2 0xcfu
#define ORBIS_VIDEO_USER_MAIN 0xff
#define ORBIS_VIDEO_OUT_BUS_MAIN 0
#define ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB 1
#define ORBIS_VIDEO_OUT_TILING_MODE_LINEAR 1
#define ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9 0
#define ORBIS_VIDEO_OUT_FLIP_VSYNC 1
int sceKernelOpen(const char *, int, mode_t);
int sceKernelClose(int);
ssize_t sceKernelRead(int, void *, size_t);
ssize_t sceKernelWrite(int, const void *, size_t);
int sceKernelFsync(int);
int sceKernelMkdir(const char *, mode_t);
const char *sceKernelGetFsSandboxRandomWord(void);
int sceKernelGetModuleList(OrbisKernelModule *, size_t, size_t *);
int sceKernelGetModuleInfo(OrbisKernelModule, OrbisKernelModuleInfo *);
int sceKernelDlsym(int, const char *, void **);
int sceKernelLoadStartModule(const char *, size_t, const void *, unsigned, const void *, int *);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(off_t, off_t, size_t, size_t, int, off_t *);
int sceKernelMapDirectMemory(void **, size_t, int, int, off_t, size_t);
int sceKernelMunmap(void *, size_t);
int sceKernelReleaseDirectMemory(off_t, size_t);
int sceSysmoduleLoadModuleInternal(uint32_t);
int sceSysmoduleLoadModule(uint32_t);
int sceKernelGetSystemSwVersion(OrbisKernelSwVersion *);
int sceSystemServiceLoadExec(const char *, const char **);
#define scePthreadAttrInit pthread_attr_init
#define scePthreadAttrSetstacksize pthread_attr_setstacksize
#define scePthreadAttrDestroy pthread_attr_destroy
int scePthreadCreate(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *, const char *);
#define scePthreadJoin pthread_join
