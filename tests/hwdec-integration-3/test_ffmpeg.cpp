/* SPDX-License-Identifier: GPL-3.0-or-later
 * Real unchanged FFmpeg5 h264_ps4 receive_frame wrapper + candidate bridge /
 * actor / Session. ONLY the host HAL uses the ordinary software H264 decoder
 * as a native-output oracle. This source is NOT linked into the PS4 package.
 */
#include "bridge.h"
#include "platform.h"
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
AVCodecContext*soft;AVFrame*frame;vd2::DecoderConfigInfo cfg;std::vector<void*>blocks;std::deque<void*>outbuffers;std::map<int64_t,vd2::InputData>metadata;vd2::InputData last;bool draining;unsigned nativeCalls;
void*alloc(size_t n,size_t a,unsigned){void*p=nullptr;if(posix_memalign(&p,a,n))return nullptr;memset(p,0,n);blocks.push_back(p);return p;}
int release(void*p,size_t){auto i=std::find(blocks.begin(),blocks.end(),p);assert(i!=blocks.end());free(p);blocks.erase(i);return 1;}
int qcm(vd2::ComputeMemoryInfo*p){p->cpuGpuMemorySize=16384;return 0;}
int queue(const vd2::ComputeConfigInfo*c,const vd2::ComputeMemoryInfo*m,void**p){assert(!c->computePipeId && !c->computeQueueId && m->pCpuGpuMemory);*p=(void*)1;return 0;}
int rq(void*){assert(!soft);return 0;}
int qdm(const vd2::DecoderConfigInfo*c,vd2::DecoderMemoryInfo*m){cfg=*c;m->cpuMemorySize=m->gpuMemorySize=m->cpuGpuMemorySize=16384;m->maxFrameBufferSize=(size_t)c->maxFrameWidth*c->maxFrameHeight*3/2+120;m->frameBufferAlignment=16384;return 0;}
int create(const vd2::DecoderConfigInfo*c,const vd2::DecoderMemoryInfo*,void**p){assert(!soft);cfg=*c;soft=avcodec_alloc_context3(avcodec_find_decoder_by_name("h264"));assert(soft);soft->thread_count=1;assert(avcodec_open2(soft,soft->codec,nullptr)>=0);frame=av_frame_alloc();*p=soft;draining=false;return 0;}
int destroy(void*){avcodec_free_context(&soft);av_frame_free(&frame);outbuffers.clear();metadata.clear();return 0;}
int picture(const vd2::OutputInfo*,void*p,void*){auto*pi=(vd2::AvcPictureInfo*)p;pi->isValid=true;pi->ptsData=last.ptsData;pi->dtsData=last.dtsData;pi->attachedData=last.attachedData;return 0;}
int receive(vd2::FrameBuffer*f,vd2::OutputInfo*o){int rc=avcodec_receive_frame(soft,frame);if(rc==AVERROR(EAGAIN)||rc==AVERROR_EOF)return 0;if(rc<0)return rc;assert(frame->format==AV_PIX_FMT_YUV420P);assert(!outbuffers.empty());void*dst=outbuffers.front();outbuffers.pop_front();uint8_t*p=(uint8_t*)dst;unsigned pitch=cfg.maxFrameWidth,rows=cfg.maxFrameHeight;memset(p,0,(size_t)pitch*rows*3/2);
 for(int y=0;y<frame->height;y++)memcpy(p+(size_t)y*pitch,frame->data[0]+(size_t)y*frame->linesize[0],frame->width);
 for(int y=0;y<frame->height/2;y++)for(int x=0;x<frame->width/2;x++){p[(size_t)pitch*rows+(size_t)y*pitch+2*x]=frame->data[1][(size_t)y*frame->linesize[1]+x];p[(size_t)pitch*rows+(size_t)y*pitch+2*x+1]=frame->data[2][(size_t)y*frame->linesize[2]+x];}
 auto i=metadata.find(frame->pts);assert(i!=metadata.end());last=i->second;metadata.erase(i);o->isValid=true;o->pictureCount=1;o->codecType=1;o->frameWidth=pitch;o->frameHeight=rows;o->framePitch=pitch;o->pFrameBuffer=dst;o->frameBufferSize=(size_t)pitch*rows*3/2;av_frame_unref(frame);(void)f;return 0;}
int decode(void*,const vd2::InputData*in,vd2::FrameBuffer*f,vd2::OutputInfo*o){nativeCalls++;AVPacket*p=av_packet_alloc();assert(av_new_packet(p,(int)in->auSize)>=0);memcpy(p->data,in->pAuData,in->auSize);p->pts=(int64_t)in->ptsData;p->dts=AV_NOPTS_VALUE;metadata[p->pts]=*in;int rc=avcodec_send_packet(soft,p);av_packet_free(&p);if(rc<0)return rc;f->isAccepted=true;outbuffers.push_back(f->pFrameBuffer);return receive(f,o);}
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
int main(int argc,char**argv){assert(argc==2);av_log_set_level(AV_LOG_ERROR);hwi::Actor actor;hwi::WorkerService codecWorker;hwi::initialize(&actor,codecWorker.get());std::atomic<bool>done{false};unsigned cases=0,total=0;
 std::thread worker([&]{
  for(auto entry:{std::pair<const char*,const char*>{"gop24.mp4","known_movie24"},{"avc_720p30_medium.mp4","avc_720p30_medium"},{"avc_1080p60_high.mp4","avc_1080p60_high"}}){
   for(bool useWorker:{false,true})for(unsigned pipeline:{1u,4u}){
    const SuiteAsset*a=asset(entry.second);assert(a);hwi::Spec spec{"host_actual_FFmpeg_wrapper",entry.first,a,pipeline,1,false,false,false,false,60,0};spec.worker=useWorker;spec.fullPixels=!strcmp(entry.first,"gop24.mp4");actor.call([&]{hwi::begin(&spec);return 0;});
    std::string path=std::string(argv[1])+"/"+entry.first;AVFormatContext*fmt=nullptr;assert(avformat_open_input(&fmt,path.c_str(),nullptr,nullptr)>=0);assert(avformat_find_stream_info(fmt,nullptr)>=0);int stream=av_find_best_stream(fmt,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);assert(stream>=0);
    const AVCodec*codec=avcodec_find_decoder_by_name("h264_ps4");assert(codec);AVCodecContext*ctx=avcodec_alloc_context3(codec);assert(avcodec_parameters_to_context(ctx,fmt->streams[stream]->codecpar)>=0);ctx->pkt_timebase=fmt->streams[stream]->time_base;assert(avcodec_open2(ctx,codec,nullptr)>=0);
    AVPacket*p=av_packet_alloc();AVFrame*f=av_frame_alloc();unsigned count=0;int64_t previous=INT64_MIN;
    auto get=[&]{for(;;){int rc=avcodec_receive_frame(ctx,f);if(rc==AVERROR(EAGAIN)||rc==AVERROR_EOF)return;if(rc<0){std::cerr<<"receive error="<<rc<<" case="<<entry.first<<" at="<<count<<"\n";abort();}verify(f,a,count++);assert(f->pts>=previous);previous=f->pts;av_frame_unref(f);}};
    while(av_read_frame(fmt,p)>=0){if(p->stream_index==stream){assert(avcodec_send_packet(ctx,p)>=0);get();}av_packet_unref(p);}assert(avcodec_send_packet(ctx,nullptr)>=0);get();assert(count==(!strcmp(entry.first,"gop24.mp4")?47:a->count));total+=count;
    av_frame_free(&f);av_packet_free(&p);avcodec_free_context(&ctx);avformat_close_input(&fmt);hwi::Outcome outcome;actor.call([&]{hwi::finish();outcome=hwi::outcome();return 0;});if(spec.fullPixels)assert(outcome.hashes==47);assert(outcome.clean && !outcome.hashFailures && outcome.stats.frames==count && blocks.empty());cases++;
   }
  }
  // Real wrapper must return an error after24 native frames without silently
  // submitting the next AU; mpv replay itself still requires console evidence.
  {const auto*a=asset("known_movie24");hwi::Spec injectedSpec{"returned_error","gop24.mp4",a,1,1,false,true,false,false,40,0};injectedSpec.worker=true;
   actor.call([&]{hwi::begin(&injectedSpec);return 0;});assert(!hwi::injectionOccurred());
   AVFormatContext*fmt=nullptr;std::string path=std::string(argv[1])+"/gop24.mp4";assert(avformat_open_input(&fmt,path.c_str(),nullptr,nullptr)>=0);assert(avformat_find_stream_info(fmt,nullptr)>=0);
   const AVCodec*codec=avcodec_find_decoder_by_name("h264_ps4");AVCodecContext*ctx=avcodec_alloc_context3(codec);assert(avcodec_parameters_to_context(ctx,fmt->streams[0]->codecpar)>=0);assert(avcodec_open2(ctx,codec,nullptr)>=0);
   AVPacket*p=av_packet_alloc();AVFrame*f=av_frame_alloc();unsigned count=0;bool rejected=false;
   while(!rejected && av_read_frame(fmt,p)>=0){if(p->stream_index==0){int sent=avcodec_send_packet(ctx,p);if(sent<0){assert(sent==AVERROR_INVALIDDATA);rejected=true;}else for(;;){int rc=avcodec_receive_frame(ctx,f);if(rc==AVERROR(EAGAIN))break;if(rc<0){assert(rc==AVERROR_INVALIDDATA);rejected=true;break;}verify(f,a,count++);av_frame_unref(f);}}av_packet_unref(p);}
   assert(rejected && count==24 && hwi::injectionOccurred());total+=count;av_frame_free(&f);av_packet_free(&p);avcodec_free_context(&ctx);avformat_close_input(&fmt);hwi::Outcome out;actor.call([&]{hwi::finish();out=hwi::outcome();return 0;});assert(out.clean && out.stats.frames==24 && blocks.empty());cases++;
  }
  // Real avcodec initialization must reject an out-of-policy SPS, not
  // silently create an oversized native decoder or report a query as decode.
  const auto*a=asset("avc_1080p24_ref8");hwi::Spec spec{"refusal","",a,1,1,false,false,false,false,20,0};actor.call([&]{hwi::begin(&spec);return 0;});AVFormatContext*fmt=nullptr;std::string path=std::string(argv[1])+"/avc_1080p24_ref8.mp4";assert(avformat_open_input(&fmt,path.c_str(),nullptr,nullptr)>=0);assert(avformat_find_stream_info(fmt,nullptr)>=0);const AVCodec*codec=avcodec_find_decoder_by_name("h264_ps4");AVCodecContext*ctx=avcodec_alloc_context3(codec);assert(avcodec_parameters_to_context(ctx,fmt->streams[0]->codecpar)>=0);unsigned before=nativeCalls;assert(avcodec_open2(ctx,codec,nullptr)<0);assert(nativeCalls==before);avcodec_free_context(&ctx);avformat_close_input(&fmt);actor.call([&]{hwi::finish();return 0;});assert(blocks.empty());cases++;done=true;
 });
 while(!done){actor.pump();std::this_thread::yield();}worker.join();codecWorker.stop();actor.stop();std::cout<<"PASS "<<cases<<" actual FFmpeg5 wrapper cases; "<<total<<" whole-frame SHA references, native HAL simulated ONLY on host\n";
}
