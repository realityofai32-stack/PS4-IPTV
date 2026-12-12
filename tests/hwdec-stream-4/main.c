/* SPDX-License-Identifier: GPL-3.0-only
 * Sustained isolated H.264 movie diagnostic, stream-4. XCloud4's GPL native sequence,
 * successful HWDG00002 initialization, checked picture metadata and reference.
 * No V7 player, mpv, FFmpeg or rendering loop is linked.
 */
#include "runtime.inc"
#include "picture_abi.h"
#include <stdlib.h>

#ifdef HWDIAG_HOST_TEST
#include "host_case.h"
uint64_t sceKernelGetProcessTime(void);
#else
#include "case.h"
#endif
#include "digest.h"
enum { WIDTH=CASE_WIDTH, HEIGHT=CASE_HEIGHT, RING=8, AU_BYTES=CASE_AU_BYTES, PICTURE_BYTES=WIDTH*HEIGHT*3/2 };
static char artifact_label[80];
static uint64_t submitted_us[CASE_COUNT*CASE_PASSES]; /* measurement state, outside main stack */
static int metadata_only;
static unsigned target_frames=CASE_COUNT*CASE_PASSES;
static const char *phase_name="correctness";
static uint64_t decode_samples[CASE_COUNT*CASE_PASSES],latency_samples[CASE_COUNT*CASE_PASSES];
static int compare_us(const void *a,const void *b){
    uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;return (x>y)-(x<y);
}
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
    unsigned held[RING], pictures, submitted, layouts, idr_notes, sps_omitted, out_of_order, last_display;
    unsigned char seen[CASE_COUNT*CASE_PASSES];
    uint8_t *visible;
    uint64_t returned_us;
    uint64_t decode_us, decode_max_us, flush_us;
    unsigned decode_calls, flush_calls;
    uint64_t copy_us, hash_us, metadata_us, begin_us, io_start_us, io_start_batches;
    const char *last_operation;
    unsigned last_call;
} Decoder;

/* Console limits are fixed. Host-only overrides make timeout paths testable. */
static uint64_t time_budget(const char *test_name,uint64_t fallback){
#ifdef HWDIAG_HOST_TEST
    const char *value=getenv(test_name);if(value && *value)return strtoull(value,NULL,10);
#endif
    return fallback;
}
static int timeout_record(Decoder *s,const char *phase,int code){
    stream_quiet=0;
    diag_log("TIMEOUT phase=%s verified=%u submitted=%u elapsed_us=%llu; cooperative stop, no SDK cancellation",phase,s->pictures,s->submitted,
        (unsigned long long)(sceKernelGetProcessTime()-s->begin_us));
    diag_flush();return code;
}
static int progress_record(Decoder *s){
    uint64_t elapsed=sceKernelGetProcessTime()-s->begin_us;
    uint64_t eta=s->pictures ? elapsed*(target_frames-s->pictures)/s->pictures : 0;
    int quiet=stream_quiet;stream_quiet=0;
    if(!diag_log("PROGRESS phase=%s pixel_SHA256=%d verified=%u/%u submitted=%u elapsed_us=%llu remaining_estimate_us=%llu decode_us=%llu metadata_us=%llu copy_us=%llu sha256_us=%llu logging_io_us=%llu durable_writes=%llu",
        phase_name,!metadata_only,s->pictures,target_frames,s->submitted,(unsigned long long)elapsed,(unsigned long long)eta,
        (unsigned long long)s->decode_us,(unsigned long long)s->metadata_us,(unsigned long long)s->copy_us,
        (unsigned long long)s->hash_us,(unsigned long long)(log_io_us-s->io_start_us),
        (unsigned long long)(log_write_batches-s->io_start_batches)))return -9000;
    int rc=diag_flush()?0:-9000;stream_quiet=quiet;return rc;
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
    snprintf(path, sizeof(path), "%s/%s.%s", root, log_name, artifact_label);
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
    if (!rc) diag_log("PICTURE SAVED %s (visible I420 1920x1080, %u bytes)", path, PICTURE_BYTES);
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

/* Clock reads are measurement bookkeeping, like the logger's own IO; they
 * sit inside the durable native-call BEFORE/AFTER envelope. No extra fsync is
 * inserted into the measured interval. Durations measure synchronous API call
 * time, not GPU utilization or presentation latency. */
static int timed_video_call(Decoder *s,const OrbisVideodec2InputData *in,
    OrbisVideodec2FrameBuffer *f,OrbisVideodec2OutputInfo *o,unsigned call){
    const char *op=in ? "Decode" : "Flush";
    s->last_operation=op;s->last_call=call;
    if(!diag_before(op))return -9000;
    uint64_t start=sceKernelGetProcessTime();
    if(in)submitted_us[call]=start;
    int rc=in ? s->Decode(s->decoder,in,f,o) : s->Flush(s->decoder,f,o);
    uint64_t end=sceKernelGetProcessTime();s->returned_us=end;
    if(!diag_after(op,rc))return -9000;
    if(end<start)return -229;
    uint64_t us=end-start;
    if(in){decode_samples[s->decode_calls]=us;s->decode_calls++;s->decode_us+=us;if(us>s->decode_max_us)s->decode_max_us=us;}
    else{s->flush_calls++;s->flush_us+=us;}
    if(!diag_log("CALL TIMING operation=%s call=%u us=%llu",op,call,(unsigned long long)us))return -9000;
    if(us>time_budget("HWDIAG_TEST_API_LIMIT_US",10000000ULL))return timeout_record(s,op,-231);
    return rc;
}

static int take_picture(Decoder *s, const OrbisVideodec2OutputInfo *o, int offered, const uint8_t *unused) {
    if (!o->isValid) return 0;
    s->last_operation="output validation";
    if(!diag_log("OUTPUT RAW valid=%d error=%d count=%u codec=%u width=%u height=%u pitch=%u ptr=%p bytes=%zu",
        o->isValid,o->isErrorFrame,o->pictureCount,o->codecType,o->frameWidth,o->frameHeight,o->framePitch,o->pFrameBuffer,o->frameBufferSize))return -9000;
    int slot = -1;
    for (unsigned i=0;i<RING;i++) if ((s->held[i] || (int)i==offered) && o->pFrameBuffer==s->output[i].address) slot=(int)i;
    if (slot<0 || o->isErrorFrame || o->pictureCount!=1 || o->codecType!=1 || o->thisSize!=48 ||
        o->frameWidth!=WIDTH || (o->frameHeight!=HEIGHT && o->frameHeight!=CASE_CODED_HEIGHT) ||
        o->framePitch<WIDTH || o->framePitch>8192 || (o->framePitch&1) ||
        o->frameBufferSize<PICTURE_BYTES || o->frameBufferSize>s->frame_size || s->output[slot].size<sizeof(PictureInfo) ||
        o->frameBufferSize>s->output[slot].size-sizeof(PictureInfo)) return -210;
    _Alignas(16) struct { PictureInfo info; uint8_t guard[32]; } metadata={0};
    memset(metadata.guard,0xa5,sizeof(metadata.guard));metadata.info.this_size=sizeof(PictureInfo);
    int rc;
    s->last_operation="GetPictureInfo";
    if(!diag_before("GetPictureInfo"))return -9000;
    uint64_t meta_start=sceKernelGetProcessTime();
    rc=s->GetPictureInfo(o,&metadata.info,NULL);
    uint64_t meta_elapsed=sceKernelGetProcessTime()-meta_start;s->metadata_us+=meta_elapsed;
    if(!diag_after("GetPictureInfo",rc))return -9000;
    if(meta_elapsed>time_budget("HWDIAG_TEST_API_LIMIT_US",10000000ULL))return timeout_record(s,"GetPictureInfo",-232);
    if(rc) return rc;
    s->last_operation="metadata validation";
    for(unsigned i=0;i<sizeof(metadata.guard);i++) if(metadata.guard[i]!=0xa5)return -211;
    const PictureInfo *p=&metadata.info;
    if(!diag_log("METADATA size=%llu valid=%d attachment=%llu pts=%llu dts=%llu profile=%u level=%u mbs=%ux%u progressive=%u field=%u IDR=%u",
        (unsigned long long)p->this_size,p->is_valid,(unsigned long long)p->attached_data,
        (unsigned long long)p->pts_data,(unsigned long long)p->dts_data,p->profile_idc,p->level_idc,
        p->pic_width_in_mbs_minus1+1,p->pic_height_in_map_units_minus1+1,p->frame_mbs_only_flag,p->field_pic_flag,p->idr_pictureflag))return -9000;
    if(!p->is_valid || p->this_size!=sizeof(PictureInfo) || p->attached_data<1 ||
       p->attached_data>CASE_COUNT*CASE_PASSES) return -212;
    unsigned id=(unsigned)p->attached_data-1, epoch=id/CASE_COUNT, packet=id%CASE_COUNT;
    const CasePacket *cp=&case_packets[packet];
    uint64_t pts=90000+epoch*CASE_DURATION+cp->pts,dts=90000+epoch*CASE_DURATION+cp->dts;
    if(s->seen[id] || id>=s->submitted)return -213;
    if(s->returned_us<submitted_us[id])return -229;
    if(!diag_log("FRAME LATENCY id=%u input_to_return_us=%llu subsequent_submits=%u (includes instrumented gaps; not display latency)",
        id,(unsigned long long)(s->returned_us-submitted_us[id]),s->submitted-1-id))return -9000;
    int metadata_error=0;
    if(p->pts_data!=pts || p->dts_data!=dts ||
       (p->profile_idc && p->profile_idc!=100) || (p->level_idc && p->level_idc!=41) ||
       (p->pic_width_in_mbs_minus1 && p->pic_width_in_mbs_minus1!=WIDTH/16-1) ||
       (p->pic_height_in_map_units_minus1 && p->pic_height_in_map_units_minus1!=CASE_CODED_HEIGHT/16-1) || p->field_pic_flag) metadata_error=-213;
    /* SPS syntax is independently verified from the immutable stream. Missing
     * optional SPS fields on non-SPS pictures cannot override that evidence;
     * contradictory populated fields and missing frame timestamps still fail. */
    if(!p->profile_idc || !p->level_idc || !p->pic_width_in_mbs_minus1 || !p->pic_height_in_map_units_minus1 || !p->frame_mbs_only_flag)s->sps_omitted++;
    if(!diag_log("OUTPUT id=%u display=%u pts=%llu dts=%llu size=%zu %ux%u pitch=%u native_IDR=%u bitstream_IDR=%u crop=%u [%u,%u,%u,%u] colour=%u/%u/%u fullrange=%u",
       id,epoch*CASE_COUNT+cp->display,(unsigned long long)p->pts_data,(unsigned long long)p->dts_data,
       o->frameBufferSize,o->frameWidth,o->frameHeight,o->framePitch,p->idr_pictureflag,cp->idr,
       p->frame_cropping_flag,p->frame_crop_left_offset,p->frame_crop_right_offset,p->frame_crop_top_offset,
       p->frame_crop_bottom_offset,p->colour_primaries,p->transfer_characteristics,p->matrix_coefficients,p->video_full_range_flag))return -9000;
    if((unsigned)(p->idr_pictureflag!=0)!=cp->idr)s->idr_notes++;
    latency_samples[s->pictures]=s->returned_us-submitted_us[id];
    if(p->video_signal_type_present_flag && p->video_full_range_flag)metadata_error=-218;
    if(p->colour_description_present_flag && (p->colour_primaries!=1 || p->transfer_characteristics!=1 || p->matrix_coefficients!=1))metadata_error=-219;
    /* Physical 13.02 reports crop offsets in pixels: 1088-1080=8.
     * Raw H.264 SPS syntax uses 4 chroma units; do not compare those units. */
    if(p->frame_cropping_flag && (p->frame_crop_left_offset || p->frame_crop_right_offset || p->frame_crop_top_offset || p->frame_crop_bottom_offset!=(CASE_CODED_HEIGHT-HEIGHT)))metadata_error=-228;
    unsigned display=epoch*CASE_COUNT+cp->display;
    if(display!=s->pictures)return -233;
    if(metadata_only){
        if(metadata_error)return metadata_error;
        s->last_display=display;s->seen[id]=1;s->pictures++;s->held[slot]=0;return 1;
    }
    int save_done=0;
    unsigned matches=0,last_candidate=0; uint8_t actual[32];char hex[65];
    const unsigned rows[2]={CASE_CODED_HEIGHT,HEIGHT};
    if(!diag_before("copy and SHA256 visible NV12/I420"))return -9000;
    s->last_operation="pixel copy/SHA256 validation";
    for(unsigned c=0;c<2;c++) if(s->layouts&(1u<<c)){
        size_t uv=(size_t)o->framePitch*rows[c];
        if(uv+(size_t)o->framePitch*HEIGHT/2>o->frameBufferSize)continue;
        uint64_t copy_start=sceKernelGetProcessTime();
        const uint8_t *y=o->pFrameBuffer,*chroma=y+uv;
        uint8_t *u=s->visible+WIDTH*HEIGHT,*v=u+WIDTH*HEIGHT/4;
        for(unsigned row=0;row<HEIGHT;row++)memcpy(s->visible+(size_t)row*WIDTH,y+(size_t)row*o->framePitch,WIDTH);
        for(unsigned row=0;row<HEIGHT/2;row++)for(unsigned x=0;x<WIDTH/2;x++){
            u[row*(WIDTH/2)+x]=chroma[(size_t)row*o->framePitch+2*x];
            v[row*(WIDTH/2)+x]=chroma[(size_t)row*o->framePitch+2*x+1];
        }
        uint64_t copy_end=sceKernelGetProcessTime();s->copy_us+=copy_end-copy_start;
        last_candidate=c;
        if(digest(s->visible,PICTURE_BYTES,actual))return -214;
        s->hash_us+=sceKernelGetProcessTime()-copy_end;
        to_hex(actual,hex);
        if(!diag_log("FRAME SHA256 id=%u storage_rows=%u sha256=%s reference_match=%d",id,rows[c],hex,!memcmp(actual,cp->sha,32)))return -9000;
        if(!memcmp(actual,cp->sha,32))matches|=1u<<c;
        /* Preserve actual first/last output, and each bounded mismatch candidate.
         * No opaque SDK/private buffer tail is exported. */
        if(!save_done && (matches&(1u<<c)) && (metadata_error || !s->pictures || s->pictures+1==target_frames)){
            save_done=1;
            snprintf(artifact_label,sizeof(artifact_label),"frame%06u-1920x1080.yuv",id+1);
            if(save_picture_at(data_dir,s->visible))return -215;
            if(usb_root[0] && save_picture_at(usb_root,s->visible))return -216;
        }
    }
    s->layouts&=matches;
    if(!diag_after("copy and SHA256 visible NV12/I420",matches?0:-217))return -9000;
    if(!matches){
        snprintf(artifact_label,sizeof(artifact_label),"mismatch%06u-storage%u-1920x1080.yuv",id+1,rows[last_candidate]);
        save_picture_at(data_dir,s->visible);
        if(usb_root[0])save_picture_at(usb_root,s->visible);
        return -217;
    }
    if(metadata_error){diag_log("METADATA FAIL rc=%d; matching actual pixels were preserved",metadata_error);return metadata_error;}
    if(s->pictures && display<s->last_display)s->out_of_order++;
    s->last_display=display;s->seen[id]=1;s->pictures++;s->held[slot]=0;
    return 1;
}

static int decode_stream(Decoder *s,const uint8_t *unused){
    if(!metadata_only){s->visible=malloc(PICTURE_BYTES);if(!s->visible)return -220;}
    s->layouts=3;
    uint64_t begin,end;int rc;
    NATIVE(begin,"sceKernelGetProcessTime(start)",sceKernelGetProcessTime());
    s->begin_us=begin;s->io_start_us=log_io_us;s->io_start_batches=log_write_batches;
    diag_log("PHASE BEGIN name=%s target=%u pixel_SHA256=%d; native ABI/profile/memory unchanged",phase_name,target_frames,!metadata_only);
    diag_log("RUN LIMIT cooperative_us=120000000 API_return_overrun_us=10000000; synchronous blocked calls cannot be safely cancelled");
    diag_flush();
    for(unsigned call=0;call<target_frames+RING+4;call++){
        if(sceKernelGetProcessTime()-begin>=time_budget("HWDIAG_TEST_RUN_LIMIT_US",120000000ULL))return timeout_record(s,"whole-run",-230);
        if(metadata_only && call<target_frames && call%24==0){
            stream_quiet=0;
            diag_log("BATCH BEGIN phase=%s next_input=%u pictures_completed=%u count_max=24; sustained native-call breadcrumbs are batch-granular",phase_name,call,s->pictures);
            if(!diag_flush())return -9000;
        }
        stream_quiet=metadata_only && call<target_frames;
        int slot=-1;for(unsigned i=0;i<RING;i++)if(!s->held[i]){slot=(int)i;break;}
        if(slot<0)return -221;
        OrbisVideodec2FrameBuffer f={.thisSize=sizeof(f),.pFrameBuffer=s->output[slot].address,.frameBufferSize=s->frame_size};
        OrbisVideodec2OutputInfo o={.thisSize=sizeof(o)};
        if(call<target_frames){
            unsigned epoch=call/CASE_COUNT;const CasePacket *cp=&case_packets[call%CASE_COUNT];
            OrbisVideodec2InputData in={.thisSize=sizeof(in),.pAuData=(uint8_t*)s->input.address+cp->offset,
                .auSize=cp->size,.ptsData=90000+epoch*CASE_DURATION+cp->pts,
                .dtsData=90000+epoch*CASE_DURATION+cp->dts,.attachedData=call+1};
            if(!diag_log("SUBMIT id=%u slot=%d AU=%u pts=%llu dts=%llu",call,slot,cp->size,
                (unsigned long long)in.ptsData,(unsigned long long)in.dtsData))return -9000;
            s->submitted++;
            rc=timed_video_call(s,&in,&f,&o,call);
        }else{rc=timed_video_call(s,NULL,&f,&o,call);}
        if(!diag_log("SUBMIT RESULT call=%u rc=0x%08x accepted=%d valid=%d slot=%d",call,(unsigned)rc,f.isAccepted,o.isValid,slot))return -9000;
        if(f.isAccepted)s->held[slot]=1;
        if(rc)return rc;
        int got=take_picture(s,&o,slot,NULL);if(got<0)return got;
        if(s->pictures && (s->pictures%24==0 || s->pictures==target_frames)){
            int status=progress_record(s);if(status)return status;
        }
        if(s->pictures==target_frames){
            stream_quiet=0;
            if(s->submitted!=target_frames)return -222;
            for(unsigned i=0;i<target_frames;i++)if(!s->seen[i])return -223;
            /* Accounted-for outputs are necessary but also observe an empty
             * Flush before teardown. Any additional picture is unexpected. */
            int drain_slot=-1;for(unsigned i=0;i<RING;i++)if(!s->held[i]){drain_slot=(int)i;break;}
            if(drain_slot<0)return -221;
            OrbisVideodec2FrameBuffer drain={.thisSize=sizeof(drain),.pFrameBuffer=s->output[drain_slot].address,.frameBufferSize=s->frame_size};
            OrbisVideodec2OutputInfo drained={.thisSize=sizeof(drained)};
            rc=timed_video_call(s,NULL,&drain,&drained,call+1);
            if(rc)return rc;
            if(drained.isValid)return -235;
            if(!diag_log("FLUSH DRAIN PASS phase=%s empty_output=1 frames=%u",phase_name,s->pictures) || !diag_flush())return -9000;
            NATIVE(end,"sceKernelGetProcessTime(end)",sceKernelGetProcessTime());
            diag_log("STREAM PASS frames=%u submitted=%u layout_mask=%u IDR_advisories=%u optional_SPS_omissions=%u output_order_decreases=%u elapsed_us=%llu",
                s->pictures,s->submitted,s->layouts,s->idr_notes,s->sps_omitted,s->out_of_order,(unsigned long long)(end-begin));
            diag_log("CALL TIMING SUMMARY decode_calls=%u decode_total_us=%llu decode_max_us=%llu flush_calls=%u flush_total_us=%llu (API intervals exclude diagnostic IO)",
                s->decode_calls,(unsigned long long)s->decode_us,(unsigned long long)s->decode_max_us,
                s->flush_calls,(unsigned long long)s->flush_us);
            qsort(decode_samples,s->decode_calls,sizeof(uint64_t),compare_us);
            qsort(latency_samples,s->pictures,sizeof(uint64_t),compare_us);
            diag_log("PHASE PASS name=%s frames=%u pixel_SHA256=%d elapsed_us=%llu decode_mean_us=%llu decode_p95_us=%llu decode_max_us=%llu input_to_return_p95_us=%llu input_to_return_max_us=%llu; throughput includes loop instrumentation, no presentation or software fallback",
                phase_name,s->pictures,!metadata_only,(unsigned long long)(end-begin),
                (unsigned long long)(s->decode_us/s->decode_calls),
                (unsigned long long)decode_samples[(s->decode_calls-1)*95/100],(unsigned long long)s->decode_max_us,
                (unsigned long long)latency_samples[(s->pictures-1)*95/100],(unsigned long long)latency_samples[s->pictures-1]);
            if(!diag_flush())return -9000;
            free(s->visible);s->visible=NULL;return 0;
        }
    }
    return -224;
}

static int run_decoder(void) {
    int rc; Decoder state = {0}; Decoder *s = &state;
    static int decoder_modules_loaded;
    if(!decoder_modules_loaded){
    NATIVE(rc, "sceSysmoduleLoadModuleInternal(VdecCore 0x80000015)", (int32_t)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VDECCORE));
    if (rc) return rc;
    NATIVE(rc, "sceSysmoduleLoadModule(Vdecwrap 0xD0)", sceSysmoduleLoadModule(ORBIS_SYSMODULE_VDECWRAP));
    if (rc) return rc;
    NATIVE(rc, "sceSysmoduleLoadModule(Videodec2 0xCF)", sceSysmoduleLoadModule(ORBIS_SYSMODULE_VIDEODEC2));
    if (rc) return rc;
    decoder_modules_loaded=1;
    }
    int handle = dump_modules("after decoder modules", "libSceVideodec2");
    if (handle < 0) return -1;
#define RESOLVE(field) do { if (symbol(handle, "sceVideodec2" #field, &s->field)) return -1; } while (0)
    RESOLVE(QueryComputeMemoryInfo); RESOLVE(AllocateComputeQueue); RESOLVE(ReleaseComputeQueue);
    RESOLVE(QueryDecoderMemoryInfo); RESOLVE(CreateDecoder); RESOLVE(DeleteDecoder);
    RESOLVE(Decode); RESOLVE(Flush); RESOLVE(GetPictureInfo);
#undef RESOLVE
    uint8_t *reference = NULL;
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
        .profile = 100, .maxLevel = 41, .maxFrameWidth = WIDTH, .maxFrameHeight = CASE_CODED_HEIGHT,
        .maxDpbFrameCount = 4, .decodePipelineDepth = 1, .computeQueue = s->queue,
        .cpuAffinityMask = 0x3f, .cpuThreadPriority = 700, .optimizeProgressiveVideo = true };
    OrbisVideodec2DecoderMemoryInfo mem = { .thisSize = sizeof(mem) };
    diag_log("DECODER ARGS size=72 resource=1 AVC=1 profile=100 level=41 max=1920x1088 DPB=4 pipeline=1 affinity=0x3f priority=700 optimize=1 check=0 queue=%p", cfg.computeQueue);
    NATIVE(rc, "QueryDecoderMemoryInfo", s->QueryDecoderMemoryInfo(&cfg, &mem));
    if (rc) goto cleanup;
    diag_log("DECODER MEMORY size=%zu CPU=%zu GPU=%zu shared=%zu frame=%zu align=%u",
        mem.thisSize, mem.cpuMemorySize, mem.gpuMemorySize, mem.cpuGpuMemorySize, mem.maxFrameBufferSize, mem.frameBufferAlignment);
    if (mem.thisSize != sizeof(mem) || mem.cpuMemorySize > MAX_BLOCK || mem.gpuMemorySize > MAX_BLOCK ||
        mem.cpuGpuMemorySize > MAX_BLOCK || mem.maxFrameBufferSize < PICTURE_BYTES + sizeof(PictureInfo) ||
        mem.maxFrameBufferSize > MAX_BLOCK / RING || mem.frameBufferAlignment > 0x200000 ||
        (mem.frameBufferAlignment & (mem.frameBufferAlignment - 1))) { rc = -133; goto cleanup; }
    uint64_t total=s->compute.size+mem.cpuMemorySize+mem.gpuMemorySize+mem.cpuGpuMemorySize+
        (uint64_t)RING*(mem.maxFrameBufferSize+sizeof(PictureInfo)+0x200000)+AU_BYTES+0x10000;
    diag_log("DIRECT MEMORY BUDGET conservative_bytes=%llu ceiling=201326592",(unsigned long long)total);
    if(total>192u*1024*1024){rc=-227;goto cleanup;}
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
        rc = allocate(&s->output[i], s->frame_size + sizeof(PictureInfo), mem.frameBufferAlignment, 3);
        if (rc) goto cleanup;
    }
    BLOCK(input, AU_BYTES, 0x4000, 0);
#undef BLOCK
    rc = read_asset("movie24.h264", s->input.address, AU_BYTES);
    if (rc) goto cleanup;
    uint8_t sha[32]; char hex[65];
    if (digest(s->input.address, AU_BYTES, sha)) { rc = -135; goto cleanup; }
    to_hex(sha,hex); if (strcmp(hex,CASE_HASH)) { rc = -136; goto cleanup; }
    diag_log("INPUT PASS immutable movie corpus SHA256=%s",hex);
    NATIVE(rc, "CreateDecoder", s->CreateDecoder(&cfg, &mem, &s->decoder));
    /* Failed native creation may leave partially owned memory even with a NULL
     * handle. Retain it until process exit rather than guess about ownership. */
    if (rc || !s->decoder) { free(reference); return rc ? rc : -134; }
    diag_log("DECODER PASS handle=%p", s->decoder);
    rc = decode_stream(s, reference);
cleanup:
    stream_quiet=0;
    diag_log("PHASE END name=%s rc=%d submitted=%u pictures=%u last_display=%u last_operation=%s last_call=%u; begin native cleanup",phase_name,rc,s->submitted,s->pictures,s->last_display,s->last_operation?s->last_operation:"setup",s->last_call);
    if(!diag_flush())return -9000;
    free(reference);
    free(s->visible); s->visible=NULL;
    if (!log_ok) return -9000;
    int cleanup = stop_decoder(s);
    if (cleanup) { diag_log("CLEANUP FAIL rc=%d; remaining native allocations retained for process exit", cleanup); return cleanup; }
    return rc;
}

static int experiment_stream(void) {
    int rc;
    OrbisKernelSwVersion version = { .Size = sizeof(version) };
    NATIVE(rc, "sceKernelGetSystemSwVersion", sceKernelGetSystemSwVersion(&version));
    if (rc) return rc;
    diag_log("firmware raw=0x%08x pointer=%zu size_t=%zu off_t=%zu", version.Version, sizeof(void *), sizeof(size_t), sizeof(off_t));
    dump_modules("process entry", NULL);
    if (!diag_log("CASE stream-4 thread=main display=piglet gnm=1 modules=fix2 decoder=H264-1080p24-High-DPB4-B3; separate pixel/throughput modes; V7-HWDIAG-case.txt intentionally ignored")) return -9000;
    uint8_t check[32];char check_hex[65];
    if(digest("abc",3,check))return -225;
    to_hex(check,check_hex);
    if(strcmp(check_hex,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"))return -226;
    rc = piglet_control_open(); if (rc) return rc;
    rc = module_by_name("libSceGnmDriver"); if (rc < 0) return rc;
    if(recovered_prior_summary || recovered_new_trace){
        diag_log("RECOVERY ONLY: fuller internal evidence or prior complete summary recovered; no new decoder attempt; PC verification required");
        diag_flush();return 2;
    }
    char mode[64]="mode=validate";
#ifdef HWDIAG_HOST_TEST
    const char *test_mode=getenv("HWDIAG_TEST_MODE");
    if(test_mode && *test_mode)snprintf(mode,sizeof(mode),"mode=%s",test_mode);
#endif
    if(usb_root[0]){
        char path[256];snprintf(path,sizeof(path),"%s/V7-HWDIAG-STREAM-4.txt",usb_root);
        int fd;NATIVE(fd,"sceKernelOpen(stream-4 mode)",sceKernelOpen(path,O_RDONLY,0));
        if(fd>=0){
            int64_t got;NATIVE(got,"sceKernelRead(stream-4 mode)",(int64_t)sceKernelRead(fd,mode,sizeof(mode)-1));
            int close_rc;NATIVE(close_rc,"sceKernelClose(stream-4 mode)",sceKernelClose(fd));
            if(got<=0 || got>=(int64_t)sizeof(mode)-1 || close_rc)return -234;
            mode[got]=0;while(got>0 && (mode[got-1]=='\n' || mode[got-1]=='\r'))mode[--got]=0;
        }
    }
    int validate=!strcmp(mode,"mode=validate"),shutdown=!strcmp(mode,"mode=shutdown"),throughput=!strcmp(mode,"mode=throughput");
    if(!validate && !shutdown && !throughput){diag_log("INVALID MODE %s; decoder not started",mode);return -234;}
    diag_log("TEST MODE %s; correctness and sustained timing are separate decoder lifetimes",mode);diag_flush();
    if(!throughput){
        metadata_only=0;phase_name="correctness-shutdown";
        /* End before the next IDR: a complete closed GOP, with B frames, so
         * Flush can return every expected display picture before teardown. */
        target_frames=CASE_COUNT;
        for(unsigned i=1;i<CASE_COUNT;i++)if(case_packets[i].idr){target_frames=i;break;}
        rc=run_decoder();if(rc || shutdown)return rc;
    }
    metadata_only=1;target_frames=CASE_COUNT*CASE_PASSES;phase_name="sustained-metadata";
    return run_decoder();
}

int main(void) {
    if (start_log()) {
        int rc = experiment_stream();
        if(rc==2 && (recovered_prior_summary || recovered_new_trace))diag_log("RESULT RECOVERY_ONLY; recovered internal evidence needs PC review; no new decoder attempt");
        else diag_log("RESULT %s rc=%d; isolated 1080p24 movie stream; no retry, no V7 integration", rc ? "FAIL" : "PASS", rc);
        diag_flush();
        if(!log_ok)_Exit(98);
        diag_log("SHUTDOWN READY rc=%d; native experiment ended; normal app closure still requires physical observation",rc);
        if(!diag_flush())_Exit(98);
        /* Match the clean Piglet lifecycle and validate the loaded exit service
         * instead of relying only on a static import (headless omission). */
        int h = module_by_name("libSceSystemService");
        int (*exit_app)(const char *, const char **);
        if (h >= 0 && !symbol(h, "sceSystemServiceLoadExec", &exit_app) && diag_before("sceSystemServiceLoadExec(exit)")) {
            rc = exit_app("exit", NULL);
            diag_after("sceSystemServiceLoadExec(exit)", rc);
            diag_log("EXIT RETURNED rc=%d; normal process-termination fallback (no infinite wait)",rc);
            diag_flush();_Exit(97);
        }
    }
    if(log_ok){diag_log("EXIT PREPARATION FAILED; process-termination fallback");diag_flush();}
    _Exit(log_ok ? 96 : 98);
}
