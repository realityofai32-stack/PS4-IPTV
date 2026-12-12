/* SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
 * SPDX-License-Identifier: GPL-2.0-or-later
 * HEVC picture and extended output layouts adapted to C. Extra config follows
 * GPL-3.0-or-later Moonlight DX, copyright2026 fourletterworkshop.com. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef struct {size_t thisSize;bool isValid,isErrorFrame;uint8_t pictureCount;uint32_t codecType,frameWidth,framePitch,frameHeight;void *pFrameBuffer;size_t frameBufferSize;uint32_t frameFormat,framePitchInBytes;} SuiteOutput;
typedef struct {uint64_t thisSize;int32_t tierType;int8_t maxBitDepthLuma,maxBitDepthChroma;uint16_t reserved0;int32_t maxTemporalIdToDecode;uint32_t hdrFrameFormat,gpuLoadLevel;} HevcExtra;
typedef struct {
    uint64_t this_size;
    bool is_valid;
    uint64_t pts_data;
    uint64_t dts_data;
    uint64_t attached_data;
    uint32_t pic_width_in_luma_samples;
    uint32_t pic_height_in_luma_samples;
    uint8_t bit_depth_luma_minus8;
    uint8_t bit_depth_chroma_minus8;
    uint8_t timing_info_present_flag;
    uint32_t num_units_in_tick;
    uint32_t time_scale;
    uint32_t aspect_ratio_info_present_flag;
    uint8_t aspect_ratio_idc;
    uint16_t sar_width;
    uint16_t sar_height;
    uint8_t video_signal_type_present_flag;
    uint8_t video_format;
    uint8_t video_full_range_flag;
    uint8_t colour_description_present_flag;
    uint8_t colour_primaries;
    uint8_t transfer_characteristics;
    uint8_t matrix_coeffs;
    uint8_t frame_field_info_present_flag;
    uint32_t pic_struct;
    uint32_t source_scan_type;
    uint32_t duplicate_flag;
    uint32_t conformance_window_flag;
    uint32_t conf_win_left_offset;
    uint32_t conf_win_right_offset;
    uint32_t conf_win_top_offset;
    uint32_t conf_win_bottom_offset;
    uint32_t default_display_window_flag;
    uint32_t def_disp_win_left_offset;
    uint32_t def_disp_win_right_offset;
    uint32_t def_disp_win_top_offset;
    uint32_t def_disp_win_bottom_offset;
    uint8_t chroma_loc_info_present_flag;
    uint8_t chroma_sample_loc_type_top_field;
    uint8_t chroma_sample_loc_type_bottom_field;
    uint8_t field_seq_flag;
    uint8_t video_parameter_set_present_flag;
    uint8_t sequence_parameter_set_present_flag;
    uint8_t picture_parameter_set_present_flag;
    uint8_t au_delimiter_present_flag;
    uint8_t end_of_sequence_present_flag;
    uint8_t end_of_stream_present_flag;
    uint8_t filler_data_present_flag;
    uint8_t picture_timing_sei_present_flag;
    uint8_t buffering_period_sei_present_flag;
    uint8_t frame_packing_arrangement_sei_present_flag;
    uint8_t alternative_transfer_characteristics_sei_present_flag;
    uint8_t idr_pictureflag;
    uint8_t irap_picture_flag;
    uint8_t general_profile_space;
    uint8_t general_tier_flag;
    uint8_t general_profile_idc;
    uint8_t general_progressive_source_flag;
    uint8_t general_interlaced_source_flag;
    uint8_t general_frame_only_constraint_flag;
    uint8_t general_level_idc;
    uint8_t sub_layer_profile_present_flag;
    uint8_t sub_layer_level_present_flag;
    uint8_t sub_layer_profile_space;
    uint8_t sub_layer_tier_flag;
    uint8_t sub_layer_profile_idc;
    uint8_t sub_layer_level_idc;
    uint8_t sub_layer_ordering_info_present_flag;
    uint8_t max_dec_pic_buffering_minus1;
    uint8_t preferred_transfer_characteristics;
    uint8_t frame_cropping_flag;
    uint32_t frame_crop_left_offset;
    uint32_t frame_crop_right_offset;
    uint32_t frame_crop_top_offset;
    uint32_t frame_crop_bottom_offset;
} HevcPicture;
_Static_assert(sizeof(SuiteOutput)==56,"extended output ABI");
_Static_assert(offsetof(SuiteOutput,frameFormat)==48,"extended output prefix ABI");
_Static_assert(sizeof(HevcExtra)==32,"HEVC extra ABI");
_Static_assert(offsetof(HevcExtra,gpuLoadLevel)==24,"HEVC GPU load ABI");
_Static_assert(sizeof(HevcPicture)==184,"HEVC picture ABI");
_Static_assert(offsetof(HevcPicture,pts_data)==16,"HEVC timestamp ABI");
