/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "../hwdec-suite-1/journal.h"
/* Shared between persistent tracing and the next-launch scheduler. */
enum { HWI_NATIVE_INIT_BOUNDARY=30 };
static inline int hwi_native_blocked(unsigned status){
 return status==JS_RUNNING || status==JS_INTERRUPTED || status==JS_FAIL;
}
