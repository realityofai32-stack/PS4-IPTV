/* NG20-FIX1: the layout of the colour conversion's table buffer, shared by colour.cl (GPU, and C++ on the PC / for the
 * processor's twin) and colour_tables.h (which fills it). Plain C macros: both languages include this file. */
#ifndef V7_COLOUR_LAYOUT_H
#define V7_COLOUR_LAYOUT_H

/* constants (floats) at the start */
#define CL_YSCALE 0
#define CL_YOFF 1
#define CL_CSCALE 2
#define CL_COFF 3
#define CL_RCR 4
#define CL_GCB 5
#define CL_GCR 6
#define CL_BCB 7
#define CL_CMS 8          /* 9: linear source RGB -> linear BT.709 */
#define CL_SRC_LUMA 17    /* 3 */
#define CL_DST_LUMA 20    /* 3 */
#define CL_PEAK 23
#define CL_OY 24          /* 3: BT.709 R'G'B' -> Y' */
#define CL_OCB 27         /* 3 */
#define CL_OCR 30         /* 3 */
#define CL_OUT_YSCALE 33
#define CL_OUT_YOFF 34
#define CL_OUT_CSCALE 35
#define CL_OUT_COFF 36
#define CL_CONSTANTS 64

/* the tables after them */
#define CL_LIN_N 4096                                   /* signal 0..1 in 4096 steps -> linear (4097 entries) */
#define CL_LOG_MANT 8                                   /* log-indexed tables: 256 entries an octave */
#define CL_LOG_MIN (-20)                                /* below 2^-20: the first entry */
#define CL_DELIN_OCT 20                                 /* linear 2^-20 ... 1 -> output signal */
#define CL_TONE_OCT 26                                  /* linear 2^-20 ... 64 -> pairs: tone mapped, desaturation */
#define CL_OOTF_OCT 22                                  /* HLG scene luma 2^-20 ... 4 -> the OOTF's factor */

#define CL_LIN_AT CL_CONSTANTS
#define CL_DELIN_AT (CL_LIN_AT + CL_LIN_N + 1)
#define CL_TONE_AT (CL_DELIN_AT + (CL_DELIN_OCT << CL_LOG_MANT) + 1)
#define CL_OOTF_AT (CL_TONE_AT + 2 * ((CL_TONE_OCT << CL_LOG_MANT) + 1))
#define CL_FLOATS (CL_OOTF_AT + (CL_OOTF_OCT << CL_LOG_MANT) + 1)

/* the kernel's flags */
#define CL_DEEP 1u        /* 16-bit samples (9 ... 16 bits) */
#define CL_HDR 2u         /* PQ or HLG: tone mapped */
#define CL_HLG 4u         /* HLG: the OOTF */
#define CL_DITHER 8u      /* ordered dither to 8 bits */
#define CL_PLAIN 16u      /* NG28, colourFit only: no colour mapping, the samples averaged and reduced to 8 bits */

#endif /* V7_COLOUR_LAYOUT_H */
