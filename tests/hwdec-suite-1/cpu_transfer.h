/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct {unsigned visible_width,visible_height,pitch;size_t visible_y_offset,visible_uv_offset;}CpuNv12Layout;
int cpu_stage_nv12(uint8_t*,const uint8_t*,size_t,int);
int cpu_nv12_rgba(uint8_t*,size_t,const uint8_t*,size_t,const CpuNv12Layout*);
