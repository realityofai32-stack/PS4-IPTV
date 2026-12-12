/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <cstddef>
#include <cstdint>
#include <sys/types.h>
extern int gnm_trace_error;
extern uint64_t gnm_allocated_bytes;
int32_t suite_gnm_allocate(off_t,off_t,size_t,size_t,int32_t,off_t*);
int32_t suite_gnm_map(void**,size_t,int32_t,int32_t,off_t,size_t);
int32_t suite_gnm_unmap(void*,size_t);
int32_t suite_gnm_release(off_t,size_t);
int32_t suite_gnm_submit(uint32_t,void*const*,uint32_t*,void*const*,uint32_t*);
int suite_gnm_done(void);
void suite_gnm_flush(void);
