/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "session.h"
#include "actor.h"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
using namespace hwi;
namespace {
struct Input {vd2::InputData in;};std::vector<Input>pending;std::vector<void*>buffers;vd2::InputData last{};hwdec::Traits t;std::vector<void*>memory;std::vector<unsigned>memoryTypes;
struct Retained {const uint8_t*p;std::vector<uint8_t>bytes;uint64_t until;};std::vector<Retained>retained;uint64_t sequence;unsigned depth;
int allocations,releases,nativeCalls;bool queueLive,decoderLive;int fault;uint64_t ticks;
void*alloc(size_t n,size_t a,unsigned type){void*p=nullptr;if(posix_memalign(&p,a,n))return nullptr;memset(p,0,n);memory.push_back(p);memoryTypes.push_back(type);allocations++;return p;}
bool release(void*p,size_t){if(fault==8)return false;auto it=std::find(memory.begin(),memory.end(),p);assert(it!=memory.end());memory.erase(it);free(p);releases++;return true;}
int qcm(vd2::ComputeMemoryInfo*m){m->cpuGpuMemorySize=16384;return 0;}
int acq(const vd2::ComputeConfigInfo*c,const vd2::ComputeMemoryInfo*m,void**q){assert(c->computePipeId==0 && c->computeQueueId==0 && m->pCpuGpuMemory);if(fault==6)return -40;*q=(void*)0x1234;queueLive=true;return 0;}
int rq(void*){assert(!decoderLive);if(fault==7)return -41;queueLive=false;return 0;}
int qdm(const vd2::DecoderConfigInfo*c,vd2::DecoderMemoryInfo*m){assert(c->profile==100 && c->maxDpbFrameCount==4 && (c->decodePipelineDepth==1 || c->decodePipelineDepth==4));assert(c->computeQueue && c->cpuAffinityMask==0x3f && c->cpuThreadPriority==700);depth=c->decodePipelineDepth;m->cpuMemorySize=m->gpuMemorySize=m->cpuGpuMemorySize=16384;m->maxFrameBufferSize=(size_t)t.codedWidth*t.codedHeight*3/2+120;m->frameBufferAlignment=16384;return 0;}
int create(const vd2::DecoderConfigInfo*,const vd2::DecoderMemoryInfo*m,void**p){assert(m->pCpuMemory && m->pGpuMemory && m->pCpuGpuMemory);if(fault==5)return -42;*p=(void*)0x5678;decoderLive=true;return 0;}
int destroy(void*){if(fault==4)return -43;decoderLive=false;pending.clear();buffers.clear();retained.clear();return 0;}
int produce(vd2::FrameBuffer*f,vd2::OutputInfo*o,bool drain){
 if(!drain){f->isAccepted=true;buffers.push_back(f->pFrameBuffer);}if(pending.empty() || (!drain && pending.size()<4))return 0;
 auto it=std::min_element(pending.begin(),pending.end(),[](const Input&a,const Input&b){return a.in.ptsData<b.in.ptsData;});last=it->in;pending.erase(it);
 void*p=buffers.front();buffers.erase(buffers.begin());uint8_t*n=(uint8_t*)p;unsigned pitch=t.codedWidth;memset(n,(int)(16+last.attachedData),(size_t)pitch*t.codedHeight);for(int y=0;y<t.codedHeight/2;y++)for(unsigned x=0;x<pitch/2;x++){n[(size_t)pitch*t.codedHeight+(size_t)y*pitch+x*2]=90;n[(size_t)pitch*t.codedHeight+(size_t)y*pitch+x*2+1]=160;}
 o->isValid=true;o->pictureCount=1;o->codecType=1;o->frameWidth=t.codedWidth;o->frameHeight=t.codedHeight;o->framePitch=pitch;o->pFrameBuffer=fault==1?(void*)0x9876:p;o->frameBufferSize=(size_t)pitch*t.codedHeight*3/2;return 0;
}
void verifyRetained(){for(const auto&r:retained)assert(!memcmp(r.p,r.bytes.data(),r.bytes.size()));}
void retire(){retained.erase(std::remove_if(retained.begin(),retained.end(),[](const Retained&r){return r.until<=sequence;}),retained.end());sequence++;}
int decode(void*,const vd2::InputData*in,vd2::FrameBuffer*f,vd2::OutputInfo*o){verifyRetained();nativeCalls++;pending.push_back({*in});auto p=(const uint8_t*)in->pAuData;retained.push_back({p,std::vector<uint8_t>(p,p+in->auSize),sequence+depth});int rc=produce(f,o,false);retire();return rc;}
int flush(void*,vd2::FrameBuffer*f,vd2::OutputInfo*o){verifyRetained();int rc=produce(f,o,true);retire();return rc;}
int reset(void*){pending.clear();buffers.clear();retained.clear();return 0;}
int pic(const vd2::OutputInfo*,void*ptr,void*){auto*p=(vd2::AvcPictureInfo*)ptr;p->isValid=true;p->ptsData=last.ptsData;p->dtsData=last.dtsData;p->attachedData=last.attachedData;if(fault==2)p->ptsData++;if(fault==3)((uint8_t*)ptr)[sizeof(*p)]=0;return 0;}
uint64_t clock_(){return ++ticks;}
Api api(){Api a;a.queryCompute=qcm;a.queue=acq;a.releaseQueue=rq;a.queryDecoder=qdm;a.create=create;a.destroy=destroy;a.decode=decode;a.drain=flush;a.reset=reset;a.picture=pic;a.allocate=alloc;a.release=release;a.clock=clock_;return a;}
void clean(){for(void*p:memory)free(p);memory.clear();memoryTypes.clear();pending.clear();buffers.clear();retained.clear();sequence=0;allocations=releases=nativeCalls=0;queueLive=decoderLive=false;fault=0;t={};t.valid=true;t.profile=100;t.level=41;t.chroma=1;t.bitDepth=8;t.progressive=true;t.codedWidth=t.width=128;t.codedHeight=80;t.height=72;t.maxRefFrames=4;}
const uint8_t au[]={0,0,0,1,0x65,0x80};
void copyframe(Session&s,const Frame&f){std::vector<uint8_t>y((size_t)t.width*t.height),u(y.size()/4),v(u.size());assert(s.copy(y.data(),t.width,u.data(),t.width/2,v.data(),t.width/2));for(auto n:y)assert(n==16+f.identity);for(auto n:u)assert(n==90);for(auto n:v)assert(n==160);}
}
int main(){
 unsigned cases=0;
 for(unsigned pipeline:{1u,4u}){clean();Session s(api());assert(s.open(t,pipeline));for(unsigned i=0;i<memoryTypes.size();i++)assert(memoryTypes[i]==(i==2?3u:0u));Frame f;std::vector<int64_t>out;for(int64_t pts:{0,3,1,2,4,5}){uint8_t varied[]={0,0,0,1,0x65,(uint8_t)(pts+33)};int r=s.decode(varied,sizeof(varied),pts,INT64_MIN,f);assert(r>=0);if(r){out.push_back(f.pts);copyframe(s,f);}}while(int r=s.drain(f)){assert(r>0);out.push_back(f.pts);copyframe(s,f);}assert(out==std::vector<int64_t>({0,1,2,3,4,5}));assert(s.stats().submitted==6 && s.stats().frames==6);assert(s.close() && releases==allocations && memory.empty());cases++;}
 for(int code:{1,2,3,4,5,6,7,8}){clean();fault=code;{Session s(api());bool opened=s.open(t);Frame f;int r=0;if(opened)for(int i=0;i<4 && r>=0;i++)r=s.decode(au,sizeof(au),i,INT64_MIN,f);
  if(code<=3)assert(r<0 && s.faulted());if(code==3 || code==5 || code==6){int old=releases;assert(s.uncertain() && !s.close() && releases==old);}else if(code>=4)assert(!s.close() && s.uncertain());else assert(s.close());}cases++;}
 clean();{Session s(api());assert(s.open(t));Frame f;assert(s.decode(au,sizeof(au),0,0,f)==0);assert(s.reset());assert(s.stats().resets==1);assert(s.close());cases++;}
 clean();{Session s(api());auto bad=t;bad.bitDepth=10;assert(!s.open(bad));bad=t;bad.progressive=false;assert(!s.open(bad));bad=t;bad.maxRefFrames=8;assert(!s.open(bad));assert(nativeCalls==0 && allocations==0);cases++;}
 clean();{Session s(api());assert(s.open(t));int result=0;std::thread wrong([&]{Frame f;result=s.decode(au,sizeof(au),0,0,f);});wrong.join();assert(result<0 && nativeCalls==0);assert(s.close());cases++;}
 clean();{Session s(api());assert(s.open(t,4));WorkerService worker;assert(worker.get());assert(s.bindDecoderThread(worker.get()->ownerId()));Frame f;assert(s.decode(au,sizeof(au),0,0,f)<0);assert(worker.get()->call([&]{assert(!s.close());return s.decode(au,sizeof(au),0,0,f);})==0);assert(!s.bindDecoderThread(std::this_thread::get_id()));assert(worker.get()->call([&]{return s.reset()?0:-1;})==0);assert(s.close() && memory.empty());worker.stop();cases++;}
 clean();{Actor a;auto owner=std::this_thread::get_id();std::atomic<bool>done{false};int count=0;std::thread worker([&]{for(int i=0;i<100;i++)assert(a.call([&]{assert(std::this_thread::get_id()==owner);return ++count;})==i+1);done=true;});while(!done){a.pump();std::this_thread::yield();}worker.join();assert(count==100);a.stop();cases++;}
 clean();std::cout<<"PASS "<<cases<<" Session/actor scenarios; native API mocked, no physical rendering claim\n";
}
