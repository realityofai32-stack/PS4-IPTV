/* libSceVideodec2 ABI types (PS4 system library; the OpenOrbis toolchain in this project declares the functions
 * without their types).
 *
 * Adapted from:
 *   - XCloud4 src/video/videodec2_abi.h (GPL-3.0-only), whose types are adapted from OpenOrbis PR #213 (Backporter,
 *     commit 9b9e82a2ec4e8cd3c34a086ca82339032cf69da0): every struct below except the picture information, with the
 *     same sizes (checked with static_assert), used on a console by XCloud4;
 *   - shadPS4 src/core/libraries/videodec/videodec2.h (GPL-2.0-or-later, Copyright 2024-2026 shadPS4 Emulator
 *     Project): OrbisVideodec2AvcPictureInfo (0x78 bytes) and the function signatures.
 * V7 Player is GPL-3.0-or-later; see NOTICE. */

#ifndef PS4IPTV_PLAYER_HWDEC_VIDEODEC2_ABI_H
#define PS4IPTV_PLAYER_HWDEC_VIDEODEC2_ABI_H

#include <stddef.h>
#include <stdint.h>

namespace vd2 {

    constexpr uint32_t RESOURCE_TYPE_COMPUTE = 1;
    constexpr uint32_t CODEC_AVC = 1;
    constexpr uint64_t TIMESTAMP_INVALID = 0xffffffffffffffffULL;

    struct DecoderConfigInfo {
        size_t thisSize;
        uint32_t resourceType;
        uint32_t codecType;
        uint32_t profile;
        uint32_t maxLevel;
        int32_t maxFrameWidth;
        int32_t maxFrameHeight;
        int32_t maxDpbFrameCount;
        uint32_t decodePipelineDepth;
        void *computeQueue;
        uint64_t cpuAffinityMask;
        int32_t cpuThreadPriority;
        bool optimizeProgressiveVideo;
        bool checkMemoryType;
        uint8_t reserved0;
        uint8_t reserved1;
        void *extraConfigInfo;
    };

    struct DecoderMemoryInfo {
        size_t thisSize;
        size_t cpuMemorySize;
        void *pCpuMemory;
        size_t gpuMemorySize;
        void *pGpuMemory;
        size_t cpuGpuMemorySize;
        void *pCpuGpuMemory;
        size_t maxFrameBufferSize;
        uint32_t frameBufferAlignment;
        uint32_t reserved0;
    };

    struct InputData {
        size_t thisSize;
        void *pAuData;
        size_t auSize;
        uint64_t ptsData;
        uint64_t dtsData;
        uint64_t attachedData;
    };

    struct OutputInfo {
        size_t thisSize;
        bool isValid;
        bool isErrorFrame;
        uint8_t pictureCount;
        uint32_t codecType;
        uint32_t frameWidth;
        uint32_t framePitch;
        uint32_t frameHeight;
        void *pFrameBuffer;
        size_t frameBufferSize;
    };

    struct FrameBuffer {
        size_t thisSize;
        void *pFrameBuffer;
        size_t frameBufferSize;
        bool isAccepted;
    };

    struct ComputeMemoryInfo {
        size_t thisSize;
        size_t cpuGpuMemorySize;
        void *pCpuGpuMemory;
    };

    struct ComputeConfigInfo {
        size_t thisSize;
        uint16_t computePipeId;
        uint16_t computeQueueId;
        bool checkMemoryType;
        uint8_t reserved0;
        uint16_t reserved1;
    };

    struct AvcPictureInfo {
        uint64_t thisSize;
        bool isValid;
        uint64_t ptsData;
        uint64_t dtsData;
        uint64_t attachedData;
        uint8_t idrPictureflag;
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
    };

    static_assert(sizeof(DecoderConfigInfo) == 72, "Videodec2 config ABI");
    static_assert(sizeof(DecoderMemoryInfo) == 72, "Videodec2 memory ABI");
    static_assert(sizeof(OutputInfo) == 48, "Videodec2 output ABI");
    static_assert(sizeof(InputData) == 48, "Videodec2 input ABI");
    static_assert(sizeof(FrameBuffer) == 32, "Videodec2 frame buffer ABI");
    static_assert(sizeof(ComputeMemoryInfo) == 24, "Videodec2 compute memory ABI");
    static_assert(sizeof(ComputeConfigInfo) == 16, "Videodec2 compute config ABI");
    static_assert(sizeof(AvcPictureInfo) == 0x78, "Videodec2 AVC picture ABI");

    // the functions (SysV ABI, as the console's libraries use)
    using QueryComputeMemoryInfoFn = int32_t (*)(ComputeMemoryInfo *);
    using AllocateComputeQueueFn = int32_t (*)(const ComputeConfigInfo *, const ComputeMemoryInfo *, void **);
    using ReleaseComputeQueueFn = int32_t (*)(void *);
    using QueryDecoderMemoryInfoFn = int32_t (*)(const DecoderConfigInfo *, DecoderMemoryInfo *);
    using CreateDecoderFn = int32_t (*)(const DecoderConfigInfo *, const DecoderMemoryInfo *, void **);
    using DeleteDecoderFn = int32_t (*)(void *);
    using DecodeFn = int32_t (*)(void *, const InputData *, FrameBuffer *, OutputInfo *);
    using FlushFn = int32_t (*)(void *, FrameBuffer *, OutputInfo *);
    using ResetFn = int32_t (*)(void *);
    using GetPictureInfoFn = int32_t (*)(const OutputInfo *, void *, void *);
}

#endif // PS4IPTV_PLAYER_HWDEC_VIDEODEC2_ABI_H
