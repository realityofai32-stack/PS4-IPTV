/* SPDX-License-Identifier: GPL-3.0-or-later
 * One focused package: V7's libmpv0.34.1 + FFmpeg5 wrapper + precompiled Piglet
 * YUV renderer. Lifecycle work is pumped by MAIN; codec work can use a dedicated actor. A separate
 * client thread owns every blocking/non-render libmpv API (render.h contract).
 */
#include "platform.h"
#include "bridge.h"
#include "native_gate.h"
#include "../hwdec-suite-1/ui.h"
#include "../hwdec-suite-1/journal.h"
#include "../hwdec-suite-1/suite_assets.h"
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <SDL2/SDL.h>
#include <atomic>
#include <array>
#include <vector>
#include <mutex>
#include <thread>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <sys/resource.h>
extern "C" int ps4_mpv_use_precompiled_shaders,ps4_mpv_dump_shaders;
namespace {
constexpr unsigned CASES=13;constexpr size_t RGB_BYTES=1920u*1080*4;
const SuiteAsset*asset(const char*id){for(const auto&a:suite_assets)if(!strcmp(a.id,id))return &a;return nullptr;}
std::array<hwi::Spec,CASES>specs(){std::array<hwi::Spec,CASES> p{{
 {"software_render_reference","/app0/assets/gop24.mp4",asset("known_movie24"),1,1,true,false,false,false,30,47},
 {"H264_I420_mpv_RGB","/app0/assets/gop24.mp4",asset("known_movie24"),1,1,false,false,false,false,40,47},
 {"movie24_audio_subtitles","/app0/assets/movie24-av.mp4",asset("known_movie24"),1,1,false,false,false,true,90,720},
 {"movie24_seek","/app0/assets/movie24-av.mp4",asset("known_movie24"),1,1,false,false,true,false,65,0},
 {"720p30_stream_switch","/app0/assets/avc_720p30_medium.mp4",asset("avc_720p30_medium"),1,5,false,false,false,false,40,300},
 {"1080p25_stream_switch","/app0/assets/avc_1080p25_medium.mp4",asset("avc_1080p25_medium"),1,5,false,false,false,false,40,250},
 {"1080p30_High","/app0/assets/avc_1080p30_high.mp4",asset("avc_1080p30_high"),1,5,false,false,false,false,40,300},
 {"1080p50_pipeline4_render","/app0/assets/avc_1080p50_high.mp4",asset("avc_1080p50_high"),4,15,false,false,false,false,80,1500},
 {"1080p60_pipeline4_render","/app0/assets/avc_1080p60_high.mp4",asset("avc_1080p60_high"),4,15,false,false,false,false,80,1800},
 {"software_policy_refusal","/app0/assets/avc_1080p24_ref8.mp4",asset("avc_1080p24_ref8"),1,1,false,false,false,false,30,0},
 {"returned_error_software_replay","/app0/assets/movie24.mp4",asset("known_movie24"),1,1,false,true,false,false,90,0},
 {"local_HLS_audio","/app0/assets/hls/fixture.txt",asset("known_movie24"),1,1,false,false,false,false,90,720},
 {"pipeline4_WB_correctness","/app0/assets/gop24.mp4",asset("known_movie24"),4,1,false,false,false,false,40,47}
 }};for(unsigned i=2;i<CASES;i++)p[i].worker=i!=9;p[1].fullPixels=p[12].fullPixels=true;return p;}
std::string quoted(const std::string&s){std::ostringstream o;o<<'"';for(unsigned char c:s){if(c=='"'||c=='\\')o<<'\\'<<(char)c;else if(c>=32 && c<127)o<<(char)c;else{o<<"\\u"<<std::hex<<std::setw(4)<<std::setfill('0')<<(unsigned)c<<std::dec;}}o<<'"';return o.str();}
int persistSkipped(unsigned i,const hwi::Spec&spec){std::ostringstream r;r<<"{\"engine\":"<<quoted(INTEGRATION_ENGINE_ID)<<",\"index\":"<<i<<",\"test\":"<<quoted(spec.id)<<",\"status\":\"SKIP\",\"reason\":\"native_initialization_quarantined\",\"native_submitted\":0}";char label[64];snprintf(label,sizeof(label),"case%02u.json",i);if(hwi_save(label,r.str().c_str()))return -1;return hwi_case(i+1,JS_SKIP);}
struct Shared {
 std::atomic<mpv_handle*>handle{nullptr};std::atomic<int>renderReady{0},phase{-1};std::atomic<bool>finished{false},renderFreed{false},terminated{false},abort{false},coreUnquiesced{false};std::atomic<uint64_t>caseBegan{0};
 std::atomic<unsigned>ordinal{0};std::atomic<bool>captureReady{false};std::atomic<unsigned>pass{0},fail{0},skip{0},renderCalls{0};std::atomic<int>renderError{0};
 std::atomic<uint64_t>renderUs{0},swapUs{0};std::array<std::vector<uint64_t>,CASES>swapIntervals;std::array<uint64_t,CASES>lastSwap{};
 void*deferredCapture{};int deferredPhase{-1};std::atomic<unsigned>droppedLogs{0};std::atomic<int>rgbResult{-2};std::atomic<unsigned>rgbBad{0},rgbMax{0};std::mutex messages;std::vector<std::string>logs;std::array<unsigned,CASES>status{};std::vector<std::string>reports;uint64_t begin{};
 void log(std::string s){std::lock_guard<std::mutex>l(messages);if(logs.size()<128)logs.push_back(std::move(s));else droppedLogs++;}
};
void persistCapture(Shared&s){if(s.deferredCapture){hwi_blob(s.deferredPhase==0?"baseline-firstframe.rgba":"hardware-firstframe.rgba",s.deferredCapture,RGB_BYTES);free(s.deferredCapture);s.deferredCapture=nullptr;}}
std::string pacing(Shared&s,unsigned i){auto v=s.swapIntervals[i];std::sort(v.begin(),v.end());std::ostringstream o;o<<"\"nonrepeat_present_requests\":"<<v.size()+(s.lastSwap[i]?1u:0u)<<",\"swap_interval_samples\":"<<v.size()<<",\"swap_interval_p95_us\":";if(v.empty())o<<"null";else o<<v[(v.size()-1)*95/100];o<<",\"swap_interval_max_us\":";if(v.empty())o<<"null";else o<<v.back();o<<",\"swap_span_us\":"<<std::accumulate(v.begin(),v.end(),uint64_t(0));o<<",\"pacing_scope\":\"CPU observed swap returns for non-repeat present requests, not confirmed scanout\"";return o.str();}
void sleepms(unsigned n){std::this_thread::sleep_for(std::chrono::milliseconds(n));}
int command(mpv_handle*h,const char**args,uint64_t tag=0){return mpv_command_async(h,tag,args);}
std::string property(mpv_handle*h,const char*key){char*p=mpv_get_property_string(h,key);std::string s=p?p:"";mpv_free(p);return s;}
int64_t number(mpv_handle*h,const char*key){int64_t n=-1;if(mpv_get_property(h,key,MPV_FORMAT_INT64,&n)<0)return -1;return n;}
void controller(Shared&s,hwi::Actor&a,std::array<hwi::Spec,CASES>&plan){
 mpv_handle*h=mpv_create();if(!h){s.log("mpv_create failed");s.finished=true;s.terminated=true;return;}
 ps4_mpv_use_precompiled_shaders=1;ps4_mpv_dump_shaders=0;
 auto option=[&](const char*k,const char*v){int rc=mpv_set_option_string(h,k,v);if(rc<0)s.log(std::string("MPV OPTION rejected ")+k+" rc="+std::to_string(rc));return rc;};
 option("config","yes");option("config-dir","/app0/assets");option("vo","libmpv");option("vd-lavc-threads","6");option("vd-lavc-dr","no");option("video-sync","audio");option("audio-channels","stereo");option("vd-lavc-software-fallback","yes");option("hwdec-codecs","h264");option("hwdec","ps4-copy");option("osd-level","0");option("sub-auto","no");option("sub-font","DejaVu Sans");
 int init=mpv_initialize(h);if(init<0){s.log("mpv_initialize failed rc="+std::to_string(init));mpv_terminate_destroy(h);s.finished=true;s.terminated=true;return;}
 mpv_request_log_messages(h,"warn");s.handle=h;
 while(!s.renderReady && !s.abort)sleepms(1);
 if(s.renderReady<0 || s.abort){s.finished=true;while(!s.renderFreed)sleepms(1);mpv_terminate_destroy(h);s.terminated=true;return;}
 for(unsigned run=0;run<CASES && !s.abort;run++){
  unsigned index=run<2?run:run==2?12:run-1;
  const auto&spec=plan[index];if(s.status[index]>=JS_PASS)continue;
  int decision=a.call([&]{if(index && hwi_native_blocked(hwi_completed(HWI_NATIVE_INIT_BOUNDARY)))return persistSkipped(index,spec)?-1:1;return 0;});if(decision<0){s.abort=true;break;}if(decision){s.status[index]=JS_SKIP;s.skip++;continue;}
  if(a.call([&]{hwi::begin(&spec);return hwi_case(index+1,JS_RUNNING);})<0){s.abort=true;break;}
  s.ordinal=run+1;s.caseBegan=hwi_clock();s.phase=(int)index;s.rgbResult=-2;s.captureReady=false;unsigned renderStart=s.renderCalls.load();uint64_t renderUsStart=s.renderUs.load(),swapUsStart=s.swapUs.load();bool eventOverflow=false,releasedCapture=false,loaded=false,eof=false,hw=false,sw=false,fallback=false,seeked=false,seekEvent=false,subVisible=false;unsigned progress=0;int error=0;int64_t drops=-1,decoderDrops=-1;double maxAv=0;bool avValid=false;int audio=0;bool audioClock=false;std::string audioOut,videoCodec;std::string lastHw;
  if(mpv_set_property_string(h,"hwdec",spec.software?"no":"ps4-copy")<0 || mpv_set_property_string(h,"loop-file",std::to_string(spec.loops-1).c_str())<0)error=-10;
  if(mpv_set_property_string(h,"pause",index<2?"yes":"no")<0)error=-13;
  mpv_set_property_string(h,"sid","no");mpv_set_property_string(h,"aid",spec.subtitles || index==3 || index==11?"auto":"no");
  const char*load[]={"loadfile",spec.path,"replace",nullptr};if(command(h,load,1)<0)error=-1;
  struct rusage cpuBefore{},cpuAfter{};bool cpuValid=!getrusage(RUSAGE_SELF,&cpuBefore);uint64_t begin=hwi_clock(),next=begin;while(!error && !eof && !s.abort){
   for(;;){mpv_event*event=mpv_wait_event(h,0);if(event->event_id==MPV_EVENT_NONE)break;
   if(event->event_id==MPV_EVENT_QUEUE_OVERFLOW){eventOverflow=true;s.log("MPV event queue overflow; this case cannot pass instrumentation validation");}
   if(event->event_id==MPV_EVENT_COMMAND_REPLY && event->error<0){error=event->error;s.log("MPV async command rejected tag="+std::to_string(event->reply_userdata)+" rc="+std::to_string(error));}
   if(event->event_id==MPV_EVENT_SEEK && seeked)seekEvent=true;
   if(event->event_id==MPV_EVENT_LOG_MESSAGE){auto*l=(mpv_event_log_message*)event->data;std::string line=l->text?l->text:"";if(line.find("Falling back to software decoding")!=std::string::npos)fallback=true;
    if(line.find("PS4 hardware")!=std::string::npos || line.find("Failed")!=std::string::npos || line.find("shader")!=std::string::npos || line.find("software decoding")!=std::string::npos || line.find("Error")!=std::string::npos){if(line.size()>1300)line.resize(1300);s.log("MPV "+std::string(l->prefix?l->prefix:"")+" "+line);}}
   if(event->event_id==MPV_EVENT_FILE_LOADED){loaded=true;if(spec.subtitles){const char*sub[]={"sub-add","/app0/assets/captions.srt","select",nullptr};if(command(h,sub,2)<0)error=-11;}}
   if(event->event_id==MPV_EVENT_END_FILE){auto*end=(mpv_event_end_file*)event->data;error=end->error;eof=end->reason==MPV_END_FILE_REASON_EOF;if(!eof && !error)error=-2;break;}
   }
   if(eof || error)break;
   if(index<2 && s.captureReady && !releasedCapture){if(mpv_set_property_string(h,"pause","no")<0)error=-14;releasedCapture=true;}
   uint64_t now=hwi_clock();if(now>begin+(uint64_t)spec.seconds*1000000){error=-230;s.log("CASE cooperative playback budget expired; request mpv stop, no SDK cancellation");break;}
   if(now>=next){next=now+1000000;lastHw=property(h,"hwdec-current");if(lastHw=="ps4-copy")hw=true;else if(loaded && !lastHw.empty() && lastHw!="no")s.log("Observed other hwdec "+lastHw);else if(loaded && lastHw=="no" && (!spec.inject || (hw && hwi::injectionOccurred())))sw=true;
    drops=std::max(drops,number(h,"frame-drop-count"));decoderDrops=std::max(decoderDrops,number(h,"decoder-frame-drop-count"));double av=0;if(mpv_get_property(h,"avsync",MPV_FORMAT_DOUBLE,&av)>=0 && std::isfinite(av)){maxAv=std::max(maxAv,std::abs(av));avValid=true;}
    {auto observed=property(h,"video-codec");if(!observed.empty())videoCodec=observed;}if(!property(h,"audio-codec-name").empty())audio=1;{auto observed=property(h,"current-ao");if(!observed.empty())audioOut=observed;}double ap=0;if(mpv_get_property(h,"audio-pts",MPV_FORMAT_DOUBLE,&ap)>=0 && std::isfinite(ap) && ap>1)audioClock=true;if(spec.subtitles && !property(h,"sub-text").empty())subVisible=true;
    if(spec.seek && !seeked && now>begin+6000000){const char*seek[]={"seek","20","absolute+keyframes",nullptr};if(command(h,seek,3)<0)error=-12;seeked=true;s.log("SEEK requested absolute keyframe20sec; native Reset/PTS epochs recorded separately");}
    if(now>begin+(uint64_t)(progress+1)*5000000){progress++;s.log(std::string("CASE_PROGRESS ")+spec.id+" elapsed_s="+std::to_string((now-begin)/1000000)+" hwdec="+lastHw+" render_calls="+std::to_string(s.renderCalls.load()-renderStart));}
   }
   sleepms(1);
  }
  if(!eof){const char*stop[]={"stop",nullptr};command(h,stop,4);bool quiesced=false;uint64_t limit=hwi_clock()+5000000;while(hwi_clock()<limit){auto*e=mpv_wait_event(h,0);if(e->event_id==MPV_EVENT_END_FILE){quiesced=true;break;}sleepms(1);}if(!quiesced){s.coreUnquiesced=true;s.abort=true;s.finished=true;return;}}
  uint64_t swapSpan=0,presentRequests=0;std::string native,cadence;hwi::Outcome out{};a.call([&]{native=hwi::finish();out=hwi::outcome();cadence=pacing(s,index);swapSpan=std::accumulate(s.swapIntervals[index].begin(),s.swapIntervals[index].end(),uint64_t(0));presentRequests=s.swapIntervals[index].size()+(s.lastSwap[index]?1u:0u);if(hwi_completed(HWI_NATIVE_INIT_BOUNDARY)==JS_RUNNING)hwi_case(HWI_NATIVE_INIT_BOUNDARY,JS_FAIL);persistCapture(s);return 0;});
  bool softwareProof=sw;const char*softwareEvidence=sw?"explicit_hwdec_current_no":"unconfirmed";
  if(eof && presentRequests>0 && !out.stats.frames && (spec.software || index==9)){softwareProof=true;softwareEvidence=spec.software?"forced_software_control_with_no_native_output":"native_refusal_followed_by_nonrepeat_video_output";}
  if(eof && spec.inject && hwi::injectionOccurred() && out.stats.frames==24 && presentRequests>24){softwareProof=true;softwareEvidence="nonrepeat_video_output_exceeds_native_frames_after_injected_error";}
  bool nativeExpected=!spec.software && index!=9;bool ok=eof && !error && !eventOverflow && s.renderError==0 && !out.hashFailures && !out.backwards && out.clean;
  if(nativeExpected)ok=ok && out.stats.frames>0;
  if(!spec.software && index!=9 && !spec.seek && !spec.inject)ok=ok && out.stats.frames==spec.expectedFrames && out.stats.copied==spec.expectedFrames && (!spec.fullPixels || out.hashes==47);
  if(spec.software || index==9)ok=ok && out.stats.frames==0 && softwareProof;
  if(spec.inject)ok=ok && out.stats.frames==24 && softwareProof && out.clean;
  if(spec.seek)ok=ok && seeked && seekEvent && out.stats.resets>0;
  if(index==1)ok=ok && s.rgbResult==0 && out.hashes==47;
  if(spec.subtitles || index==11)ok=ok && audio && audioClock && !audioOut.empty() && audioOut!="null";
  if(spec.subtitles)ok=ok && subVisible;
  unsigned status=s.abort?JS_INTERRUPTED:ok?JS_PASS:JS_FAIL;
  // Correct decoding and real-time output are distinct. A nonzero drop count
  // is preserved, and this scenario cannot earn a real-time PASS.
  bool functionalOK=ok;bool realTimeRequired=index==2 || (index>=4 && index<=8) || index==11;double nominalSpan=spec.asset && spec.expectedFrames>1?((double)spec.expectedFrames-1)*1000000/spec.asset->fps:0;bool ratePass=nominalSpan>0 && swapSpan>0 && swapSpan<=nominalSpan*1.05;bool realTime=ok && ratePass && presentRequests==spec.expectedFrames && drops==0 && decoderDrops==0 && (!(spec.subtitles || index==11) || (avValid && maxAv<=0.150));
  if(realTimeRequired && !realTime)ok=false;status=s.abort?JS_INTERRUPTED:ok?JS_PASS:JS_FAIL;
  if(getrusage(RUSAGE_SELF,&cpuAfter))cpuValid=false;uint64_t cpuUs=0;if(cpuValid)cpuUs=((uint64_t)(cpuAfter.ru_utime.tv_sec-cpuBefore.ru_utime.tv_sec)+(cpuAfter.ru_stime.tv_sec-cpuBefore.ru_stime.tv_sec))*1000000+(int64_t)cpuAfter.ru_utime.tv_usec-cpuBefore.ru_utime.tv_usec+cpuAfter.ru_stime.tv_usec-cpuBefore.ru_stime.tv_usec;
  std::ostringstream r;r<<"{\"engine\":"<<quoted(INTEGRATION_ENGINE_ID)<<",\"index\":"<<index<<",\"test\":"<<quoted(spec.id)<<",\"status\":"<<quoted(status==JS_PASS?"PASS":status==JS_INTERRUPTED?"INTERRUPTED":"FAIL")<<",\"functional_pass\":"<<(functionalOK?"true":"false")<<",\"real_time_required\":"<<(realTimeRequired?"true":"false")<<",\"EOF\":"<<(eof?"true":"false")<<",\"error\":"<<error<<",\"expected_native_frames\":"<<spec.expectedFrames<<",\"hardware_selection_observed\":"<<(hw?"true":"false")<<",\"software_selection_observed\":"<<(sw?"true":"false")<<",\"software_output_confirmed\":"<<(softwareProof?"true":"false")<<",\"software_evidence_kind\":"<<quoted(softwareEvidence)<<",\"video_codec_descriptor\":"<<quoted(videoCodec)<<",\"software_fallback_message\":"<<(fallback?"true":"false")<<",\"mpv_render_calls\":"<<s.renderCalls.load()-renderStart<<",\"render_API_CPU_us\":"<<s.renderUs.load()-renderUsStart<<",\"GL_swap_API_CPU_us\":"<<s.swapUs.load()-swapUsStart<<",\"mpv_frame_drops\":"<<drops<<",\"mpv_decoder_drops\":"<<decoderDrops<<",\"swap_rate_within_5pct_nominal\":"<<(ratePass?"true":"false")<<",\"real_time_no_drop_pass\":"<<(realTime?"true":"false")<<",\"elapsed_us\":"<<hwi_clock()-begin<<",\"process_cpu_us\":";if(cpuValid)r<<cpuUs;else r<<"null";r<<",\"audio_codec_observed\":"<<audio<<",\"audio_clock_advanced\":"<<(audioClock?"true":"false")<<",\"audio_output\":"<<quoted(audioOut)<<",\"subtitle_text_observed\":"<<(subVisible?"true":"false")<<",\"max_abs_avsync_seconds\":";if(avValid)r<<maxAv;else r<<"null";r<<",\"first_display_RGB_compare\":"<<s.rgbResult.load()<<",\"RGB_channels_above3\":"<<s.rgbBad.load()<<",\"RGB_max_difference\":"<<s.rgbMax.load()<<","<<cadence<<","<<native<<"}";
  std::string json=r.str();int saved=a.call([&]{char label[64];snprintf(label,sizeof(label),"case%02u.json",index);if(hwi_save(label,json.c_str()))return -1;return hwi_case(index+1,status);});if(saved<0){s.abort=true;break;}
  if(spec.fullPixels && !functionalOK){a.call([&]{hwi_case(HWI_NATIVE_INIT_BOUNDARY,JS_FAIL);hwi_log("WB Onion correctness failed; all remaining native scenarios quarantined");return 0;});}
  s.reports.push_back(json);s.status[index]=status;if(status==JS_PASS)s.pass++;else s.fail++;
  if(spec.worker && out.stats.error && !spec.inject){a.call([&]{if(!hwi_native_blocked(hwi_completed(HWI_NATIVE_INIT_BOUNDARY))){hwi_case(31,JS_FAIL);hwi_log("Codec worker returned an error after initialization; remaining cases revert to graphics-main baseline");}return 0;});for(unsigned k=index+1;k<CASES;k++)plan[k].worker=false;}
  if(!out.clean){s.abort=true;break;}s.phase=-1;sleepms(100);
 }
 s.finished=true;while(!s.renderFreed)sleepms(1);mpv_terminate_destroy(h);s.terminated=true;
}
void*proc(void*,const char*name){return SDL_GL_GetProcAddress(name);}
void update(void*p){((std::atomic<bool>*)p)->store(true);}
}
int main(){
 if(hwi_boot())_Exit(98);
 if(hwi_completed(0)==JS_INTERRUPTED || hwi_completed(0)==JS_FAIL){hwi_done("{\"status\":\"bootstrap_quarantined\",\"production_hardware_enabled\":false}");_Exit(97);}
 if(hwi_case(0,JS_RUNNING))_Exit(98);hwi_log("IMPORT AUDIT before Piglet context initialization");hwi_import_audit();hwi_trace("CORE Piglet context",1,0);if(ui_open())_Exit(98);hwi_trace("CORE Piglet context",0,0);
 hwi_watch_start();hwi_log("IMPORT AUDIT after Piglet context initialization");hwi_import_audit();hwi::Actor actor;hwi::WorkerService codecWorker;hwi::initialize(&actor,codecWorker.get());auto plan=specs();bool nativeFamilyBlocked=hwi_native_blocked(hwi_completed(HWI_NATIVE_INIT_BOUNDARY)) || !hwi_native_ready();
 // An interrupted active native scenario may have failed during Decode, not just initialization.
 for(unsigned i=1;i<CASES;i++)if(hwi_completed(i+1)==JS_INTERRUPTED)nativeFamilyBlocked=true;
 if(nativeFamilyBlocked)hwi_case(HWI_NATIVE_INIT_BOUNDARY,JS_FAIL);
 if(nativeFamilyBlocked){hwi_log("NATIVE PATH QUARANTINED: interrupted native scenario, failed prerequisite or uncertain ownership; remaining native scenarios SKIP; inspect the prior operation breadcrumb for the failure site");for(unsigned i=1;i<CASES;i++)if(hwi_completed(i+1)<JS_PASS)if(persistSkipped(i,plan[i]))_Exit(98);}
 hwi_log("IMPORT AUDIT after required native dependencies");hwi_import_audit();bool workerQuarantine=!nativeFamilyBlocked && hwi_completed(31)==JS_FAIL;for(unsigned i=0;i<CASES;i++)if(!nativeFamilyBlocked && plan[i].worker && hwi_completed(i+1)==JS_INTERRUPTED)workerQuarantine=true;if(workerQuarantine || !codecWorker.get()){hwi_case(31,JS_FAIL);hwi_log("Codec worker quarantined/unavailable; remaining scenarios use graphics-main baseline");for(auto&x:plan)x.worker=false;}Shared s;s.begin=hwi_clock();
 for(unsigned i=0;i<CASES;i++){s.status[i]=hwi_completed(i+1);if(s.status[i]==JS_PASS)s.pass++;else if(s.status[i]==JS_FAIL || s.status[i]==JS_INTERRUPTED)s.fail++;else if(s.status[i]==JS_SKIP)s.skip++;}
 bool allPreviouslyTerminal=std::all_of(s.status.begin(),s.status.end(),[](unsigned x){return x>=JS_PASS;});
 std::thread client([&]{controller(s,actor,plan);});mpv_render_context*render=nullptr;std::atomic<bool>dirty{true};bool pending=false,staged=false,bootstrap=false;int64_t swapTarget=0;bool stagedPresent=false;int stagedPhase=-1;unsigned capturedCase=99;void*reference=malloc(RGB_BYTES);bool referenceGood=reference && !hwi_reference(reference,RGB_BYTES);uint64_t lastUi=0;
 while(!s.terminated){
  hwi_heartbeat();if(ui_poll()&2)s.abort=true;
  // An uncertain native return retains all GPU-visible resources. Do not free
  // mpv/Piglet state or issue more GPU commands; persist and exit for restart.
  uint64_t tick=hwi_clock();int liveCase=s.phase.load();uint64_t caseBegan=s.caseBegan.load();bool clientOverdue=(!s.handle && !s.finished && tick>s.begin+45000000) || (liveCase>=0 && caseBegan && !s.finished && tick>caseBegan+(uint64_t)(plan[(unsigned)liveCase].seconds+30)*1000000);
  if(s.coreUnquiesced || clientOverdue){hwi_log("RESTART REQUIRED: libmpv client did not quiesce; retain resources, no forced thread cancellation or graphics destruction");hwi_case(liveCase>=0?(unsigned)liveCase+1:0,JS_FAIL);if(liveCase>=0 && plan[(unsigned)liveCase].worker)hwi_case(31,JS_FAIL);hwi_done("{\"status\":\"mpv_client_restart_required\",\"production_hardware_enabled\":false}");_Exit(98);}
  if(hwi::unsafe()){hwi_case(HWI_NATIVE_INIT_BOUNDARY,JS_FAIL);hwi_log("RESTART REQUIRED: native ownership uncertain; no graphics teardown or buffer reuse");int phase=s.phase.load();if(phase>=0){hwi_case((unsigned)phase+1,JS_FAIL);if(plan[(unsigned)phase].worker)hwi_case(31,JS_FAIL);}hwi_done("{\"status\":\"restart_required\",\"production_hardware_enabled\":false}");_Exit(98);}
  {std::vector<std::string>messages;{std::lock_guard<std::mutex>l(s.messages);messages.swap(s.logs);}for(const auto&line:messages)hwi_log(line.c_str());}
  if(!bootstrap && s.handle && !s.finished){
   hwi_trace("V7 libmpv precompiled renderer creation",1,0);mpv_opengl_init_params gl{proc,nullptr,nullptr};mpv_render_param params[]={{MPV_RENDER_PARAM_API_TYPE,(void*)MPV_RENDER_API_TYPE_OPENGL},{MPV_RENDER_PARAM_OPENGL_INIT_PARAMS,&gl},{MPV_RENDER_PARAM_INVALID,nullptr}};int rc=mpv_render_context_create(&render,s.handle.load(),params);hwi_trace("V7 libmpv precompiled renderer creation",0,rc);bootstrap=true;s.renderReady=rc<0?-1:1;if(rc>=0){mpv_render_context_set_update_callback(render,update,&dirty);hwi_case(0,JS_PASS);}else {s.renderError=rc;hwi_case(0,JS_FAIL);}
  }
  if(render && dirty.exchange(false)){if(mpv_render_context_update(render)&MPV_RENDER_UPDATE_FRAME)pending=true;}
  if(render && pending && !staged && !s.finished){
   mpv_render_frame_info info{};mpv_render_param query{MPV_RENDER_PARAM_NEXT_FRAME_INFO,&info};int qr=mpv_render_context_get_info(render,query);if(qr<0){s.renderError=qr;s.abort=true;}
   { // Render ahead; wait for target time before swapping, outside libmpv.
    hwi_piglet_prepare();mpv_opengl_fbo fbo{0,1920,1080,0};int flip=1,block=0;mpv_render_param params[]={{MPV_RENDER_PARAM_OPENGL_FBO,&fbo},{MPV_RENDER_PARAM_FLIP_Y,&flip},{MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME,&block},{MPV_RENDER_PARAM_INVALID,nullptr}};
    uint64_t renderBegan=hwi_clock();int rc=mpv_render_context_render(render,params);s.renderUs+=hwi_clock()-renderBegan;if(rc<0)s.renderError=rc;
    int phase=s.phase.load();if(rc>=0 && (phase==0 || phase==1) && capturedCase!=(unsigned)phase && (info.flags&MPV_RENDER_FRAME_INFO_PRESENT) && !(info.flags&(MPV_RENDER_FRAME_INFO_REDRAW|MPV_RENDER_FRAME_INFO_REPEAT))){
     hwi_trace("one-frame mpv display readback outside throughput scope",1,0);void*p=hwi_capture();if(p){
      if(phase==0){if(reference){memcpy(reference,p,RGB_BYTES);referenceGood=true;}}
      else{if(referenceGood){unsigned bad=0,maxdiff=0;const auto*x=(const uint8_t*)reference,*y=(const uint8_t*)p;for(size_t i=0;i<RGB_BYTES;i++)if((i&3)!=3){unsigned diff=(unsigned)abs((int)x[i]-y[i]);if(diff>maxdiff)maxdiff=diff;if(diff>3)bad++;}s.rgbBad=bad;s.rgbMax=maxdiff;s.rgbResult=bad?-1:0;}else s.rgbResult=-3;}
      s.deferredCapture=p;s.deferredPhase=phase;capturedCase=(unsigned)phase;s.captureReady=true;
     }hwi_trace("one-frame mpv display readback outside throughput scope",0,p?0:-1);
    }
    swapTarget=info.target_time;stagedPresent=(info.flags&MPV_RENDER_FRAME_INFO_PRESENT) && !(info.flags&(MPV_RENDER_FRAME_INFO_REDRAW|MPV_RENDER_FRAME_INFO_REPEAT));stagedPhase=s.phase.load();staged=true;pending=false;
   }
  }
  if(render && staged && (!swapTarget || mpv_get_time_us(s.handle.load())>=swapTarget)){uint64_t swapBegan=hwi_clock();hwi_piglet_swap();if(stagedPresent && stagedPhase>=0 && (unsigned)stagedPhase<CASES){uint64_t at=hwi_clock();auto&i=s.swapIntervals[(unsigned)stagedPhase];auto&last=s.lastSwap[(unsigned)stagedPhase];if(last && i.size()<4096)i.push_back(at-last);last=at;}s.swapUs+=hwi_clock()-swapBegan;mpv_render_context_report_swap(render);s.renderCalls++;staged=false;}
  actor.pump();if(hwi::unsafe())continue; // process-recovery path before any render teardown
  uint64_t now=hwi_clock();if(now>lastUi+1000000){lastUi=now;int index=s.phase.load();char title[128],footer[256];snprintf(title,sizeof(title),"V7 H264 INTEGRATION %u / %u",index>=0?s.ordinal.load():0,CASES);snprintf(footer,sizeof(footer),"%.43s\nP%u F%u S%u  elapsed %llu s",index>=0?plan[(unsigned)index].id:"initializing / finalizing",s.pass.load(),s.fail.load(),s.skip.load(),(unsigned long long)((now-s.begin)/1000000));hwi_piglet_progress(title,footer);if(!render)ui_status(title,"V7 libmpv / FFmpeg / Piglet\nSame graphics environment as CORE\nEstimated total 5-8 minutes",footer);}
  if(s.finished && !s.renderFreed){if(render){hwi_trace("mpv render context free",1,0);mpv_render_context_free(render);render=nullptr;staged=false;hwi_trace("mpv render context free",0,0);}s.renderFreed=true;}
  sleepms(1);
 }
 while(actor.pump()){}client.join();if(!bootstrap)hwi_case(0,allPreviouslyTerminal?JS_PASS:JS_FAIL);hwi::forceCleanup();codecWorker.stop();actor.stop();persistCapture(s);free(reference);hwi_watch_stop();
 std::ostringstream report;report<<"{\"engine\":"<<quoted(INTEGRATION_ENGINE_ID)<<",\"schema\":1,\"package\":\"HWDG00013\",\"production_hardware_enabled\":false,\"software_fallback_retained\":true,\"OpenGNM_used\":false,\"HEVC_4K_HDR_enabled\":false,\"external_network_tested\":false,\"pass\":"<<s.pass.load()<<",\"fail_or_interrupted\":"<<s.fail.load()<<",\"skip\":"<<s.skip.load()<<",\"native_prerequisites_ready\":"<<(hwi_native_ready()?"true":"false")<<",\"native_family_quarantined\":"<<(hwi_native_blocked(hwi_completed(HWI_NATIVE_INIT_BOUNDARY))?"true":"false")<<",\"suite_status\":"<<quoted(hwi_native_blocked(hwi_completed(HWI_NATIVE_INIT_BOUNDARY)) || hwi_completed(0)!=JS_PASS || s.fail.load()?"FAIL":"PASS")<<",\"bootstrap_status\":"<<hwi_completed(0)<<",\"render_api_error\":"<<s.renderError.load()<<",\"log_queue_overflow_count\":"<<s.droppedLogs.load()<<",\"new_results\":[";for(size_t i=0;i<s.reports.size();i++)report<<(i?",":"")<<s.reports[i];report<<"],\"all_persistent_statuses\":[";for(unsigned i=0;i<CASES;i++)report<<(i?",":"")<<s.status[i];report<<"],\"normal_exit\":\"requires_physical_observation\",\"prior_results\":\"preserved in per-case exclusive reports and checksummed journal\"}";
 ui_status("V7 INTEGRATION COMPLETE","Results saved internally and to USB\nReport normal menu return / error\nCompleted cases do not repeat","Preserve ALL HWDG00013 files");SDL_Delay(5000);int close=ui_close();hwi_trace("integration graphics shutdown result",0,close);hwi_done(report.str().c_str());_Exit(97);
}
