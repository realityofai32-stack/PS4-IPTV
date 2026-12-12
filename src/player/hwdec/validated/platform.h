/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
int hwi_boot(void);void hwi_log(const char*);void hwi_trace(const char*,int,int64_t);uint64_t hwi_clock(void);
void*hwi_allocate(size_t,size_t,unsigned);int hwi_release(void*,size_t);int hwi_critical(void);
void*hwi_symbol(const char*);int hwi_modules(void);
void hwi_marker_path(const char*);int hwi_marker(const char*);int hwi_clear_marker(void);
int hwi_extended_marker(int on); /* separate file: the extended mode's own crash guard */
void hwi_flush_log(void);   /* NG15: at shutdown (the history export it used to end is gone) */
#ifdef __cplusplus
}
#endif
