/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
int hwi_boot(void);void hwi_log(const char*);void hwi_trace(const char*,int,int64_t);uint64_t hwi_clock(void);
void*hwi_allocate(size_t,size_t,unsigned);int hwi_release(void*,size_t);int hwi_critical(void);
void*hwi_symbol(const char*);int hwi_modules(void);int hwi_save(const char*,const char*);int hwi_done(const char*);
int hwi_native_ready(void);
int hwi_case(unsigned,int);unsigned hwi_completed(unsigned);void hwi_import_audit(void);
void hwi_heartbeat(void);void hwi_watch_start(void);void hwi_watch_stop(void);
int hwi_blob(const char*,const void*,size_t);int hwi_reference(void*,size_t);
void*hwi_capture(void);void hwi_piglet_prepare(void);void hwi_piglet_swap(void);void hwi_piglet_progress(const char*,const char*);
#ifdef __cplusplus
}
#endif
