/* SPDX-License-Identifier: GPL-3.0-only
 * Isolated one-access-unit decoder diagnostic, picture-2. XCloud4's GPL native sequence,
 * successful HWDG00002 initialization, checked picture metadata and reference.
 * No V7 player, mpv, FFmpeg or rendering loop is linked.
 */
#include "runtime.inc"
#include "picture_abi.h"
#include <stdlib.h>

enum { WIDTH = 640, HEIGHT = 368, RING = 4, AU_BYTES = 2199,
       PICTURE_BYTES = WIDTH * HEIGHT * 3 / 2 };
static const uint64_t reference_hash = 0xbdf811bc371be341ULL;
static const uint64_t timestamp = 90000, attachment = 0x4857444730303033ULL;

typedef struct {
    int32_t (*QueryComputeMemoryInfo)(OrbisVideodec2ComputeMemoryInfo *);
    int32_t (*AllocateComputeQueue)(const OrbisVideodec2ComputeConfigInfo *, const OrbisVideodec2ComputeMemoryInfo *, void **);
    int32_t (*ReleaseComputeQueue)(void *);
    int32_t (*QueryDecoderMemoryInfo)(const OrbisVideodec2DecoderConfigInfo *, OrbisVideodec2DecoderMemoryInfo *);
    int32_t (*CreateDecoder)(const OrbisVideodec2DecoderConfigInfo *, const OrbisVideodec2DecoderMemoryInfo *, void **);
    int32_t (*DeleteDecoder)(void *);
    int32_t (*Decode)(void *, const OrbisVideodec2InputData *, OrbisVideodec2FrameBuffer *, OrbisVideodec2OutputInfo *);
    int32_t (*Flush)(void *, OrbisVideodec2FrameBuffer *, OrbisVideodec2OutputInfo *);
    int32_t (*GetPictureInfo)(const OrbisVideodec2OutputInfo *, void *, void *);
    void *queue, *decoder;
    Block compute, cpu, gpu, shared, input, output[RING];
    size_t frame_size;
    unsigned held[RING], pictures;
} Decoder;

static uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ULL;
    return h;
}

static int read_asset(const char *name, void *data, size_t size) {
    char path[256]; int fd, rc; int64_t got;
    snprintf(path, sizeof(path), "/app0/assets/%s", name);
    if (!diag_log("ASSET %s expected_bytes=%zu", name, size)) return -9000;
    NATIVE(fd, "sceKernelOpen(asset)", sceKernelOpen(path, O_RDONLY, 0));
    if (fd < 0) return fd;
    size_t done = 0;
    while (done < size) {
        NATIVE(got, "sceKernelRead(asset)", (int64_t)sceKernelRead(fd, (uint8_t *)data + done, size - done));
        if (got <= 0 || (uint64_t)got > size - done) return -101;
        done += (size_t)got;
    }
    uint8_t extra;
    NATIVE(got, "sceKernelRead(asset EOF)", (int64_t)sceKernelRead(fd, &extra, 1));
    NATIVE(rc, "sceKernelClose(asset)", sceKernelClose(fd));
    return got == 0 ? rc : -102;
}

/* Persist visible I420 bytes for independent inspection. This uses O_EXCL and
 * the run's unique log name; neither older pictures nor logs are overwritten.
 * This is artifact IO, so unlike recursive log transport it is traced too.
 */
static int save_picture_at(const char *root, const uint8_t *picture) {
    char path[512]; int fd, rc; int64_t count;
    snprintf(path, sizeof(path), "%s/%s.picture-640x368.yuv", root, log_name);
    NATIVE(fd, "sceKernelOpen(picture O_EXCL)", new_file(path));
    if (fd < 0) return fd;
    size_t done = 0;
    while (done < PICTURE_BYTES) {
        NATIVE(count, "sceKernelWrite(picture)", (int64_t)sceKernelWrite(fd, picture + done, PICTURE_BYTES - done));
        if (count <= 0 || (uint64_t)count > PICTURE_BYTES - done) return -103;
        done += (size_t)count;
    }
    NATIVE(rc, "sceKernelFsync(picture)", sceKernelFsync(fd));
    if (rc) return rc;
    NATIVE(rc, "sceKernelClose(picture)", sceKernelClose(fd));
    if (!rc) diag_log("PICTURE SAVED %s (visible I420, %u bytes)", path, PICTURE_BYTES);
    return rc;
}

static int stop_decoder(Decoder *s) {
    int rc;
    if (s->decoder) {
        NATIVE(rc, "DeleteDecoder", s->DeleteDecoder(s->decoder));
        if (rc) return rc;
        s->decoder = NULL;
    }
    if (s->queue) {
        NATIVE(rc, "ReleaseComputeQueue", s->ReleaseComputeQueue(s->queue));
        if (rc) return rc;
        s->queue = NULL;
    }
    /* Delete and queue release must succeed before any GPU-visible memory is
     * unmapped. On failure, process exit owns every remaining allocation. */
    for (unsigned i = 0; i < RING; ++i) if ((rc = free_block(&s->output[i]))) return rc;
    if ((rc = free_block(&s->input))) return rc;
    if ((rc = free_block(&s->shared))) return rc;
    if ((rc = free_block(&s->gpu))) return rc;
    if ((rc = free_block(&s->cpu))) return rc;
    if ((rc = free_block(&s->compute))) return rc;
    return diag_log("CLEANUP PASS: decoder deleted, queue released, all diagnostic direct blocks released") ? 0 : -9000;
}

static int take_picture(Decoder *s, const OrbisVideodec2OutputInfo *o, int offered, const uint8_t *reference) {
    if (!diag_log("OUTPUT valid=%d error=%d pictures=%u codec=%u width=%u height=%u pitch=%u ptr=%p bytes=%zu size=%zu",
        o->isValid, o->isErrorFrame, o->pictureCount, o->codecType, o->frameWidth, o->frameHeight,
        o->framePitch, o->pFrameBuffer, o->frameBufferSize, o->thisSize)) return -9000;
    if (!o->isValid) return 0;
    int slot = -1;
    for (unsigned i = 0; i < RING; ++i)
        if ((s->held[i] || (int)i == offered) && o->pFrameBuffer == s->output[i].address) slot = (int)i;
    if (slot < 0 || o->thisSize != sizeof(*o) || o->isErrorFrame || o->pictureCount != 1 ||
        o->codecType != 1 || o->frameWidth != WIDTH || o->frameHeight != HEIGHT ||
        o->framePitch < WIDTH || o->framePitch > 8192 || (o->framePitch & 1) || s->pictures) return -110;
    size_t plane = (size_t)o->framePitch * o->frameHeight;
    size_t needed = plane + plane / 2;
    /* Native 13.02 returned the whole supplied 428032-byte capacity, not
     * just the 353280-byte NV12 pixel extent. Keep OutputInfo unchanged for
     * GetPictureInfo; never derive its opaque metadata location ourselves.
     * Bound pixels/span by the offered and mapped allocation. The extra
     * mapped-tail guard is conservative for the previously observed emulator
     * convention too; it is not a claim about the native metadata location.
     */
    size_t mapped = s->output[slot].size;
    if (!diag_log("OUTPUT BOUNDS pixels=%zu returned_span=%zu offered=%zu mapped=%zu metadata_guard=%zu",
        needed, o->frameBufferSize, s->frame_size, mapped, sizeof(PictureInfo))) return -9000;
    if (needed > o->frameBufferSize || o->frameBufferSize > s->frame_size || s->frame_size > mapped ||
        mapped < sizeof(PictureInfo) || o->frameBufferSize > mapped - sizeof(PictureInfo)) return -111;
    int rc;
    uint8_t *visible = malloc(PICTURE_BYTES);
    if (!visible) return -114;
    if (!diag_before("copy and validate visible NV12 against I420 reference")) { free(visible); return -9000; }
    const uint8_t *yplane = o->pFrameBuffer, *uvplane = yplane + plane;
    for (unsigned y = 0; y < HEIGHT; ++y)
        memcpy(visible + (size_t)y * WIDTH, yplane + (size_t)y * o->framePitch, WIDTH);
    uint8_t *u = visible + WIDTH * HEIGHT, *v = u + WIDTH * HEIGHT / 4;
    for (unsigned y = 0; y < HEIGHT / 2; ++y) for (unsigned x = 0; x < WIDTH / 2; ++x) {
        u[y * (WIDTH / 2) + x] = uvplane[(size_t)y * o->framePitch + 2 * x];
        v[y * (WIDTH / 2) + x] = uvplane[(size_t)y * o->framePitch + 2 * x + 1];
    }
    uint64_t hash = hash_bytes(visible, PICTURE_BYTES);
    size_t mismatches = 0, first = PICTURE_BYTES;
    for (size_t i = 0; i < PICTURE_BYTES; ++i) if (visible[i] != reference[i]) {
        if (!mismatches) first = i;
        ++mismatches;
    }
    if (!diag_log("PLANES I420 Y bytes=%u stride=640 hash=%016llx reference=%016llx; U bytes=%u stride=320 hash=%016llx reference=%016llx; V bytes=%u stride=320 hash=%016llx reference=%016llx",
        WIDTH * HEIGHT, (unsigned long long)hash_bytes(visible, WIDTH * HEIGHT),
        (unsigned long long)hash_bytes(reference, WIDTH * HEIGHT), WIDTH * HEIGHT / 4,
        (unsigned long long)hash_bytes(u, WIDTH * HEIGHT / 4),
        (unsigned long long)hash_bytes(reference + WIDTH * HEIGHT, WIDTH * HEIGHT / 4), WIDTH * HEIGHT / 4,
        (unsigned long long)hash_bytes(v, WIDTH * HEIGHT / 4),
        (unsigned long long)hash_bytes(reference + WIDTH * HEIGHT * 5 / 4, WIDTH * HEIGHT / 4))) { free(visible); return -9000; }
    rc = (mismatches || hash != reference_hash) ? -115 : 0;
    if (!diag_after("copy and validate visible NV12 against I420 reference", rc)) { free(visible); return -9000; }
    if (!diag_log("PIXELS %s visible=640x368 bytes=%u hash=%016llx expected=%016llx mismatches=%zu first=%zu",
        rc ? "MISMATCH" : "PASS", PICTURE_BYTES, (unsigned long long)hash,
        (unsigned long long)reference_hash, mismatches, first)) { free(visible); return -9000; }
    /* Save mismatches too, to distinguish native format/content failures from
     * metadata/layout assumptions without another speculative build. */
    int saved = save_picture_at(data_dir, visible);
    if (!saved && usb_root[0]) {
        int usb_saved = save_picture_at(usb_root, visible);
        if (usb_saved) diag_log("USB picture save failed rc=%d; internal artifact retained", usb_saved);
    }
    free(visible);
    if (saved) return saved;
    if (rc) return rc;
    /* Pixels are already preserved if this first native metadata call fails
     * or crashes. Overall success still requires valid AVC metadata. */
    _Alignas(16) struct { PictureInfo info; uint8_t guard[32]; } metadata;
    memset(&metadata, 0, sizeof(metadata));
    metadata.info.this_size = sizeof(PictureInfo);
    memset(metadata.guard, 0xa5, sizeof(metadata.guard));
    NATIVE(rc, "GetPictureInfo", s->GetPictureInfo(o, &metadata.info, NULL));
    if (rc) return rc;
    for (size_t i = 0; i < sizeof(metadata.guard); ++i) if (metadata.guard[i] != 0xa5) return -112;
    const PictureInfo *p = &metadata.info;
    if (!diag_log("AVC size=%llu valid=%d pts=%llu dts=%llu attached=0x%llx profile=%u level=%u IDR=%u mbs=%ux%u progressive=%u field=%u crop=%u [%u,%u,%u,%u]",
        (unsigned long long)p->this_size, p->is_valid, (unsigned long long)p->pts_data,
        (unsigned long long)p->dts_data, (unsigned long long)p->attached_data, p->profile_idc, p->level_idc,
        p->idr_pictureflag, p->pic_width_in_mbs_minus1 + 1, p->pic_height_in_map_units_minus1 + 1,
        p->frame_mbs_only_flag, p->field_pic_flag, p->frame_cropping_flag, p->frame_crop_left_offset,
        p->frame_crop_right_offset, p->frame_crop_top_offset, p->frame_crop_bottom_offset)) return -9000;
    if (p->this_size != sizeof(PictureInfo) || !p->is_valid || p->pts_data != timestamp ||
        p->dts_data != timestamp || p->attached_data != attachment || p->profile_idc != 66 ||
        p->level_idc != 30 || !p->idr_pictureflag || p->pic_width_in_mbs_minus1 != WIDTH / 16 - 1 ||
        p->pic_height_in_map_units_minus1 != HEIGHT / 16 - 1 || p->frame_mbs_only_flag != 1 || p->field_pic_flag ||
        (p->frame_cropping_flag && (p->frame_crop_left_offset || p->frame_crop_right_offset ||
         p->frame_crop_top_offset || p->frame_crop_bottom_offset))) return -113;
    if (!diag_log("COLOUR SIGNAL present=%u format=%u full_range=%u description=%u primaries=%u transfer=%u matrix=%u; raw Y/U/V byte equality verified",
        p->video_signal_type_present_flag, p->video_format, p->video_full_range_flag,
        p->colour_description_present_flag, p->colour_primaries, p->transfer_characteristics,
        p->matrix_coefficients)) return -9000;
    if (!diag_log("PICTURE PASS: native AVC metadata and every visible Y/U/V byte verified")) return -9000;
    s->pictures++;
    s->held[slot] = 0;
    return 1;
}

static int decode_small(Decoder *s, const uint8_t *reference) {
    OrbisVideodec2InputData input = { .thisSize = sizeof(input), .pAuData = s->input.address,
        .auSize = AU_BYTES, .ptsData = timestamp, .dtsData = timestamp, .attachedData = attachment };
    for (unsigned attempt = 0; attempt <= RING; ++attempt) {
        int slot = -1;
        for (unsigned i = 0; i < RING; ++i) if (!s->held[i]) { slot = (int)i; break; }
        if (slot < 0) return -120;
        OrbisVideodec2FrameBuffer frame = { .thisSize = sizeof(frame),
            .pFrameBuffer = s->output[slot].address, .frameBufferSize = s->frame_size };
        OrbisVideodec2OutputInfo output = { .thisSize = sizeof(output) };
        if (!diag_log("SUBMIT attempt=%u operation=%s slot=%d input=%p AU=%zu pts=%llu frame=%p capacity=%zu",
            attempt, attempt ? "Flush" : "Decode", slot, input.pAuData, input.auSize,
            (unsigned long long)input.ptsData, frame.pFrameBuffer, frame.frameBufferSize)) return -9000;
        int rc;
        if (!attempt) { NATIVE(rc, "Decode", s->Decode(s->decoder, &input, &frame, &output)); }
        else { NATIVE(rc, "Flush", s->Flush(s->decoder, &frame, &output)); }
        if (!diag_log("SUBMIT RESULT rc=0x%08x isAccepted=%d", (unsigned)rc, frame.isAccepted)) return -9000;
        if (frame.isAccepted) s->held[slot] = 1;
        if (rc) return rc;
        int picture = take_picture(s, &output, slot, reference);
        if (picture < 0) return picture;
        if (picture == 1) return 0;
    }
    diag_log("NO PICTURE: one Decode and at most four Flush calls; no retry/recreate");
    return -121;
}

static int run_decoder(void) {
    int rc; Decoder state = {0}; Decoder *s = &state;
    NATIVE(rc, "sceSysmoduleLoadModuleInternal(VdecCore 0x80000015)", (int32_t)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VDECCORE));
    if (rc) return rc;
    NATIVE(rc, "sceSysmoduleLoadModule(Vdecwrap 0xD0)", sceSysmoduleLoadModule(ORBIS_SYSMODULE_VDECWRAP));
    if (rc) return rc;
    NATIVE(rc, "sceSysmoduleLoadModule(Videodec2 0xCF)", sceSysmoduleLoadModule(ORBIS_SYSMODULE_VIDEODEC2));
    if (rc) return rc;
    int handle = dump_modules("after decoder modules", "libSceVideodec2");
    if (handle < 0) return -1;
#define RESOLVE(field) do { if (symbol(handle, "sceVideodec2" #field, &s->field)) return -1; } while (0)
    RESOLVE(QueryComputeMemoryInfo); RESOLVE(AllocateComputeQueue); RESOLVE(ReleaseComputeQueue);
    RESOLVE(QueryDecoderMemoryInfo); RESOLVE(CreateDecoder); RESOLVE(DeleteDecoder);
    RESOLVE(Decode); RESOLVE(Flush); RESOLVE(GetPictureInfo);
#undef RESOLVE
    uint8_t *reference = malloc(PICTURE_BYTES);
    if (!reference) return -130;
    rc = read_asset("small.yuv", reference, PICTURE_BYTES);
    if (rc || hash_bytes(reference, PICTURE_BYTES) != reference_hash) { free(reference); return -131; }
    diag_log("REFERENCE PASS: packaged I420 hash=%016llx; no software decoder in process", (unsigned long long)reference_hash);
    OrbisVideodec2ComputeMemoryInfo cm = { .thisSize = sizeof(cm) };
    NATIVE(rc, "QueryComputeMemoryInfo", s->QueryComputeMemoryInfo(&cm));
    if (rc) { free(reference); return rc; }
    diag_log("COMPUTE MEMORY size=%zu bytes=%zu pointer=%p", cm.thisSize, cm.cpuGpuMemorySize, cm.pCpuGpuMemory);
    if (cm.thisSize != sizeof(cm)) { free(reference); return -136; }
    rc = allocate(&s->compute, cm.cpuGpuMemorySize, 0x4000, 0);
    if (rc) { free(reference); return rc; }
    cm.pCpuGpuMemory = s->compute.address;
    OrbisVideodec2ComputeConfigInfo cc = { .thisSize = sizeof(cc), .computePipeId = 0, .computeQueueId = 0 };
    NATIVE(rc, "AllocateComputeQueue", s->AllocateComputeQueue(&cc, &cm, &s->queue));
    if (rc || !s->queue) { free(reference); return rc ? rc : -132; }
    diag_log("QUEUE PASS handle=%p", s->queue);
    OrbisVideodec2DecoderConfigInfo cfg = { .thisSize = sizeof(cfg), .resourceType = 1, .codecType = 1,
        .profile = 66, .maxLevel = 30, .maxFrameWidth = WIDTH, .maxFrameHeight = HEIGHT,
        .maxDpbFrameCount = 4, .decodePipelineDepth = 1, .computeQueue = s->queue,
        .cpuAffinityMask = 0x3f, .cpuThreadPriority = 700, .optimizeProgressiveVideo = true };
    OrbisVideodec2DecoderMemoryInfo mem = { .thisSize = sizeof(mem) };
    diag_log("DECODER ARGS size=72 resource=1 AVC=1 profile=66 level=30 max=640x368 DPB=4 pipeline=1 affinity=0x3f priority=700 optimize=1 check=0 queue=%p", cfg.computeQueue);
    NATIVE(rc, "QueryDecoderMemoryInfo", s->QueryDecoderMemoryInfo(&cfg, &mem));
    if (rc) goto cleanup;
    diag_log("DECODER MEMORY size=%zu CPU=%zu GPU=%zu shared=%zu frame=%zu align=%u",
        mem.thisSize, mem.cpuMemorySize, mem.gpuMemorySize, mem.cpuGpuMemorySize, mem.maxFrameBufferSize, mem.frameBufferAlignment);
    if (mem.thisSize != sizeof(mem) || mem.cpuMemorySize > MAX_BLOCK || mem.gpuMemorySize > MAX_BLOCK ||
        mem.cpuGpuMemorySize > MAX_BLOCK || mem.maxFrameBufferSize < PICTURE_BYTES + sizeof(PictureInfo) ||
        mem.maxFrameBufferSize > MAX_BLOCK / RING || mem.frameBufferAlignment > 0x200000 ||
        (mem.frameBufferAlignment & (mem.frameBufferAlignment - 1))) { rc = -133; goto cleanup; }
    s->frame_size = mem.maxFrameBufferSize;
#define BLOCK(field, bytes, align, type) do { \
    if (!diag_log("BLOCK " #field " bytes=%zu align=%zu type=%d", (size_t)(bytes), (size_t)(align), type)) return -9000; \
    if ((bytes) && (rc = allocate(&s->field, bytes, align, type))) goto cleanup; \
} while (0)
    BLOCK(cpu, mem.cpuMemorySize, 0x4000, 0);
    BLOCK(gpu, mem.gpuMemorySize, 0x4000, 3);
    BLOCK(shared, mem.cpuGpuMemorySize, 0x4000, 0);
    mem.pCpuMemory = s->cpu.address; mem.pGpuMemory = s->gpu.address; mem.pCpuGpuMemory = s->shared.address;
    for (unsigned i = 0; i < RING; ++i) {
        diag_log("BLOCK output[%u] capacity=%zu type=3", i, s->frame_size);
        rc = allocate(&s->output[i], s->frame_size, mem.frameBufferAlignment, 3);
        if (rc) goto cleanup;
    }
    BLOCK(input, AU_BYTES, 0x4000, 0);
#undef BLOCK
    rc = read_asset("small.h264", s->input.address, AU_BYTES);
    if (rc) goto cleanup;
    if (hash_bytes(s->input.address, AU_BYTES) != 0x41dff4fb3f0b9e9aULL) { rc = -135; goto cleanup; }
    diag_log("INPUT PASS: exact packaged Annex-B AU hash=41dff4fb3f0b9e9a");
    NATIVE(rc, "CreateDecoder", s->CreateDecoder(&cfg, &mem, &s->decoder));
    /* Failed native creation may leave partially owned memory even with a NULL
     * handle. Retain it until process exit rather than guess about ownership. */
    if (rc || !s->decoder) { free(reference); return rc ? rc : -134; }
    diag_log("DECODER PASS handle=%p", s->decoder);
    rc = decode_small(s, reference);
cleanup:
    free(reference);
    if (!log_ok) return -9000;
    int cleanup = stop_decoder(s);
    if (cleanup) { diag_log("CLEANUP FAIL rc=%d; remaining native allocations retained for process exit", cleanup); return cleanup; }
    return rc;
}

static int experiment_picture(void) {
    int rc;
    OrbisKernelSwVersion version = { .Size = sizeof(version) };
    NATIVE(rc, "sceKernelGetSystemSwVersion", sceKernelGetSystemSwVersion(&version));
    if (rc) return rc;
    diag_log("firmware raw=0x%08x pointer=%zu size_t=%zu off_t=%zu", version.Version, sizeof(void *), sizeof(size_t), sizeof(off_t));
    dump_modules("process entry", NULL);
    if (!diag_log("CASE picture-2 FIXED thread=main display=piglet gnm=1 modules=fix2 decoder=H264-small; V7-HWDIAG-case.txt intentionally ignored")) return -9000;
    rc = piglet_control_open(); if (rc) return rc;
    rc = module_by_name("libSceGnmDriver"); if (rc < 0) return rc;
    return run_decoder();
}

int main(void) {
    if (start_log()) {
        int rc = experiment_picture();
        diag_log("RESULT %s rc=%d; one 640x368 H264 picture; no retry, no 1080p, no V7 integration", rc ? "FAIL" : "PASS", rc);
        /* Match the clean Piglet lifecycle and validate the loaded exit service
         * instead of relying only on a static import (headless omission). */
        int h = module_by_name("libSceSystemService");
        int (*exit_app)(const char *, const char **);
        if (h >= 0 && !symbol(h, "sceSystemServiceLoadExec", &exit_app) && diag_before("sceSystemServiceLoadExec(exit)")) {
            rc = exit_app("exit", NULL);
            diag_after("sceSystemServiceLoadExec(exit)", rc);
            diag_log("EXIT RETURNED rc=%d; close this diagnostic from the PS4 system menu", rc);
        }
    }
#ifdef HWDIAG_HOST_TEST
    _Exit(log_ok ? 99 : 98);
#endif
    for (;;) { __asm__ volatile("pause"); }
}
