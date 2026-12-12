/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
typedef struct {uint32_t offset,size;int64_t pts,dts;uint32_t display,idr;uint8_t sha[32];}CasePacket;
typedef struct {
 const char *id,*filename,*sha256,*content;
 unsigned width,height,coded_width,coded_height,fps,profile,level,refs,bit_depth,interlaced,codec;
 unsigned count,bytes;uint64_t duration;const CasePacket *packets;
} SuiteAsset;
extern const SuiteAsset *active_asset;
extern unsigned packet_start,packet_count,display_start;
#define CASE_WIDTH (active_asset->width)
#define CASE_HEIGHT (active_asset->height)
#define CASE_CODED_HEIGHT (active_asset->coded_height)
#define CASE_COUNT packet_count
#define CASE_DURATION (active_asset->duration)
#define CASE_AU_BYTES (active_asset->bytes)
#define CASE_HASH (active_asset->sha256)
#define case_packets (active_asset->packets+packet_start)
#define CASE_PASSES 128u
#define MAX_FRAMES 8192u
