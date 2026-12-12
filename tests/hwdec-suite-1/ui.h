/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int ui_open(void);
int ui_poll(void); /* bit0 advanced, bit1 stop */
int ui_status(const char *,const char *,const char *);
int ui_video_open(unsigned,unsigned,int,int);
/* Native GPU mode1/4 bind decoder NV12 directly, with completion fences.
 * Piglet mode3/4 use scalar CPU RGBA; mode5/6 use bounded SSE staging.
 * Modes4/6 additionally use presentation-timestamp pacing. */
int ui_video_frame(const uint8_t *,unsigned,unsigned,const uint8_t *,int);
int ui_video_compare(const uint8_t *,unsigned,unsigned);
void ui_video_close(void);
int ui_close(void);
const char *ui_extensions(void);
uint64_t ui_confirmed_flips(void);
uint64_t ui_graphics_memory(void);

#ifdef __cplusplus
}
#endif
