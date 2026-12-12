/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdio.h>
#include <string.h>
enum {JK_CORRECT,JK_SPEED,JK_CPU_RENDER,JK_RENDER_CHECK,JK_PACED,JK_SEEK,JK_EMPTY,JK_QUERY,JK_SKIP,JK_BOOTSTRAP,JK_FAST_CHECK,JK_FAST_RENDER,JK_FAST_PACED};
typedef struct {char id[96];unsigned asset,kind,frames,pipeline,experimental;int dependency;unsigned reason;} SuiteJob;
#define MAX_JOBS 160
static SuiteJob suite_jobs[MAX_JOBS];static unsigned job_count;
static int asset_index(const char *name){for(unsigned i=0;i<ASSET_COUNT;i++)if(!strcmp(suite_assets[i].id,name))return (int)i;return -1;}
static int add_job(const char *prefix,unsigned asset,unsigned kind,unsigned frames,unsigned pipeline,unsigned experimental,int dependency,unsigned reason){
 if(job_count>=MAX_JOBS)return -1;SuiteJob*j=&suite_jobs[job_count];if(kind==JK_SKIP)snprintf(j->id,sizeof(j->id),"%s",prefix);else snprintf(j->id,sizeof(j->id),"%s_%s",prefix,suite_assets[asset].id);j->asset=asset;j->kind=kind;j->frames=frames;j->pipeline=pipeline;j->experimental=experimental;j->dependency=dependency;j->reason=reason;return (int)job_count++;
}
static void make_jobs(void){
 job_count=0;
 add_job("graphics_environment",0,JK_BOOTSTRAP,0,1,0,-1,0);
#ifdef SUITE_GPU
 int smoke=add_job("gnm_environment_pixels",0,JK_CORRECT,0,1,0,0,0);
 int capture=add_job("gpu_NV12_full_RGB_correctness",0,JK_RENDER_CHECK,0,1,0,smoke,0);
 add_job("gpu_NV12_throughput",0,JK_SPEED,1440,1,0,capture,0);
 add_job("gpu_NV12_paced24",0,JK_PACED,1440,1,0,capture,0);
 int p4=add_job("pipeline4_pixels",0,JK_CORRECT,0,4,0,smoke,0);
 int r4=add_job("pipeline4_RGB",0,JK_RENDER_CHECK,0,4,0,p4,0);
 int s4=add_job("pipeline4_GPU_speed",0,JK_SPEED,1440,4,0,r4,0);
 add_job("pipeline4_GPU_paced24",0,JK_PACED,1440,4,0,s4,0);
 for(unsigned i=1;i<ASSET_COUNT;i++){
  const SuiteAsset*a=&suite_assets[i];if(a->count){
   int c=add_job("gpu_environment_pixels",i,JK_CORRECT,0,1,0,smoke,0);
   int r=add_job("gpu_RGB_correctness",i,JK_RENDER_CHECK,0,1,0,c,0);
   add_job("gpu_render_speed",i,JK_SPEED,a->count*3,1,0,r,0);
  }
 }
#else
 int smoke=add_job("native_pixels",0,JK_CORRECT,0,1,0,0,0);
 add_job("native_known_1440",0,JK_SPEED,1440,1,0,smoke,0);
 for(unsigned i=1;i<ASSET_COUNT;i++){
  const SuiteAsset*a=&suite_assets[i];if(a->codec!=1)continue;
  unsigned experimental=a->height>1080 || a->refs>4 || a->interlaced;
  int c=add_job("pixels",i,JK_CORRECT,0,1,experimental,smoke,0);
  add_job("native_speed",i,JK_SPEED,a->count*5,1,experimental,c,0);
  if(a->height==1080 && a->fps>=50 && strstr(a->id,"high")){int p4=add_job("pipeline4_pixels",i,JK_CORRECT,0,4,1,c,0);add_job("pipeline4_speed",i,JK_SPEED,a->count*5,4,1,p4,0);}
 }
 int rc=add_job("CPU_RGB_correctness",0,JK_RENDER_CHECK,0,1,0,smoke,0);
 int rs=add_job("CPU_copy_RGBA_render",0,JK_CPU_RENDER,0,1,0,rc,0);
 add_job("CPU_paced24",0,JK_PACED,1440,1,0,rs,0);
 int fc=add_job("SSE4_RGB_correctness",0,JK_FAST_CHECK,0,1,1,smoke,0);
 int fs=add_job("SSE4_copy_RGBA_speed",0,JK_FAST_RENDER,1440,1,1,fc,0);
 add_job("SSE4_RGBA_paced24",0,JK_FAST_PACED,1440,1,1,fs,0);
 add_job("seek_Reset_IDR",0,JK_SEEK,0,1,1,smoke,0);
 add_job("empty_AU_recovery",0,JK_EMPTY,0,1,1,smoke,0);
 add_job("movie_stability_7200",0,JK_SPEED,7200,1,0,smoke,0);
 int sports=asset_index("avc_1080p60_high");if(sports>=0)add_job("sports_stability_7200",(unsigned)sports,JK_SPEED,7200,1,0,smoke,0);
#endif
 int hi=asset_index("hevc_1080p24_main");if(hi>=0)add_job("HEVC_Main10_memory_query_no_decode",(unsigned)hi,JK_QUERY,0,1,1,-1,0);
 add_job("HEVC_Main10_output",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
 add_job("H264_High10",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
 add_job("HDR10_output",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
 add_job("AV1_VP9_other_codecs",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
 add_job("malformed_NAL_payload_recovery",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
 add_job("inband_resolution_change",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
 add_job("runtime_software_fallback",0,JK_SKIP,0,1,0,-1,JR_HOST_ONLY);
 add_job("network_audio_subtitle_sync",0,JK_SKIP,0,1,0,-1,JR_HOST_ONLY);
 add_job("GPU_utilization_counters",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
#ifndef SUITE_GPU
 add_job("native_GPU_zero_copy_companion",0,JK_SKIP,0,1,0,-1,JR_UNIMPLEMENTED);
#endif
}
