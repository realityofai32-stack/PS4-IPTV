/* SPDX-License-Identifier: GPL-3.0-or-later
 * Implements V7's unchanged FFmpeg bridge API with the CORE-derived Session.
 * Initialization/destruction use the Piglet owner; tested-baseline decode is
 * main-thread, later scenarios exercise upstream-style dedicated codec work.
 * No timestamp sorting, RGB conversion, kernel patch,
 * graphics-context replacement, or native retry after uncertain consumption.
 */
#include "bridge.h"
#include "platform.h"
#include "../../src/player/hwdec/v7hw_bridge.h"
#ifdef HWDIAG_HOST_TEST
#include <openssl/sha.h>
using mbedtls_sha256_context=SHA256_CTX;
static void mbedtls_sha256_init(SHA256_CTX*){}
static void mbedtls_sha256_free(SHA256_CTX*){}
static int mbedtls_sha256_starts_ret(SHA256_CTX*c,int){return SHA256_Init(c)==1?0:-1;}
static int mbedtls_sha256_update_ret(SHA256_CTX*c,const uint8_t*p,size_t n){return SHA256_Update(c,p,n)==1?0:-1;}
static int mbedtls_sha256_finish_ret(SHA256_CTX*c,uint8_t*p){return SHA256_Final(p,c)==1?0:-1;}
#else
extern "C" {
#include <mbedtls/sha256.h>
}
#endif
#include <cstring>
#include <cstdio>
#include <sstream>
#include <vector>
#include <atomic>
namespace hwi {
static std::atomic<bool>injected{false};static Actor*actor;static Actor*workerActor;static Actor*codecActor;static std::atomic<bool>codecBusy{false},faultPublished{false};static Api native;static Session*session;static const Spec*spec;static int serial,current=-1;static Frame ready;
static Stats totals;static unsigned copiedIndex,hashes,hashFails,opens,refusals;static bool disabled,critical,sessionCollected;static const char*reason="";
static int64_t lastPts;static unsigned backwards;static bool firstPts;
static void log(const char*s){if(actor->call([&]{hwi_log(s);return 0;})<0)_Exit(98);}
static void trace(const char*s,bool before,int64_t rc){if(actor->call([&]{hwi_trace(s,before,rc);return 0;})<0)_Exit(98);}
struct CodecScope {CodecScope(){codecBusy=true;}~CodecScope(){if(session && session->uncertain())faultPublished=true;codecBusy=false;}};
static bool release(void*p,size_t n){return hwi_release(p,n)!=0;}
void initialize(Actor*a,Actor*w){actor=a;workerActor=w;codecActor=a;int rc=hwi_modules();if(rc){hwi_log("Native module initialization failed; individual HW cases must fail or skip, software remains available");return;}
#define LOAD(field,name) native.field=reinterpret_cast<decltype(native.field)>(hwi_symbol("sceVideodec2" name))
 LOAD(queryCompute,"QueryComputeMemoryInfo");LOAD(queue,"AllocateComputeQueue");LOAD(releaseQueue,"ReleaseComputeQueue");LOAD(queryDecoder,"QueryDecoderMemoryInfo");LOAD(create,"CreateDecoder");LOAD(destroy,"DeleteDecoder");LOAD(decode,"Decode");LOAD(drain,"Flush");LOAD(reset,"Reset");LOAD(picture,"GetPictureInfo");
#undef LOAD
 native.allocate=hwi_allocate;native.release=release;native.clock=hwi_clock;native.trace=trace;
}
static void collect(){if(!session)return;const auto&m=session->stats();
 totals.submitted+=m.submitted;totals.frames+=m.frames;totals.copied+=m.copied;totals.decode_us+=m.decode_us;totals.stage_us+=m.stage_us;totals.planar_us+=m.planar_us;totals.peak_direct_bytes=std::max(totals.peak_direct_bytes,m.peak_direct_bytes);totals.resets+=m.resets;totals.flush_calls+=m.flush_calls;totals.sessions+=m.sessions;if(m.error)totals.error=m.error;
}
void forceCleanup(){if(!session)return;if(codecBusy){critical=true;faultPublished=true;return;}if(!sessionCollected){collect();sessionCollected=true;}if(critical)return;bool ok=session->close();critical|=!ok || session->uncertain() || hwi_critical();if(critical)faultPublished=true;if(session->stats().error)totals.error=session->stats().error;if(!critical){delete session;session=nullptr;}current=-1;}
bool injectionOccurred(){return injected.load();}
bool unsafe(){return faultPublished.load() || hwi_critical();}
void begin(const Spec*s){forceCleanup();injected=false;spec=s;totals={};copiedIndex=hashes=hashFails=opens=refusals=backwards=0;disabled=false;firstPts=true;lastPts=0;reason="";}
std::string finish(){forceCleanup();std::ostringstream o;o<<"\"frame_memory\":\"WB_Onion\",\"transfer\":\"direct_cached_NV12_to_I420\",\"native_submitted\":"<<totals.submitted<<",\"native_frames\":"<<totals.frames<<",\"native_copied\":"<<totals.copied<<",\"sampled_pixel_hashes\":"<<hashes<<",\"pixel_mismatches\":"<<hashFails<<",\"decode_api_us\":"<<totals.decode_us<<",\"NV12_staging_us\":"<<totals.stage_us<<",\"cached_I420_copy_us\":"<<totals.planar_us<<",\"peak_native_direct_bytes\":"<<totals.peak_direct_bytes<<",\"native_sessions\":"<<totals.sessions<<",\"open_attempts\":"<<opens<<",\"open_refusals\":"<<refusals<<",\"native_resets\":"<<totals.resets<<",\"empty_or_picture_flush_calls\":"<<totals.flush_calls<<",\"native_returned_error\":"<<totals.error<<",\"output_PTS_decreases_within_epoch\":"<<backwards<<",\"native_ownership_uncertain\":"<<(unsafe()?"true":"false")<<",\"decoder_execution_thread\":\""<<(spec && spec->worker?"codec_worker":"graphics_main")<<"\",\"native_reason\":\""<<reason<<"\"";return o.str();}
Outcome outcome(){return {totals,hashes,hashFails,backwards,!unsafe()};}
static void setwhy(char*p,int n,const char*s){if(p && n>0)snprintf(p,(size_t)n,"%s",s);}
}
extern "C" int v7hw_open(const V7HwStream*stream,char*why,int n){using namespace hwi;if(!actor || !stream)return -1;
 return actor->call([&]{opens++;if(!spec || spec->software || disabled || unsafe() || session){setwhy(why,n,"native path disabled, busy or ownership uncertain");refusals++;return -1;}
  hwdec::Traits t;if(!hwdec::fromExtradata(stream->extradata,stream->extradataSize>0?(size_t)stream->extradataSize:0,t)){reason="no_valid_SPS";setwhy(why,n,"valid AVC SPS required");refusals++;return -1;}
  sessionCollected=false;session=new Session(native);if(!session->open(t,spec->pipeline)){reason="SPS_policy_or_native_open_failure";setwhy(why,n,"outside validated AVC envelope or native initialization failed");refusals++;forceCleanup();return -1;}
  codecActor=spec->worker && workerActor?workerActor:actor;
  if(codecActor!=actor && !session->bindDecoderThread(codecActor->ownerId())){reason="decoder_thread_binding_failed";forceCleanup();return -1;}
  current=++serial;copiedIndex=0;firstPts=true;char b[200];snprintf(b,sizeof(b),"HW_SESSION id=%d shape=%dx%d profile=%d level=%d refs=%d pipeline=%u init_owner=main decode_worker=%u",current,t.width,t.height,t.profile,t.level,t.maxRefFrames,spec->pipeline,(unsigned)(codecActor!=actor));hwi_log(b);return current;
 });}
extern "C" int v7hw_decode(int id,const uint8_t*au,int size,int64_t pts,V7HwPicture*pic){using namespace hwi;if(!actor)return -1;return codecActor->call([&]{CodecScope scope;if(!session || current!=id || disabled || unsafe() || !pic)return -1;
 if(spec->inject && session->stats().frames>=24){disabled=true;injected=true;reason="injected_returned_error_before_native_submission";log("FALLBACK INJECTION: AU was NOT submitted; FFmpeg/mpv owns software replay. No native retry.");return -1;}
 int rc=session->decode(au,size>0?(size_t)size:0,pts,INT64_MIN,ready);if(rc>0){pic->width=ready.width;pic->height=ready.height;pic->pts=ready.pts;}if(rc<0){disabled=true;reason="native_decode_or_metadata_error";}return rc;});}
extern "C" int v7hw_drain(int id,V7HwPicture*pic){using namespace hwi;if(!actor)return -1;return codecActor->call([&]{CodecScope scope;if(!session || current!=id || disabled || !pic)return -1;int rc=session->drain(ready);if(rc>0){pic->width=ready.width;pic->height=ready.height;pic->pts=ready.pts;}return rc;});}
extern "C" int v7hw_copy(int id,uint8_t*y,int ly,uint8_t*u,int lu,uint8_t*v,int lv){using namespace hwi;if(!actor)return -1;return codecActor->call([&]{CodecScope scope;if(!session || current!=id || disabled || !session->copy(y,ly,u,lu,v,lv))return -1;
 if(ready.pts!=INT64_MIN){int64_t p=ready.pts;if(!firstPts && p<lastPts)backwards++;firstPts=false;lastPts=p;}
 if(spec->fullPixels && spec->asset && !spec->seek && !spec->inject && (spec->fullPixels || copiedIndex<3 || copiedIndex+1==spec->asset->count)){
  mbedtls_sha256_context ctx;mbedtls_sha256_init(&ctx);int rc=mbedtls_sha256_starts_ret(&ctx,0);for(int r=0;r<ready.height && !rc;r++)rc=mbedtls_sha256_update_ret(&ctx,y+(size_t)r*ly,ready.width);for(int r=0;r<ready.height/2 && !rc;r++)rc=mbedtls_sha256_update_ret(&ctx,u+(size_t)r*lu,ready.width/2);for(int r=0;r<ready.height/2 && !rc;r++)rc=mbedtls_sha256_update_ret(&ctx,v+(size_t)r*lv,ready.width/2);uint8_t sha[32]={0};if(!rc)rc=mbedtls_sha256_finish_ret(&ctx,sha);mbedtls_sha256_free(&ctx);
  const CasePacket*expected=nullptr;for(unsigned i=0;i<spec->asset->count;i++)if(spec->asset->packets[i].display==copiedIndex){expected=&spec->asset->packets[i];break;}
  bool match=!rc && expected && !memcmp(sha,expected->sha,32);hashes++;if(!match)hashFails++;char hex[65];for(unsigned i=0;i<32;i++)snprintf(hex+i*2,3,"%02x",sha[i]);char b[256];snprintf(b,sizeof(b),"I420_PIXEL_CHECK frame=%u %dx%d sha256=%s match=%d (after FFmpeg stride copy, before mpv render)",copiedIndex,ready.width,ready.height,hex,match);log(b);if(!match){disabled=true;reason="I420_pixel_reference_mismatch";return -1;}
 }
 copiedIndex++;return 0;});}
extern "C" void v7hw_flush(int id){using namespace hwi;if(actor)codecActor->call([&]{CodecScope scope;if(!session || id!=current || disabled)return -1;bool ok=session->reset();copiedIndex=0;firstPts=true;if(!ok){disabled=true;reason="native_Reset_failure";}return ok?0:-1;});}
extern "C" void v7hw_close(int id){using namespace hwi;if(actor)actor->call([&]{if(id==current)forceCleanup();return 0;});}
