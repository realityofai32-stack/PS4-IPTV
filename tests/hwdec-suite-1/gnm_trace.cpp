/* SPDX-License-Identifier: GPL-3.0-only
 * Trace native allocations/teardown and submission without changing the
 * upstream graphics descriptors or shaders. Per-frame barriers are suppressed
 * by the suite's explicitly documented throughput batch mode. */
#include "gnm_trace.h"
#include <orbis/libkernel.h>
#define _Static_assert static_assert
#include <gnmdriver.h>
#undef _Static_assert
extern "C" {
#include "../hwdec-standalone/diag.h"
}
int gnm_trace_error;uint64_t gnm_allocated_bytes;
static int finish(const char*name,int rc){if(rc)gnm_trace_error=rc;if(!diag_after(name,rc)){gnm_trace_error=-9000;return -9000;}return rc;}
int32_t suite_gnm_allocate(off_t a,off_t b,size_t n,size_t align,int32_t type,off_t*p){const char*s="Moonlight GPU allocate";if(!diag_before(s))return -9000;int rc=sceKernelAllocateDirectMemory(a,b,n,align,type,p);if(!rc)gnm_allocated_bytes+=n;return finish(s,rc);}
int32_t suite_gnm_map(void**p,size_t n,int32_t prot,int32_t flags,off_t offset,size_t align){const char*s="Moonlight GPU map";if(!diag_before(s))return -9000;return finish(s,sceKernelMapDirectMemory(p,n,prot,flags,offset,align));}
int32_t suite_gnm_unmap(void*p,size_t n){const char*s="Moonlight GPU unmap";if(!diag_before(s))return -9000;return finish(s,sceKernelMunmap(p,n));}
int32_t suite_gnm_release(off_t p,size_t n){const char*s="Moonlight GPU release physical memory";if(!diag_before(s))return -9000;int rc=sceKernelReleaseDirectMemory(p,n);if(!rc && gnm_allocated_bytes>=n)gnm_allocated_bytes-=n;return finish(s,rc);}
int32_t suite_gnm_submit(uint32_t n,void*const*a,uint32_t*as,void*const*b,uint32_t*bs){const char*s="Moonlight GPU submit command buffers";if(!diag_before(s))return -9000;return finish(s,sceGnmSubmitCommandBuffers(n,a,as,b,bs));}
int suite_gnm_done(void){const char*s="Moonlight GnmSubmitDone";if(!diag_before(s))return -9000;return finish(s,sceGnmSubmitDone());}
void suite_gnm_flush(void){const char*s="Moonlight flush GPU-visible writes";if(!diag_before(s)){gnm_trace_error=-9000;return;}sceGnmFlushGarlic();(void)finish(s,0);}
