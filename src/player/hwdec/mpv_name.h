#pragma once

// mpv's hwdec method for the PS4 hardware decoder (FFmpeg "h264_ps4", wrapper "ps4", scripts/ffmpeg-hwdec/ps4dec.c).
// mpv 0.34.1 lists a wrapper decoder that declares no hardware configurations as "<wrapper>-copy"
// (video/decode/vd_lavc.c, add_all_hwdec_methods and add_hwdec_item). --hwdec must name exactly that: "ps4" matches
// nothing and mpv silently decodes in software (the HWDEC-1 console result, 2026-11-28). hwdec-current reports the
// same name while that decoder is in use. tests/host/test_hwdec.cpp checks it against the wrapper's declaration.
inline constexpr const char MPV_HWDEC_PS4[] = "ps4-copy";
