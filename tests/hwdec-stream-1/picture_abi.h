/* SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Adapted to C: integer type names and typedef only. See NOTICE.txt.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef struct {
    uint64_t this_size;

    bool is_valid;

    uint64_t pts_data;
    uint64_t dts_data;
    uint64_t attached_data;

    uint8_t idr_pictureflag;

    uint8_t profile_idc;
    uint8_t level_idc;
    uint32_t pic_width_in_mbs_minus1;
    uint32_t pic_height_in_map_units_minus1;
    uint8_t frame_mbs_only_flag;

    uint8_t frame_cropping_flag;
    uint32_t frame_crop_left_offset;
    uint32_t frame_crop_right_offset;
    uint32_t frame_crop_top_offset;
    uint32_t frame_crop_bottom_offset;

    uint8_t aspect_ratio_info_present_flag;
    uint8_t aspect_ratio_idc;
    uint16_t sar_width;
    uint16_t sar_height;

    uint8_t video_signal_type_present_flag;
    uint8_t video_format;
    uint8_t video_full_range_flag;
    uint8_t colour_description_present_flag;
    uint8_t colour_primaries;
    uint8_t transfer_characteristics;
    uint8_t matrix_coefficients;

    uint8_t timing_info_present_flag;
    uint32_t num_units_in_tick;
    uint32_t time_scale;
    uint8_t fixed_frame_rate_flag;

    uint8_t bitstream_restriction_flag;
    uint8_t max_dec_frame_buffering;

    uint8_t pic_struct_present_flag;
    uint8_t pic_struct;
    uint8_t field_pic_flag;
    uint8_t bottom_field_flag;

    uint8_t sequence_parameter_set_present_flag;
    uint8_t picture_parameter_set_present_flag;
    uint8_t au_delimiter_present_flag;
    uint8_t end_of_sequence_present_flag;
    uint8_t end_of_stream_present_flag;
    uint8_t filler_data_present_flag;
    uint8_t picture_timing_sei_present_flag;
    uint8_t buffering_period_sei_present_flag;

    uint8_t constraint_set0_flag;
    uint8_t constraint_set1_flag;
    uint8_t constraint_set2_flag;
    uint8_t constraint_set3_flag;
    uint8_t constraint_set4_flag;
    uint8_t constraint_set5_flag;
} PictureInfo;
_Static_assert(sizeof(PictureInfo) == 0x78, "AVC picture ABI");
_Static_assert(offsetof(PictureInfo, pts_data) == 16, "AVC timestamp ABI");
_Static_assert(offsetof(PictureInfo, frame_crop_left_offset) == 56, "AVC crop ABI");
