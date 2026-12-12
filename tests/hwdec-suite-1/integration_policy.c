/* SPDX-License-Identifier: GPL-3.0-only */
#include "integration_policy.h"
#include <limits.h>
int ip_select(int enabled,const IpStream*s,unsigned firmware,unsigned pro,unsigned backend,const IpEvidence*e,size_t n){
 if(!enabled || !s || !e || !s->progressive || s->chroma!=1 || s->color_matrix!=1 || s->transfer!=1 || s->primaries!=1 || s->full_range || s->depth!=8 || !s->fps || s->fps>120 || !s->width || !s->height || s->width>3840 || s->height>2160 || !s->refs || s->refs>16 || (s->codec!=1 && s->codec!=974921) || (s->codec==974921 && !pro))return IP_SOFTWARE;
 for(size_t i=0;i<n;i++){
  const IpEvidence*c=&e[i];const IpStream*t=&c->stream;
  if(c->firmware!=firmware || c->pro!=pro || !c->native_decoded || !c->pixel_correct || !c->renderer_correct || !c->clean_shutdown || !c->integration_validated || !backend || c->renderer_backend!=backend || c->sessions<3 || c->frames<1440 || !c->elapsed_us)continue;
  if(t->codec!=s->codec || t->profile!=s->profile || t->width!=s->width || t->height!=s->height || t->depth!=s->depth || t->progressive!=s->progressive || t->level<s->level || t->refs<s->refs || t->fps<s->fps)continue;
  /* 15% measured headroom; avoid overflow from untrusted report numbers. */
  if(c->frames>100000000 || c->elapsed_us>UINT64_C(86400000000))continue;
  if(c->frames*UINT64_C(100000000)<c->elapsed_us*(uint64_t)s->fps*115)continue;
  return IP_HARDWARE;
 }return IP_SOFTWARE;
}
void ip_start(IpState*s,int hw){*s=(IpState){.decoder=hw?IP_HARDWARE:IP_SOFTWARE,.reason=hw?IP_ACCEPTED:IP_DISABLED,.release_gpu_after_fence=1};}
void ip_native_failure(IpState*s,int au_consumed,int gpu_inflight){s->decoder=IP_WAIT_IDR;s->reason=IP_NATIVE_ERROR;s->clock_epoch++;s->retain_packet=au_consumed==0;s->release_gpu_after_fence=!gpu_inflight;}
void ip_discontinuity(IpState*s){s->decoder=IP_WAIT_IDR;s->reason=IP_DISCONTINUITY;s->clock_epoch++;s->retain_packet=0;}
void ip_keyframe(IpState*s){if(s->decoder==IP_WAIT_IDR){s->decoder=IP_SOFTWARE;s->retain_packet=1;}}
int64_t ip_pts33(uint64_t raw,int64_t*previous){
 raw&=(UINT64_C(1)<<33)-1;if(*previous==INT64_MIN || *previous>INT64_MAX-(INT64_C(1)<<34) || *previous<INT64_MIN+(INT64_C(1)<<34)){*previous=(int64_t)raw;return *previous;}
 int64_t base=*previous&~((INT64_C(1)<<33)-1),value=base+(int64_t)raw;
 if(value-*previous>(INT64_C(1)<<32))value-=INT64_C(1)<<33;
 else if(*previous-value>(INT64_C(1)<<32))value+=INT64_C(1)<<33;
 *previous=value;return value;
}
