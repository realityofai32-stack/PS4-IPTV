/* SPDX-License-Identifier: GPL-3.0-or-later
 * NG3: adapted from tests/v7-ng2 (the extended mode at depth 1 to 4, less depth when memory is short).
 * Real unchanged FFmpeg5 h264_ps4 receive_frame wrapper + candidate bridge /
 * actor / Session. ONLY the host HAL uses the ordinary software H264 decoder
 * as a native-output oracle. This source is NOT linked into the PS4 package.
 */
#include "../../src/player/hwdec/broker.h"
#include "../../src/player/hwdec/validated/runtime.h"
#include "../../src/player/hwdec/validated/platform.h"
#include "../../src/player/hwdec/validated/session.h"
#include "../../src/player/hwdec/v7hw_bridge.h"
#include "../hwdec-suite-1/suite_assets.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}
#include <openssl/sha.h>
#include <cassert>
#include <vector>
#include <deque>
#include <map>
#include <cstring>
#include <cstdlib>
#include <atomic>
#include <thread>
#include <iostream>
#include <fstream>
#include <algorithm>
#include <chrono>
namespace {
AVCodecContext*soft;AVFrame*frame;vd2::DecoderConfigInfo cfg;std::vector<void*>blocks;std::deque<void*>outbuffers;std::map<int64_t,vd2::InputData>metadata;vd2::InputData last;bool draining;unsigned nativeCalls,returnedFrames;bool forceFailure;int forceErrorFrame;int extendedMarks,extendedClears;
size_t blockLimit;bool failCreate;unsigned mostBlocks,createCalls;
void*alloc(size_t n,size_t a,unsigned){void*p=nullptr;if(blockLimit && blocks.size()>=blockLimit)return nullptr;if(posix_memalign(&p,a,n))return nullptr;memset(p,0,n);blocks.push_back(p);return p;}
int release(void*p,size_t){auto i=std::find(blocks.begin(),blocks.end(),p);assert(i!=blocks.end());free(p);blocks.erase(i);return 1;}
int qcm(vd2::ComputeMemoryInfo*p){p->cpuGpuMemorySize=16384;return 0;}
int queue(const vd2::ComputeConfigInfo*c,const vd2::ComputeMemoryInfo*m,void**p){assert(!c->computePipeId && !c->computeQueueId && m->pCpuGpuMemory);*p=(void*)1;return 0;}
int rq(void*){assert(!soft);return 0;}
int qdm(const vd2::DecoderConfigInfo*c,vd2::DecoderMemoryInfo*m){cfg=*c;m->cpuMemorySize=m->gpuMemorySize=m->cpuGpuMemorySize=16384;m->maxFrameBufferSize=(size_t)c->maxFrameWidth*c->maxFrameHeight*3/2+120;m->frameBufferAlignment=16384;return 0;}
int create(const vd2::DecoderConfigInfo*c,const vd2::DecoderMemoryInfo*,void**p){createCalls++;mostBlocks=std::max(mostBlocks,(unsigned)blocks.size());if(failCreate)return -77;assert(!soft);cfg=*c;soft=avcodec_alloc_context3(avcodec_find_decoder_by_name("h264"));assert(soft);soft->thread_count=1;assert(avcodec_open2(soft,soft->codec,nullptr)>=0);frame=av_frame_alloc();*p=soft;draining=false;returnedFrames=0;return 0;}
int destroy(void*){avcodec_free_context(&soft);av_frame_free(&frame);outbuffers.clear();metadata.clear();return 0;}
int picture(const vd2::OutputInfo*,void*p,void*){auto*pi=(vd2::AvcPictureInfo*)p;pi->isValid=true;pi->ptsData=last.ptsData;pi->dtsData=last.dtsData;pi->attachedData=last.attachedData;return 0;}
int receive(vd2::FrameBuffer*f,vd2::OutputInfo*o){int rc=avcodec_receive_frame(soft,frame);if(rc==AVERROR(EAGAIN)||rc==AVERROR_EOF)return 0;if(rc<0)return rc;assert(frame->format==AV_PIX_FMT_YUV420P);assert(!outbuffers.empty());void*dst=outbuffers.front();outbuffers.pop_front();uint8_t*p=(uint8_t*)dst;unsigned pitch=cfg.maxFrameWidth,rows=cfg.maxFrameHeight;memset(p,0,(size_t)pitch*rows*3/2);
 for(int y=0;y<frame->height;y++)memcpy(p+(size_t)y*pitch,frame->data[0]+(size_t)y*frame->linesize[0],frame->width);
 for(int y=0;y<frame->height/2;y++)for(int x=0;x<frame->width/2;x++){p[(size_t)pitch*rows+(size_t)y*pitch+2*x]=frame->data[1][(size_t)y*frame->linesize[1]+x];p[(size_t)pitch*rows+(size_t)y*pitch+2*x+1]=frame->data[2][(size_t)y*frame->linesize[2]+x];}
 auto i=metadata.find(frame->pts);assert(i!=metadata.end());last=i->second;metadata.erase(i);o->isValid=true;o->isErrorFrame=forceErrorFrame && returnedFrames+1==(unsigned)forceErrorFrame;o->pictureCount=1;o->codecType=1;o->frameWidth=pitch;o->frameHeight=rows;o->framePitch=pitch;o->pFrameBuffer=dst;o->frameBufferSize=(size_t)pitch*rows*3/2;returnedFrames++;av_frame_unref(frame);(void)f;return 0;}
int decode(void*,const vd2::InputData*in,vd2::FrameBuffer*f,vd2::OutputInfo*o){if(forceFailure && returnedFrames>=24)return -1234;nativeCalls++;AVPacket*p=av_packet_alloc();assert(av_new_packet(p,(int)in->auSize)>=0);memcpy(p->data,in->pAuData,in->auSize);p->pts=(int64_t)in->ptsData;p->dts=AV_NOPTS_VALUE;metadata[p->pts]=*in;int rc=avcodec_send_packet(soft,p);av_packet_free(&p);if(rc<0)return rc;f->isAccepted=true;outbuffers.push_back(f->pFrameBuffer);return receive(f,o);}
int flush(void*,vd2::FrameBuffer*f,vd2::OutputInfo*o){if(!draining){assert(avcodec_send_packet(soft,nullptr)>=0);draining=true;}return receive(f,o);}
int reset(void*){avcodec_flush_buffers(soft);outbuffers.clear();metadata.clear();draining=false;return 0;}
const SuiteAsset*asset(const char*name){for(auto&a:suite_assets)if(!strcmp(a.id,name))return &a;return nullptr;}
void verify(AVFrame*f,const SuiteAsset*a,unsigned index){const CasePacket*cp=nullptr;for(unsigned i=0;i<a->count;i++)if(a->packets[i].display==index)cp=&a->packets[i];assert(cp);SHA256_CTX c;SHA256_Init(&c);for(int plane=0;plane<3;plane++){int w=plane?f->width/2:f->width,h=plane?f->height/2:f->height;for(int y=0;y<h;y++)SHA256_Update(&c,f->data[plane]+(size_t)y*f->linesize[plane],w);}uint8_t hash[32];SHA256_Final(hash,&c);assert(!memcmp(hash,cp->sha,32));}
}
extern "C" int hwi_modules(){return 0;}
extern "C" void*hwi_symbol(const char*n){
#define F(name,fn) if(!strcmp(n,"sceVideodec2" name))return(void*)&fn;
 F("QueryComputeMemoryInfo",qcm)F("AllocateComputeQueue",queue)F("ReleaseComputeQueue",rq)F("QueryDecoderMemoryInfo",qdm)F("CreateDecoder",create)F("DeleteDecoder",destroy)F("Decode",decode)F("Flush",flush)F("Reset",reset)F("GetPictureInfo",picture)
 return nullptr;
}
extern "C" uint64_t hwi_clock(){return(uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
extern "C" void*hwi_allocate(size_t n,size_t a,unsigned t){return alloc(n,a,t);}
extern "C" int hwi_release(void*p,size_t n){return release(p,n);}
extern "C" int hwi_critical(){return 0;}
extern "C" void hwi_trace(const char*,int,int64_t){}
extern "C" void hwi_log(const char*){}
extern "C" void hwi_flush_log(){}   // platform.c since NG15

extern "C" int hwi_boot(){return 0;}
extern "C" int hwi_marker(const char*){return 1;}
extern "C" int hwi_clear_marker(){return 1;}
extern "C" int hwi_extended_marker(int on){(on?extendedMarks:extendedClears)++;return 1;}
extern "C" void hwi_marker_path(const char*){}
extern "C" void hwi_export(){}
namespace v7hw {void shutdownClientService(){}}
namespace diag {enum class Level;void writef(Level,const char*,const char*,...){};void flush(){}}   // flush: termination.cpp since NG13-FIX3
int main(int argc,char**argv){assert(argc==2);av_log_set_level(AV_LOG_ERROR);auto&broker=hwdec::Broker::get();broker.setBuilt(true);broker.setMarkerPath("host");broker.setEnabled(true);assert(broker.usable());std::atomic<bool>done{false};unsigned cases=0,total=0;
 std::thread client([&]{
  auto run=[&](const char*file,const char*assetId,bool refused,bool fail,bool seek=false,int extendedDpb=0,unsigned depth=1){
   const SuiteAsset*a=asset(assetId);assert(a);AVFormatContext*fmt=nullptr;std::string path=std::string(argv[1])+"/"+file;
   assert(avformat_open_input(&fmt,path.c_str(),nullptr,nullptr)>=0);assert(avformat_find_stream_info(fmt,nullptr)>=0);int stream=av_find_best_stream(fmt,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);assert(stream>=0);
   AVCodecContext*ctx=avcodec_alloc_context3(avcodec_find_decoder_by_name("h264_ps4"));assert(ctx);assert(avcodec_parameters_to_context(ctx,fmt->streams[stream]->codecpar)>=0);ctx->pkt_timebase=fmt->streams[stream]->time_base;
   int rc=avcodec_open2(ctx,ctx->codec,nullptr);if(refused){assert(rc<0 && blocks.empty());avcodec_free_context(&ctx);avformat_close_input(&fmt);cases++;return;}
   assert(rc>=0);if(extendedDpb){auto st=broker.status();assert(cfg.decodePipelineDepth==depth && cfg.maxDpbFrameCount==extendedDpb && st.extended && st.pipeline==depth && st.dpb==extendedDpb && st.outputs==std::max(8,extendedDpb+(int)depth+2) && mostBlocks<=23);}else assert(cfg.decodePipelineDepth==4 && cfg.maxDpbFrameCount==4 && !broker.status().extended);AVPacket*p=av_packet_alloc();AVFrame*f=av_frame_alloc();unsigned count=0;int64_t previous=INT64_MIN;bool rejected=false,didReset=false;
   auto get=[&]{for(;;){int r=avcodec_receive_frame(ctx,f);if(r==AVERROR(EAGAIN)||r==AVERROR_EOF)return;if(r<0){assert(fail);rejected=true;return;}verify(f,a,count++);total++;assert(f->pts>=previous);previous=f->pts;av_frame_unref(f);}};
   while(!rejected && av_read_frame(fmt,p)>=0){if(p->stream_index==stream){int sent=avcodec_send_packet(ctx,p);if(sent<0){assert(fail);rejected=true;}else get();
     if(seek && !didReset && count>=10){avcodec_flush_buffers(ctx);assert(av_seek_frame(fmt,stream,0,AVSEEK_FLAG_BACKWARD)>=0);count=0;previous=INT64_MIN;didReset=true;}
    }av_packet_unref(p);}
   if(!fail){assert(avcodec_send_packet(ctx,nullptr)>=0);get();assert(count==(!strcmp(file,"gop24.mp4")?47:a->count));}
   else assert(rejected && count==(forceErrorFrame?(unsigned)forceErrorFrame-1:24u));
   if(seek)assert(didReset && broker.status().resets==1);av_frame_free(&f);av_packet_free(&p);avcodec_free_context(&ctx);avformat_close_input(&fmt);assert(blocks.empty() && !broker.status().active);cases++;
  };
  run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",true,false);assert(broker.usable());
  {auto s=broker.status();assert(s.lastReason==hwdec::Reason::ReferencesMode && s.refused==1 && s.errors==0 && s.setupFailures==0 && s.refs==8 && s.level==51);}
  run("avc_720p24_ref6.mp4","avc_720p24_ref6",true,false);assert(extendedMarks==0 && broker.status().errors==0);
  broker.setExtended(true);
  // NG19-FIX1: playback's floor is depth 3 (hwdec::MIN_EXTENDED_DEPTH, below it software); these checks of depth 1 to 4
  // run with floor 1, as Validation's depth steps do. The floor's own checks follow the memory ones below.
  broker.setExtendedFloor(1);
  // whole pictures and their times, through the extended set-up (native decoder simulated); standard streams keep theirs
  run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",false,false,false,8);assert(extendedMarks==1 && extendedClears==1);
  run("avc_720p24_ref6.mp4","avc_720p24_ref6",false,false,false,6);
  run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",false,false,true,8);assert(extendedMarks==3 && extendedClears==3);
  // deeper: the same pictures (whole-frame hashes) and times, also after a seek. The standard mode never changes.
  for(unsigned depth:{2u,3u,4u}){
   broker.setExtendedDepth(depth);
   run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",false,false,false,8,depth);
   run("avc_720p24_ref6.mp4","avc_720p24_ref6",false,false,false,6,depth);
   run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",false,false,true,8,depth);
   run("avc_720p30_medium.mp4","avc_720p30_medium",false,false);
  }
  assert(extendedMarks==extendedClears && mostBlocks==23);
  // short of memory: depth 4 (23 blocks) and 3 (21) fail before a decoder exists, everything is given back, 2 works
  {auto before=broker.status().setupFailures;createCalls=0;blockLimit=20;run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",false,false,false,8,2);
   assert(broker.status().setupFailures==before+2 && createCalls==1 && extendedMarks==extendedClears && broker.usable());}
  // no depth fits: software, nothing left behind, hardware for the next video
  {auto before=broker.status().setupFailures;createCalls=0;blockLimit=10;run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",true,false);
   auto st=broker.status();assert(st.setupFailures==before+4 && createCalls==0 && st.lastReason==hwdec::Reason::MemoryFailed && st.errors==0 && extendedMarks==extendedClears && broker.usable());}
  // NG19-FIX1, the floor: below depth 3 software decodes the stream (refused, nothing created, nothing left behind)
  broker.setExtendedFloor(hwdec::MIN_EXTENDED_DEPTH);blockLimit=0;
  {broker.setExtendedDepth(1);auto before=broker.status();createCalls=0;run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",true,false);
   auto st=broker.status();assert(st.lastReason==hwdec::Reason::ExtendedSlow && st.refused==before.refused+1 && st.setupFailures==before.setupFailures && createCalls==0 && extendedMarks==extendedClears && broker.usable());}
  // the memory retry stops at the floor: depth 4 and 3 fail, depth 2 (which would fit) is not tried
  {broker.setExtendedDepth(4);auto before=broker.status();createCalls=0;blockLimit=20;run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",true,false);
   auto st=broker.status();assert(st.setupFailures==before.setupFailures+2 && st.refused==before.refused+1 && createCalls==0 && st.lastReason==hwdec::Reason::ExtendedSlow && extendedMarks==extendedClears && broker.usable());}
  blockLimit=0;
  // at the floor it plays; a proof with 6 references gives 8-reference streams depth 1 (software), 6-reference ones depth 4
  run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",false,false,false,8,4);
  broker.setExtendedDepth(3);run("avc_720p24_ref6.mp4","avc_720p24_ref6",false,false,false,6,3);
  broker.setExtendedDepth(4,6);run("avc_1080p24_ref8.mp4","avc_1080p24_ref8",true,false);assert(broker.status().lastReason==hwdec::Reason::ExtendedSlow);
  run("avc_720p24_ref6.mp4","avc_720p24_ref6",false,false,false,6,4);
  broker.setExtendedDepth(4);broker.setExtendedFloor(1);
  blockLimit=0;run("avc_720p24_ref6.mp4","avc_720p24_ref6",false,false,false,6,4);
  broker.setExtendedDepth(1);
  extendedMarks=3;extendedClears=3;   // counted from here on again
  for(unsigned repeat=0;repeat<2;repeat++){
   run("gop24.mp4","known_movie24",false,false);
   run("avc_720p30_medium.mp4","avc_720p30_medium",false,false);
   run("avc_1080p60_high.mp4","avc_1080p60_high",false,false);
  }
  run("gop24.mp4","known_movie24",false,false,true);
  assert(extendedMarks==3);   // the standard streams never touched the extended marker
  // a broken picture: software for that stream only, hardware again for the next one, at most twice in a run
  forceErrorFrame=10;run("gop24.mp4","known_movie24",false,true);
  {auto s=broker.status();assert(broker.usable() && s.lastFault==hwi::Session::FAULT_ERROR_FRAME && s.errors==1 && s.sessionErrors==1 && s.lastReason==hwdec::Reason::StreamFault);}
  forceErrorFrame=0;run("gop24.mp4","known_movie24",false,false);assert(broker.status().sessionErrors==0 && broker.status().errors==1);
  forceErrorFrame=12;run("gop24.mp4","known_movie24",false,true);assert(broker.usable());
  forceErrorFrame=0;run("avc_720p30_medium.mp4","avc_720p30_medium",false,false);
  if(getenv("V7_CREATE_FAULT")){createCalls=0;failCreate=true;broker.setExtendedDepth(4);
   AVFormatContext*fmt=nullptr;std::string path=std::string(argv[1])+"/avc_1080p24_ref8.mp4";assert(avformat_open_input(&fmt,path.c_str(),nullptr,nullptr)>=0);assert(avformat_find_stream_info(fmt,nullptr)>=0);
   AVCodecContext*ctx=avcodec_alloc_context3(avcodec_find_decoder_by_name("h264_ps4"));assert(avcodec_parameters_to_context(ctx,fmt->streams[0]->codecpar)>=0 || true);int vs=av_find_best_stream(fmt,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);assert(avcodec_parameters_to_context(ctx,fmt->streams[vs]->codecpar)>=0);
   assert(avcodec_open2(ctx,ctx->codec,nullptr)<0);assert(createCalls==1 && !broker.usable() && !blocks.empty());   // kept: releasing it could free memory the decoder uses
   avcodec_free_context(&ctx);avformat_close_input(&fmt);std::cout<<"PASS no second try after a failed CreateDecoder; its memory is kept\n";std::cout.flush();_Exit(0);}
  else if(getenv("V7_THIRD_FAULT")){forceErrorFrame=8;run("gop24.mp4","known_movie24",false,true);assert(!broker.usable() && broker.status().errors==3);}
  // a failed native call: off until the app restarts, as before
  else {forceFailure=true;run("gop24.mp4","known_movie24",false,true);assert(!broker.usable() && broker.status().lastFault==-1234);}
  done=true;
 });
 while(!done){v7hw::pump();std::this_thread::yield();}client.join();broker.shutdown();v7hw::stopServices();assert(blocks.empty());
 std::cout<<"PASS "<<cases<<" production Broker+FFmpeg5 cases, "<<total<<" whole-frame hashes/PTS; refs6/refs8 refusal and extended decoding, repeated pipeline4 sessions, bounded content faults, returned native error disables HW, full cleanup. HAL simulated ONLY on host\n";
}
