// SPDX-License-Identifier: GPL-3.0-or-later
// NG20-FIX1: the colour mapping of mpv 0.34.1's OpenGL renderer on the PS4's GPU (AMD GCN, gfx701).
//
// The console's mpv has no shader compiler: for HLG, HDR10 with metadata and BT.2020 / P3 SDR it generates a fragment
// shader that is not among its five precompiled ones and draws its error blue (player/colour_plan.h). This program
// computes what that shader would have computed (the GLSL dumped by tests/v7-ng20/shader_oracle), on 4:2:0 pictures,
// and writes 8-bit BT.709 SDR, which mpv's default shader shows as it is:
//     Y'CbCr -> R'G'B'      the source's matrix and range (each pixel its chroma sample)
//     linearize             the table built by colour_tables.h (BT.1886, sRGB, gamma, linear, PQ x 10000/203, HLG)
//     HLG                   the OOTF of a 1000 nit display: x 1.000749 * Ys^0.2
//     HDR (PQ, HLG)         BT.2390 per channel against the signal's peak, mixed with the largest channel's ratio by
//                           mpv's desaturation (0.75, exponent 1.5, base 0.18): pass_tone_map() with sig_avg 0.25
//     cms_matrix            to BT.709 primaries; a negative channel mixed towards the BT.709 luma, a channel above 1
//                           divides all three (mpv's gamut handling)
//     delinearize           the source's SDR curve, gamma 2.2 after HDR / linear light (mpv's target when none is set)
//     -> Y'CbCr BT.709 limited, 8 bits: the luma per pixel, the chroma from the mean R'G'B' of its four pixels,
//        rounded, or with a fixed 8x8 ordered dither from deeper sources
// The processor runs this same file compiled as C++ (colour_cpu.h) to check the GPU's rows, and on the PC; there RCP is
// a division, so a result may differ by a level where the GPU's reciprocal rounds the other way.
//
// OpenCL C 1.2 without its standard headers, compiled and checked by tests/gpu-lab/build_kernels.py: buffer loads and
// stores of bytes and words only. One item converts four chroma samples, 8 x 2 pixels; groups of 64 items along a
// row of blocks. Needs: width a multiple of 8, even height, rows and planes at multiples of 4 bytes.

#include "colour_layout.h"

#ifndef V7_HOST_CL
typedef unsigned char uchar;
typedef unsigned int uint;

#define KERNEL __kernel __attribute__((reqd_work_group_size(64, 1, 1)))
#define INLINE static inline __attribute__((always_inline))
#define GROUP_X() __builtin_amdgcn_workgroup_id_x()
#define GROUP_Y() __builtin_amdgcn_workgroup_id_y()
#define ITEM() __builtin_amdgcn_workitem_id_x()
#define BITS(f) __builtin_astype((f), uint)
#define RCP(x) __builtin_amdgcn_rcpf(x)   // v_rcp_f32 (1 ulp): a division would switch the float mode (s_setreg)
#define UNROLL _Pragma("unroll")         // NG28: fitBlock's arrays stay in registers only when its loops are unrolled
#pragma OPENCL FP_CONTRACT OFF
#endif
#ifndef UNROLL
#define UNROLL
#endif

INLINE float cmin3(float a, float b, float c) {
    const float m = a < b ? a : b;
    return m < c ? m : c;
}

INLINE float cmax3(float a, float b, float c) {
    const float m = a > b ? a : b;
    return m > c ? m : c;
}

INLINE float clamp01(float v) {
    v = v < 0.0f ? 0.0f : v;
    return v > 1.0f ? 1.0f : v;
}

// the entry of a log-indexed table for x >= 0 (256 an octave from 2^CL_LOG_MIN, the first below it, the last above)
INLINE int logIndex(float x, int octaves) {
    const int i = (int) (BITS(x) >> (23 - CL_LOG_MANT)) - ((127 + CL_LOG_MIN) << CL_LOG_MANT);
    const int lo = i < 0 ? 0 : i;
    return lo > (octaves << CL_LOG_MANT) ? (octaves << CL_LOG_MANT) : lo;
}

INLINE int linIndex(float v) { return (int) (clamp01(v) * (float) CL_LIN_N + 0.5f); }

// one pixel: normalised Y'CbCr of the source in, BT.709 R'G'B' (0..1) out
INLINE void colourPixel(__global const float *restrict t, uint flags, float Y, float Cb, float Cr, float *R, float *G,
                        float *B) {
    float r = t[CL_LIN_AT + linIndex(Y + t[CL_RCR] * Cr)];
    float g = t[CL_LIN_AT + linIndex(Y + t[CL_GCB] * Cb + t[CL_GCR] * Cr)];
    float b = t[CL_LIN_AT + linIndex(Y + t[CL_BCB] * Cb)];
    if (flags & CL_HLG) {
        const float ys = t[CL_SRC_LUMA] * r + t[CL_SRC_LUMA + 1] * g + t[CL_SRC_LUMA + 2] * b;
        const float f = t[CL_OOTF_AT + logIndex(ys, CL_OOTF_OCT)];
        r *= f;
        g *= f;
        b *= f;
    }
    if (flags & CL_HDR) {
        const float peak = t[CL_PEAK];
        const float m = cmax3(r, g, b);
        const float orig = m < peak ? m : peak;   // sig_orig: the largest channel, at most the peak
        const int im = CL_TONE_AT + 2 * logIndex(m, CL_TONE_OCT);
        const float tm = t[im], k = t[im + 1];
        const float tr = t[CL_TONE_AT + 2 * logIndex(r, CL_TONE_OCT)];
        const float tg = t[CL_TONE_AT + 2 * logIndex(g, CL_TONE_OCT)];
        const float tb = t[CL_TONE_AT + 2 * logIndex(b, CL_TONE_OCT)];
        // mpv: sig_lin = color * (sig[idx] / sig_orig); color = mix(sig_lin, sig, coeff)
        const float ratio = orig > 0.0f ? tm * RCP(orig) : 0.0f;
        const float lr = r * ratio, lg = g * ratio, lb = b * ratio;
        r = lr + (tr - lr) * k;
        g = lg + (tg - lg) * k;
        b = lb + (tb - lb) * k;
    }
    float lr = t[CL_CMS] * r + t[CL_CMS + 1] * g + t[CL_CMS + 2] * b;
    float lg = t[CL_CMS + 3] * r + t[CL_CMS + 4] * g + t[CL_CMS + 5] * b;
    float lb = t[CL_CMS + 6] * r + t[CL_CMS + 7] * g + t[CL_CMS + 8] * b;
    const float cmin = cmin3(lr, lg, lb);
    if (cmin < 0.0f) {
        const float luma = t[CL_DST_LUMA] * lr + t[CL_DST_LUMA + 1] * lg + t[CL_DST_LUMA + 2] * lb;
        const float den = cmin - luma;
        const float kk = den < 0.0f ? cmin * RCP(den) : 1.0f;
        lr = lr + (luma - lr) * kk;
        lg = lg + (luma - lg) * kk;
        lb = lb + (luma - lb) * kk;
    }
    const float cmax = cmax3(lr, lg, lb);
    if (cmax > 1.0f) {
        const float inv = RCP(cmax);
        lr = lr * inv;
        lg = lg * inv;
        lb = lb * inv;
    }
    *R = t[CL_DELIN_AT + logIndex(lr > 0.0f ? lr : 0.0f, CL_DELIN_OCT)];
    *G = t[CL_DELIN_AT + logIndex(lg > 0.0f ? lg : 0.0f, CL_DELIN_OCT)];
    *B = t[CL_DELIN_AT + logIndex(lb > 0.0f ? lb : 0.0f, CL_DELIN_OCT)];
}

// the 8x8 ordered (Bayer) dither threshold of a position, 0..63 (as restore.cl)
INLINE uint bayer(uint x, uint y) {
    const uint a = x ^ y, b = y;
    return ((a & 1u) << 5) | ((b & 1u) << 4) | ((a & 2u) << 2) | ((b & 2u) << 1) | ((a & 4u) >> 1) | ((b & 4u) >> 2);
}

INLINE uint quantise(float v, uint x, uint y, uint flags) {
    const float d = (flags & CL_DITHER) ? (float) bayer(x, y) * (1.0f / 64.0f) : 0.5f;
    float q = v + d;
    q = q < 0.0f ? 0.0f : q;
    q = q > 255.0f ? 255.0f : q;
    return (uint) q;
}

// sample i (0..7) of a row of 8: 8-bit from two words, 16-bit from four
INLINE uint sampleOf(const uint *w, int i, uint flags) {
    return (flags & CL_DEEP) ? (w[i >> 1] >> (16 * (i & 1))) & 0xffffu : (w[i >> 2] >> (8 * (i & 3))) & 0xffu;
}

// One item: the 4 chroma samples from cx0 (a multiple of 4) of chroma row cy, their 8 x 2 pixels.
INLINE void colourBlock(__global const uchar *restrict src, __global uchar *restrict dst,
                        __global const float *restrict t, uint pitchY, uint pitchC, uint offU, uint offV, uint dpitchY,
                        uint dpitchC, uint doffU, uint doffV, uint cx0, uint cy, uint flags) {
    // (fixed counts only: every array index is a constant after unrolling, so nothing goes to scratch memory)
    const uint bytes = (flags & CL_DEEP) ? 2u : 1u;
    uint yw[2][4] = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u}}, uw[2] = {0u, 0u}, vw[2] = {0u, 0u};
    for (uint r = 0; r < 2; r++) {
        __global const uint *row = (__global const uint *) (src + (2 * cy + r) * pitchY + 2 * cx0 * bytes);
        yw[r][0] = row[0];
        yw[r][1] = row[1];
        if (flags & CL_DEEP) {
            yw[r][2] = row[2];
            yw[r][3] = row[3];
        }
    }
    __global const uint *urow = (__global const uint *) (src + offU + cy * pitchC + cx0 * bytes);
    __global const uint *vrow = (__global const uint *) (src + offV + cy * pitchC + cx0 * bytes);
    uw[0] = urow[0];
    vw[0] = vrow[0];
    if (flags & CL_DEEP) {
        uw[1] = urow[1];
        vw[1] = vrow[1];
    }
    const float ys = t[CL_YSCALE], yo = t[CL_YOFF], cs = t[CL_CSCALE], co = t[CL_COFF];
    const float oys = t[CL_OUT_YSCALE], oyo = t[CL_OUT_YOFF], ocs = t[CL_OUT_CSCALE], oco = t[CL_OUT_COFF];
    uint outY[2][2] = {{0u, 0u}, {0u, 0u}}, outU = 0u, outV = 0u;
    for (uint c = 0; c < 4; c++) {
        const float Cb = (float) sampleOf(uw, (int) c, flags) * cs + co;
        const float Cr = (float) sampleOf(vw, (int) c, flags) * cs + co;
        float sr = 0.0f, sg = 0.0f, sb = 0.0f;
        for (uint r = 0; r < 2; r++) {
            for (uint h = 0; h < 2; h++) {
                const uint i = 2 * c + h;
                const float Y = (float) sampleOf(yw[r], (int) i, flags) * ys + yo;
                float R, G, B;
                colourPixel(t, flags, Y, Cb, Cr, &R, &G, &B);
                sr += R;
                sg += G;
                sb += B;
                const float yv = t[CL_OY] * R + t[CL_OY + 1] * G + t[CL_OY + 2] * B;
                outY[r][i >> 2] |= quantise(yv * oys + oyo, 2 * cx0 + i, 2 * cy + r, flags) << (8 * (i & 3));
            }
        }
        sr *= 0.25f;
        sg *= 0.25f;
        sb *= 0.25f;
        const float u = t[CL_OCB] * sr + t[CL_OCB + 1] * sg + t[CL_OCB + 2] * sb;
        const float v = t[CL_OCR] * sr + t[CL_OCR + 1] * sg + t[CL_OCR + 2] * sb;
        outU |= quantise(u * ocs + oco, cx0 + c, cy, flags) << (8 * c);
        outV |= quantise(v * ocs + oco, cx0 + c, cy, flags) << (8 * c);
    }
    for (uint r = 0; r < 2; r++) {
        __global uint *row = (__global uint *) (dst + (2 * cy + r) * dpitchY + 2 * cx0);
        row[0] = outY[r][0];
        row[1] = outY[r][1];
    }
    *(__global uint *) (dst + doffU + cy * dpitchC + cx0) = outU;
    *(__global uint *) (dst + doffV + cy * dpitchC + cx0) = outV;
}

// NG28: sample i (0..15) of a row of 16: 8-bit from four words, 16-bit from eight
INLINE uint sample16Of(const uint *w, int i, uint flags) {
    return (flags & CL_DEEP) ? (w[i >> 1] >> (16 * (i & 1))) & 0xffffu : (w[i >> 2] >> (8 * (i & 3))) & 0xffu;
}

// NG28 ("fit"): the picture halved in both directions on the way, for pictures larger than 1920x1088 (4K): one output
// pixel is the mean of its 2 x 2 source pixels' Y' and the source's own chroma sample there (a 4:2:0 source has one
// chroma sample per 2 x 2 pixels: exactly one output pixel's), then as colourBlock: mapped per pixel, the output's
// chroma from the mean R'G'B' of its four pixels. CL_PLAIN (a picture the renderer draws as it is): Y' and the chroma
// only averaged and brought to 8 bits (the tables' scales; limited range out).
// One item: the 4 output chroma samples from cx0 (a multiple of 4) of output chroma row cy, their 8 x 2 output pixels
// (source: luma rows 4 cy ... + 3, 16 samples each; chroma rows 2 cy, 2 cy + 1, 8 samples each).
INLINE void fitBlock(__global const uchar *restrict src, __global uchar *restrict dst, __global const float *restrict t,
                     uint pitchY, uint pitchC, uint offU, uint offV, uint dpitchY, uint dpitchC, uint doffU, uint doffV,
                     uint cx0, uint cy, uint flags) {
    const uint bytes = (flags & CL_DEEP) ? 2u : 1u;
    // (fixed counts only, as colourBlock)
    uint yw[4][8] = {{0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u},
                     {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}};
    uint uw[2][4] = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u}}, vw[2][4] = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u}};
    UNROLL
    for (uint r = 0; r < 4; r++) {
        __global const uint *row = (__global const uint *) (src + (4 * cy + r) * pitchY + 4 * cx0 * bytes);
        UNROLL
        for (uint k = 0; k < 4; k++) {
            yw[r][k] = row[k];
        }
        if (flags & CL_DEEP) {
            UNROLL
            for (uint k = 4; k < 8; k++) {
                yw[r][k] = row[k];
            }
        }
    }
    UNROLL
    for (uint r = 0; r < 2; r++) {
        __global const uint *urow = (__global const uint *) (src + offU + (2 * cy + r) * pitchC + 2 * cx0 * bytes);
        __global const uint *vrow = (__global const uint *) (src + offV + (2 * cy + r) * pitchC + 2 * cx0 * bytes);
        uw[r][0] = urow[0];
        uw[r][1] = urow[1];
        vw[r][0] = vrow[0];
        vw[r][1] = vrow[1];
        if (flags & CL_DEEP) {
            uw[r][2] = urow[2];
            uw[r][3] = urow[3];
            vw[r][2] = vrow[2];
            vw[r][3] = vrow[3];
        }
    }
    const float ys = t[CL_YSCALE], yo = t[CL_YOFF], cs = t[CL_CSCALE], co = t[CL_COFF];
    const float oys = t[CL_OUT_YSCALE], oyo = t[CL_OUT_YOFF], ocs = t[CL_OUT_CSCALE], oco = t[CL_OUT_COFF];
    uint outY[2][2] = {{0u, 0u}, {0u, 0u}}, outU = 0u, outV = 0u;
    UNROLL
    for (uint c = 0; c < 4; c++) {
        float sr = 0.0f, sg = 0.0f, sb = 0.0f, su = 0.0f, sv = 0.0f;
        UNROLL
        for (uint r = 0; r < 2; r++) {
            UNROLL
            for (uint h = 0; h < 2; h++) {
                const uint i = 2 * c + h;   // the output pixel's column in the block: source columns 2 i, 2 i + 1
                const uint s0 = sample16Of(yw[2 * r], (int) (2 * i), flags) + sample16Of(yw[2 * r], (int) (2 * i + 1), flags);
                const uint s1 = sample16Of(yw[2 * r + 1], (int) (2 * i), flags)
                                + sample16Of(yw[2 * r + 1], (int) (2 * i + 1), flags);
                const float Y = (float) (s0 + s1) * 0.25f * ys + yo;
                const float Cb = (float) sampleOf(uw[r], (int) i, flags) * cs + co;
                const float Cr = (float) sampleOf(vw[r], (int) i, flags) * cs + co;
                float yv;
                if (flags & CL_PLAIN) {
                    yv = Y;
                    su += Cb;
                    sv += Cr;
                } else {
                    float R, G, B;
                    colourPixel(t, flags, Y, Cb, Cr, &R, &G, &B);
                    sr += R;
                    sg += G;
                    sb += B;
                    yv = t[CL_OY] * R + t[CL_OY + 1] * G + t[CL_OY + 2] * B;
                }
                outY[r][i >> 2] |= quantise(yv * oys + oyo, 2 * cx0 + i, 2 * cy + r, flags) << (8 * (i & 3));
            }
        }
        float u, v;
        if (flags & CL_PLAIN) {
            u = su * 0.25f;
            v = sv * 0.25f;
        } else {
            sr *= 0.25f;
            sg *= 0.25f;
            sb *= 0.25f;
            u = t[CL_OCB] * sr + t[CL_OCB + 1] * sg + t[CL_OCB + 2] * sb;
            v = t[CL_OCR] * sr + t[CL_OCR + 1] * sg + t[CL_OCR + 2] * sb;
        }
        outU |= quantise(u * ocs + oco, cx0 + c, cy, flags) << (8 * c);
        outV |= quantise(v * ocs + oco, cx0 + c, cy, flags) << (8 * c);
    }
    UNROLL
    for (uint r = 0; r < 2; r++) {
        __global uint *row = (__global uint *) (dst + (2 * cy + r) * dpitchY + 2 * cx0);
        row[0] = outY[r][0];
        row[1] = outY[r][1];
    }
    *(__global uint *) (dst + doffU + cy * dpitchC + cx0) = outU;
    *(__global uint *) (dst + doffV + cy * dpitchC + cx0) = outV;
}

// groups of 64 items along a chroma row (GROUP_Y()): item -> chroma samples 4 * item ... + 3
KERNEL void colourConvert(__global const uchar *restrict src, __global uchar *restrict dst,
                          __global const float *restrict tables, uint pitchY, uint pitchC, uint offU, uint offV,
                          uint dpitchY, uint dpitchC, uint doffU, uint doffV, uint width, uint flags) {
    const uint cx0 = 4u * (GROUP_X() * 64u + ITEM());
    if (cx0 >= width / 2u) {
        return;
    }
    colourBlock(src, dst, tables, pitchY, pitchC, offU, offV, dpitchY, dpitchC, doffU, doffV, cx0, GROUP_Y(), flags);
}

// NG28: as colourConvert, for fitBlock; width = the OUTPUT's (half the source's), its chroma rows in GROUP_Y()
KERNEL void colourFit(__global const uchar *restrict src, __global uchar *restrict dst,
                      __global const float *restrict tables, uint pitchY, uint pitchC, uint offU, uint offV,
                      uint dpitchY, uint dpitchC, uint doffU, uint doffV, uint width, uint flags) {
    const uint cx0 = 4u * (GROUP_X() * 64u + ITEM());
    if (cx0 >= width / 2u) {
        return;
    }
    fitBlock(src, dst, tables, pitchY, pitchC, offU, offV, dpitchY, dpitchC, doffU, doffV, cx0, GROUP_Y(), flags);
}
