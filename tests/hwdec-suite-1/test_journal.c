#include "journal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(void){
 char path[]="/tmp/v7-journal-XXXXXX";int fd=mkstemp(path);assert(fd>=0);close(fd);
 SuiteJournal j;SuiteResult r[4];uint64_t m[M_METRICS]={0};assert(!journal_open(&j,path,r,4));
 assert(!journal_append(&j,1,'B',JS_RUNNING,0,0,NULL));m[M_FRAMES]=24;assert(!journal_append(&j,1,'C',JS_RUNNING,0,0,m));journal_close(&j);
 assert(!journal_open(&j,path,r,4));assert(r[1].status==JS_RUNNING && r[1].m[M_FRAMES]==24);assert(!journal_append(&j,1,'R',JS_INTERRUPTED,JR_ABORTED,-17,r[1].m));
 assert(!journal_append(&j,2,'B',JS_RUNNING,0,0,NULL));m[M_FRAMES]=48;assert(!journal_append(&j,2,'R',JS_PASS,0,0,m));assert(journal_append(&j,99,'R',JS_PASS,0,0,m));assert(journal_append(&j,0,'?',JS_PASS,0,0,m));journal_close(&j);
 FILE*f=fopen(path,"ab");assert(f);fputs("torn record",f);fclose(f);assert(!journal_open(&j,path,r,4));assert(j.corrupt_lines==1 && r[1].status==JS_INTERRUPTED && r[1].m[M_FRAMES]==24 && r[2].status==JS_PASS);assert(!journal_append(&j,3,'R',JS_SKIP,JR_UNIMPLEMENTED,0,NULL));journal_close(&j);
 assert(!journal_open(&j,path,r,4));assert(r[2].status==JS_PASS && r[3].status==JS_SKIP && r[0].status==JS_PENDING);journal_close(&j);
 f=fopen(path,"rb");assert(f);char bytes[8192];size_t n=fread(bytes,1,sizeof(bytes)-1,f);bytes[n]=0;fclose(f);assert(strstr(bytes,"torn record\n"));unlink(path);return 0;
}
