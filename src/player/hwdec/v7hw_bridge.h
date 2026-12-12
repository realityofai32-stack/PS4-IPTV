/* The C interface between FFmpeg's "h264_ps4" decoder (libavcodec/ps4dec.c, added to the FFmpeg build by
 * scripts/build-ffmpeg-tls.sh --hwdec) and V7 Player's PS4 hardware decoder broker (src/player/hwdec/).
 *
 * FFmpeg only moves packets and frames: every native call, the stream checks, the memory, the timestamps and the copy
 * into FFmpeg's frame live in V7 Player (host-testable). The application defines these functions; the FFmpeg side
 * declares them weak, so a build without them fails to open the decoder (mpv then decodes in software).
 *
 * Experimental, used only when Settings > Playback > Hardware decoding is on (mpv hwdec=ps4). This file is copied
 * next to ps4dec.c when FFmpeg is built: keep it C and self-contained. */

#ifndef V7HW_BRIDGE_H
#define V7HW_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define V7HW_NO_PTS INT64_MIN

typedef struct V7HwStream {
    int profile;                  /* H.264 profile_idc as FFmpeg knows it (0 = unknown) */
    int level;                    /* level_idc (0 = unknown) */
    int width;                    /* visible size the container says (0 = unknown) */
    int height;
    const uint8_t *extradata;     /* avcC or Annex B parameter sets (may be NULL) */
    int extradataSize;
} V7HwStream;

typedef struct V7HwPicture {
    int width;                    /* visible picture size */
    int height;
    int64_t pts;                  /* the pts given with the access unit of this picture (V7HW_NO_PTS = unknown) */
} V7HwPicture;

/* NG11: memory for one picture that the application's GPU work reads where it is (8-bit 4:2:0 planes). FFmpeg owns
 * it from v7hw_buffer() until it calls release(opaque, base), on any thread. */
typedef struct V7HwBuffer {
    uint8_t *data[3];
    int linesize[3];
    uint8_t *base;                /* the whole buffer */
    int size;
    void *opaque;
    void (*release)(void *opaque, uint8_t *base);
} V7HwBuffer;

/* A session for one stream: >= 0, or < 0 when hardware decoding is not used for it (why: a short English reason
 * for FFmpeg's log; whyLen includes the terminating zero). */
int v7hw_open(const V7HwStream *stream, char *why, int whyLen);

/* One complete access unit in Annex B. 1: a picture is ready (*pic filled; copy it with v7hw_copy before the next
 * call), 0: none yet, < 0: an error (mpv falls back to software decoding after repeated errors). */
int v7hw_decode(int session, const uint8_t *au, int size, int64_t pts, V7HwPicture *pic);

/* End of stream: the pictures still inside the decoder, one per call (1), then 0; < 0 on an error. */
int v7hw_drain(int session, V7HwPicture *pic);

/* Optional (NG11): memory for the frame of the next width x height picture. 0: *buffer is filled; else FFmpeg makes
 * the frame itself, as without this function. */
int v7hw_buffer(int session, int width, int height, V7HwBuffer *buffer);

/* Copies the ready picture into 8-bit 4:2:0 planes (FFmpeg's YUV420P frame). 0 on success. */
int v7hw_copy(int session, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV);

/* A seek: every picture and reference is dropped; the next access unit starts at a key frame. */
void v7hw_flush(int session);

void v7hw_close(int session);

#ifdef __cplusplus
}
#endif

#endif /* V7HW_BRIDGE_H */
