/* NG20-FIX1: what FFmpeg's "v7colour" filter (scripts/ffmpeg-filters/vf_v7colour.c) asks of V7 Player. C, no FFmpeg
 * types: the filter is compiled into FFmpeg, the answers are in the application (colour_bridge.cpp). An application
 * without them (FFmpeg's own tools) leaves the functions unset: the filter then only describes the pictures as BT.709
 * SDR (as NG20's Approx). */
#ifndef PS4IPTV_V7COLOUR_BRIDGE_H
#define PS4IPTV_V7COLOUR_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A file's pictures: their description in mpv's names (as colour_plan.h gives them: colormatrix, colorlevels,
 * primaries, gamma; peak = mpv's sig-peak, 0: none), size and depth (8 ... 16). NULL: not converted (the filter
 * describes the pictures only). */
typedef void *(*V7ColourOpen)(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                              double peak, int width, int height, int depth);

/* One 4:2:0 picture (16-bit samples when depth > 8) into 8-bit BT.709 SDR 4:2:0. time: its presentation time in
 * seconds (NaN: not known); interval: the time since the picture before (0: not known). 1: converted; 0: not (the
 * filter describes this picture only; the application has noted why). */
typedef int (*V7ColourConvert)(void *session, const uint8_t *const in[3], const int inStride[3], uint8_t *const out[3],
                               const int outStride[3], double time, double interval);

typedef void (*V7ColourClose)(void *session);

/* NG28: as V7ColourOpen, with a mode: V7COLOUR_FIT halves a picture larger than 1920x1088 on the way (the output is
 * (width / 16 * 8) x (height / 4 * 2): the filter sizes its output so); V7COLOUR_PLAIN maps no colour (a picture the
 * renderer draws as it is: only its samples are averaged and brought to 8 bits, limited range). */
#define V7COLOUR_FIT 1
#define V7COLOUR_PLAIN 2
typedef void *(*V7ColourOpen2)(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                               double peak, int width, int height, int depth, int mode);

/* NG28: defined by the filter (vf_v7colour.c) of an FFmpeg that knows the modes: the application asks for them only
 * then (a weak reference: absent from an older FFmpeg, and from the PC's tests). Returns 1. */
typedef int (*V7ColourModes)(void);

#ifdef __cplusplus
}
#endif

#endif /* PS4IPTV_V7COLOUR_BRIDGE_H */
