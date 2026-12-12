/* SPDX-License-Identifier: GPL-3.0-only
 * Exact CORE module, resolver and memory helpers. No graphics replacement.
 * Initialization runs after V7 creates its working Piglet context.
 */
#include "build_info.h"
/* NG15: the build is in the log's name: only this build's logs are kept (platform/diag_retention.h) */
#define HWDIAG_TITLE_ID "V7PLAYER-" BUILD_CHECKPOINT_ID
#define HWDIAG_DATA_DIR "/data/PS4IPTV/hwdec"
#define HWDIAG_EXPORT_AT_START 0   /* NG15: no history export at all (NG13-FIX2 moved it off the main thread) */
#define HWDIAG_USB_MIRROR 0        /* NG15: nothing goes to a USB drive by itself; the diagnostics ZIP takes the log */
#include "../../../../tests/hwdec-suite-1/runtime.inc"
#include "../crash_steps.h"
#include "platform.h"
#include "native_modules.h"
#include <stdlib.h>
static Block owned[24];static int loaded=-1;static char marker_path[512];
void hwi_marker_path(const char*p){snprintf(marker_path,sizeof(marker_path),"%s",p?p:"");}
int hwi_marker(const char*s){
 if(!marker_path[0])return 0;
 int fd=sceKernelOpen(marker_path,O_WRONLY|O_CREAT|O_TRUNC,0666);
 int ok=fd>=0 && durable_write(fd,s,strlen(s));if(fd>=0)sceKernelClose(fd);return ok;
}
int hwi_clear_marker(void){return marker_path[0] && sceKernelUnlink(marker_path)==0;}
int hwi_extended_marker(int on){
 char p[600];if(!marker_path[0])return 0;snprintf(p,sizeof(p),"%s.extended",marker_path);
 if(!on)return sceKernelUnlink(p)==0;
 int fd=sceKernelOpen(p,O_WRONLY|O_CREAT|O_TRUNC,0666);static const char text[]="extended hardware decoding session open";
 int ok=fd>=0 && durable_write(fd,text,sizeof(text)-1);if(fd>=0)sceKernelClose(fd);return ok;
}
int hwi_boot(void){
 /* NG13-FIX2: until the second marker nothing native has been called. */
 if(!hwi_marker(HWDEC_STEP_LOG_START))return -1;
 if(!start_log())return -1;
 if(!hwi_marker(HWDEC_STEP_MODULES))return -1;
 diag_log("V7 experimental HW3: HWDG13 WB Onion, pipeline4, native lifecycle main, codec worker; no steady frame hashing/fsync");
 OrbisKernelSwVersion fw={.Size=sizeof(fw)};int rc;NATIVE(rc,"sceKernelGetSystemSwVersion",sceKernelGetSystemSwVersion(&fw));
 diag_log("FIRMWARE raw=0x%08x",fw.Version);
 if(rc || fw.Version!=0x13020001){diag_log("Unverified firmware: software only");diag_flush();return -1;}
 NATIVE(rc,"sceKernelIsAuthenticNeo",sceKernelIsAuthenticNeo());
 if(rc!=0){diag_log("Unverified hardware model: software only");diag_flush();return -1;}
 return diag_flush()?0:-1;
}
void hwi_log(const char*s){diag_log("%s",s);if(!diag_flush())_Exit(98);}
void hwi_trace(const char*op,int before,int64_t rc){
 if(before){if(!hwi_marker(op) || !diag_before(op))_Exit(98);}
 else {if(!diag_after(op,rc))_Exit(98);if(!strcmp(op,"Reset") && !rc && !hwi_marker("HW3 active Decode/Flush/Reset; see native log for last completed seek"))_Exit(98);}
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

 return loaded>=0?0:-1;
}

void*hwi_symbol(const char*name){void*p=NULL;if(loaded<0 || symbol(loaded,name,&p))return NULL;return p;}
/* At exit (NG13-FIX2): the background export stops after its current write; nothing is copied here any more. */
void hwi_flush_log(void){if(log_fd>=0)diag_flush();}
