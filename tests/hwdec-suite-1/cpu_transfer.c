/* SPDX-License-Identifier: GPL-3.0-only
 * Serial SSE2/SSE4.1 helpers adapted from asp11edgr/XCloud4 v1.3.0-beta,
 * src/video/live_h264.c. See NOTICE.txt. Coefficients changed to BT.709,
 * luma below16 preserved, no helper threads or native GPU operations added. */
#include "cpu_transfer.h"
#include <emmintrin.h>
#include <smmintrin.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
static unsigned clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : (unsigned)v; }

/* Original SSE2 conversion using Intel's documented PMADDWD, PSRAD and
 * saturation contracts. Uses the suite BT.709 coefficients and signed luma:
 * products/sums use signed 32 bits; after >>8 every result lies within
 * [-258,534], so the signed 16-bit pack cannot alter it. The unsigned byte
 * pack then implements clamp(0,255). */
__attribute__((target("sse2"), noinline))
static void convert_nv12_sse2(uint32_t *pixels, const uint8_t *nv12,
    const CpuNv12Layout *layout)
{
    unsigned width = layout->visible_width, height = layout->visible_height, pitch = layout->pitch;
    const __m128i zero = _mm_setzero_si128();
    const __m128i ybias = _mm_set1_epi16(16);
    const __m128i uvbias = _mm_set1_epi16(128);
    const __m128i rounding = _mm_set1_epi32(128);
    const __m128i rcoeff = _mm_setr_epi16(298,459,298,459,298,459,298,459);
    const __m128i bcoeff = _mm_setr_epi16(298,541,298,541,298,541,298,541);
    const __m128i gcoeff = _mm_setr_epi16(-55,-136,-55,-136,-55,-136,-55,-136);
    const __m128i ycoeff = _mm_set1_epi32(298);
    const __m128i alpha = _mm_set1_epi8((char)-1);
    const uint8_t *uvplane = nv12 + layout->visible_uv_offset;
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t *yrow = nv12 + layout->visible_y_offset + (size_t)y * pitch;
        const uint8_t *uvrow = uvplane + (size_t)(y / 2) * pitch;
        uint32_t *out = pixels + (size_t)y * width;
        unsigned x = 0;
        /* MOVQ loads exactly eight bytes within the visible row; the layout
         * rejects odd pitch. Stores write eight pixels without row padding. */
        for (; width - x >= 8; x += 8) {
            __m128i luma = _mm_sub_epi16(
                _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(yrow + x)), zero), ybias);
            __m128i uv = _mm_sub_epi16(
                _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(uvrow + x)), zero), uvbias);
            /* [U0,V0,U1,V1,U2,V2,U3,V3] becomes each chroma value twice,
             * matching NV12's two adjacent pixels per U/V pair. */
            __m128i u = _mm_shufflehi_epi16(
                _mm_shufflelo_epi16(uv, _MM_SHUFFLE(2,2,0,0)), _MM_SHUFFLE(2,2,0,0));
            __m128i w = _mm_shufflehi_epi16(
                _mm_shufflelo_epi16(uv, _MM_SHUFFLE(3,3,1,1)), _MM_SHUFFLE(3,3,1,1));
            __m128i rlo = _mm_srai_epi32(_mm_add_epi32(rounding,
                _mm_madd_epi16(_mm_unpacklo_epi16(luma, w), rcoeff)), 8);
            __m128i rhi = _mm_srai_epi32(_mm_add_epi32(rounding,
                _mm_madd_epi16(_mm_unpackhi_epi16(luma, w), rcoeff)), 8);
            __m128i blo = _mm_srai_epi32(_mm_add_epi32(rounding,
                _mm_madd_epi16(_mm_unpacklo_epi16(luma, u), bcoeff)), 8);
            __m128i bhi = _mm_srai_epi32(_mm_add_epi32(rounding,
                _mm_madd_epi16(_mm_unpackhi_epi16(luma, u), bcoeff)), 8);
            __m128i glo = _mm_srai_epi32(_mm_add_epi32(rounding, _mm_add_epi32(
                _mm_madd_epi16(_mm_unpacklo_epi16(luma, zero), ycoeff),
                _mm_madd_epi16(_mm_unpacklo_epi16(u, w), gcoeff))), 8);
            __m128i ghi = _mm_srai_epi32(_mm_add_epi32(rounding, _mm_add_epi32(
                _mm_madd_epi16(_mm_unpackhi_epi16(luma, zero), ycoeff),
                _mm_madd_epi16(_mm_unpackhi_epi16(u, w), gcoeff))), 8);
            __m128i r = _mm_packus_epi16(_mm_packs_epi32(rlo, rhi), zero);
            __m128i g = _mm_packus_epi16(_mm_packs_epi32(glo, ghi), zero);
            __m128i b = _mm_packus_epi16(_mm_packs_epi32(blo, bhi), zero);
            __m128i rg = _mm_unpacklo_epi8(r, g);
            __m128i ba = _mm_unpacklo_epi8(b, alpha);
            _mm_storeu_si128((__m128i *)(out + x), _mm_unpacklo_epi16(rg, ba));
            _mm_storeu_si128((__m128i *)(out + x + 4), _mm_unpackhi_epi16(rg, ba));
        }
        /* Bounded scalar fallback for a short row or its final 0..7 pixels. */
        for (; x < width; ++x) {
            int luma = yrow[x] - 16;
            size_t uv = x & ~1u;
            int u = uvrow[uv] - 128, w = uvrow[uv + 1] - 128;
            unsigned r = clamp((298 * luma + 459 * w + 128) >> 8);
            unsigned g = clamp((298 * luma - 55 * u - 136 * w + 128) >> 8);
            unsigned b = clamp((298 * luma + 541 * u + 128) >> 8);
            out[x] = 0xff000000u | (b << 16) | (g << 8) | r;
        }
    }
}

/* Original fixed-block copy based on the instruction contracts in Intel's
 * SSE4 programming reference, section 2.2.3. Owned GPU output bases are
 * 16-byte aligned; heap stores may be
 * unaligned. Every vector load stays inside the validated NV12 region. */
__attribute__((noinline))
static void copy_nv12_sse2(uint8_t *destination, const uint8_t *source, size_t length)
{
    size_t at = 0;
    for (; length - at >= 64; at += 64) {
        __m128i a = _mm_load_si128((const __m128i *)(source + at));
        __m128i b = _mm_load_si128((const __m128i *)(source + at + 16));
        __m128i c = _mm_load_si128((const __m128i *)(source + at + 32));
        __m128i d = _mm_load_si128((const __m128i *)(source + at + 48));
        _mm_storeu_si128((__m128i *)(destination + at), a);
        _mm_storeu_si128((__m128i *)(destination + at + 16), b);
        _mm_storeu_si128((__m128i *)(destination + at + 32), c);
        _mm_storeu_si128((__m128i *)(destination + at + 48), d);
    }
    for (; length - at >= 16; at += 16)
        _mm_storeu_si128((__m128i *)(destination + at), _mm_load_si128((const __m128i *)(source + at)));
    for (; at < length; ++at) destination[at] = source[at];
}
__attribute__((target("sse4.1"), noinline))
static void copy_nv12_sse41(uint8_t *destination, const uint8_t *source, size_t length)
{
    size_t at = 0;
    for (; length - at >= 64; at += 64) {
        __m128i a = _mm_stream_load_si128((__m128i *)(uintptr_t)(source + at));
        __m128i b = _mm_stream_load_si128((__m128i *)(uintptr_t)(source + at + 16));
        __m128i c = _mm_stream_load_si128((__m128i *)(uintptr_t)(source + at + 32));
        __m128i d = _mm_stream_load_si128((__m128i *)(uintptr_t)(source + at + 48));
        _mm_storeu_si128((__m128i *)(destination + at), a);
        _mm_storeu_si128((__m128i *)(destination + at + 16), b);
        _mm_storeu_si128((__m128i *)(destination + at + 32), c);
        _mm_storeu_si128((__m128i *)(destination + at + 48), d);
    }
    for (; length - at >= 16; at += 16)
        _mm_storeu_si128((__m128i *)(destination + at),
            _mm_stream_load_si128((__m128i *)(uintptr_t)(source + at)));
    for (; at < length; ++at) destination[at] = source[at];
}

static void copy_span(uint8_t *destination, const uint8_t *source, size_t length, bool streaming)
{
    /* Each reader orders its own WC loads and cached stores. These fences
     * preserve the existing CPU ordering; they are not a new GPU contract. */
    _mm_mfence();
    if (streaming) copy_nv12_sse41(destination, source, length);
    else copy_nv12_sse2(destination, source, length);
    _mm_mfence();
}


int cpu_stage_nv12(uint8_t*d,const uint8_t*s,size_t n,int streaming){
 if(!d || !s || !n || n>64u*1024*1024 || ((uintptr_t)s&15) || ((uintptr_t)d&63))return -1;
#ifdef HWDIAG_HOST_TEST
 if(streaming && !__builtin_cpu_supports("sse4.1"))streaming=0;
#endif
 copy_span(d,s,n,streaming!=0);return 0;
}
int cpu_nv12_rgba(uint8_t*d,size_t out_bytes,const uint8_t*s,size_t bytes,const CpuNv12Layout*l){
 if(!d || !s || !l || !l->visible_width || !l->visible_height || (l->visible_width&1) || (l->visible_height&1) || l->pitch<l->visible_width || l->pitch>8192 || l->visible_width>3840 || l->visible_height>2160)return -1;
 size_t need=(size_t)l->visible_width*l->visible_height*4;
 if(need>out_bytes || l->visible_y_offset>bytes || l->visible_uv_offset>bytes ||
   (size_t)(l->visible_height-1)*l->pitch+l->visible_width>bytes-l->visible_y_offset ||
   (size_t)(l->visible_height/2-1)*l->pitch+l->visible_width>bytes-l->visible_uv_offset)return -1;
 convert_nv12_sse2((uint32_t*)d,s,l);return 0;
}
