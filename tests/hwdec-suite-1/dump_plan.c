/* SPDX-License-Identifier: GPL-3.0-only
 * Host-only finite-plan integrity check; executes no native operation. */
#include <assert.h>
#include "suite_assets.h"
#include "journal.h"
#include "jobs.h"
int main(void){
 make_jobs();assert(job_count>0 && job_count<MAX_JOBS);
 unsigned matrix=0;
 for(unsigned a=0;a<ASSET_COUNT;a++){
  const SuiteAsset*s=&suite_assets[a];
  assert(s->count && s->count<=MAX_FRAMES && s->width && s->height && !(s->width&1) && !(s->height&1));
  if(strstr(s->id,"_low") || strstr(s->id,"_medium") || strstr(s->id,"_high"))matrix++;
  unsigned char seen[MAX_FRAMES]={0};unsigned end=0;
  for(unsigned p=0;p<s->count;p++){
   const CasePacket*c=&s->packets[p];
   assert(c->size && c->offset==end && c->offset+c->size<=s->bytes && c->size<=4u*1024*1024);
   assert(c->display<s->count && !seen[c->display]);seen[c->display]=1;end=c->offset+c->size;
  }
  assert(end==s->bytes);
 }
 assert(matrix==30);
 printf("{\"assets\":%zu,\"matrix_assets\":%u,\"scenarios\":%u,\"plan\":[\n",(size_t)ASSET_COUNT,matrix,job_count);
 for(unsigned i=0;i<job_count;i++){
  const SuiteJob*j=&suite_jobs[i];assert(j->frames<=MAX_FRAMES && j->asset<ASSET_COUNT && j->dependency<(int)i);
  for(unsigned k=0;k<i;k++)assert(strcmp(j->id,suite_jobs[k].id));
  printf("%s{\"index\":%u,\"test\":\"%s\",\"asset\":\"%s\",\"kind\":%u,\"frames\":%u,\"experimental\":%u,\"dependency\":%d}",i?",\n":"",i,j->id,suite_assets[j->asset].id,j->kind,j->frames,j->experimental,j->dependency);
 }
 puts("\n]}");return 0;
}
