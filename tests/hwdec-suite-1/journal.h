/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include <stddef.h>
enum {JS_PENDING,JS_RUNNING,JS_PASS,JS_FAIL,JS_SKIP,JS_INTERRUPTED};
enum {JR_NONE,JR_DISABLED,JR_DEPENDENCY,JR_ABORTED,JR_NATIVE,JR_BUDGET,JR_NO_PRO,JR_UNIMPLEMENTED,JR_SLOW,JR_HOST_ONLY,JR_FORMAT,JR_STORAGE,JR_RESTART,JR_QUARANTINE};
enum {M_SUBMITTED,M_FRAMES,M_HASHES,M_WALL,M_DECODE,M_DECODE_P95,M_DECODE_MAX,M_LATENCY_P95,M_LATENCY_MAX,M_COPY,M_HASH,M_RENDER,M_RENDER_P95,M_LATE,M_DIRECT,M_SESSIONS,M_CPU,M_RSS,M_FLUSH,M_RESETS,M_PRESENT_LATENCY_P95,M_PRESENT_LATENCY_MAX,M_CONFIRMED_FLIPS,M_LAYOUT_MASK,M_METRICS};
typedef struct {unsigned status,reason;int rc;uint64_t m[M_METRICS];} SuiteResult;
typedef struct {unsigned sequence,corrupt_lines;int fd;SuiteResult *results;unsigned count;int advanced,exit_requested;} SuiteJournal;
int journal_open(SuiteJournal *,const char *,SuiteResult *,unsigned);
int journal_append(SuiteJournal *,unsigned,char,unsigned,unsigned,int,const uint64_t *);
void journal_close(SuiteJournal *);
const char *journal_status(unsigned);
const char *journal_reason(unsigned);
