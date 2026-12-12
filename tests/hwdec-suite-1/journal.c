/* SPDX-License-Identifier: GPL-3.0-only
 * Append-only, checksummed records. Torn bytes are retained; no truncation.
 * A checksum is corruption detection, not authentication. */
#include "journal.h"
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
static uint32_t checksum(const char *s,size_t n){uint32_t h=2166136261u;for(size_t i=0;i<n;i++){h^=(unsigned char)s[i];h*=16777619u;}return h;}
static int all_write(int fd,const char *b,size_t n){while(n){ssize_t r=write(fd,b,n);if(r<0 && errno==EINTR)continue;if(r<=0 || (size_t)r>n)return -1;b+=r;n-=(size_t)r;}return 0;}
static int apply(SuiteJournal *j,char *line){
 char *bar=strrchr(line,'|');if(!bar || strlen(bar+1)!=8)return -1;
 char *end;errno=0;unsigned long expected=strtoul(bar+1,&end,16);if(errno || *end || expected!=checksum(line,(size_t)(bar-line)))return -1;*bar=0;
 unsigned long long values[6+M_METRICS];char *save=NULL,*word=strtok_r(line," ",&save);unsigned n=0;
 while(word){if(n>=6+M_METRICS || *word=='-')return -1;errno=0;values[n]=strtoull(word,&end,10);if(errno || *end)return -1;n++;word=strtok_r(NULL," ",&save);}
 if(n!=6+M_METRICS || values[0]>UINT_MAX || values[1]>=j->count || values[2]>255 || values[3]>JS_INTERRUPTED || values[4]>JR_QUARANTINE || values[5]>UINT_MAX || values[0]<=j->sequence)return -1;
 unsigned idx=(unsigned)values[1];char kind=(char)values[2];
 if(kind!='B' && kind!='R' && kind!='A' && kind!='X' && kind!='C')return -1;
 j->sequence=(unsigned)values[0];
 if(kind=='A'){j->advanced=values[3]!=0;return 0;}
 if(kind=='X'){j->exit_requested=1;return 0;}
 SuiteResult *r=&j->results[idx];r->status=(unsigned)values[3];r->reason=(unsigned)values[4];r->rc=(int32_t)(uint32_t)values[5];
 for(unsigned i=0;i<M_METRICS;i++)r->m[i]=values[6+i];
 return 0;
}
int journal_open(SuiteJournal *j,const char *path,SuiteResult *results,unsigned count){
 memset(j,0,sizeof(*j));j->fd=-1;j->results=results;j->count=count;memset(results,0,sizeof(*results)*count);
 int in=open(path,O_RDONLY);char line[2048];size_t used=0;int dropping=0;
 if(in>=0){char buffer[4096];ssize_t n;
  while((n=read(in,buffer,sizeof(buffer)))>0)for(ssize_t i=0;i<n;i++){
   if(buffer[i]=='\n'){
    if(dropping)j->corrupt_lines++;
    else if(used){line[used]=0;if(apply(j,line))j->corrupt_lines++;}
    used=0;dropping=0;
   }else if(used<sizeof(line)-1)line[used++]=buffer[i];else dropping=1;
  }
  int err=n<0;close(in);if(err)return -1;
  if(used || dropping)j->corrupt_lines++;
 }else if(errno!=ENOENT)return -1;
 j->fd=open(path,O_WRONLY|O_APPEND|O_CREAT,0666);if(j->fd<0)return -1;
 /* Separate any torn final record without destroying its bytes. */
 if(all_write(j->fd,"\n",1) || fsync(j->fd)){close(j->fd);j->fd=-1;return -1;}
 return 0;
}
int journal_append(SuiteJournal *j,unsigned idx,char kind,unsigned status,unsigned reason,int rc,const uint64_t *m){
 if((kind!='B' && kind!='R' && kind!='C' && kind!='A' && kind!='X') || j->fd<0 || idx>=j->count || status>JS_INTERRUPTED || reason>JR_QUARANTINE || j->sequence==UINT_MAX)return -1;
 char line[2048];int n=snprintf(line,sizeof(line),"%u %u %u %u %u %u",j->sequence+1,idx,(unsigned char)kind,status,reason,(uint32_t)rc);
 for(unsigned i=0;i<M_METRICS && n>0 && n<(int)sizeof(line);i++){
  int r=snprintf(line+n,sizeof(line)-(size_t)n," %llu",(unsigned long long)(m?m[i]:0));if(r<0 || r>=(int)sizeof(line)-n)return -1;n+=r;
 }
 if(n<=0 || n>(int)sizeof(line)-11)return -1;
 uint32_t sum=checksum(line,(size_t)n);int tail=snprintf(line+n,sizeof(line)-(size_t)n,"|%08x\n",sum);if(tail!=10)return -1;
 if(all_write(j->fd,line,(size_t)n+10) || fsync(j->fd))return -1;
 line[n+9]=0;return apply(j,line);
}
void journal_close(SuiteJournal *j){if(j->fd>=0)close(j->fd);j->fd=-1;}
const char *journal_status(unsigned i){static const char *s[]={"PENDING","RUNNING","PASS","FAIL","SKIP","INTERRUPTED"};return i<6?s[i]:"INVALID";}
const char *journal_reason(unsigned i){static const char*s[]={"none","experimental_disabled","prerequisite_not_passed","interrupted_on_previous_run","native_or_validation_error","resource_budget","PS4_Pro_not_confirmed","unverified_API_or_output_path","below_target_rate","host_validation_only","unsupported_output_layout","persistent_storage_failure","restart_required_ownership_uncertain","family_quarantined_after_unsafe_interruption"};return i<sizeof(s)/sizeof(s[0])?s[i]:"invalid";}
