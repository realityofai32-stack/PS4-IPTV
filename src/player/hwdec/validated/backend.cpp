/* SPDX-License-Identifier: GPL-3.0-or-later
 * V7 facade over HWDG13's physically verified Session. Native initialization and
 * destruction stay on Piglet's owner; codec calls use one dedicated worker.
 * No speculative GPU import, timestamp sorting, or cancellation of native calls.
 */
#include "../broker.h"
#include "session.h"
#include "actor.h"
#include "platform.h"
#include "runtime.h"
#include "../../enhance/pipeline.h"
#include "../../../platform/termination.h"
#include "../../../platform/log.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
namespace v7hw {
struct Runtime {
 hwi::Actor main;hwi::WorkerService codec{exitflow::markCodecThread};hwi::Api api{};hwi::Session*session{};hwi::Frame frame{};
 std::atomic<bool>built{false},enabled{false},ready{false},disabled{false},busy{false},active{false},extended{false};
 std::atomic<unsigned>extendedDepth{1},extendedFloor{hwdec::MIN_EXTENDED_DEPTH};std::atomic<int>extendedRefs{hwdec::EXTENDED_MAX_DPB};
 std::atomic<bool>streamFault{false};bool extendedSession{};int contentFaults{};
 static constexpr int CONTENT_FAULTS=3; // in one run; after the third, software until restart
 std::atomic<int>current{-1};int serial{};bool attempted{};std::mutex statusMutex;hwdec::Status report;
 std::string nextMarkerPath; // owner thread only. The current session keeps its path through native cleanup.
 uint64_t priorPictures{},lastProgress{};double lastCopyMs{};
 enhance::Timings decodeDispatch, copyDispatch;
 void note(hwdec::Reason why,const char*text){std::lock_guard<std::mutex>l(statusMutex);report.lastReason=why;report.initError=text;}
 void error(hwdec::Reason why,const char*text){note(why,text);std::lock_guard<std::mutex>l(statusMutex);report.errors++;report.sessionErrors++;}
 void refuse(hwdec::Reason why,const std::string&text){note(why,text.c_str());{std::lock_guard<std::mutex>l(statusMutex);report.refused++;}LOG_I("hwdec","software decoding for this stream: %s (%s)",hwdec::reasonText(why),text.c_str());}
 void setupFailed(hwdec::Reason why,const char*text){note(why,text);{std::lock_guard<std::mutex>l(statusMutex);report.setupFailures++;}LOG_W("hwdec","decoder not created: %s",text);}
 // A failed picture or call. Faults of the stream's own content leave the native decoder to a normal close, and the
 // next video may use it again (at most CONTENT_FAULTS times a run). Everything else: software until restart.
 void fault(hwdec::Reason why,const char*text){
  int code=session?session->stats().error:0;bool content=session && !session->uncertain() && hwi::Session::contentFault(code) && ++contentFaults<CONTENT_FAULTS;
  if(content)streamFault=true;else disabled=true;
  error(why,text);{std::lock_guard<std::mutex>l(statusMutex);report.lastFault=code;}
  LOG_W("hwdec","HW_FAULT code=%d (0x%08x) %s; %s",code,(unsigned)code,text,content?"software for this stream, hardware again for the next video":"software until restart");
 }
 void publish(enhance::Timings *dispatch=nullptr,double dispatchMs=0){if(!session)return;const auto&s=session->stats();std::lock_guard<std::mutex>l(statusMutex);
  if(dispatch)dispatch->add(dispatchMs);
  report.sessionPictures=s.frames;report.pictures=priorPictures+s.frames;report.resets=s.resets;
  report.avgDecodeMs=s.submitted?s.decode_us/(double)s.submitted/1000:0;
  report.copyMs=s.copied?s.planar_us/(double)s.copied/1000:0;
  report.directBytes=s.peak_direct_bytes;
  report.width=frame.width;report.height=frame.height;
 }
 bool clean(){
  if(!session){active=false;current=-1;return !disabled;}
  if(busy || session->uncertain()){disabled=true;error(hwdec::Reason::Disabled,"native ownership uncertain: retained until process restart");return false;}
  publish();auto s=session->stats();
  if(!session->close() || hwi_critical()){disabled=true;error(hwdec::Reason::Disabled,"native cleanup incomplete: retained until process restart");return false;}
  char b[512];snprintf(b,sizeof(b),"HW3_SESSION_END submitted=%llu frames=%llu copied=%llu decode_us=%llu copy_us=%llu peak_direct_bytes=%llu resets=%llu flush_calls=%llu error=%d cleanup=PASS",
   (unsigned long long)s.submitted,(unsigned long long)s.frames,(unsigned long long)s.copied,(unsigned long long)s.decode_us,(unsigned long long)s.planar_us,(unsigned long long)s.peak_direct_bytes,(unsigned long long)s.resets,(unsigned long long)s.flush_calls,s.error);hwi_log(b);LOG_I("hwdec","%s",b);
  {std::lock_guard<std::mutex>l(statusMutex);report.sessionPictures=s.frames;}priorPictures+=s.frames;delete session;session=nullptr;current=-1;active=false;
  if(extendedSession){extendedSession=false;if(!hwi_extended_marker(0))LOG_W("hwdec","extended marker not removed");}
  if(!hwi_clear_marker()){disabled=true;error(hwdec::Reason::Disabled,"could not clear native crash marker");return false;}return true;
 }
};
// Explicitly instantiated on the GL owner by App's Broker::get(), before clients.
Runtime&runtime(){static Runtime*r=new Runtime;return *r;}
struct Scope {
 Runtime&r;
 enhance::Timings *dispatch;
 double dispatchMs;
 explicit Scope(Runtime&v,exitflow::Stage stage=exitflow::Stage::NativeDecode,enhance::Timings *timing=nullptr,uint64_t queued=0)
     :r(v),dispatch(timing),dispatchMs(timing?(hwi_clock()-queued)/1000.0:0){
  exitflow::phase(stage);r.busy=true;
 }
 ~Scope(){
  if(r.session && r.session->uncertain())r.disabled=true;
  r.publish(dispatch,dispatchMs);r.busy=false;exitflow::phase(exitflow::Stage::Running);
 }
};
static bool release(void*p,size_t n){return hwi_release(p,n)!=0;}
static void trace(const char*op,bool before,int64_t rc){
 auto&r=runtime();
 // Keep one durable active-session marker, not a synchronous USB/fsync roundtrip
 // for every batch/Flush. A stuck SDK call requires restart, never cancellation.
 if(!strcmp(op,"Decode batch boundary") || !strcmp(op,"Flush"))return;
 if(r.main.call([&]{hwi_trace(op,before,rc);return 0;})<0)fatal("native trace actor unavailable");
}
static bool prepare(){auto&r=runtime();if(r.attempted)return r.ready;r.attempted=true;
 hwi_marker_path(r.nextMarkerPath.c_str());
 if(!r.codec.get() || hwi_boot() || hwi_modules()){r.setupFailed(hwdec::Reason::ModuleUnavailable,"native prerequisites or verified firmware/model unavailable; software retained");if(!hwi_critical())hwi_clear_marker();return false;}
#define LOAD(field,name) r.api.field=reinterpret_cast<decltype(r.api.field)>(hwi_symbol("sceVideodec2" name))
 LOAD(queryCompute,"QueryComputeMemoryInfo");LOAD(queue,"AllocateComputeQueue");LOAD(releaseQueue,"ReleaseComputeQueue");LOAD(queryDecoder,"QueryDecoderMemoryInfo");LOAD(create,"CreateDecoder");LOAD(destroy,"DeleteDecoder");LOAD(decode,"Decode");LOAD(drain,"Flush");LOAD(reset,"Reset");LOAD(picture,"GetPictureInfo");
#undef LOAD
 r.api.allocate=hwi_allocate;r.api.release=release;r.api.clock=hwi_clock;r.api.trace=trace;
 r.ready=r.api.queryCompute && r.api.queue && r.api.releaseQueue && r.api.queryDecoder && r.api.create && r.api.destroy && r.api.decode && r.api.drain && r.api.reset && r.api.picture;
 if(!r.ready)r.setupFailed(hwdec::Reason::SymbolsMissing,"required executable native symbols unavailable");
 if(!hwi_clear_marker())r.ready=false;
 return r.ready;
}
void stopServices(){auto&r=runtime();if(r.session || r.busy)v7hw::fatal("native service still owns resources at shutdown");shutdownClientService();r.codec.stop();r.main.stop();}
void pump(){auto&r=runtime();if(std::this_thread::get_id()!=r.main.ownerId())return;r.main.pump();
 auto now=hwi_clock();if(r.active && now-r.lastProgress>=10000000){r.lastProgress=now;hwdec::Status s;{std::lock_guard<std::mutex>l(r.statusMutex);s=r.report;}LOG_I("hwdec","HW3_PROGRESS frames=%llu decode_avg_ms=%.3f copy_avg_ms=%.3f",(unsigned long long)s.sessionPictures,s.avgDecodeMs,s.copyMs);}}
[[noreturn]] void fatal(const char*why){LOG_E("hwdec","HW3_RESTART_REQUIRED: %s; native memory retained; restart with software",why);hwi_marker(why);diag::flush();_Exit(98);}
}
namespace hwdec {
const Shape PLAYBACK_SHAPE={"HW3 verified pipeline4 Onion",1920,1088,100,42,4,false};
struct Broker::Impl {};
Broker::Broker():impl(new Impl){v7hw::runtime();}Broker::~Broker()=default;Broker&Broker::get(){static Broker b;return b;}
void Broker::setBuilt(bool b){v7hw::runtime().built=b;}
void Broker::setMarkerPath(const std::string&p){auto&r=v7hw::runtime();r.main.call([&]{r.nextMarkerPath=p;return 0;});}
void Broker::setEnabled(bool b){auto&r=v7hw::runtime();r.enabled=b;if(b && r.built && !r.disabled)v7hw::prepare();}
bool Broker::usable()const{auto&r=v7hw::runtime();return r.built && r.enabled && r.ready && !r.disabled;}
void Broker::setExtended(bool b){v7hw::runtime().extended=b;}
void Broker::setExtendedDepth(unsigned d,int refs){auto&r=v7hw::runtime();r.extendedDepth=std::min(MAX_DEPTH,std::max(1u,d));r.extendedRefs=refs;}
void Broker::setExtendedFloor(unsigned d){v7hw::runtime().extendedFloor=std::min(MAX_DEPTH,std::max(1u,d));}
void Broker::noteTooSlow(){v7hw::runtime().note(Reason::TooSlow,"hardware decoding could not keep up with this video");}
void Broker::useApi(const Api&){v7hw::runtime().note(Reason::Disabled,"legacy API injection unavailable in verified backend");}
void Broker::setTimeouts(double,double){} // no claim of interrupting synchronous SDK calls
int Broker::open(int,int,int,int,const uint8_t*extra,size_t size,std::string&why){auto&r=v7hw::runtime();return r.main.call([&]{
 if(!usable() || r.session){why="hardware off, unverified environment, busy, or restart required";return -1;}
 hwi_marker_path(r.nextMarkerPath.c_str());
 r.streamFault=false;Traits t;fromExtradata(extra,size,t);Plan plan=hwdec::plan(t,r.extended,hwdec::depthFor(t,r.extendedDepth,r.extendedRefs),r.extendedFloor);
 {std::lock_guard<std::mutex>l(r.statusMutex);r.report.refs=t.maxRefFrames;r.report.level=t.level;r.report.sessionErrors=0;r.report.sessionPictures=0;r.report.extended=false;}
 if(!plan.ok()){why=std::string(reasonText(plan.reason))+(plan.detail.empty()?"":": "+plan.detail);r.refuse(plan.reason,plan.detail.empty()?"-":plan.detail);return -1;}
 for(;;){
  if(plan.extended){if(!hwi_extended_marker(1)){why="extended crash marker could not be written";r.setupFailed(Reason::CreateFailed,why.c_str());return -1;}r.extendedSession=true;}
  r.frame={};r.session=new hwi::Session(r.api);
  if(r.session->open(t,plan) && r.session->bindDecoderThread(r.codec.get()->ownerId()))break;
  const int code=r.session->stats().error;const bool memory=(code<=-3003 && code>=-3006)||code==-3001;const Reason failed=memory?Reason::MemoryFailed:code==-3002?Reason::ComputeQueueFailed:Reason::CreateFailed;
  char text[200];snprintf(text,sizeof(text),"native set-up failed with code %d (0x%08x) at depth %u (%s)",code,(unsigned)code,plan.pipeline,plan.detail.c_str());
  // Not enough memory for so many pictures at once: fewer. Only before a decoder was created, with nothing left
  // uncertain, and only when everything was really given back.
  const bool retry=plan.extended && plan.pipeline>1 && memory && !r.session->active() && !r.session->uncertain();
  why=text;r.setupFailed(failed,text);{std::lock_guard<std::mutex>l(r.statusMutex);r.report.lastFault=code;}
  // NG13-FIX1: what else held direct memory when the decoder found too little
  if(memory){if(auto note=hwdec::memoryNote.load())LOG_W("hwdec","too little direct memory for the decoder (%llu bytes of its own at the failure): %s",(unsigned long long)r.session->stats().peak_direct_bytes,note().c_str());}
  if(!r.clean() || !retry)return -1;
  // NG19-FIX1: not below the floor: software is faster than the extended mode at a smaller depth
  plan=hwdec::plan(t,r.extended,plan.pipeline-1,r.extendedFloor);
  if(!plan.ok()){why=std::string(reasonText(plan.reason))+": "+plan.detail;r.refuse(plan.reason,plan.detail);return -1;}
  LOG_I("hwdec","trying depth %u",plan.pipeline);
 }
 r.current=++r.serial;r.active=true;r.lastProgress=hwi_clock();{std::lock_guard<std::mutex>l(r.statusMutex);r.report.sessions++;r.report.lastReason=Reason::None;r.report.initError.clear();r.report.maxDecodeMs=0;r.report.recentMs=0;r.lastCopyMs=0;r.report.extended=plan.extended;r.report.pipeline=plan.pipeline;r.report.dpb=plan.dpb;r.report.outputs=plan.outputs;r.decodeDispatch={};r.copyDispatch={};}
 char b[300];snprintf(b,sizeof(b),"HW3_SESSION_BEGIN id=%d shape=%dx%d coded=%dx%d profile=%d level=%d refs=%d max_dec_buffering=%d pipeline=%u dpb=%d outputs=%d mode=%s output=WB_Onion native_lifecycle=main decode=worker",(int)r.current,t.width,t.height,t.codedWidth,t.codedHeight,t.profile,t.level,t.maxRefFrames,t.maxDecBuffering,plan.pipeline,plan.dpb,plan.outputs,plan.extended?"extended":"standard");hwi_log(b);LOG_I("hwdec","%s",b);
 if(!hwi_marker("HW3 active Decode/Flush/Reset; native synchronous calls cannot be cancelled"))v7hw::fatal("native session marker failed");return (int)r.current;
 });}
int Broker::decode(int id,const uint8_t*au,size_t n,int64_t pts,Picture&out){auto&r=v7hw::runtime();const auto queued=hwi_clock();return r.codec.get()->call([&]{v7hw::Scope scope(r,exitflow::Stage::NativeDecode,&r.decodeDispatch,queued);if(!r.session || r.current!=id || r.disabled || r.streamFault || n>MAX_AU_BYTES)return -1;
 auto before=r.session->stats().decode_us;int rc=r.session->decode(au,n,pts,INT64_MIN,r.frame);
 {std::lock_guard<std::mutex>l(r.statusMutex);r.report.lastDecodeMs=(r.session->stats().decode_us-before)/1000.0;r.report.maxDecodeMs=std::max(r.report.maxDecodeMs,r.report.lastDecodeMs);
  const double one=r.report.lastDecodeMs+r.lastCopyMs;r.report.recentMs=r.report.recentMs<=0?one:r.report.recentMs+(one-r.report.recentMs)/32;}
 if(rc>0)out={r.frame.width,r.frame.height,r.frame.pts};if(rc<0)r.fault(Reason::DecodeError,"decode failed");return rc;});}
int Broker::drain(int id,Picture&out){auto&r=v7hw::runtime();return r.codec.get()->call([&]{v7hw::Scope scope(r,exitflow::Stage::NativeDrain);if(!r.session || r.current!=id || r.disabled || r.streamFault)return -1;int rc=r.session->drain(r.frame);if(rc>0)out={r.frame.width,r.frame.height,r.frame.pts};if(rc<0)r.fault(Reason::DecodeError,"drain failed");return rc;});}
bool Broker::copy(int id,uint8_t*y,int ly,uint8_t*u,int lu,uint8_t*v,int lv){auto&r=v7hw::runtime();const auto queued=hwi_clock();return r.codec.get()->call([&]{v7hw::Scope scope(r,exitflow::Stage::NativeCopy,&r.copyDispatch,queued);if(!r.session || r.current!=id || r.disabled || r.streamFault)return -1;auto before=r.session->stats().planar_us;if(!r.session->copy(y,ly,u,lu,v,lv)){r.fault(Reason::CopyFailed,"NV12 layout or copy rejected");return -1;}r.lastCopyMs=(r.session->stats().planar_us-before)/1000.0;return 0;})==0;}
void Broker::flush(int id){auto&r=v7hw::runtime();r.codec.get()->call([&]{v7hw::Scope scope(r,exitflow::Stage::NativeReset);if(!r.session || r.current!=id || r.disabled || r.streamFault)return -1;if(!r.session->reset()){r.fault(Reason::DecodeError,"reset failed");return -1;}return 0;});}
void Broker::close(int id){auto&r=v7hw::runtime();r.main.call([&]{if(r.current==id)r.clean();return 0;});}
Status Broker::status()const{auto&r=v7hw::runtime();std::lock_guard<std::mutex>l(r.statusMutex);auto s=r.report;s.built=r.built;s.enabled=r.enabled;s.loaded=r.ready;s.active=r.active;s.decodeDispatchP95Ms=r.decodeDispatch.percentile(0.95);s.copyDispatchP95Ms=r.copyDispatch.percentile(0.95);if(!s.built)s.lastReason=Reason::NotInThisBuild;else if(!s.enabled)s.lastReason=Reason::SettingOff;else if(r.disabled)s.lastReason=Reason::Disabled;else if(r.streamFault)s.lastReason=Reason::StreamFault;return s;}
void Broker::shutdown(){auto&r=v7hw::runtime();if(!r.clean() && r.session)v7hw::fatal("native shutdown incomplete");hwi_flush_log();}
std::string Broker::probe(){return "HW3: HWDG13 physically verified H.264 8-bit progressive 720p/1080p, refs1..4, level<=4.2 (depth 4); extended refs5..8 / level 5.x at depth 1 (picture test only). HEVC/4K/GPU import disabled. Live queries are not decoding proof.";}
bool Broker::testBegin(const Shape&,int,std::string&why){why="Legacy queue diagnostic disabled. Validate through normal V7 playback with the bundled media.";return false;}
TestStep Broker::testStep(TestPicture&){return {0,false,true,"Use normal experimental V7 playback"};}
void Broker::resetForTests(){}
}
