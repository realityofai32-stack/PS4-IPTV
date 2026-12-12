/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_modules.h"
#include "native_gate.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static int at,fail=-1,mismatch,allow_queue,events[8];
static int call(int stage,int success){assert(at<8);events[at++]=stage;return fail==stage?-100-stage:success;}
static int gnm(void){return call(0,0x41);}
static int inventory(void){return call(1,mismatch?0x42:0x41);}
static int core(void){return call(2,0);}
static int wrap(void){return call(3,0);}
static int vd(void){return call(4,0);}
static int lookup(void){return call(5,0x46);}
int main(void){
 HwiDependencyOps ops={gnm,inventory,core,wrap,vd,lookup};unsigned cases=0;
 for(fail=-1;fail<6;fail++){
  at=allow_queue=0;int result=hwi_native_dependencies(&ops);if(result>=0)allow_queue++;
  assert(at==(fail<0?6:fail+1));for(int n=0;n<at;n++)assert(events[n]==n);
  if(fail<0)assert(result==0x46 && allow_queue==1);else assert(result<0 && !allow_queue);cases++;
 }
 fail=-1;mismatch=1;at=0;assert(hwi_native_dependencies(&ops)<0 && at==2);cases++;
 ops.gnm_load=0;at=0;assert(hwi_native_dependencies(&ops)<0 && !at);cases++;
 for(unsigned status=0;status<=JS_INTERRUPTED;status++){assert(hwi_native_blocked(status)==(status==JS_RUNNING || status==JS_FAIL || status==JS_INTERRUPTED));}
 cases++;
 char path[]="/tmp/hwi12-journal-XXXXXX";int fd=mkstemp(path);assert(fd>=0);close(fd);SuiteJournal journal;SuiteResult state[32];
 assert(!journal_open(&journal,path,state,32));assert(!journal_append(&journal,1,'R',JS_PASS,0,0,0));assert(!journal_append(&journal,HWI_NATIVE_INIT_BOUNDARY,'B',JS_RUNNING,0,0,0));journal_close(&journal);
 assert(!journal_open(&journal,path,state,32));assert(state[1].status==JS_PASS && hwi_native_blocked(state[HWI_NATIVE_INIT_BOUNDARY].status));assert(!journal_append(&journal,HWI_NATIVE_INIT_BOUNDARY,'R',JS_INTERRUPTED,JR_ABORTED,0,0));journal_close(&journal);assert(!journal_open(&journal,path,state,32));assert(hwi_native_blocked(state[HWI_NATIVE_INIT_BOUNDARY].status) && state[1].status==JS_PASS);journal_close(&journal);unlink(path);cases++;
 puts("PASS 11 dependency/order/failure/quarantine cases; no native queue permitted after missing prerequisite");assert(cases==11);
}
