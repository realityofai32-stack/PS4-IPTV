/* SPDX-License-Identifier: GPL-3.0-or-later
 * Native initialization derived from CORE / XCloud4 (GPL3). Buffered input,
 * native picture identity/PTS, experimental WB Onion picture output.
 * Decoder GPU work memory stays Garlic. WB output verified physically in HWDG00013.
 * No changes to the historical broker or stable software decoder.
 */
#include "session.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
namespace hwi {
static constexpr size_t ALIGN=0x4000,MAX_DIRECT=256u<<20,MAX_FRAME=16u<<20;
// platform.c keeps 24 direct memory blocks: 4 of the decoder, the output pictures and depth + 1 compressed ones
static_assert(4+hwdec::MAX_OUTPUTS+(int)hwdec::MAX_DEPTH+1<=24,"more blocks than platform.c can hold");
Session::Session(Api a):api(a),owner(std::this_thread::get_id()),codecOwner(owner){}
Session::~Session(){free(staging);/* Native ownership changes require explicit close on owner. */}
bool Session::onOwner()const{return owner==std::this_thread::get_id();}
bool Session::onDecoder()const{return codecOwner==std::this_thread::get_id();}
bool Session::bindDecoderThread(std::thread::id id){if(!onOwner() || !decoder || broken || metrics.submitted || ready>=0 || id==std::thread::id())return false;codecOwner=id;return true;}
int Session::fail(int32_t rc,bool uncertain){broken=true;metrics.error=rc?rc:-1;metrics.uncertain|=uncertain;return -1;}
bool Session::block(Block&b,size_t bytes,size_t align,unsigned type){
 if(!bytes)return true;if(bytes>MAX_DIRECT || align>0x200000 || (align && (align&(align-1))))return false;
 align=std::max(align,ALIGN);if(bytes>SIZE_MAX-ALIGN)return false;size_t rounded=(bytes+ALIGN-1)&~(ALIGN-1);
 if(metrics.direct_bytes>MAX_DIRECT-rounded)return false;
 b.p=api.allocate(rounded,align,type);if(!b.p)return false;b.n=rounded;metrics.direct_bytes+=rounded;metrics.peak_direct_bytes=std::max(metrics.direct_bytes,metrics.peak_direct_bytes);return true;
}
bool Session::open(const hwdec::Traits&t,const hwdec::Plan&plan){
 const unsigned pipeline=plan.pipeline;const hwdec::Plan allowed=hwdec::plan(t,plan.extended,pipeline);
 if(!onOwner() || decoder || queue || broken || !api.queryCompute || !api.queue || !api.releaseQueue || !api.queryDecoder || !api.create || !api.destroy || !api.decode || !api.drain || !api.reset || !api.picture || !api.allocate || !api.release || !api.clock)return false;
 // the plan is computed again here: a caller cannot widen it
 if(!t.valid || !plan.ok() || !allowed.ok() || allowed.extended!=plan.extended || allowed.pipeline!=pipeline || allowed.dpb!=plan.dpb || allowed.outputs!=plan.outputs || plan.outputs<8 || plan.outputs>(int)output.size() || t.codedWidth>1920 || t.codedHeight>1088)return false;
 traits=t;inputCount=pipeline+1;outputCount=(unsigned)plan.outputs;dpb=plan.dpb;extended=plan.extended;vd2::ComputeMemoryInfo cm{};cm.thisSize=sizeof(cm);
#define INITCALL(label,expr) do{if(api.trace)api.trace(label,true,0);int r=(expr);if(api.trace)api.trace(label,false,r);if(r){fail(r);return false;}}while(0)
 INITCALL("QueryComputeMemoryInfo",api.queryCompute(&cm));if(cm.thisSize!=sizeof(cm) || !block(compute,cm.cpuGpuMemorySize,ALIGN,0))return fail(-3001),false;
 cm.pCpuGpuMemory=compute.p;vd2::ComputeConfigInfo cc{};cc.thisSize=sizeof(cc);
 if(api.trace)api.trace("AllocateComputeQueue",true,0);int qr=api.queue(&cc,&cm,&queue);if(api.trace)api.trace("AllocateComputeQueue",false,qr);if(qr || !queue)return fail(qr?qr:-3002,true),false;
 vd2::DecoderConfigInfo cfg{};cfg.thisSize=sizeof(cfg);cfg.resourceType=1;cfg.codecType=1;cfg.profile=100;cfg.maxLevel=t.level;cfg.maxFrameWidth=t.codedWidth;cfg.maxFrameHeight=t.codedHeight;cfg.maxDpbFrameCount=plan.dpb;cfg.decodePipelineDepth=pipeline;cfg.computeQueue=queue;cfg.cpuAffinityMask=0x3f;cfg.cpuThreadPriority=700;cfg.optimizeProgressiveVideo=true;
 vd2::DecoderMemoryInfo dm{};dm.thisSize=sizeof(dm);INITCALL("QueryDecoderMemoryInfo",api.queryDecoder(&cfg,&dm));
 if(dm.thisSize!=sizeof(dm) || dm.maxFrameBufferSize<(size_t)t.codedWidth*t.codedHeight*3/2 || dm.maxFrameBufferSize>MAX_FRAME)return fail(-3003),false;
 frame_size=dm.maxFrameBufferSize;
 if(!block(cpu,dm.cpuMemorySize,ALIGN,0)||!block(gpu,dm.gpuMemorySize,ALIGN,3)||!block(shared,dm.cpuGpuMemorySize,ALIGN,0))return fail(-3004),false;
 dm.pCpuMemory=cpu.p;dm.pGpuMemory=gpu.p;dm.pCpuGpuMemory=shared.p;
 for(unsigned i=0;i<outputCount;i++)if(auto&b=output[i];!block(b,frame_size+sizeof(vd2::AvcPictureInfo),dm.frameBufferAlignment,0))return fail(-3005),false;
 // Retain each AU through the return of the depth-th subsequent native call.
 // A depth+1 ring avoids overwriting it BEFORE that retirement call returns.
 for(unsigned i=0;i<inputCount;i++)if(!block(input[i],hwdec::MAX_AU_BYTES,ALIGN,0))return fail(-3006),false;
 // WB Onion output is copied directly into FFmpeg I420; no WC staging allocation.
 if(api.trace)api.trace("CreateDecoder",true,0);int r=api.create(&cfg,&dm,&decoder);if(api.trace)api.trace("CreateDecoder",false,r);
 if(r || !decoder)return fail(r?r:-3008,true),false;
 metrics.sessions++;waitingIdr=true;return true;
#undef INITCALL
}
int Session::take(const vd2::OutputInfo&o,int offered,Frame&frame){
 if(!o.isValid)return 0;int index=-1;for(unsigned i=0;i<outputCount;i++)if(o.pFrameBuffer==output[i].p && (held[i] || (int)i==offered))index=(int)i;
 if(index<0)return fail(FAULT_BUFFER);if(ready>=0)return fail(FAULT_ORDER);if(o.thisSize!=sizeof(o))return fail(FAULT_RECORD);
 if(o.isErrorFrame)return fail(FAULT_ERROR_FRAME);if(o.pictureCount!=1)return fail(FAULT_PICTURES);if(o.codecType!=1)return fail(FAULT_CODEC);
 if(o.frameWidth!=(unsigned)traits.codedWidth || (o.frameHeight!=(unsigned)traits.height && o.frameHeight!=(unsigned)traits.codedHeight))return fail(FAULT_SIZE);
 if(o.framePitch<(unsigned)traits.codedWidth || o.framePitch>8192 || (o.framePitch&1))return fail(FAULT_PITCH);
 if(o.frameBufferSize>frame_size || (size_t)o.framePitch*traits.codedHeight*3/2>o.frameBufferSize)return fail(FAULT_BYTES);
 struct alignas(16) Guard {vd2::AvcPictureInfo p;uint8_t guard[32];}g{};g.p.thisSize=sizeof(g.p);memset(g.guard,0xa5,sizeof(g.guard));int rc=api.picture(&o,&g.p,nullptr);
 if(rc)return fail(rc);for(auto b:g.guard)if(b!=0xa5)return fail(-3011,true);
 auto&p=g.p;if(!p.isValid || p.thisSize!=sizeof(p) || !p.attachedData || p.field_pic_flag)return fail(-3012);
 Stamp&s=stamps[p.attachedData%stamps.size()];if(!s.live || s.id!=p.attachedData || p.ptsData!=(s.pts==INT64_MIN?vd2::TIMESTAMP_INVALID:(uint64_t)s.pts))return fail(-3013);
 if((p.video_signal_type_present_flag && p.video_full_range_flag) || (p.colour_description_present_flag && (!hwdec::colourOk(p.colour_primaries) || !hwdec::colourOk(p.transfer_characteristics) || !hwdec::colourOk(p.matrix_coefficients))))return fail(FAULT_COLOUR);
 if(p.frame_cropping_flag && (p.frame_crop_left_offset || p.frame_crop_top_offset || p.frame_crop_right_offset || p.frame_crop_bottom_offset!=(unsigned)(traits.codedHeight-traits.height)))return fail(FAULT_CROP);
 frame={traits.width,traits.height,s.pts,s.id};s.live=false;ready=index;readyInfo=o;metrics.frames++;return 1;
}
int Session::video(const uint8_t*au,size_t size,int64_t pts,int64_t dts,Frame&frame){
 if(!onDecoder() || !decoder || broken || ready>=0)return -1;int slot=-1;for(unsigned i=0;i<outputCount;i++)if(!held[i]){slot=(int)i;break;}if(slot<0)return fail(-3020);
 vd2::FrameBuffer f{};f.thisSize=sizeof(f);f.pFrameBuffer=output[slot].p;f.frameBufferSize=frame_size;vd2::OutputInfo o{};o.thisSize=sizeof(o);
 vd2::InputData in{};const bool trace=calls<3 || !au || calls%24==0;
 if(au){
  Block&compressed=input[calls%inputCount];
  if(!size || size>compressed.n || size>hwdec::MAX_AU_BYTES || nextId==UINT64_MAX)return fail(-3021);
  Stamp&s=stamps[nextId%stamps.size()];if(s.live)return fail(-3022);
  memcpy(compressed.p,au,size);in.thisSize=sizeof(in);in.pAuData=compressed.p;in.auSize=size;in.ptsData=pts==INT64_MIN?vd2::TIMESTAMP_INVALID:(uint64_t)pts;in.dtsData=dts==INT64_MIN?vd2::TIMESTAMP_INVALID:(uint64_t)dts;in.attachedData=nextId;s={nextId++,pts,true};metrics.submitted++;
 }
 if(trace && api.trace)api.trace(au?"Decode batch boundary":"Flush",true,0);uint64_t start=api.clock();int rc=au?api.decode(decoder,&in,&f,&o):api.drain(decoder,&f,&o);uint64_t elapsed=api.clock()-start;
 if(trace && api.trace)api.trace(au?"Decode batch boundary":"Flush",false,rc);if(au)metrics.decode_us+=elapsed;else metrics.flush_calls++;calls++;
 if(f.isAccepted)held[slot]=true; // OUTPUT ownership, never input consumption.
 if(rc)return fail(rc);if(elapsed>10000000)return fail(-3023);return take(o,slot,frame);
}
int Session::decode(const uint8_t*au,size_t size,int64_t pts,int64_t dts,Frame&out){
 if(!onDecoder() || !au || !size || size>hwdec::MAX_AU_BYTES)return -1;auto info=hwdec::inspect(au,size);
 if(info.sps && (!info.traits.valid || hwdec::check(info.traits)!=hwdec::Reason::None || info.traits.codedWidth!=traits.codedWidth || info.traits.codedHeight!=traits.codedHeight || info.traits.width!=traits.width || info.traits.height!=traits.height || info.traits.maxRefFrames>dpb || (extended && info.traits.maxDecBuffering>dpb) || info.traits.level>traits.level))return fail(FAULT_SPS);
 if(waitingIdr){if(!info.idr)return 0;waitingIdr=false;}return video(au,size,pts,dts,out);
}
int Session::drain(Frame&f){int rc=video(nullptr,0,0,0,f);if(!rc)for(const auto&s:stamps)if(s.live)return fail(-3031);return rc;}
bool Session::copy(uint8_t*y,int ly,uint8_t*u,int lu,uint8_t*v,int lv){
 if(!onDecoder() || broken || ready<0 || !y || !u || !v || ly<traits.width || lu<traits.width/2 || lv<traits.width/2)return false;
 size_t n=(size_t)readyInfo.framePitch*traits.codedHeight*3/2;if(n>frame_size)return fail(-3040),false;
 uint64_t start=api.clock();
 if(!hwdec::copyNv12((const uint8_t*)readyInfo.pFrameBuffer,n,(int)readyInfo.framePitch,traits.codedHeight,0,0,traits.width,traits.height,y,ly,u,lu,v,lv))return fail(-3042),false;
 metrics.planar_us+=api.clock()-start;held[ready]=false;ready=-1;metrics.copied++;return true;
}
bool Session::reset(){
 if(!onDecoder() || !decoder || broken)return false;if(api.trace)api.trace("Reset",true,0);int rc=api.reset(decoder);if(api.trace)api.trace("Reset",false,rc);if(rc)return fail(rc),false;
 held.fill(false);stamps.fill({});ready=-1;waitingIdr=true;metrics.resets++;return true;
}
bool Session::close(){
 if(!onOwner() || metrics.uncertain)return false;
 if(decoder){if(api.trace)api.trace("DeleteDecoder",true,0);int rc=api.destroy(decoder);if(api.trace)api.trace("DeleteDecoder",false,rc);if(rc)return fail(rc,true),false;decoder=nullptr;}
 if(queue){if(api.trace)api.trace("ReleaseComputeQueue",true,0);int rc=api.releaseQueue(queue);if(api.trace)api.trace("ReleaseComputeQueue",false,rc);if(rc)return fail(rc,true),false;queue=nullptr;}
 auto drop=[&](Block&b){if(!b.p)return true;if(!api.release(b.p,b.n))return fail(-3050,true),false;metrics.direct_bytes-=b.n;b={};return true;};
 for(auto&b:output)if(!drop(b))return false;
 for(auto&b:input)if(!drop(b))return false;
 if(!drop(shared)||!drop(gpu)||!drop(cpu)||!drop(compute))return false;
 free(staging);staging=nullptr;staging_size=0;held.fill(false);stamps.fill({});ready=-1;return true;
}
}
