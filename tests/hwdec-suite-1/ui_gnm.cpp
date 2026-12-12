/* SPDX-License-Identifier: GPL-3.0-only
 * Experimental backend: complete GfxManager framebuffer setup and
 * GpuVideoRenderer from Moonlight DX69a985c (GPL3+), OpenGNM4b295ca (MIT).
 * Separate process/package: no Piglet context or other renderer competes.
 */
#include "ui.h"
#include "gnm_trace.h"
#include <cstddef>
extern "C" {
#include "../hwdec-standalone/diag.h"
int suite_artifact(const char*,const void*,size_t);
}
#include <orbis/libkernel.h>
#include <orbis/VideoOut.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/SystemService.h>
#define _Static_assert static_assert
#include <gnm_rendertarget.h>
#include <gpuaddr.h>
#include <gnmdriver.h>
#include <platform.h>
#undef _Static_assert
#include "vendor/moonlight-dx/GpuVideoRenderer.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
static ps4::GpuVideoRenderer *renderer;
static GnmRenderTarget target;
static int video=-1;static void *memory,*buffers[2],*last_buffer;static off_t offset;static size_t memory_size,frame_bytes;
static unsigned slot,vw,vh,draws;static uint64_t video_flips;static int vmode;static int64_t flip_serial=1;
static unsigned char *atlas,*canvas;static char title[128],footer[256];
static bool allocated,mapped,submitted_uncertain;
static int present(){
 if(!diag_before("VideoOut flip"))return -1;
 int rc=sceVideoOutSubmitFlip(video,(int32_t)slot,ORBIS_VIDEO_OUT_FLIP_VSYNC,flip_serial);
 if(!diag_after("VideoOut flip",rc) || rc<0){submitted_uncertain=true;return -1;}
 rc=sceGnmSubmitDone();if(rc<0){submitted_uncertain=true;return -1;}
 uint64_t start=sceKernelGetProcessTime();
 for(;;){OrbisVideoOutFlipStatus status={};rc=sceVideoOutGetFlipStatus(video,&status);if(rc<0){submitted_uncertain=true;return -1;}
  if(status.flipArg==flip_serial)break;
  if(sceKernelGetProcessTime()-start>2000000){submitted_uncertain=true;diag_log("VideoOut flip observation timeout; buffer retained");return -1;}
  sceKernelUsleep(1000);
 }
 last_buffer=buffers[slot];slot^=1;flip_serial++;return 0;
}
static void text(const char*s,unsigned top){unsigned x=80,y=top;
 for(const unsigned char*p=(const unsigned char*)s;*p;p++){
  if(*p=='\n'){x=80;y+=54;continue;}unsigned c=*p;if(c<32 || c>126)c='?';c-=32;
  for(unsigned row=0;row<54;row++)for(unsigned col=0;col<36;col++){
   unsigned px=x+col,py=y+row;if(px>=1920 || py>=1080)continue;
   unsigned alpha=atlas[(((c/16)*36+row*2/3)*384+(c%16)*24+col*2/3)*4+3];if(!alpha)continue;
   auto out=canvas+((size_t)py*1920+px)*4;out[0]=out[1]=out[2]=255;out[3]=(unsigned char)alpha;
  }
  x+=36;
 }
}
static void hud(){memset(canvas,0,1920*1080*4);for(unsigned y=0;y<1080;y++)if(y<130 || y>900)for(unsigned x=0;x<1920;x++){auto p=canvas+((size_t)y*1920+x)*4;p[3]=180;}text(title,20);text(footer,920);}
extern "C" int ui_open(){
 if(!diag_before("OpenGNM native display initialization"))return -1;
 if(!diag_before("GPU SystemService module load"))return -1;
 int init=sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);if(!diag_after("GPU SystemService module load",init) || init)return -1;
 if(!diag_before("GPU UserService module load"))return -1;
 init=sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_USER_SERVICE);if(!diag_after("GPU UserService module load",init) || init)return -1;
 OrbisUserServiceInitializeParams param={};param.priority=ORBIS_KERNEL_PRIO_FIFO_LOWEST;
 if(!diag_before("GPU UserService initialize"))return -1;
 init=sceUserServiceInitialize(&param);if(!diag_after("GPU UserService initialize",init) || (init && (uint32_t)init!=ORBIS_USER_SERVICE_ERROR_ALREADY_INITIALIZED))return -1;
 if(!diag_before("GPU HideSplashScreen"))return -1;sceSystemServiceHideSplashScreen();if(!diag_after("GPU HideSplashScreen",0))return -1;int32_t user=ORBIS_VIDEO_USER_MAIN;
 if(!diag_before("GPU GetInitialUser"))return -1;init=sceUserServiceGetInitialUser(&user);if(!diag_after("GPU GetInitialUser",init) || init)return -1;
 if(!diag_before("GPU VideoOutOpen"))return -1;video=sceVideoOutOpen(user,ORBIS_VIDEO_OUT_BUS_MAIN,0,nullptr);if(!diag_after("GPU VideoOutOpen",video) || video<0)return -1;
 if(!diag_before("GPU VideoOutGetResolutionStatus"))return -1;OrbisVideoOutResolutionStatus display={};int display_rc=sceVideoOutGetResolutionStatus(video,&display);if(!diag_after("GPU VideoOutGetResolutionStatus",display_rc))return -1;
 diag_log("OUTPUT observation rc=%d display=%ux%u; diagnostic target remains1920x1080 SDR, no HDR or4K-output support claim",display_rc,display.width,display.height);
 GnmRenderTargetCreateInfo ci={};ci.width=1920;ci.height=1080;ci.pitch=0;ci.numslices=1;ci.colorfmt=GNM_FMT_R8G8B8A8_UNORM;ci.colortilemodehint=GNM_TM_DISPLAY_2D_THIN;ci.mingpumode=sceGnmGpuMode();ci.numsamples=1;ci.numfragments=1;
 if(sceGnmCreateRenderTarget(&target,&ci)!=GNM_ERROR_OK)return -1;
 uint64_t bytes=0;uint32_t align=0;if(sceGnmRtCalcByteSize(&bytes,&align,&target)!=GNM_ERROR_OK || !bytes || bytes>32u*1024*1024 || align>0x200000)return -1;
 frame_bytes=(size_t)bytes;memory_size=(frame_bytes*2+0x1fffff)&~(size_t)0x1fffff;
 if(!diag_after("OpenGNM native display initialization",0) || !diag_before("GPU VideoOut direct memory allocation"))return -1;
 int rc=sceKernelAllocateDirectMemory(0,(off_t)sceKernelGetDirectMemorySize(),memory_size,0x200000,3,&offset);if(!diag_after("GPU VideoOut direct memory allocation",rc) || rc)return -1;allocated=true;
 if(!diag_before("GPU VideoOut direct memory map"))return -1;
 rc=sceKernelMapDirectMemory(&memory,memory_size,0x33,0,offset,0x200000);if(!diag_after("GPU VideoOut direct memory map",rc) || rc || !memory)return -1;mapped=true;
 if(!diag_before("GPU initial framebuffer clear before registration"))return -1;memset(memory,0,memory_size);sceGnmFlushGarlic();if(!diag_after("GPU initial framebuffer clear before registration",0))return -1;
 buffers[0]=memory;buffers[1]=(uint8_t*)memory+frame_bytes;
 OrbisVideoOutBufferAttribute attr={};sceVideoOutSetBufferAttribute(&attr,ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB,ORBIS_VIDEO_OUT_TILING_MODE_TILE,ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9,1920,1080,sceGnmRtGetPitch(&target));
 if(!diag_before("GPU VideoOut register tiled buffers"))return -1;
 rc=sceVideoOutRegisterBuffers(video,0,buffers,2,&attr);if(!diag_after("GPU VideoOut register tiled buffers",rc) || rc)return -1;
 if(!diag_before("GPU VideoOutSetFlipRate60Hz"))return -1;rc=sceVideoOutSetFlipRate(video,ORBIS_VIDEO_OUT_FLIP_60HZ);if(!diag_after("GPU VideoOutSetFlipRate60Hz",rc) || rc)return -1;
 renderer=new ps4::GpuVideoRenderer();if(!diag_before("Moonlight DX renderer initialize"))return -1;
 auto result=renderer->initialize(1920,1080);if(!diag_after("Moonlight DX renderer initialize",(int)result.category) || !result.succeeded())return -1;
 atlas=(unsigned char*)malloc(384*216*4);canvas=(unsigned char*)malloc(1920*1080*4);if(!atlas || !canvas)return -1;
 FILE*f=fopen("/app0/assets/font.bin","rb");if(!f)return -1;size_t n=fread(atlas,1,384*216*4,f);fclose(f);if(n!=384*216*4)return -1;
 diag_log("GPU display pitch=%u frame_bytes=%zu explicit_display_memory=%zu gpu_mode=%d; direct decoded NV12 textures, no intermediate copy",sceGnmRtGetPitch(&target),frame_bytes,memory_size,(int)sceGnmGpuMode());
 return 0;
}
extern "C" int ui_poll(){return 0;}
extern "C" int ui_status(const char*t,const char*body,const char*f){
 if(!renderer)return -1;snprintf(title,sizeof(title),"%s",t);snprintf(footer,sizeof(footer),"%s",f);
 memset(canvas,0,1920*1080*4);for(size_t i=0;i<1920u*1080;i++)canvas[i*4+3]=255;text(t,70);text(body,180);text(f,880);
 auto r=renderer->stageOverlay(canvas,1920,1080,1920*4);if(!r.succeeded())return -1;
 if(!diag_before("GPU progress overlay"))return -1;
 r=renderer->blendOverlay(renderer->overlayStaging(),1920,1080,1920*4,buffers[slot],1920,1080);
 if(!diag_after("GPU progress overlay",(int)r.category) || !r.succeeded()){submitted_uncertain=true;return -1;}
 if(present())return -1;hud();r=renderer->stageOverlay(canvas,1920,1080,1920*4);return r.succeeded()?0:-1;
}
extern "C" const char*ui_extensions(){return "OpenGNM4b295ca, Moonlight DX69a985c; native GPU sampler path; not EGL/Piglet";}
extern "C" int ui_video_open(unsigned w,unsigned h,int mode,int check){vw=w;vh=h;vmode=mode;draws=0;video_flips=0;return w && h && (mode==1 || mode==4)?0:-1;}
extern "C" int ui_video_frame(const uint8_t*nv,unsigned pitch,unsigned rows,const uint8_t*unused,int mode){
 (void)unused;if(!renderer || mode!=vmode || pitch<vw || rows<vh)return -1;
 ps4::GpuVideoFrame f;f.yPlane=const_cast<uint8_t*>(nv);f.uvPlane=const_cast<uint8_t*>(nv)+(size_t)pitch*rows;f.width=vw;f.height=vh;f.surfaceHeight=rows;f.pitch=pitch;f.colorSpace=1;f.colorRange=0;
 if(!diag_before("OpenGNM decoded NV12 render EOP"))return -1;
 auto r=!draws?renderer->renderFrame(f,buffers[slot],1920,1080):renderer->renderFrameWithOverlay(f,renderer->overlayStaging(),1920,1080,1920*4,buffers[slot],1920,1080);
 if(!diag_after("OpenGNM decoded NV12 render EOP",(int)r.category) || !r.succeeded() || gnm_trace_error){submitted_uncertain=true;return -1;}
 draws++;int pr=present();if(!pr)video_flips++;return pr;
}
static int rounded(float x){if(x<0)return 0;if(x>255)return 255;return (int)floorf(x+.5f);}
extern "C" int ui_video_compare(const uint8_t*nv,unsigned pitch,unsigned rows){
 if(!last_buffer || draws!=1)return -1;
 /* Use the library's authoritative render-target descriptor to detile.
  * Never assume linear VideoOut layout or invent a tiled-address formula. */
 auto info=sceGnmRtBuildInfo(&target);GpaTilingParams tp={};GpaSurfaceContext ctx={};
 if(sceGpaTpInit(&tp,&info,0,0)!=GPA_ERR_OK || sceGpaInitSurfaceContext(&ctx,frame_bytes,&tp)!=GPA_ERR_OK)return -1;
 uint8_t*copy=(uint8_t*)malloc(frame_bytes),*pixels=(uint8_t*)calloc(1920u*1080,4),*source=(uint8_t*)malloc((size_t)vw*vh*3/2);if(!copy || !pixels || !source){free(copy);free(pixels);free(source);return -1;}
 memcpy(copy,last_buffer,frame_bytes);
 for(unsigned y=0;y<vh;y++)memcpy(source+(size_t)y*vw,nv+(size_t)y*pitch,vw);
 for(unsigned y=0;y<vh/2;y++)memcpy(source+(size_t)vw*vh+(size_t)y*vw,nv+(size_t)pitch*rows+(size_t)y*pitch,vw);
 unsigned bad=0,maxdiff=0;int rc=0;
 for(unsigned y=0;y<1080 && !rc;y++)for(unsigned x=0;x<1920;x++){
  uint64_t off=0,bit=0;if(sceGpaComputeSurfaceCoord(&off,&bit,&ctx,x,y,0,0)!=GPA_ERR_OK || bit || off>frame_bytes-4){rc=-1;break;}
  memcpy(pixels+((size_t)y*1920+x)*4,copy+off,4);
  unsigned sx=(unsigned)(((uint64_t)x*2+1)*vw/(1920*2)),sy=(unsigned)(((uint64_t)y*2+1)*vh/(1080*2));if(sx>=vw || sy>=vh){rc=-1;break;}
  float Y=(source[(size_t)sy*vw+sx]-16)*1.16438356f;const uint8_t*uv=source+(size_t)vw*vh+(size_t)(sy/2)*vw+(sx/2)*2;float U=uv[0]-128,V=uv[1]-128;
  int expected[]={rounded(Y+1.79274107f*V),rounded(Y-.21324861f*U-.53290933f*V),rounded(Y+2.11240179f*U)};
  for(unsigned c=0;c<3;c++){unsigned diff=(unsigned)abs((int)copy[off+c]-expected[c]);if(diff>maxdiff)maxdiff=diff;if(diff>3)bad++;}
 }
 diag_log("GNM RGB CORRECTNESS full_pixels=2073600 channels_above3=%u max_error=%u detile_rc=%d; native sampler pitch=%u, no decoded-frame copy",bad,maxdiff,rc,pitch);
 if(suite_artifact("gpu-first-frame-1920x1080.rgba",pixels,1920u*1080*4))rc=-1;
 free(copy);free(pixels);free(source);return rc || bad?-1:0;
}
extern "C" uint64_t ui_confirmed_flips(){return video_flips;}
extern "C" uint64_t ui_graphics_memory(){return memory_size+gnm_allocated_bytes;}
extern "C" void ui_video_close(){/* No surface leases survive EOP + flip observation. */}
extern "C" int ui_close(){
 if(submitted_uncertain){diag_log("GPU cleanup deferred to process exit: submission ownership uncertain");return -1;}
 if(!diag_before("OpenGNM renderer shutdown"))return -1;if(renderer){renderer->shutdown();if(gnm_trace_error)return -1;delete renderer;renderer=nullptr;}if(!diag_after("OpenGNM renderer shutdown",0))return -1;
 if(video>=0){if(!diag_before("GPU VideoOut close"))return -1;int rc=sceVideoOutClose(video);if(!diag_after("GPU VideoOut close",rc) || rc)return -1;video=-1;}
 if(mapped){if(!diag_before("GPU VideoOut unmap"))return -1;int rc=sceKernelMunmap(memory,memory_size);if(!diag_after("GPU VideoOut unmap",rc) || rc)return -1;mapped=false;}
 if(allocated){if(!diag_before("GPU VideoOut release memory"))return -1;int rc=sceKernelReleaseDirectMemory(offset,memory_size);if(!diag_after("GPU VideoOut release memory",rc) || rc)return -1;allocated=false;}
 free(atlas);free(canvas);atlas=canvas=nullptr;return 0;
}
