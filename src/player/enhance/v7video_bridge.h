/* The C interface between FFmpeg's "v7video" filter (libavfilter/vf_v7video.c, added to V7 Player's FFmpeg build by
 * scripts/build-ffmpeg-tls.sh) and V7 Player's video processing (src/player/enhance/).
 *
 * FFmpeg only moves frames here. The application defines these functions; the filter declares them weak and passes
 * every frame through untouched without them. All calls for one session come from one thread at a time (mpv's), and
 * the application calls the functions of V7VideoFrames only inside them: other threads only read and write pixels.
 * Copied next to vf_v7video.c when FFmpeg is built: keep it C and self-contained. */

#ifndef V7VIDEO_BRIDGE_H
#define V7VIDEO_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct V7VideoPicture {
    uint8_t *data[3];             /* 8-bit 4:2:0: Y, U, V */
    int stride[3];
    int width;
    int height;
} V7VideoPicture;

/* what the application may do with the filter's frames (opaque to it) */
typedef struct V7VideoFrames {
    void *context;                                                         /* for create and view */
    void *(*create)(void *context, void *like);                            /* a new one, its pixels not set, with the
                                                                              properties of `like`. NULL: no memory */
    void *(*share)(void *frame);                                           /* another reference to the same pixels */
    void (*release)(void *frame);
    int (*view)(void *context, void *frame, V7VideoPicture *picture);      /* 0: not 8-bit 4:2:0 of the session's size */
    double (*time)(void *frame);                                           /* seconds, NaN when missing */
    void (*set_time)(void *frame, double seconds);                         /* NaN: leaves it as it is */
    int (*interlaced)(void *frame);
} V7VideoFrames;

/* usable = 0: the format is not 8-bit 4:2:0: everything passes through. NULL: no memory. */
void *v7video_open(const V7VideoFrames *frames, int width, int height, int usable);

/* Stops the work of this session and releases all its frames. */
void v7video_close(void *session);

/* 1: there is room for another frame */
int v7video_wants_input(void *session);

/* The next frame, in order. It belongs to the session from now on. */
void v7video_push(void *session, void *frame);

enum { V7VIDEO_FRAME = 0, V7VIDEO_MORE = 1, V7VIDEO_END = 2 };

/* The next frame to show, with its time. It belongs to the caller.
 *   V7VIDEO_FRAME   *frame is set
 *   V7VIDEO_MORE    nothing yet, and there is room: push another frame (work goes on meanwhile). Without room, this
 *                   function waits: FFmpeg's filters cannot be woken up by another thread.
 *   V7VIDEO_END     ended != 0 (no further frame will be pushed) and everything was shown */
int v7video_pull(void *session, int ended, void **frame);

#ifdef __cplusplus
}
#endif

#endif /* V7VIDEO_BRIDGE_H */
