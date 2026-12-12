/* SPDX-License-Identifier: GPL-3.0-only
 * Host-only fault injection. Not part of the PS4 executable or PKG.
 * Reuse old logging/queue mocks, replace memory/module mocks for real buffers.
 */
#define sceKernelFsync base_fsync
#define sceKernelOpen base_open
#define sceKernelWrite base_write
#define sceKernelGetModuleList base_modules
#define sceKernelGetModuleInfo base_info
#define sceKernelDlsym base_dlsym
#define sceKernelAllocateDirectMemory base_allocate
#define sceKernelMapDirectMemory base_map
#define sceKernelMunmap base_unmap
#define sceKernelReleaseDirectMemory base_release
#include "../hwdec-standalone/host_native.c"
#undef sceKernelFsync
#undef sceKernelOpen
#undef sceKernelWrite
#undef sceKernelGetModuleList
#undef sceKernelGetModuleInfo
#undef sceKernelDlsym
#undef sceKernelAllocateDirectMemory
#undef sceKernelMapDirectMemory
#undef sceKernelMunmap
#undef sceKernelReleaseDirectMemory
#include "picture_abi.h"
#include "dataset.h"
#include "host_suite_assets.h"
#include "native_extra.h"
#define OrbisVideodec2OutputInfo SuiteOutput
#include "../hwdec-standalone/diag.h"
#include <time.h>

#define W CASE_WIDTH
#define H CASE_CODED_HEIGHT
#define PITCH CASE_WIDTH
enum {CAP=32768};
static struct { off_t offset; size_t size, align; int type, alive; void *p; } blocks[16];
static unsigned allocated, unmapped, released;
static size_t capacity(void) { return mode("no-metadata-space") ? 442368 : CAP; }
static int picture_fds[1024], internal_log_fds[1024];
static int decoder_alive, queue_alive, create_failed, decode_calls;
static unsigned pending_count;

int sceKernelOpen(const char *path, int flags, mode_t bits) {
    char mapped[1024];
    if (!strncmp(path, "/app0/assets/", 13)) {
        snprintf(mapped, sizeof(mapped), "%s/%s", HWDIAG_ASSETS, path+13);
        path=mapped;
        int fd=open(path,flags,bits);
        if (fd>=0 && fd<1024) picture_fds[fd]=internal_log_fds[fd]=0;
        return fd;
    }
    int fd=base_open(path,flags,bits);
    if(fd>=0 && fd<1024){
        picture_fds[fd]=strstr(path,".yuv")!=NULL;
        internal_log_fds[fd]=!strncmp(path,HWDIAG_DATA_DIR,strlen(HWDIAG_DATA_DIR)) && !picture_fds[fd] && strstr(path,".log")!=NULL;
    }
    return fd;
}
ssize_t sceKernelWrite(int fd,const void *p,size_t n) {
    if (fd>=0 && fd<1024 && picture_fds[fd]) return write(fd,p,n);
    return base_write(fd,p,n); /* 19-byte partial writes for real log transport */
}

int sceKernelFsync(int fd){
    if(mode("log-fsync-late") && decoder_alive && decode_calls>=4 && fd>=0 && fd<1024 && internal_log_fds[fd])return -73;
    return base_fsync(fd);
}
int piglet_control_open(void) { return mode("piglet-error") ? -50 : 0; }
int sceKernelGetModuleList(OrbisKernelModule *p,size_t n,size_t *count) {
    if (n<3) return -1;
    p[0]=1; p[1]=2; p[2]=3; *count=3; return 0;
}
int sceKernelGetModuleInfo(OrbisKernelModule h,OrbisKernelModuleInfo *info) {
    if (h<1 || h>3) return -1;
    const char *names[]={"","libSceVideodec2.sprx","libSceGnmDriver.sprx","libSceSystemService.sprx"};
    strcpy(info->name,names[h]); info->segmentCount=1;
    info->segmentInfo[0].address=NULL;info->segmentInfo[0].size=UINT32_MAX;
    info->segmentInfo[0].prot=mode("non-executable-symbol") ? 3 : 5; return 0;
}
int sceKernelAllocateDirectMemory(off_t start,off_t end,size_t n,size_t align,int type,off_t *offset) {
    if(allocated && released==allocated){memset(blocks,0,sizeof(blocks));allocated=unmapped=released=0;}
    if (mode("allocate-error")) return -44;
    if (allocated>=16 || start || end!=(off_t)sceKernelGetDirectMemorySize() ||
        align<0x4000 || (align&(align-1)) || n%align || (type!=0 && type!=3)) return -51;
    *offset=0x20000000+(off_t)allocated*0x1000000;
    blocks[allocated].offset=*offset;blocks[allocated].size=n;
    blocks[allocated].align=align;blocks[allocated].type=type;blocks[allocated].alive=1;
    allocated++;return 0;
}
int sceKernelMapDirectMemory(void **p,size_t n,int prot,int flags,off_t offset,size_t align) {
    if (mode("map-error") && allocated==3) return -52;
    for (unsigned i=0;i<allocated;++i) if (blocks[i].offset==offset) {
        if (prot!=0x33 || flags || n!=blocks[i].size || align!=blocks[i].align) return -53;
        int rc=posix_memalign(p,align,n);if(!rc) blocks[i].p=*p;return rc;
    }
    return -54;
}
int sceKernelMunmap(void *p,size_t n) {
    if (decoder_alive || queue_alive || create_failed) _Exit(89);
    if (mode("unmap-error")) return -55;
    for (unsigned i=0;i<allocated;++i) if(blocks[i].p==p && blocks[i].size==n) {
        free(p);blocks[i].p=NULL;unmapped++;return 0;
    }
    return -56;
}
int sceKernelReleaseDirectMemory(off_t offset,size_t n) {
    if (decoder_alive || queue_alive || create_failed) _Exit(89);
    if (mode("memory-release-error")) return -57;
    for (unsigned i=0;i<allocated;++i) if(blocks[i].offset==offset && blocks[i].size==n && !blocks[i].p && blocks[i].alive) {
        blocks[i].alive=0;released++;return 0;
    }
    return -58;
}

static int create_queue(const OrbisVideodec2ComputeConfigInfo *c,const OrbisVideodec2ComputeMemoryInfo *m,void **q) {
    static unsigned calls;calls++;if(mode("later-queue-crash") && calls==3)_Exit(77);
    int rc=queue_create(c,m,q);if(!rc)queue_alive=1;return rc;
}
static int release_queue(void *q) {
    if(decoder_alive) _Exit(88);
    int rc=queue_release(q);if(!rc)queue_alive=0;return rc;
}
static int query_decoder(const OrbisVideodec2DecoderConfigInfo *c,OrbisVideodec2DecoderMemoryInfo *m) {
    if(mode("query-decoder-error"))return -59;
    if(!queue_alive || c->thisSize!=72 || m->thisSize!=72 || c->resourceType!=1 || c->codecType!=active_asset->codec ||
       c->profile!=(active_asset->codec==1?100:active_asset->profile) || c->maxLevel!=active_asset->level || c->maxFrameWidth!=(int)W || c->maxFrameHeight!=(int)H ||
       c->maxDpbFrameCount!=(active_asset->codec==1?(int)(active_asset->refs>4?active_asset->refs:4):6) || (c->decodePipelineDepth!=1 && c->decodePipelineDepth!=4) || c->computeQueue!=(void*)0x12345678 ||
       c->cpuAffinityMask!=0x3f || c->cpuThreadPriority!=700 || !c->optimizeProgressiveVideo || c->checkMemoryType) return -60;
    m->cpuMemorySize=16384;m->gpuMemorySize=16384;m->cpuGpuMemorySize=16384;
    m->maxFrameBufferSize=mode("oversized-frame") ? 128u*1024*1024 : capacity();
    m->frameBufferAlignment=mode("zero-default-alignment") ? 0 : 256;return 0;
}
static int create_decoder(const OrbisVideodec2DecoderConfigInfo *c,const OrbisVideodec2DecoderMemoryInfo *m,void **d) {
    if(mode("create-crash"))_Exit(77);
    if(mode("create-error")){create_failed=1;return -61;}
    if(active_asset->codec!=1){HevcExtra*e=c->extraConfigInfo;if(!e || e->thisSize!=32 || e->maxBitDepthLuma!=(int)active_asset->bit_depth || e->gpuLoadLevel!=3)return -62;}
    if(*d || allocated!=13 || !queue_alive || !m->pCpuMemory || !m->pGpuMemory || !m->pCpuGpuMemory ||
       blocks[0].type!=0 || blocks[1].type!=0 || blocks[2].type!=3 || blocks[3].type!=0 || blocks[12].type!=0) return -62;
    for(unsigned i=4;i<12;++i)if(blocks[i].type!=3)return -62;
    *d=(void*)0x4321;decoder_alive=1;decode_calls=0;pending_count=0;return 0;
}
static int delete_decoder(void *d) {
    if(mode("delete-error"))return -63;
    if(d!=(void*)0x4321 || !decoder_alive)return -64;
    decoder_alive=0;return 0;
}
static struct { void *frame; unsigned id; uint64_t pts,dts; } pending_frames[32], last;
static void *offered_frame;
static int emit(OrbisVideodec2OutputInfo *o) {
    if(!pending_count)return 0;
    unsigned chosen=0;
    for(unsigned i=1;i<pending_count;i++){
        unsigned a=pending_frames[i].id,b=pending_frames[chosen].id;
        if(a/CASE_COUNT*CASE_COUNT+case_packets[a%CASE_COUNT].display < b/CASE_COUNT*CASE_COUNT+case_packets[b%CASE_COUNT].display)chosen=i;
    }
    if(mode("out-of-order") && pending_count>1)chosen=(chosen+1)%pending_count;
    last=pending_frames[chosen];pending_frames[chosen]=pending_frames[--pending_count];
    if(mode("observed-start"))last.frame=offered_frame;
    unsigned frame=case_packets[last.id%CASE_COUNT].display;
    unsigned rows=mode("visible-storage") ? CASE_HEIGHT : H;
    unsigned pitch=(mode("padded-pitch") || (mode("hevc-byte-pitch") && active_asset->codec!=1))?W+16:W;
    uint8_t *y=last.frame,*uv=y+pitch*rows;memset(y,frame==0 ? 128 : 0xcc,CAP);
    for(unsigned row=0;row<CASE_HEIGHT;row++)for(unsigned x=0;x<W;x++)y[row*pitch+x]=16+(x+2*row+frame*7)%180;
    for(unsigned row=0;row<CASE_HEIGHT/2;row++)for(unsigned x=0;x<W/2;x++){
        uv[row*pitch+2*x]=frame==0 ? 128 : 80+(x+row+frame*3)%80;
        uv[row*pitch+2*x+1]=frame==0 ? 128 : 96+(2*x+row+frame*5)%100;
    }
    o->isValid=true;o->pictureCount=1;o->codecType=active_asset->codec;o->frameFormat=0;o->framePitchInBytes=pitch;o->frameWidth=W;o->frameHeight=mode("visible-height")||mode("visible-storage") ? CASE_HEIGHT : H;
    o->framePitch=pitch;o->pFrameBuffer=last.frame;o->frameBufferSize=mode("pixel-span") ? pitch*rows*3/2 : CAP;
    if(mode("hevc-byte-pitch") && active_asset->codec!=1){o->framePitch=W;o->framePitchInBytes=pitch;}
    if(mode("wrong-pixels"))y[0]^=1;
    if(mode("foreign-picture"))o->pFrameBuffer=(void*)0xdeadbeef;
    if(mode("oversized-pitch"))o->framePitch=UINT32_MAX;
    if(mode("oversized-output"))o->frameBufferSize=SIZE_MAX;
    if(mode("undersized-output"))o->frameBufferSize=1;
    if(mode("error-picture"))o->isErrorFrame=true;
    return 0;
}
static int decode(void *d,const OrbisVideodec2InputData *in,OrbisVideodec2FrameBuffer *f,OrbisVideodec2OutputInfo *o) {
    if(!in->auSize)return -67;
    if(mode("later-decode-crash") && decode_calls==30)_Exit(77);
    if(mode("decode-crash"))_Exit(77);
    if(mode("decode-slow")){struct timespec pause={0,5000000};nanosleep(&pause,NULL);}
    if(mode("decode-error"))return -67;
    if(mode("log-burst") && !decode_calls){char text[501];memset(text,'q',500);text[500]=0;for(unsigned i=0;i<100;i++)diag_log("BULK %u %s",i,text);}
    if(!decoder_alive || !queue_alive || d!=(void*)0x4321 || in->thisSize!=48 || f->thisSize!=32 || o->thisSize!=(active_asset->codec==1?48:56) || f->frameBufferSize!=CAP)return -68;
    unsigned id=decode_calls++,index=id%CASE_COUNT,epoch=id/CASE_COUNT;const CasePacket *p=&case_packets[index];
    if(id>=CASE_COUNT*CASE_PASSES || in->attachedData!=id+1 || in->auSize!=p->size ||
       in->pAuData!=(uint8_t*)blocks[12].p+p->offset || in->ptsData!=90000+epoch*CASE_DURATION+p->pts ||
       in->dtsData!=90000+epoch*CASE_DURATION+p->dts)return -69;
    f->isAccepted=!mode("observed-start");
    offered_frame=f->pFrameBuffer;
    pending_frames[pending_count].frame=f->pFrameBuffer;pending_frames[pending_count].id=id;
    pending_frames[pending_count].pts=in->ptsData;pending_frames[pending_count].dts=in->dtsData;pending_count++;
    if(mode("no-picture"))return 0;
    if(mode("observed-start")){if(decode_calls==1)return 0;f->isAccepted=true;return emit(o);}
    if(pending_count<=3)return 0;
    return emit(o);
}
static int flush(void *d,OrbisVideodec2FrameBuffer *f,OrbisVideodec2OutputInfo *o) {
    offered_frame=f->pFrameBuffer;
    if(mode("extra-flush-picture") && !pending_count){o->isValid=true;return 0;}
    if(mode("observed-start") && pending_count)f->isAccepted=true;
    if(mode("flush-error"))return -70;
    if(mode("no-picture"))return 0;
    return emit(o);
}
static int picture_info(const OrbisVideodec2OutputInfo *o,void *first,void *second) {
    if(mode("picture-info-crash"))_Exit(77);
    if(mode("metadata-slow")){struct timespec pause={0,5000000};nanosleep(&pause,NULL);}
    if(mode("picture-info-error"))return -71;
    PictureInfo *p=first;if(p->this_size!=0x78 || second)return -72;
    p->is_valid=true;p->pts_data=last.pts;p->dts_data=last.dts;p->attached_data=last.id+1;
    p->profile_idc=active_asset->profile;p->level_idc=active_asset->level;p->idr_pictureflag=0;
    p->pic_width_in_mbs_minus1=W/16-1;p->pic_height_in_map_units_minus1=H/16-1;p->frame_mbs_only_flag=1;
    p->frame_cropping_flag=1;p->frame_crop_bottom_offset=H-CASE_HEIGHT;
    p->colour_primaries=p->transfer_characteristics=p->matrix_coefficients=1;
    p->video_signal_type_present_flag=p->colour_description_present_flag=1;
    if(mode("wrong-colour"))p->matrix_coefficients=6;
    if(mode("wrong-crop"))p->frame_crop_bottom_offset++;
    if(mode("sps-omitted")){p->profile_idc=p->level_idc=0;p->pic_width_in_mbs_minus1=p->pic_height_in_map_units_minus1=0;p->frame_mbs_only_flag=0;}
    if(mode("wrong-profile"))p->profile_idc=77;
    if(mode("wrong-timestamp"))p->pts_data++;
    if(mode("duplicate-picture") && last.id>0)p->attached_data=1;
    if(mode("wrong-dimensions"))p->pic_width_in_mbs_minus1++;
    if(mode("metadata-overrun"))((uint8_t*)first)[sizeof(PictureInfo)]=0;
    return 0;
}
static int reset_decoder(void*d){if(mode("reset-error"))return -75;if(d!=(void*)0x4321)return -74;pending_count=0;decode_calls=0;return 0;}
static int hevc_picture(const SuiteOutput*o,HevcPicture*p){
 if(p->this_size!=184)return -72;p->is_valid=1;p->pts_data=last.pts;p->dts_data=last.dts;p->attached_data=last.id+1;
 p->pic_width_in_luma_samples=CASE_WIDTH;p->pic_height_in_luma_samples=CASE_HEIGHT;p->general_profile_idc=1;return 0;
}
uint64_t sceKernelGetProcessTime(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000+t.tv_nsec/1000;}
static int exit_checked(const char *p,const char **args) {
    if(!mode("delete-error") && !mode("release-error") && !mode("create-error") && !mode("queue-error") &&
       !mode("allocate-error") && !mode("unmap-error") && !mode("memory-release-error") && !mode("non-executable-symbol") &&
       !mode("render-error") && (released!=allocated || unmapped>released || decoder_alive || queue_alive))_Exit(87);
    if(mode("exit-returns"))return -1;
    _Exit(0);
}
int sceKernelDlsym(int h,const char *name,void **out) {
#define FN(n,f) if(!strcmp(name,n)){*out=(void*)&f;return 0;}
    FN("sceVideodec2AllocateComputeQueue",create_queue)
    FN("sceVideodec2ReleaseComputeQueue",release_queue)
    FN("sceVideodec2QueryDecoderMemoryInfo",query_decoder)
    FN("sceVideodec2CreateDecoder",create_decoder)
    FN("sceVideodec2DeleteDecoder",delete_decoder)
    FN("sceVideodec2Decode",decode)
    FN("sceVideodec2Flush",flush)
    FN("sceVideodec2GetPictureInfo",picture_info)
    FN("sceVideodec2GetHevcPictureInfo",hevc_picture)
    FN("sceVideodec2Reset",reset_decoder)
    FN("sceSystemServiceLoadExec",exit_checked)
#undef FN
    return base_dlsym(h,name,out);
}
