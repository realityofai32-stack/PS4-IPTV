/* SPDX-License-Identifier: GPL-3.0-only
 * Isolated resumable validation suite, based on physically passing STREAM-4.
 * XCloud4 native sequence, independent pixel oracles and optional render tests.
 * No V7 player, mpv or FFmpeg software decoder is linked.
 */
#include "runtime.inc"
#include "picture_abi.h"
#include <stdlib.h>
#include <time.h>
#include <sys/resource.h>
#include <stdatomic.h>
#include "ui.h"
#include "journal.h"
#include "native_extra.h"
#define OrbisVideodec2OutputInfo SuiteOutput
#include "dataset.h"
#include "digest.h"

#ifdef HWDIAG_HOST_TEST
#include "host_suite_assets.h"
#else
#include "suite_assets.h"
#endif
const SuiteAsset *active_asset;
unsigned packet_start,packet_count,display_start;
#define WIDTH CASE_WIDTH
#define HEIGHT CASE_HEIGHT
#define AU_BYTES CASE_AU_BYTES
#define PICTURE_BYTES ((size_t)WIDTH*HEIGHT*3/2)
#define OUTPUT_SIZE (active_asset->codec==1?48u:56u)
enum {RING=8};
static unsigned suite_pipeline=1;
static int render_check;
static int render_mode,query_only,seek_test,error_test,save_correct_images;
static unsigned prefix_limit,reset_count;
static uint64_t job_budget_us=180000000ULL;
static uint64_t render_samples[MAX_FRAMES],present_latency[MAX_FRAMES];
static unsigned render_rows;
static uint64_t engine_metrics[M_METRICS];
static _Atomic unsigned live_input;
static _Atomic int live_operation;
static _Atomic uint64_t live_progress_us;
static void suite_progress(unsigned,unsigned,uint64_t);
static int suite_checkpoint(const uint64_t *);
static char artifact_label[80];
static uint64_t submitted_us[MAX_FRAMES]; /* measurement state, outside main stack */
static int metadata_only;
static unsigned target_frames;
static const char *phase_name="correctness";
static uint64_t decode_samples[MAX_FRAMES],latency_samples[MAX_FRAMES];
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
    int32_t (*GetHevcPictureInfo)(const OrbisVideodec2OutputInfo *,HevcPicture *);
    int32_t (*Reset)(void *);
    void *queue, *decoder;
    Block compute, cpu, gpu, shared, input, output[RING];
    size_t frame_size;
    unsigned held[RING], pictures, submitted, layouts, idr_notes, sps_omitted, out_of_order, last_display,hashes;
    uint64_t render_us,late,cpu_start_us;long rss_start;
    unsigned char seen[MAX_FRAMES];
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
    suite_progress(s->pictures,target_frames,sceKernelGetProcessTime()-s->begin_us);
    if(require_restart)return -243;
    uint64_t checkpoint[M_METRICS]={0};checkpoint[M_SUBMITTED]=s->submitted;checkpoint[M_FRAMES]=s->pictures;checkpoint[M_HASHES]=s->hashes;checkpoint[M_WALL]=sceKernelGetProcessTime()-s->begin_us;
    checkpoint[M_DECODE]=s->decode_us;checkpoint[M_DECODE_MAX]=s->decode_max_us;checkpoint[M_COPY]=s->copy_us;checkpoint[M_HASH]=s->hash_us;checkpoint[M_RENDER]=s->render_us;checkpoint[M_LATE]=s->late;checkpoint[M_SESSIONS]=1;
    if(suite_checkpoint(checkpoint)){require_restart=1;return -9000;}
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
    if (!rc) diag_log("PICTURE SAVED %s (visible I420 %ux%u, %zu bytes)", path, WIDTH,HEIGHT,PICTURE_BYTES);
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
    atomic_store(&live_input,call);atomic_store(&live_operation,in?1:2);
    if(!diag_before(op))return -9000;
    uint64_t start=sceKernelGetProcessTime();
    if(in)submitted_us[call]=start;
    int rc=in ? s->Decode(s->decoder,in,f,o) : s->Flush(s->decoder,f,o);
    uint64_t end=sceKernelGetProcessTime();s->returned_us=end;atomic_store(&live_operation,0);atomic_store(&live_progress_us,end);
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
    unsigned pitch=active_asset->codec==1?o->framePitch:(o->framePitchInBytes?o->framePitchInBytes:o->framePitch);
    s->last_operation="output validation";
    if(!diag_log("OUTPUT RAW valid=%d error=%d count=%u codec=%u width=%u height=%u pitch=%u ptr=%p bytes=%zu",
        o->isValid,o->isErrorFrame,o->pictureCount,o->codecType,o->frameWidth,o->frameHeight,pitch,o->pFrameBuffer,o->frameBufferSize))return -9000;
    if(active_asset->codec!=1 && o->frameFormat!=0)return -242;
    if(active_asset->interlaced && o->pictureCount!=1)return -242;
    int slot = -1;
    for (unsigned i=0;i<RING;i++) if ((s->held[i] || (int)i==offered) && o->pFrameBuffer==s->output[i].address) slot=(int)i;
    if (slot<0 || o->isErrorFrame || o->pictureCount!=1 || o->codecType!=active_asset->codec || o->thisSize!=OUTPUT_SIZE ||
        (o->frameWidth<WIDTH || o->frameWidth>(active_asset->codec==1?active_asset->coded_width:(active_asset->coded_width+255u)&~255u)) || (o->frameHeight!=HEIGHT && o->frameHeight!=CASE_CODED_HEIGHT) ||
        pitch<WIDTH || pitch>8192 || (pitch&1) ||
        o->frameBufferSize<PICTURE_BYTES || o->frameBufferSize>s->frame_size || s->output[slot].size<sizeof(HevcPicture) ||
        o->frameBufferSize>s->output[slot].size-sizeof(HevcPicture)) return -210;
    _Alignas(16) struct { PictureInfo info; uint8_t guard[32]; } metadata={0};
    memset(metadata.guard,0xa5,sizeof(metadata.guard));metadata.info.this_size=sizeof(PictureInfo);
    int rc;
    s->last_operation="GetPictureInfo";
    if(!diag_before("GetPictureInfo"))return -9000;
    uint64_t meta_start=sceKernelGetProcessTime();
    atomic_store(&live_operation,3);
    if(active_asset->codec==1)rc=s->GetPictureInfo(o,&metadata.info,NULL);
    else{
        _Alignas(16) struct {HevcPicture info;uint8_t guard[32];} hp={0};
        hp.info.this_size=sizeof(HevcPicture);memset(hp.guard,0xa5,sizeof(hp.guard));
        rc=s->GetHevcPictureInfo(o,&hp.info);
        if(!rc){
            for(unsigned z=0;z<sizeof(hp.guard);z++)if(hp.guard[z]!=0xa5)return -211;
            if(hp.info.this_size!=sizeof(HevcPicture) || hp.info.bit_depth_luma_minus8 || hp.info.bit_depth_chroma_minus8)return -242;
            if(hp.info.pic_width_in_luma_samples!=WIDTH || hp.info.pic_height_in_luma_samples!=HEIGHT)return -213;
            if(hp.info.general_profile_idc && hp.info.general_profile_idc!=active_asset->profile)return -213;
            PictureInfo *p=&metadata.info;p->is_valid=hp.info.is_valid;p->pts_data=hp.info.pts_data;p->dts_data=hp.info.dts_data;p->attached_data=hp.info.attached_data;
            p->video_signal_type_present_flag=hp.info.video_signal_type_present_flag;p->video_full_range_flag=hp.info.video_full_range_flag;
            p->colour_description_present_flag=hp.info.colour_description_present_flag;p->colour_primaries=hp.info.colour_primaries;p->transfer_characteristics=hp.info.transfer_characteristics;p->matrix_coefficients=hp.info.matrix_coeffs;
        }
    }
    atomic_store(&live_operation,0);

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
       p->attached_data>MAX_FRAMES) return -212;
    unsigned id=(unsigned)p->attached_data-1, epoch=id/CASE_COUNT, packet=id%CASE_COUNT;
    const CasePacket *cp=&case_packets[packet];
    uint64_t pts=90000+epoch*CASE_DURATION+cp->pts,dts=90000+epoch*CASE_DURATION+cp->dts;
    if(s->seen[id] || id>=s->submitted)return -213;
    if(s->returned_us<submitted_us[id])return -229;
    if(!diag_log("FRAME LATENCY id=%u input_to_return_us=%llu subsequent_submits=%u (includes instrumented gaps; not display latency)",
        id,(unsigned long long)(s->returned_us-submitted_us[id]),s->submitted-1-id))return -9000;
    if(p->field_pic_flag)return -242;
    if(active_asset->codec==1 && p->timing_info_present_flag && p->num_units_in_tick && p->time_scale && (uint64_t)p->time_scale!=2ULL*active_asset->fps*p->num_units_in_tick)return -213;
    int metadata_error=0;
    if(p->pts_data!=pts || p->dts_data!=dts ||
       (p->profile_idc && p->profile_idc!=active_asset->profile && !(active_asset->codec==1 && p->profile_idc==100)) || (p->level_idc && p->level_idc!=active_asset->level) ||
       (p->pic_width_in_mbs_minus1 && p->pic_width_in_mbs_minus1!=WIDTH/16-1) ||
       (p->pic_height_in_map_units_minus1 && p->pic_height_in_map_units_minus1!=CASE_CODED_HEIGHT/(active_asset->interlaced?32u:16u)-1 && !(active_asset->interlaced && p->pic_height_in_map_units_minus1==CASE_CODED_HEIGHT/16-1)) || p->field_pic_flag) metadata_error=-213;
    if(p->profile_idc==100 && active_asset->profile!=100)diag_log("SPS PROFILE advisory native_reports_configured_High_ceiling=100 source_profile=%u; immutable SPS and pixel references remain authoritative",active_asset->profile);
    /* SPS syntax is independently verified from the immutable stream. Missing
     * optional SPS fields on non-SPS pictures cannot override that evidence;
     * contradictory populated fields and missing frame timestamps still fail. */
    if(!p->profile_idc || !p->level_idc || !p->pic_width_in_mbs_minus1 || !p->pic_height_in_map_units_minus1 || !p->frame_mbs_only_flag)s->sps_omitted++;
    if(!diag_log("OUTPUT id=%u display=%u pts=%llu dts=%llu size=%zu %ux%u pitch=%u native_IDR=%u bitstream_IDR=%u crop=%u [%u,%u,%u,%u] colour=%u/%u/%u fullrange=%u",
       id,epoch*CASE_COUNT+cp->display,(unsigned long long)p->pts_data,(unsigned long long)p->dts_data,
       o->frameBufferSize,o->frameWidth,o->frameHeight,pitch,p->idr_pictureflag,cp->idr,
       p->frame_cropping_flag,p->frame_crop_left_offset,p->frame_crop_right_offset,p->frame_crop_top_offset,
       p->frame_crop_bottom_offset,p->colour_primaries,p->transfer_characteristics,p->matrix_coefficients,p->video_full_range_flag))return -9000;
    if((unsigned)(p->idr_pictureflag!=0)!=cp->idr)s->idr_notes++;
    latency_samples[s->pictures]=s->returned_us-submitted_us[id];
    if(p->video_signal_type_present_flag && p->video_full_range_flag)metadata_error=-218;
    if(p->colour_description_present_flag && (p->colour_primaries!=1 || p->transfer_characteristics!=1 || p->matrix_coefficients!=1))metadata_error=-219;
    /* Physical 13.02 reports crop offsets in pixels: 1088-1080=8.
     * Raw H.264 SPS syntax uses 4 chroma units; do not compare those units. */
    if(p->frame_cropping_flag && (p->frame_crop_left_offset || p->frame_crop_right_offset || p->frame_crop_top_offset || p->frame_crop_bottom_offset!=(CASE_CODED_HEIGHT-HEIGHT)))metadata_error=-228;
    unsigned display=epoch*CASE_COUNT+cp->display-display_start;
    if(display!=s->pictures)return -233;
    if(render_mode){
        if((size_t)pitch*render_rows*3/2>o->frameBufferSize)return -210;
        if(render_mode==4 || render_mode==6){
            uint64_t due=s->begin_us+100000+(uint64_t)display*1000000/active_asset->fps;
            while(sceKernelGetProcessTime()<due){
#ifndef HWDIAG_HOST_TEST
                sceKernelUsleep(1000);
#else
                break;
#endif
            }
        }
        uint64_t rt=sceKernelGetProcessTime();
        if(render_mode==3){
            /* CPU comparison is measured in the backend, no SHA in throughput. */
        }
        int old_quiet=stream_quiet;if(metadata_only)stream_quiet=1;
        atomic_store(&live_operation,4);
        if(ui_video_frame(o->pFrameBuffer,pitch,render_rows,NULL,render_mode)){stream_quiet=0;diag_log("RENDER FAILURE output=%u mode=%d",id,render_mode);require_restart=1;return -243;}
        stream_quiet=old_quiet;
        atomic_store(&live_operation,0);
        uint64_t finished=sceKernelGetProcessTime();render_samples[s->pictures]=finished-rt;s->render_us+=finished-rt;present_latency[s->pictures]=finished-submitted_us[id];
        if(!s->pictures && render_check){
            stream_quiet=0;
            if(!diag_before("renderer one-frame full-pixel RGB readback"))return -9000;
            int compare=ui_video_compare(o->pFrameBuffer,pitch,render_rows);
            if(!diag_after("renderer one-frame full-pixel RGB readback",compare))return -9000;
            if(compare)return -244;
            /* Exclude one-time correctness readback from reported render mean,
             * but retain it in total wall time and explain it in the report. */
            stream_quiet=1;
        }
        if(render_mode==4 || render_mode==6){uint64_t due=s->begin_us+100000+(uint64_t)display*1000000/active_asset->fps;if(finished>due+1000000/active_asset->fps)s->late++;}

    }
    int sample=!metadata_only && (render_check?display==0:(display<3 || display==target_frames/2 || display+1==target_frames));
    if(!sample){
        if(metadata_error)return metadata_error;
        s->last_display=display;s->seen[id]=1;s->pictures++;s->held[slot]=0;return 1;
    }
    int save_done=0;
    unsigned matches=0,last_candidate=0; uint8_t actual[32];char hex[65];
    const unsigned rows[2]={CASE_CODED_HEIGHT,HEIGHT};
    if(!diag_before("copy and SHA256 visible NV12/I420"))return -9000;
    s->last_operation="pixel copy/SHA256 validation";
    for(unsigned c=0;c<2;c++) if(s->layouts&(1u<<c)){
        size_t uv=(size_t)pitch*rows[c];
        if(uv+(size_t)pitch*HEIGHT/2>o->frameBufferSize)continue;
        uint64_t copy_start=sceKernelGetProcessTime();
        const uint8_t *y=o->pFrameBuffer,*chroma=y+uv;
        uint8_t *u=s->visible+WIDTH*HEIGHT,*v=u+WIDTH*HEIGHT/4;
        for(unsigned row=0;row<HEIGHT;row++)memcpy(s->visible+(size_t)row*WIDTH,y+(size_t)row*pitch,WIDTH);
        for(unsigned row=0;row<HEIGHT/2;row++)for(unsigned x=0;x<WIDTH/2;x++){
            u[row*(WIDTH/2)+x]=chroma[(size_t)row*pitch+2*x];
            v[row*(WIDTH/2)+x]=chroma[(size_t)row*pitch+2*x+1];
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
        if(save_correct_images && !save_done && (matches&(1u<<c)) && (metadata_error || !s->pictures || s->pictures+1==target_frames)){
            save_done=1;
            snprintf(artifact_label,sizeof(artifact_label),"%s.frame%06u-%ux%u.yuv",active_asset->id,id+1,WIDTH,HEIGHT);
            if(save_picture_at(data_dir,s->visible))return -215;
            if(usb_root[0] && save_picture_at(usb_root,s->visible))return -216;
        }
    }
    s->layouts&=matches;
    if(matches)s->hashes++;
    if(!diag_after("copy and SHA256 visible NV12/I420",matches?0:-217))return -9000;
    if(!matches){
        snprintf(artifact_label,sizeof(artifact_label),"%s.mismatch%06u-storage%u-%ux%u.yuv",active_asset->id,id+1,rows[last_candidate],WIDTH,HEIGHT);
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
    diag_log("RUN LIMIT cooperative_us=%llu API_return_overrun_us=10000000; synchronous blocked calls cannot be safely cancelled",(unsigned long long)job_budget_us);
    diag_flush();
    for(unsigned call=0;call<target_frames+RING+4;call++){
        if(prefix_limit && call==prefix_limit)return 1;
        if(sceKernelGetProcessTime()-begin>=time_budget("HWDIAG_TEST_RUN_LIMIT_US",job_budget_us))return timeout_record(s,"whole-run",-230);
        if(metadata_only && call<target_frames && call%active_asset->fps==0){
            stream_quiet=0;
            diag_log("BATCH BEGIN phase=%s next_input=%u pictures_completed=%u count_max=one_second; sustained native-call breadcrumbs are batch-granular",phase_name,call,s->pictures);
            if(!diag_flush())return -9000;
        }
        stream_quiet=metadata_only && call<target_frames;
        int slot=-1;for(unsigned i=0;i<RING;i++)if(!s->held[i]){slot=(int)i;break;}
        if(slot<0)return -221;
        OrbisVideodec2FrameBuffer f={.thisSize=sizeof(f),.pFrameBuffer=s->output[slot].address,.frameBufferSize=s->frame_size};
        OrbisVideodec2OutputInfo o={.thisSize=OUTPUT_SIZE};
        if(call<target_frames){
            unsigned epoch=call/CASE_COUNT;const CasePacket *cp=&case_packets[call%CASE_COUNT];
            if(!cp->size || cp->size>4u*1024*1024 || cp->offset>AU_BYTES || cp->size>AU_BYTES-cp->offset)return -241;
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
        if(s->pictures && (s->pictures%active_asset->fps==0 || s->pictures==target_frames)){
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
            OrbisVideodec2OutputInfo drained={.thisSize=OUTPUT_SIZE};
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
    int rc;static Decoder state;memset(&state,0,sizeof(state));Decoder *s=&state;
    reset_count=0;memset(engine_metrics,0,sizeof(engine_metrics));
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
    static int cached_handle=-1;
    int handle=cached_handle;
    if(handle<0){handle=dump_modules("after decoder modules","libSceVideodec2");cached_handle=handle;}
    static Decoder api_cache;
    if (handle < 0) return -1;
#define RESOLVE(field) do { s->field=api_cache.field;if(!s->field){if(symbol(handle,"sceVideodec2" #field,&s->field))return -1;api_cache.field=s->field;} } while (0)
    RESOLVE(QueryComputeMemoryInfo); RESOLVE(AllocateComputeQueue); RESOLVE(ReleaseComputeQueue);
    RESOLVE(QueryDecoderMemoryInfo); RESOLVE(CreateDecoder); RESOLVE(DeleteDecoder);
    RESOLVE(Decode); RESOLVE(Flush); RESOLVE(GetPictureInfo);
    if(active_asset->codec!=1 && !query_only)RESOLVE(GetHevcPictureInfo);
    if(seek_test)RESOLVE(Reset);
#undef RESOLVE
    if(active_asset->codec!=1){static int hevc_dependency_attempted;if(!hevc_dependency_attempted){int dep=module_by_name("libSceVdecSdec");diag_log("HEVC optional dependency result=%d; capability still requires actual decoding",dep);hevc_dependency_attempted=1;}}
    uint8_t *reference = NULL;
    OrbisVideodec2ComputeMemoryInfo cm = { .thisSize = sizeof(cm) };
    NATIVE(rc, "QueryComputeMemoryInfo", s->QueryComputeMemoryInfo(&cm));
    if (rc) { free(reference); return rc; }
    diag_log("COMPUTE MEMORY size=%zu bytes=%zu pointer=%p", cm.thisSize, cm.cpuGpuMemorySize, cm.pCpuGpuMemory);
    if (cm.thisSize != sizeof(cm)) { free(reference); return -136; }
    rc = allocate(&s->compute, cm.cpuGpuMemorySize, 0x4000, 0);
    if (rc) {require_restart=1;free(reference);return rc;}
    cm.pCpuGpuMemory = s->compute.address;
    OrbisVideodec2ComputeConfigInfo cc = { .thisSize = sizeof(cc), .computePipeId = 0, .computeQueueId = 0 };
    NATIVE(rc, "AllocateComputeQueue", s->AllocateComputeQueue(&cc, &cm, &s->queue));
    if (rc || !s->queue) {require_restart=1;free(reference);return rc?rc:-132;}
    diag_log("QUEUE PASS handle=%p", s->queue);
    HevcExtra hevc={.thisSize=sizeof(HevcExtra),.tierType=1,.maxBitDepthLuma=(int8_t)active_asset->bit_depth,.maxBitDepthChroma=(int8_t)active_asset->bit_depth,.maxTemporalIdToDecode=-1,.hdrFrameFormat=0,.gpuLoadLevel=3};
    OrbisVideodec2DecoderConfigInfo cfg = { .thisSize = sizeof(cfg), .resourceType = 1, .codecType = active_asset->codec,
        .profile = active_asset->codec==1?100:active_asset->profile, .maxLevel = active_asset->level, .maxFrameWidth = active_asset->coded_width, .maxFrameHeight = CASE_CODED_HEIGHT,
        .maxDpbFrameCount = active_asset->codec==1?(int)(active_asset->refs>4?active_asset->refs:4):6, .decodePipelineDepth = suite_pipeline, .computeQueue = s->queue,
        .cpuAffinityMask = 0x3f, .cpuThreadPriority = 700, .optimizeProgressiveVideo = !active_asset->interlaced, .extraConfigInfo=active_asset->codec==1?NULL:&hevc };
    OrbisVideodec2DecoderMemoryInfo mem = { .thisSize = sizeof(mem) };
    diag_log("DECODER ARGS codec=%u profile=%u level=%u max=%dx%d DPB=%d pipeline=%u optimize=%d extra=%zu",cfg.codecType,cfg.profile,cfg.maxLevel,cfg.maxFrameWidth,cfg.maxFrameHeight,cfg.maxDpbFrameCount,cfg.decodePipelineDepth,cfg.optimizeProgressiveVideo,cfg.extraConfigInfo?sizeof(hevc):0);
    NATIVE(rc, "QueryDecoderMemoryInfo", s->QueryDecoderMemoryInfo(&cfg, &mem));
    if (rc) goto cleanup;
    diag_log("DECODER MEMORY size=%zu CPU=%zu GPU=%zu shared=%zu frame=%zu align=%u",
        mem.thisSize, mem.cpuMemorySize, mem.gpuMemorySize, mem.cpuGpuMemorySize, mem.maxFrameBufferSize, mem.frameBufferAlignment);
    if (mem.thisSize != sizeof(mem) || mem.cpuMemorySize > MAX_BLOCK || mem.gpuMemorySize > MAX_BLOCK ||
        mem.cpuGpuMemorySize > MAX_BLOCK || mem.maxFrameBufferSize < PICTURE_BYTES + sizeof(HevcPicture) ||
        mem.maxFrameBufferSize > 64u*1024*1024 || mem.frameBufferAlignment > 0x200000 ||
        (mem.frameBufferAlignment & (mem.frameBufferAlignment - 1))) { rc = -240; goto cleanup; }
    uint64_t total=s->compute.size+mem.cpuMemorySize+mem.gpuMemorySize+mem.cpuGpuMemorySize+
        (uint64_t)RING*(mem.maxFrameBufferSize+sizeof(PictureInfo)+0x200000)+AU_BYTES+0x10000;
    diag_log("DIRECT MEMORY BUDGET conservative_bytes=%llu ceiling=536870912",(unsigned long long)total);
    if(total>512u*1024*1024){rc=-240;goto cleanup;}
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
        rc = allocate(&s->output[i], s->frame_size + sizeof(HevcPicture), mem.frameBufferAlignment, 3);
        if (rc) goto cleanup;
    }
    BLOCK(input, AU_BYTES, 0x4000, 0);
#undef BLOCK
    rc = read_asset(active_asset->filename, s->input.address, AU_BYTES);
    if (rc) goto cleanup;
    uint8_t sha[32]; char hex[65];
    if (digest(s->input.address, AU_BYTES, sha)) { rc = -135; goto cleanup; }
    to_hex(sha,hex); if (strcmp(hex,CASE_HASH)) { rc = -136; goto cleanup; }
    diag_log("INPUT PASS immutable movie corpus SHA256=%s",hex);
    if(query_only){diag_log("QUERY ONLY: memory accepted; decode capability remains untested");rc=0;goto cleanup;}
    NATIVE(rc, "CreateDecoder", s->CreateDecoder(&cfg, &mem, &s->decoder));
    /* Failed native creation may leave partially owned memory even with a NULL
     * handle. Retain it until process exit rather than guess about ownership. */
    if (rc || !s->decoder) {require_restart=1;free(reference);return rc?rc:-134;}
    diag_log("DECODER PASS handle=%p", s->decoder);
    engine_metrics[M_SESSIONS]=1;
    if(error_test){
        OrbisVideodec2InputData empty={.thisSize=sizeof(empty),.pAuData=s->input.address};
        OrbisVideodec2FrameBuffer ef={.thisSize=sizeof(ef),.pFrameBuffer=s->output[0].address,.frameBufferSize=s->frame_size};
        SuiteOutput eo={.thisSize=OUTPUT_SIZE};int er;
        NATIVE(er,"Decode(empty AU, mapped pointer)",s->Decode(s->decoder,&empty,&ef,&eo));
        diag_log("EMPTY AU observed_rc=%d accepted=%d valid=%d; rejection alone is not recovery proof",er,ef.isAccepted,eo.isValid);
        if(er>=0 || ef.isAccepted || eo.isValid){rc=-245;goto cleanup;}
    }
    if(render_mode && ui_video_open(WIDTH,HEIGHT,render_mode,render_check)){rc=-242;goto cleanup;}
    if(seek_test){
        unsigned next=0;for(unsigned i=1;i<CASE_COUNT;i++)if(case_packets[i].idr){next=i;break;}
        if(!next){rc=-246;goto cleanup;}
        prefix_limit=next>12?12:1;rc=decode_stream(s,reference);prefix_limit=0;
        stream_quiet=0;if(rc!=1)goto cleanup;
        NATIVE(rc,"Reset(seek discards queued outputs)",s->Reset(s->decoder));if(rc)goto cleanup;reset_count++;
        diag_log("SEEK RESET PASS intentionally_discarded_pending=%u restart_IDR=%u",s->submitted-s->pictures,next);
        memset(s->held,0,sizeof(s->held));memset(s->seen,0,sizeof(s->seen));s->pictures=s->submitted=s->hashes=s->decode_calls=s->flush_calls=0;
        s->decode_us=s->decode_max_us=s->flush_us=s->metadata_us=s->copy_us=s->hash_us=0;
        packet_start=next;display_start=active_asset->packets[next].display;packet_count=active_asset->count-next;target_frames=packet_count;
    }
    rc = decode_stream(s, reference);
cleanup:
    stream_quiet=0;
    diag_log("PHASE END name=%s rc=%d submitted=%u pictures=%u last_display=%u last_operation=%s last_call=%u; begin native cleanup",phase_name,rc,s->submitted,s->pictures,s->last_display,s->last_operation?s->last_operation:"setup",s->last_call);
    if(!diag_flush())return -9000;
    if(s->pictures){
        qsort(decode_samples,s->decode_calls,sizeof(uint64_t),compare_us);qsort(latency_samples,s->pictures,sizeof(uint64_t),compare_us);
        if(render_mode){qsort(render_samples,s->pictures,sizeof(uint64_t),compare_us);qsort(present_latency,s->pictures,sizeof(uint64_t),compare_us);engine_metrics[M_PRESENT_LATENCY_P95]=present_latency[(s->pictures-1)*95/100];engine_metrics[M_PRESENT_LATENCY_MAX]=present_latency[s->pictures-1];}
        engine_metrics[M_DECODE_P95]=decode_samples[(s->decode_calls-1)*95/100];engine_metrics[M_LATENCY_P95]=latency_samples[(s->pictures-1)*95/100];engine_metrics[M_LATENCY_MAX]=latency_samples[s->pictures-1];
        if(render_mode)engine_metrics[M_RENDER_P95]=render_samples[(s->pictures-1)*95/100];
    }
    engine_metrics[M_SUBMITTED]=s->submitted;engine_metrics[M_FRAMES]=s->pictures;engine_metrics[M_HASHES]=s->hashes;
    engine_metrics[M_WALL]=s->begin_us?sceKernelGetProcessTime()-s->begin_us:0;engine_metrics[M_DECODE]=s->decode_us;engine_metrics[M_DECODE_MAX]=s->decode_max_us;
    engine_metrics[M_COPY]=s->copy_us;engine_metrics[M_HASH]=s->hash_us;engine_metrics[M_RENDER]=s->render_us;engine_metrics[M_LATE]=s->late;engine_metrics[M_RESETS]=reset_count;
    engine_metrics[M_DIRECT]=(s->compute.allocated?s->compute.size:0)+(s->cpu.allocated?s->cpu.size:0)+(s->gpu.allocated?s->gpu.size:0)+(s->shared.allocated?s->shared.size:0)+(s->input.allocated?s->input.size:0);for(unsigned i=0;i<RING;i++)if(s->output[i].allocated)engine_metrics[M_DIRECT]+=s->output[i].size;
    engine_metrics[M_FLUSH]=s->flush_calls;engine_metrics[M_LAYOUT_MASK]=s->hashes?s->layouts:0;engine_metrics[M_CONFIRMED_FLIPS]=render_mode?ui_confirmed_flips():UINT64_MAX;
    if(!render_mode)engine_metrics[M_PRESENT_LATENCY_P95]=engine_metrics[M_PRESENT_LATENCY_MAX]=UINT64_MAX;
    if(require_restart){diag_log("GPU submission state uncertain; retain all GPU-visible resources for process exit");return rc;}
    if(render_mode)ui_video_close();
    free(reference);
    free(s->visible); s->visible=NULL;
    if (!log_ok) return -9000;
    int cleanup = stop_decoder(s);
    if (cleanup) { require_restart=1;diag_log("CLEANUP FAIL rc=%d; remaining native allocations retained for process exit", cleanup); return cleanup; }
    return rc;
}


#include "runner.inc"
