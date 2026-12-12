/* SPDX-License-Identifier: GPL-3.0-only
 * Host-only fault injection. Not part of the PS4 executable or PKG.
 * Reuse old logging/queue mocks, replace memory/module mocks for real buffers.
 */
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

enum { W=640, H=368, BYTES=W*H*3/2, PITCH=640, CAP=428032 };
static struct { off_t offset; size_t size, align; int type, alive; void *p; } blocks[16];
static unsigned allocated, unmapped, released;
static size_t capacity(void) { return mode("no-metadata-space") ? 442368 : CAP; }
static int picture_fds[1024];
static int decoder_alive, queue_alive, create_failed, decode_calls;
static void *pending;

int sceKernelOpen(const char *path, int flags, mode_t bits) {
    char mapped[1024];
    if (!strncmp(path, "/app0/assets/", 13)) {
        snprintf(mapped, sizeof(mapped), "%s/%s", HWDIAG_ASSETS, path+13);
        path=mapped;
        int fd=open(path,flags,bits);
        if (fd>=0 && fd<1024) picture_fds[fd]=0;
        return fd;
    }
    int fd=base_open(path,flags,bits);
    if (fd>=0 && fd<1024) picture_fds[fd]=strstr(path,".picture-")!=NULL;
    return fd;
}
ssize_t sceKernelWrite(int fd,const void *p,size_t n) {
    if (fd>=0 && fd<1024 && picture_fds[fd]) return write(fd,p,n);
    return base_write(fd,p,n); /* 19-byte partial writes for real log transport */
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
    int rc=queue_create(c,m,q);if(!rc)queue_alive=1;return rc;
}
static int release_queue(void *q) {
    if(decoder_alive) _Exit(88);
    int rc=queue_release(q);if(!rc)queue_alive=0;return rc;
}
static int query_decoder(const OrbisVideodec2DecoderConfigInfo *c,OrbisVideodec2DecoderMemoryInfo *m) {
    if(mode("query-decoder-error"))return -59;
    if(!queue_alive || c->thisSize!=72 || m->thisSize!=72 || c->resourceType!=1 || c->codecType!=1 ||
       c->profile!=66 || c->maxLevel!=30 || c->maxFrameWidth!=W || c->maxFrameHeight!=H ||
       c->maxDpbFrameCount!=4 || c->decodePipelineDepth!=1 || c->computeQueue!=(void*)0x12345678 ||
       c->cpuAffinityMask!=0x3f || c->cpuThreadPriority!=700 || !c->optimizeProgressiveVideo || c->checkMemoryType) return -60;
    m->cpuMemorySize=16384;m->gpuMemorySize=16384;m->cpuGpuMemorySize=16384;
    m->maxFrameBufferSize=mode("oversized-frame") ? 128u*1024*1024 : capacity();
    m->frameBufferAlignment=mode("zero-default-alignment") ? 0 : 256;return 0;
}
static int create_decoder(const OrbisVideodec2DecoderConfigInfo *c,const OrbisVideodec2DecoderMemoryInfo *m,void **d) {
    if(mode("create-crash"))_Exit(77);
    if(mode("create-error")){create_failed=1;return -61;}
    if(*d || allocated!=9 || !queue_alive || !m->pCpuMemory || !m->pGpuMemory || !m->pCpuGpuMemory ||
       blocks[0].type!=0 || blocks[1].type!=0 || blocks[2].type!=3 || blocks[3].type!=0 || blocks[8].type!=0) return -62;
    for(unsigned i=4;i<8;++i)if(blocks[i].type!=3)return -62;
    *d=(void*)0x4321;decoder_alive=1;return 0;
}
static int delete_decoder(void *d) {
    if(mode("delete-error"))return -63;
    if(d!=(void*)0x4321 || !decoder_alive)return -64;
    decoder_alive=0;return 0;
}
static int fill_output(OrbisVideodec2FrameBuffer *f,OrbisVideodec2OutputInfo *o) {
    if(!decoder_alive || f->thisSize!=32 || o->thisSize!=48 || f->frameBufferSize!=capacity() || f->isAccepted)return -65;
    f->isAccepted=true;
    void *target=pending ? pending : f->pFrameBuffer;pending=NULL;
    o->isValid=true;o->pictureCount=1;o->codecType=1;o->frameWidth=W;o->frameHeight=H;
    const unsigned pitch=mode("padded-pitch") ? 704 : PITCH;
    o->framePitch=pitch;o->pFrameBuffer=target;o->frameBufferSize=capacity();
    if(mode("pixel-span"))o->frameBufferSize=pitch*H*3/2;
    uint8_t ref[BYTES];char path[1024];snprintf(path,sizeof(path),"%s/small.yuv",HWDIAG_ASSETS);
    FILE *file=fopen(path,"rb");if(!file)return -66;
    size_t got=fread(ref,1,sizeof(ref),file);fclose(file);if(got!=sizeof(ref))return -66;
    uint8_t *y=target,*uv=y+pitch*H;
    memset(y,0xcc,capacity());
    for(unsigned row=0;row<H;++row)memcpy(y+row*pitch,ref+row*W,W);
    for(unsigned row=0;row<H/2;++row)for(unsigned x=0;x<W/2;++x){
        uv[row*pitch+2*x]=ref[W*H+row*(W/2)+x];uv[row*pitch+2*x+1]=ref[W*H+W*H/4+row*(W/2)+x];
    }
    if(mode("wrong-pixels"))y[0]^=1;
    if(mode("foreign-picture"))o->pFrameBuffer=(void*)0xdeadbeef;
    if(mode("oversized-pitch"))o->framePitch=UINT32_MAX;
    if(mode("oversized-output"))o->frameBufferSize=SIZE_MAX;
    if(mode("reported-past-offer"))o->frameBufferSize=capacity()+1;
    if(mode("error-picture"))o->isErrorFrame=true;
    if(mode("unaccepted-picture")){f->isAccepted=false;}
    if(mode("unoffered-picture"))o->pFrameBuffer=blocks[7].p;
    return 0;
}
static int decode(void *d,const OrbisVideodec2InputData *in,OrbisVideodec2FrameBuffer *f,OrbisVideodec2OutputInfo *o) {
    if(mode("decode-crash"))_Exit(77);
    if(mode("decode-error"))return -67;
    if(d!=(void*)0x4321 || in->thisSize!=48 || in->auSize!=2199 || in->ptsData!=90000 || in->dtsData!=90000 ||
       in->attachedData!=0x4857444730303033ULL || decode_calls++)return -68;
    if(mode("flush-picture") || mode("no-picture")){
        f->isAccepted=true;pending=f->pFrameBuffer;return 0;
    }
    return fill_output(f,o);
}
static int flush(void *d,OrbisVideodec2FrameBuffer *f,OrbisVideodec2OutputInfo *o) {
    if(mode("no-picture")){f->isAccepted=true;return 0;}
    return fill_output(f,o);
}
static int picture_info(const OrbisVideodec2OutputInfo *o,void *first,void *second) {
    if(mode("picture-info-crash"))_Exit(77);
    if(mode("picture-info-error"))return -69;
    PictureInfo *p=first;
    if(p->this_size!=0x78 || second || !o->isValid)return -70;
    p->is_valid=true;p->pts_data=p->dts_data=90000;p->attached_data=0x4857444730303033ULL;
    p->profile_idc=66;p->level_idc=30;p->idr_pictureflag=1;
    p->pic_width_in_mbs_minus1=W/16-1;p->pic_height_in_map_units_minus1=H/16-1;p->frame_mbs_only_flag=1;
    if(mode("wrong-timestamp"))p->pts_data++;
    if(mode("wrong-crop")){p->frame_cropping_flag=1;p->frame_crop_bottom_offset=1;}
    if(mode("metadata-overrun"))((uint8_t*)first)[sizeof(PictureInfo)]=0;
    return 0;
}
static int exit_checked(const char *p,const char **args) {
    if(!mode("delete-error") && !mode("release-error") && !mode("create-error") && !mode("queue-error") &&
       !mode("allocate-error") && !mode("unmap-error") && !mode("memory-release-error") && !mode("non-executable-symbol") &&
       (released!=allocated || unmapped>released || decoder_alive || queue_alive))_Exit(87);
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
    FN("sceSystemServiceLoadExec",exit_checked)
#undef FN
    return base_dlsym(h,name,out);
}
