/* SPDX-License-Identifier: GPL-3.0-only
 * Persistent transport, module resolver and direct-memory implementation are
 * included from the exact CORE source. No prior checkpoint file is changed.
 */
#define HWDIAG_TITLE_ID "HWDG00013"
#include "../hwdec-suite-1/runtime.inc"
#include "platform.h"
#include "native_modules.h"
#include "native_gate.h"
#include <stdlib.h>
#include <unistd.h>
#include "../hwdec-suite-1/journal.h"
#ifndef INTEGRATION_ENGINE_ID
#define INTEGRATION_ENGINE_ID "host-only"
#endif
static Block owned[24];static int loaded=-1;static char run_state[512];static SuiteJournal journal={.fd=-1};static SuiteResult states[32];
int hwi_boot(void){
 if(!start_log())return -1;
 diag_log("INTEGRATION3 main lifecycle + main/worker codec actor, FFmpeg YUV420P + existing mpv precompiled renderer; not OpenGNM");
 /* Export any internal HWDG00010 evidence before touching graphics or decoder.
  * Its absence on USB is not proof the process entered a specific native call. */
 DIR*d=opendir(data_dir);struct dirent*e;
 if(d){while((e=readdir(d))){if((!strstr(e->d_name,"HWDG00010") && !strstr(e->d_name,"HWDG00011") && !strstr(e->d_name,"HWDG00012")) || strchr(e->d_name,'/'))continue;
  char from[512],to[768];snprintf(from,sizeof(from),"%s/%s",data_dir,e->d_name);snprintf(to,sizeof(to),"%s/%s.recovered-by-%s",usb_root,e->d_name,log_name);
  if(!usb_root[0])continue;int in=sceKernelOpen(from,O_RDONLY,0),out=new_file(to);if(in<0 || out<0){if(in>=0)sceKernelClose(in);if(out>=0)sceKernelClose(out);continue;}
  char b[16384];int64_t n;int ok=1;while((n=sceKernelRead(in,b,sizeof(b)))>0){if(n>(int64_t)sizeof(b)||!durable_write(out,b,(size_t)n)){ok=0;break;}}if(n<0)ok=0;sceKernelClose(in);sceKernelClose(out);diag_log("PREVIOUS INTERNAL RECOVERY %s success=%d",e->d_name,ok);
 }closedir(d);}
 diag_log("ENGINE %s",INTEGRATION_ENGINE_ID);
 snprintf(run_state,sizeof(run_state),"%s/V7-HWDIAG-HWDG00013-%.16s.journal",data_dir,INTEGRATION_ENGINE_ID);
 if(journal_open(&journal,run_state,states,32))return -1;
 for(unsigned i=0;i<32;i++)if(states[i].status==JS_RUNNING)if(hwi_case(i,JS_INTERRUPTED))return -1;
 return diag_flush()?0:-1;
}
void hwi_log(const char*s){diag_log("%s",s);diag_flush();}
void hwi_trace(const char*op,int before,int64_t rc){
 if(before && (!strcmp(op,"QueryComputeMemoryInfo") || !strcmp(op,"AllocateComputeQueue")))if(hwi_case(HWI_NATIVE_INIT_BOUNDARY,JS_RUNNING))_Exit(98);
 if(before)diag_before(op);else diag_after(op,rc);
 if(!before && (!strcmp(op,"CreateDecoder") || (rc && (!strcmp(op,"QueryComputeMemoryInfo") || !strcmp(op,"AllocateComputeQueue") || !strcmp(op,"QueryDecoderMemoryInfo")))))if(hwi_case(HWI_NATIVE_INIT_BOUNDARY,rc?JS_FAIL:JS_PASS))_Exit(98);
 if(!log_ok)_Exit(98);
}
uint64_t hwi_clock(void){return sceKernelGetProcessTime();}
void*hwi_allocate(size_t size,size_t align,unsigned type){for(unsigned i=0;i<24;i++)if(!owned[i].allocated){int rc=allocate(&owned[i],size,align,(int)type);if(rc){require_restart=owned[i].allocated;return NULL;}return owned[i].address;}return NULL;}
int hwi_release(void*p,size_t n){(void)n;for(unsigned i=0;i<24;i++)if(owned[i].allocated && owned[i].address==p){int rc=free_block(&owned[i]);if(rc)require_restart=1;return rc==0;}return 0;}
int hwi_critical(void){return require_restart || !log_ok;}
static int gnm_load(void){int h=module_by_name("libSceGnmDriver");diag_log("REQUIRED GnmDriver load handle=%d success=%d (module handles, not Sysmodule return codes)",h,h>=0);diag_flush();return h;}
static int gnm_inventory(void){return dump_modules("required GnmDriver verification","libSceGnmDriver");}
static int load_core(void){int rc;NATIVE(rc,"VdecCore",(int)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VDECCORE));return rc;}
static int load_wrap(void){int rc;NATIVE(rc,"Vdecwrap",sceSysmoduleLoadModule(ORBIS_SYSMODULE_VDECWRAP));return rc;}
static int load_vd2(void){int rc;NATIVE(rc,"Videodec2",sceSysmoduleLoadModule(ORBIS_SYSMODULE_VIDEODEC2));return rc;}
static int vd2_inventory(void){return dump_modules("integration module audit","libSceVideodec2");}
int hwi_modules(void){
 const HwiDependencyOps ops={gnm_load,gnm_inventory,load_core,load_wrap,load_vd2,vd2_inventory};loaded=hwi_native_dependencies(&ops);
 diag_log("NATIVE PREREQUISITES ready=%d; exact CORE GnmDriver -> VdecCore -> Vdecwrap -> Videodec2 sequence",loaded>=0);diag_flush();
 if(loaded<0)hwi_case(HWI_NATIVE_INIT_BOUNDARY,JS_FAIL);
 return loaded>=0?0:-1;
}
int hwi_native_ready(void){return loaded>=0;}
void*hwi_symbol(const char*name){void*p=NULL;if(loaded<0 || symbol(loaded,name,&p))return NULL;return p;}
int hwi_save(const char*suffix,const char*text){
 const char*roots[]={data_dir,usb_root};int primary=0;for(unsigned i=0;i<2;i++){if(!roots[i][0])continue;char path[768];snprintf(path,sizeof(path),"%s/%s.%s",roots[i],log_name,suffix);int fd=new_file(path);int ok=fd>=0 && durable_write(fd,text,strlen(text));if(fd>=0)sceKernelClose(fd);if(i==0)primary=ok;diag_log("REPORT %s root=%u success=%d",suffix,i,ok);}diag_flush();return primary?0:-1;
}
unsigned hwi_completed(unsigned i){return i<32?states[i].status:0;}
int hwi_case(unsigned i,int status){
 if(i>=32 || status<1 || status>5)return -1;
 int rc=journal_append(&journal,i,status==JS_RUNNING?'B':'R',(unsigned)status,status==JS_INTERRUPTED?JR_ABORTED:JR_NONE,0,NULL);
 diag_log("CASE_STATE case=%u status=%d durable=%d",i,status,rc==0);diag_flush();return rc;
}
void hwi_import_audit(void){
 static const char*names[]={"sceGnmDrawInitDefaultHardwareState350","sceGnmDrawIndexIndirectCountMulti","sceGnmFlushGarlic","sceGnmInsertWaitFlipDone","sceGnmSetEmbeddedPsShader","sceGnmSetEmbeddedVsShader","sceGnmSubmitCommandBuffers","sceGnmSubmitDone","sceKernelIsNeoMode","sceUserServiceGetInitialUser","sceVideoOutGetBufferLabelAddress","sceVideoOutOpen","sceVideoOutClose","sceVideoOutGetFlipStatus","sceVideoOutRegisterBuffers","sceVideoOutGetResolutionStatus","pthread_once","pthread_rwlock_rdlock","pthread_rwlock_unlock","pthread_rwlock_wrlock","raise","sigprocmask"};
 OrbisKernelModule modules[256];size_t n=0;int rc=sceKernelGetModuleList(modules,256,&n);if(rc){diag_log("IMPORT_AUDIT module enumeration rc=%d",rc);return;}if(n>256)n=256;
 for(unsigned k=0;k<sizeof(names)/sizeof(names[0]);k++){int found=0;for(size_t i=0;i<n;i++){void*p=NULL;if(!sceKernelDlsym(modules[i],names[k],&p) && p){found=1;break;}}diag_log("IMPORT_AUDIT %s found=%d; lookup only, no native rendering call",names[k],found);}diag_flush();
}
static int journal_snapshot(void){
 /* Resume journal has no .log in its primary name; export an exclusive snapshot
  * explicitly rather than relying on the generic historical-log filter. */
 int in=sceKernelOpen(run_state,O_RDONLY,0);if(in<0)return -1;const char*roots[]={data_dir,usb_root};int primary=0;
 for(unsigned i=0;i<2;i++){if(!roots[i][0])continue;char path[768];snprintf(path,sizeof(path),"%s/%s.%.16s.journal-final.txt",roots[i],log_name,INTEGRATION_ENGINE_ID);int out=new_file(path);int ok=out>=0;char b[8192];int64_t got=0;
  if(sceKernelLseek(in,0,SEEK_SET)<0)ok=0;while(ok && (got=sceKernelRead(in,b,sizeof(b)))>0)if(got>(int64_t)sizeof(b) || !durable_write(out,b,(size_t)got))ok=0;if(got<0)ok=0;if(out>=0)sceKernelClose(out);if(!i)primary=ok;diag_log("JOURNAL SNAPSHOT root=%u success=%d",i,ok);
 }sceKernelClose(in);diag_flush();return primary?0:-1;
}
int hwi_done(const char*report){
 if(journal_snapshot())diag_log("ERROR: final journal snapshot failed; primary append-only journal retained");
 if(hwi_save("summary.json",report))return -1;diag_log("INTEGRATION END critical=%d normal_exit_requires_physical_observation=1",hwi_critical());diag_flush();
 int h=module_by_name("libSceSystemService");int(*exit_fn)(const char*,const char**);if(h>=0 && !symbol(h,"sceSystemServiceLoadExec",&exit_fn) && diag_before("sceSystemServiceLoadExec(exit)")){int rc=exit_fn("exit",NULL);diag_after("sceSystemServiceLoadExec(exit)",rc);}return -1;
}
int hwi_blob(const char*suffix,const void*bytes,size_t n){
 const char*roots[]={data_dir,usb_root};int primary=0;for(unsigned i=0;i<2;i++){if(!roots[i][0])continue;char path[768];snprintf(path,sizeof(path),"%s/%s.%.16s.%s",roots[i],log_name,INTEGRATION_ENGINE_ID,suffix);int fd=new_file(path);int ok=fd>=0 && durable_write(fd,bytes,n);if(fd>=0)sceKernelClose(fd);if(!i)primary=ok;diag_log("BLOB %s bytes=%zu root=%u success=%d",suffix,n,i,ok);}diag_flush();return primary?0:-1;
}
int hwi_reference(void*bytes,size_t n){
 char marker[80];snprintf(marker,sizeof(marker),".%.16s.baseline-firstframe.rgba",INTEGRATION_ENGINE_ID);
 DIR*d=opendir(data_dir);if(!d)return -1;struct dirent*e;int ok=0;while((e=readdir(d))){
  if(strncmp(e->d_name,"V7-HWDIAG-HWDG00013-run",23) || !strstr(e->d_name,marker))continue;
  char p[512];snprintf(p,sizeof(p),"%s/%s",data_dir,e->d_name);FILE*f=fopen(p,"rb");if(!f)continue;size_t r=fread(bytes,1,n,f);int end=fgetc(f);fclose(f);if(r==n && end==EOF){ok=1;break;}
 }closedir(d);return ok?0:-1;
}
#include <stdatomic.h>
static _Atomic uint64_t heartbeat;
static _Atomic int watch_finished;
static pthread_t watch_thread;static int watch_started;
static void*watch_loop(void*unused){
 (void)unused;char p[512];snprintf(p,sizeof(p),"%s/%s.watchdog.txt",data_dir,log_name);int fd=new_file(p);if(fd<0)return NULL;uint64_t last=0;
 while(!atomic_load(&watch_finished)){sceKernelUsleep(1000000);uint64_t now=hwi_clock(),tick=atomic_load(&heartbeat);if(tick && now>tick+15000000 && now>last+15000000){char b[256];int n=snprintf(b,sizeof(b),"t=%llu main_no_progress_us=%llu; could be native SDK, GL/render, or IO; observation only, no cancellation\n",(unsigned long long)now,(unsigned long long)(now-tick));size_t done=0;while(done<(size_t)n){int64_t k=sceKernelWrite(fd,b+done,(size_t)n-done);if(k<=0)break;done+=(size_t)k;}sceKernelFsync(fd);last=now;}}
 sceKernelClose(fd);return NULL;
}
void hwi_heartbeat(void){atomic_store(&heartbeat,hwi_clock());}
void hwi_watch_start(void){hwi_heartbeat();atomic_store(&watch_finished,0);watch_started=!pthread_create(&watch_thread,NULL,watch_loop,NULL);}
void hwi_watch_stop(void){atomic_store(&watch_finished,1);if(watch_started){pthread_join(watch_thread,NULL);watch_started=0;}export_history();diag_flush();}
