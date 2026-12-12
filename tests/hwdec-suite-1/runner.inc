/* SPDX-License-Identifier: GPL-3.0-only
 * Finite scenario runner. Completed results are never rerun automatically.
 * A pending native call is NOT cancelled: after relaunch its scenario is
 * quarantined and the remaining independent work continues. */
#include "jobs.h"
#ifndef SUITE_ENGINE_ID
#define SUITE_ENGINE_ID "host-mocked-suite1"
#endif
#include <unistd.h>
#include <errno.h>
static SuiteJournal journal={.fd=-1};
static SuiteResult results[MAX_JOBS];
static unsigned current_job;
static uint64_t suite_begin;
static unsigned suite_firmware;static int suite_is_pro;
static char campaign[80],journal_path[512];
static _Atomic int watch_done;
static pthread_t watcher;
static int watcher_started;
static const char *metric_names[M_METRICS]={"submitted","frames","pixel_hashes","elapsed_us","decode_us","decode_p95_us","decode_max_us","input_to_return_p95_us","input_to_return_max_us","copy_us","sha256_us","render_us","render_p95_us","late_frames","direct_memory_bytes","sessions","process_cpu_us","peak_rss_native_units","flush_calls","resets","input_to_render_completion_p95_us","input_to_render_completion_max_us","observed_video_flips","validated_NV12_layout_mask"};
static uint64_t job_estimate(unsigned i){
 SuiteJob*j=&suite_jobs[i];const SuiteAsset*a=&suite_assets[j->asset];
 if(j->kind==JK_SKIP || (j->experimental && !journal.advanced) || (a->codec!=1 && suite_is_pro!=1))return 1000;
 if(j->kind==JK_BOOTSTRAP)return 2000000;
 unsigned frames=j->frames;if(!frames){frames=a->count;for(unsigned k=1;k<a->count;k++)if(a->packets[k].idr){frames=k;break;}}
 uint64_t native=18889ULL*a->width*a->height/(1920*1080);if(native<3000)native=3000;
 uint64_t estimate=(uint64_t)frames*native+500000;
 if(j->kind==JK_CORRECT)estimate+=5ULL*285000*a->width*a->height/(1920*1080);
#ifdef SUITE_GPU
 if(j->kind==JK_RENDER_CHECK || j->kind==JK_SPEED || j->kind==JK_PACED){uint64_t per=((native+1000+16666-1)/16666)*16666;estimate=frames*per+500000;if(j->kind==JK_RENDER_CHECK)estimate+=1500000;}
#else
 if(j->kind==JK_CPU_RENDER || j->kind==JK_RENDER_CHECK || j->kind==JK_PACED)estimate=frames*(native+300000)+500000;
#endif
 if(j->kind==JK_FAST_RENDER || j->kind==JK_FAST_CHECK || j->kind==JK_FAST_PACED)estimate=frames*(native+16000)+1000000;
 if(j->kind==JK_PACED || j->kind==JK_FAST_PACED){uint64_t duration=(uint64_t)frames*1000000/a->fps;if(estimate<duration)estimate=duration;}
 uint64_t budget=frames>2000?300000000ULL:180000000ULL;return estimate>budget?budget:estimate;
}
static uint64_t remaining_estimate(unsigned frames,unsigned target,uint64_t elapsed){
 uint64_t remaining=0;for(unsigned i=0;i<job_count;i++)if(results[i].status==JS_PENDING)remaining+=job_estimate(i);
 if(target && frames<target){uint64_t current=frames?elapsed*(target-frames)/frames:job_estimate(current_job);uint64_t cap=job_budget_us>elapsed?job_budget_us-elapsed:0;if(current>cap)current=cap;remaining+=current;}
 return remaining;
}
static unsigned completed_count(void){unsigned n=0;for(unsigned i=0;i<job_count;i++)if(results[i].status>=JS_PASS)n++;return n;}
static void counts(unsigned *pass,unsigned *fail,unsigned *skip){*pass=*fail=*skip=0;for(unsigned i=0;i<job_count;i++){if(results[i].status==JS_PASS)(*pass)++;if(results[i].status==JS_FAIL || results[i].status==JS_INTERRUPTED)(*fail)++;if(results[i].status==JS_SKIP)(*skip)++;}}
static void suite_progress(unsigned frames,unsigned target,uint64_t elapsed){
 unsigned pass,fail,skip;counts(&pass,&fail,&skip);char body[700],footer[256];
 uint64_t total=sceKernelGetProcessTime()-suite_begin;unsigned done=completed_count();uint64_t eta=remaining_estimate(frames,target,elapsed);
 snprintf(body,sizeof(body),"%.48s\nFrames %u / %u\nTest elapsed %llu seconds\nOverall %u / %u\nPASS %u   FAIL %u   SKIP %u\nTotal %llu min  ETA %llu min",suite_jobs[current_job].id,frames,target,(unsigned long long)(elapsed/1000000),done,job_count,pass,fail,skip,(unsigned long long)(total/60000000),(unsigned long long)(eta/60000000));
 snprintf(footer,sizeof(footer),"Test %u/%u  P%u F%u S%u\nIf frozen 90s: close, relaunch same app",current_job+1,job_count,pass,fail,skip);
 atomic_store(&live_operation,5);
 if(ui_status("V7 HARDWARE VALIDATION",body,footer)){diag_log("UI progress update failed; stop before more GPU/native work");require_restart=1;}
 atomic_store(&live_operation,0);atomic_store(&live_progress_us,sceKernelGetProcessTime());
}
int suite_artifact(const char *suffix,const void *bytes,size_t count){
 if(!suffix || strlen(suffix)>100 || strchr(suffix,'/'))return -1;
 const char *roots[2]={data_dir,usb_root};int primary_ok=0;
 for(unsigned i=0;i<2;i++){
  if(!roots[i][0])continue;char path[768];snprintf(path,sizeof(path),"%s/%s.case%03u.%s",roots[i],log_name,current_job,suffix);
  if(!diag_before("suite artifact O_EXCL write"))return -1;
  int fd=new_file(path);int ok=fd>=0 && durable_write(fd,bytes,count);if(fd>=0 && sceKernelClose(fd))ok=0;
  if(!diag_after("suite artifact O_EXCL write",ok?0:-1))return -1;
  if(!i){primary_ok=ok;if(!ok)return -1;}else if(!ok)diag_log("USB artifact export failed; internal copy retained");
 }
 return primary_ok?0:-1;
}
static int suite_checkpoint(const uint64_t*m){return journal_append(&journal,current_job,'C',JS_RUNNING,0,0,m);}
static unsigned risk_family(const SuiteJob*j){const SuiteAsset*a=&suite_assets[j->asset];return a->codec!=1?1:a->interlaced?2:a->height>1080?3:j->pipeline>1?4:a->refs>4?5:0;}
static int quarantined(const SuiteJob*j){unsigned family=risk_family(j);if(!family)return 0;for(unsigned i=0;i<job_count;i++)if(risk_family(&suite_jobs[i])==family && (results[i].status==JS_INTERRUPTED || results[i].reason==JR_RESTART))return 1;return 0;}
static int export_copy(const char *source,const char *label){
 if(!usb_root[0])return 0;
 char target[768];snprintf(target,sizeof(target),"%s/%s.%s",usb_root,log_name,label);
 int in=sceKernelOpen(source,O_RDONLY,0);if(in<0)return -1;int out=new_file(target);if(out<0){sceKernelClose(in);return -1;}
 char buffer[16384];int ok=1;int64_t n;
 while((n=(int64_t)sceKernelRead(in,buffer,sizeof(buffer)))>0){if(n>(int64_t)sizeof(buffer) || !durable_write(out,buffer,(size_t)n)){ok=0;break;}}
 if(n<0)ok=0;sceKernelClose(in);if(sceKernelClose(out))ok=0;
 diag_log("EXPORT %s success=%d",label,ok);return ok?0:-1;
}
static int result_line(unsigned i){
 SuiteResult*r=&results[i];SuiteJob*j=&suite_jobs[i];
 int q=j->kind==JK_QUERY;
 if(!diag_log("SUITE RESULT index=%u id=%s status=%s reason=%s rc=%d scope=%s frames=%llu hashes=%llu elapsed_us=%llu",i,j->id,journal_status(r->status),journal_reason(r->reason),r->rc,q?"query_only_no_decode_support_claim":j->kind==JK_CORRECT?"sampled_full_pixel_correctness":(j->kind==JK_RENDER_CHECK || j->kind==JK_FAST_CHECK)?"render_RGB_correctness":j->kind==JK_SKIP?"not_tested":"runtime_metadata_order_timestamps",(unsigned long long)r->m[M_FRAMES],(unsigned long long)r->m[M_HASHES],(unsigned long long)r->m[M_WALL]))return -1;
 return diag_flush()?0:-1;
}
static int finish_job(unsigned i,unsigned status,unsigned reason,int rc){
 if(journal_append(&journal,i,'R',status,reason,rc,engine_metrics))return -1;
 if(result_line(i))return -1;
 /* The run's mirrored log carries incremental results. Full journal snapshots
  * are exported at startup and orderly finish under exclusive fresh names. */
 return 0;
}
static void *watch_progress(void *unused){
 (void)unused;char path[512];snprintf(path,sizeof(path),"%s/%s.watchdog.txt",data_dir,log_name);int fd=new_file(path);if(fd<0)return NULL;
 uint64_t last_warning=0;while(!atomic_load(&watch_done)){
  struct timespec pause={1,0};nanosleep(&pause,NULL);uint64_t now=sceKernelGetProcessTime(),last=atomic_load(&live_progress_us);
  if(atomic_load(&live_operation) && now>last+15000000 && now>last_warning+15000000){
   char line[256];int n=snprintf(line,sizeof(line),"t_us=%llu OVERDUE input=%u operation=%d no_progress_us=%llu; observation only, no cancellation or proof of SDK hang\n",(unsigned long long)now,atomic_load(&live_input),atomic_load(&live_operation),(unsigned long long)(now-last));
   if(n>0 && (size_t)n<sizeof(line)){
    size_t done=0;while(done<(size_t)n){ssize_t k=sceKernelWrite(fd,line+done,(size_t)n-done);if(k<=0)break;done+=(size_t)k;}(void)sceKernelFsync(fd);
   }last_warning=now;
  }
 }
 sceKernelClose(fd);return NULL;
}
static int report(const char *stage){
 char path[512];snprintf(path,sizeof(path),"%s/%s.%s.json",data_dir,log_name,stage);FILE *f=fopen(path,"wx");if(!f)return -1;
 unsigned pass,fail,skip;counts(&pass,&fail,&skip);
 fprintf(f,"{\n\"schema\":1,\"firmware_raw\":%u,\"authentic_neo\":%d,\"campaign\":\"%s\",\"package\":\"%s\",\"pass\":%u,\"fail_or_interrupted\":%u,\"skip\":%u,\"complete\":%s,\"experimental_enabled\":%s,\"normal_exit\":\"requires_physical_observation\",\"gpu_utilization\":null,\"audio_network_subtitles\":\"not_exercised\",\"results\":[\n",suite_firmware,suite_is_pro,campaign,HWDIAG_TITLE_ID,pass,fail,skip,completed_count()==job_count?"true":"false",journal.advanced?"true":"false");
 for(unsigned i=0;i<job_count;i++){
  SuiteJob*j=&suite_jobs[i];SuiteResult*r=&results[i];const SuiteAsset*a=&suite_assets[j->asset];
  const char*scope=j->kind==JK_QUERY?"query_only":j->kind==JK_CORRECT?"sampled_full_pixel_correctness":(j->kind==JK_RENDER_CHECK || j->kind==JK_FAST_CHECK)?"full_frame_RGB_correctness":j->kind==JK_SKIP?"not_tested":j->kind==JK_BOOTSTRAP?"graphics_and_services_initialization":"runtime_order_timestamps_count_and_timing";
  fprintf(f,"%s{\"test\":\"%s\",\"asset\":\"%s\",\"status\":\"%s\",\"reason\":\"%s\",\"rc\":%d,\"scope\":\"%s\",\"codec\":%u,\"width\":%u,\"height\":%u,\"fps\":%u,\"source_profile\":%u,\"level\":%u,\"refs\":%u,\"bit_depth\":%u,\"requested_decoder_profile\":%u,\"requested_bit_depth\":%u,\"pipeline\":%u,\"metrics\":{",i?",\n":"",j->id,(j->kind==JK_SKIP || j->kind==JK_BOOTSTRAP)?"not_applicable":a->id,journal_status(r->status),journal_reason(r->reason),r->rc,scope,a->codec,a->width,a->height,a->fps,a->profile,a->level,a->refs,a->bit_depth,a->codec==1?100:j->kind==JK_QUERY?2:a->profile,j->kind==JK_QUERY?10:a->bit_depth,j->pipeline);
  for(unsigned m=0;m<M_METRICS;m++){if(r->m[m]==UINT64_MAX)fprintf(f,"%s\"%s\":null",m?",":"",metric_names[m]);else fprintf(f,"%s\"%s\":%llu",m?",":"",metric_names[m],(unsigned long long)r->m[m]);}
  fprintf(f,"}}");
 }
 fprintf(f,"\n],\"graphics_direct_memory_bytes\":");uint64_t graphics=ui_graphics_memory();if(graphics==UINT64_MAX)fprintf(f,"null");else fprintf(f,"%llu",(unsigned long long)graphics);
#ifdef SUITE_GPU
 fprintf(f,",\"renderer_environment\":\"experimental_OpenGNM_direct_NV12\",\"render_completion_measurement\":\"EOP_and_observed_VideoOut_flip\"");
#else
 fprintf(f,",\"renderer_environment\":\"Piglet_CPU_RGBA\",\"render_completion_measurement\":\"GL_finish_and_swap_request_not_scanout\"");
#endif
 fprintf(f,"}\n");int ok=!ferror(f) && !fflush(f) && !fsync(fileno(f));if(fclose(f))ok=0;if(!ok)return -1;char json_label[64];snprintf(json_label,sizeof(json_label),"%s.json",stage);if(export_copy(path,json_label))diag_log("USB summary export failed; internal complete report retained");
 snprintf(path,sizeof(path),"%s/%s.%s.txt",data_dir,log_name,stage);f=fopen(path,"wx");if(!f)return -1;
 fprintf(f,"V7 hardware validation %s\nCampaign %s\nPASS %u FAIL/INTERRUPTED %u SKIP %u; completed %u/%u\nEach status applies only to its named test scope. Queries are not decode support.\nPixel correctness is sampled full frames; throughput has no per-frame readback/hash.\nNative call return times are not presentation latency. GPU utilization is unmeasured.\nReal broadcast sports, network protocols, audio and subtitles are not tested here.\nProcess exit cannot be confirmed by a non-returning exit request alone.\n",HWDIAG_TITLE_ID,campaign,pass,fail,skip,completed_count(),job_count);
 for(unsigned i=0;i<job_count;i++)fprintf(f,"%s %s reason=%s rc=%d frames=%llu hashes=%llu elapsed_ms=%llu\n",journal_status(results[i].status),suite_jobs[i].id,journal_reason(results[i].reason),results[i].rc,(unsigned long long)results[i].m[M_FRAMES],(unsigned long long)results[i].m[M_HASHES],(unsigned long long)(results[i].m[M_WALL]/1000));
 ok=!ferror(f)&&!fflush(f)&&!fsync(fileno(f));if(fclose(f))ok=0;if(!ok)return -1;char text_label[64];snprintf(text_label,sizeof(text_label),"%s.txt",stage);if(export_copy(path,text_label))diag_log("USB human report export failed; internal report retained");
 if(export_copy(journal_path,!strcmp(stage,"summary")?"journal-final.txt":"journal-plan.txt"))diag_log("USB journal export failed; internal journal retained");return 0;
}
static uint64_t cpu_clock(struct rusage*r){return ((uint64_t)r->ru_utime.tv_sec+r->ru_stime.tv_sec)*1000000+(uint64_t)r->ru_utime.tv_usec+r->ru_stime.tv_usec;}
static int run_suite(void){
 OrbisKernelSwVersion firmware={.Size=sizeof(firmware)};int version_rc;NATIVE(version_rc,"sceKernelGetSystemSwVersion",sceKernelGetSystemSwVersion(&firmware));if(version_rc)return version_rc;
 suite_firmware=firmware.Version;diag_log("FIRMWARE raw=0x%08x",firmware.Version);
 make_jobs();if(!job_count || job_count>=MAX_JOBS)return -1;
 /* Include fixture identities and every executable scenario in the campaign
  * key. Results from a different fixture/plan version cannot suppress a test. */
 uint8_t key[32];char hex[65];static char plan[32768];size_t n=(size_t)snprintf(plan,sizeof(plan),"engine%s schema1 firmware%u;",SUITE_ENGINE_ID,firmware.Version);
 for(unsigned i=0;i<ASSET_COUNT;i++){int k=snprintf(plan+n,sizeof(plan)-n,"%s %s;",suite_assets[i].id,suite_assets[i].sha256);if(k<0 || (size_t)k>=sizeof(plan)-n)return -1;n+=(size_t)k;}
 for(unsigned i=0;i<job_count;i++){SuiteJob*j=&suite_jobs[i];int k=snprintf(plan+n,sizeof(plan)-n,"%s %u %u %u %u %d;",j->id,j->kind,j->frames,j->pipeline,j->experimental,j->dependency);if(k<0 || (size_t)k>=sizeof(plan)-n)return -1;n+=(size_t)k;}
 if(digest(plan,n,key))return -1;to_hex(key,hex);snprintf(campaign,sizeof(campaign),"suite1-%s-%.16s",HWDIAG_TITLE_ID,hex);
 snprintf(journal_path,sizeof(journal_path),"%s/V7-HWDIAG-%s.journal",data_dir,campaign);
 if(journal_open(&journal,journal_path,results,job_count))return -1;
 diag_log("CAMPAIGN %s jobs=%u journal_sequence=%u corrupt_lines=%u; interrupted scenarios quarantined, no automatic retries",campaign,job_count,journal.sequence,journal.corrupt_lines);
 export_copy(journal_path,"journal-before.txt");
 for(unsigned i=0;i<job_count;i++)if(results[i].status==JS_RUNNING){memcpy(engine_metrics,results[i].m,sizeof(engine_metrics));if(finish_job(i,JS_INTERRUPTED,JR_ABORTED,0))return -1;}
 if(report("plan"))return -1;
 int bootstrap_interrupted=results[0].status==JS_INTERRUPTED;
 if(bootstrap_interrupted){
  diag_log("BOOTSTRAP QUARANTINED after interrupted initialization; no blind retry");
  for(unsigned i=1;i<job_count;i++)if(results[i].status==JS_PENDING){memset(engine_metrics,0,sizeof(engine_metrics));if(finish_job(i,JS_SKIP,JR_DEPENDENCY,0))return -1;}
  return report("summary");
 }
 /* Native process resources must be initialized on every launch, even when
  * the preceding boot's environment test passed. A new interrupted setup is
  * quarantined instead of retried indefinitely. */
 if(journal_append(&journal,0,'B',JS_RUNNING,0,0,NULL))return -1;
#ifdef SUITE_GPU
 int gnm=module_by_name("libSceGnmDriver");if(gnm<0)return -1;
#endif
 if(ui_open())return -1;
#ifndef SUITE_GPU
 int gnm=module_by_name("libSceGnmDriver");if(gnm<0)return -1;
#endif
#ifndef HWDIAG_HOST_TEST
 int is_pro=sceKernelIsAuthenticNeo();
#else
 int is_pro=getenv("HWDIAG_TEST_PRO")?1:0;
#endif
 memset(engine_metrics,0,sizeof(engine_metrics));if(finish_job(0,JS_PASS,0,0))return -1;
 suite_is_pro=is_pro;diag_log("HARDWARE observation authentic_Neo=%d; not a decoder capability test",is_pro);
 diag_log("GL extensions %s",ui_extensions());
#ifndef SUITE_GPU
 if(usb_root[0]){
  char path[512],value[32]={0};snprintf(path,sizeof(path),"%s/V7-HWDIAG-SUITE-1-options.txt",usb_root);
  int fd=sceKernelOpen(path,O_RDONLY,0);
  if(fd>=0){int64_t got=sceKernelRead(fd,value,sizeof(value)-1);sceKernelClose(fd);if(got<=0 || got>=(int64_t)sizeof(value)-1)return -1;while(got>0 && (value[got-1]=='\n' || value[got-1]=='\r'))value[--got]=0;if(!strcmp(value,"advanced=1"))journal.advanced=1;else if(!strcmp(value,"advanced=0"))journal.advanced=0;else return -1;diag_log("SUITE USB CONFIG applied advanced=%d",journal.advanced);diag_flush();}
 }
 uint64_t menu_until=sceKernelGetProcessTime()+15000000;
#ifdef HWDIAG_HOST_TEST
 menu_until=0;
 if(getenv("HWDIAG_TEST_ADVANCED") && !strcmp(getenv("HWDIAG_TEST_ADVANCED"),"1"))journal.advanced=1;
#endif
 while(sceKernelGetProcessTime()<menu_until){
  char body[700];snprintf(body,sizeof(body),"%u independent tests\nCore estimate 15-25 minutes\nExperimental: %s\nSQUARE enables advanced scenarios\nAlready completed tests are retained\nAfter crash: relaunch this app\nNo package reinstall or USB move needed",job_count,journal.advanced?"ENABLED":"disabled");
  ui_status("V7 HARDWARE SUITE",body,"Starts automatically after15 seconds\nCIRCLE stops between completed tests");
  int flags=ui_poll();if(flags&1){journal.advanced=1;break;}if(flags&2)break;
  struct timespec pause={0,100000000};nanosleep(&pause,NULL);
 }
 if(journal_append(&journal,0,'A',journal.advanced?1u:0u,0,0,NULL))return -1;
#else
 journal.advanced=1; /* launching the separate experimental app is opt-in */
#endif
 suite_begin=sceKernelGetProcessTime();atomic_store(&live_progress_us,suite_begin);atomic_store(&watch_done,0);
#ifndef HWDIAG_HOST_TEST
 if(!pthread_create(&watcher,NULL,watch_progress,NULL))watcher_started=1;
#else
 (void)watch_progress;
#endif
 for(unsigned i=1;i<job_count;i++){
  current_job=i;SuiteJob*j=&suite_jobs[i];SuiteResult*r=&results[i];
  if(r->status==JS_SKIP && r->reason==JR_DISABLED && journal.advanced)r->status=JS_PENDING;
  if(r->status!=JS_PENDING)continue;
  memset(engine_metrics,0,sizeof(engine_metrics));
  unsigned skip=JR_NONE;
  if(j->kind==JK_SKIP)skip=j->reason;
  else if(j->experimental && !journal.advanced)skip=JR_DISABLED;
  else if(quarantined(j))skip=JR_QUARANTINE;
  else if(j->dependency>=0 && results[j->dependency].status!=JS_PASS)skip=JR_DEPENDENCY;
  active_asset=&suite_assets[j->asset];
  SuiteAsset query_asset;if(j->kind==JK_QUERY){query_asset=*active_asset;query_asset.profile=2;query_asset.bit_depth=10;active_asset=&query_asset;}
  if(active_asset->codec!=1 && is_pro!=1)skip=JR_NO_PRO;
  if(skip){if(finish_job(i,JS_SKIP,skip,0))return -1;continue;}
  if(ui_poll()&2){diag_log("USER STOP between tests; remaining work resumes next launch");break;}
  if(journal_append(&journal,i,'B',JS_RUNNING,0,0,NULL))return -1;
  packet_start=display_start=0;packet_count=active_asset->count;target_frames=j->frames;
  if(!target_frames){target_frames=active_asset->count;for(unsigned k=1;k<packet_count;k++)if(case_packets[k].idr){target_frames=k;break;}}
#ifdef HWDIAG_HOST_TEST
  const char *cap=getenv("HWDIAG_TEST_FRAME_CAP");if(cap && target_frames>(unsigned)atoi(cap))target_frames=(unsigned)atoi(cap);
#endif
  if(!target_frames || target_frames>MAX_FRAMES)return -1;
  metadata_only=j->kind!=JK_CORRECT && j->kind!=JK_RENDER_CHECK && j->kind!=JK_FAST_CHECK;render_mode=0;render_check=j->kind==JK_RENDER_CHECK || j->kind==JK_FAST_CHECK;
  if(j->kind==JK_CPU_RENDER || j->kind==JK_RENDER_CHECK)render_mode=3;
  if(j->kind==JK_PACED)render_mode=4;
  if(j->kind==JK_FAST_CHECK || j->kind==JK_FAST_RENDER)render_mode=5;
  if(j->kind==JK_FAST_PACED)render_mode=6;
#ifdef SUITE_GPU
  if(j->kind==JK_SPEED || j->kind==JK_RENDER_CHECK)render_mode=1;
#endif
  if((j->kind==JK_PACED || j->kind==JK_FAST_PACED) && j->dependency>=0){SuiteResult*d=&results[j->dependency];if(d->m[M_WALL] && d->m[M_FRAMES]*1000000<d->m[M_WALL]*active_asset->fps){if(finish_job(i,JS_SKIP,JR_SLOW,0))return -1;continue;}}
  render_rows=active_asset->coded_height;for(unsigned z=0;z<job_count;z++)if(suite_jobs[z].asset==j->asset && results[z].status==JS_PASS && results[z].m[M_LAYOUT_MASK]==2)render_rows=active_asset->height;
  phase_name=j->id;suite_pipeline=j->pipeline;seek_test=j->kind==JK_SEEK;error_test=j->kind==JK_EMPTY;query_only=j->kind==JK_QUERY;save_correct_images=i==1;job_budget_us=target_frames>2000?300000000ULL:180000000ULL;
  diag_log("SCENARIO BEGIN %u %s",i,j->id);diag_flush();
  suite_progress(0,target_frames,0);if(require_restart){if(finish_job(i,JS_FAIL,JR_RESTART,-243))return -1;break;}
  struct rusage before,after;int cpu_valid=!getrusage(RUSAGE_SELF,&before);
  int rc=run_decoder();stream_quiet=0;atomic_store(&live_operation,0);
  engine_metrics[M_CPU]=UINT64_MAX;engine_metrics[M_RSS]=UINT64_MAX;
  if(cpu_valid && !getrusage(RUSAGE_SELF,&after)){uint64_t a=cpu_clock(&after),b=cpu_clock(&before);engine_metrics[M_CPU]=a>=b?a-b:0;engine_metrics[M_RSS]=(uint64_t)after.ru_maxrss;}
  unsigned status=rc?JS_FAIL:JS_PASS,reason=rc?JR_NATIVE:JR_NONE;
  if(rc==-240){status=JS_SKIP;reason=JR_BUDGET;}
  if(rc==-242 || rc==-246 || rc==-245){status=JS_SKIP;reason=JR_FORMAT;}
  if(query_only && !rc){status=JS_SKIP;reason=JR_UNIMPLEMENTED;}
  if(!rc && (j->kind==JK_SPEED || j->kind==JK_FAST_RENDER) && engine_metrics[M_WALL] && engine_metrics[M_FRAMES]*1000000<engine_metrics[M_WALL]*active_asset->fps){status=JS_FAIL;reason=JR_SLOW;}
  if(!rc && (j->kind==JK_PACED || j->kind==JK_FAST_PACED) && engine_metrics[M_LATE]){status=JS_FAIL;reason=JR_SLOW;}
  if(require_restart)reason=JR_RESTART;
  if(finish_job(i,status,reason,rc))return -1;
  if(require_restart){diag_log("RESTART REQUIRED: remaining allocations retained; relaunch same package to resume independent scenarios");break;}
 }
 atomic_store(&watch_done,1);if(watcher_started){pthread_join(watcher,NULL);watcher_started=0;}
 if(report("summary"))return -1;
 char watchdog_path[512];snprintf(watchdog_path,sizeof(watchdog_path),"%s/%s.watchdog.txt",data_dir,log_name);if(watcher_started || access(watchdog_path,F_OK)==0)export_copy(watchdog_path,"watchdog.txt");
 unsigned pass,fail,skip;counts(&pass,&fail,&skip);char body[500];snprintf(body,sizeof(body),"Completed %u / %u\nPASS %u  FAIL %u  SKIP %u\nInternal report saved\nUSB export attempted; check log\n%s",completed_count(),job_count,pass,fail,skip,require_restart?"RELAUNCH same app to continue":"No completed tests will repeat");
 ui_status("V7 SUITE RESULTS",body,"Returning to PS4 menu\nIf exit fails: close, preserve USB");
#ifndef HWDIAG_HOST_TEST
 if(!require_restart)sceKernelUsleep(7000000);
#endif
 int graphics_close=require_restart?-1:ui_close();
 char final_path[512];snprintf(final_path,sizeof(final_path),"%s/%s.finalization.json",data_dir,log_name);FILE *final=fopen(final_path,"wx");
 if(!final)return -1;
 fprintf(final,"{\"schema\":1,\"campaign\":\"%s\",\"graphics_teardown_rc\":%d,\"restart_required\":%s,\"normal_exit\":\"requires_physical_observation\"}\n",campaign,graphics_close,require_restart?"true":"false");
 int final_ok=!ferror(final)&&!fflush(final)&&!fsync(fileno(final));if(fclose(final))final_ok=0;if(!final_ok)return -1;
 if(export_copy(final_path,"finalization.json"))diag_log("USB finalization export failed; internal retained");
 if(graphics_close && !require_restart)return -1;

 return 0;
}
int main(void){
 if(!start_log())_Exit(98);
 int rc=run_suite();stream_quiet=0;atomic_store(&watch_done,1);if(watcher_started){pthread_join(watcher,NULL);watcher_started=0;}
 diag_log("SUITE END rc=%d require_restart=%d; test failures are recorded individually, no software decoder linked",rc,require_restart);diag_flush();
 if(journal.fd>=0){if(journal_append(&journal,0,'X',0,0,0,NULL))rc=-1;journal_close(&journal);}
 if(!log_ok || rc)_Exit(98);
 int h=module_by_name("libSceSystemService");int(*exit_app)(const char*,const char**);
 if(h>=0 && !symbol(h,"sceSystemServiceLoadExec",&exit_app) && diag_before("sceSystemServiceLoadExec(exit)")){
  rc=exit_app("exit",NULL);diag_after("sceSystemServiceLoadExec(exit)",rc);diag_log("EXIT RETURNED rc=%d; standard process exit fallback",rc);diag_flush();_Exit(97);
 }
 _Exit(96);
}
