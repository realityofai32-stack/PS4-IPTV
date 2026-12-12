//
// Created by cpasjuste on 09/12/18.
//
// PS4 IPTV: adapted copy (via the hardware-validated playback test) of pPlay src/player/video_texture.h (Cpasjuste/pplay @ 0399546,
// GPL-3.0). Changes: takes the Mpv instance directly instead of pPlay's Main, drops the pPlay fade
// skin texture, and counts rendered frames and their render time for diagnostics. See video_texture.cpp.
//

#ifndef PPLAY_VIDEO_TEXTURE_H
#define PPLAY_VIDEO_TEXTURE_H

#include <functional>
#include <memory>
#include "cross2d/c2d.h"
#include "mpv.h"
#include "../render_timing.h"

class VideoTexture : public c2d::GLTextureBuffer {

public:

    explicit VideoTexture(Mpv *mpv, const c2d::Vector2f &size);
    ~VideoTexture() override;

    // Controlled A/B test. Install a native-size framebuffer and reuse the
    // renderer's existing upscaling shader. A failed setup leaves the normal target.
    bool tryGpuUpscale(int width, int height);
    void stopGpuUpscale();

    // NG20: asked before a new picture is drawn (Playback::pictureReady). A picture drawn while it says no is drawn
    // as always (mpv's timing is unchanged) but not shown until it says yes; the previous picture stays meanwhile.
    void setShowGate(std::function<bool()> gate) { showGate = std::move(gate); }

    // diagnostics
    void resetFrameStats();

    unsigned long getFramesRendered() const { return framesRendered; }

    // time spent in mpv_render_context_render since the last resetFrameStats()
    const RenderTiming &renderTiming() const { return timing; }

private:
    class UpscaleTarget;
    std::unique_ptr<UpscaleTarget> upscale;

    void onDraw(c2d::Transform &transform, bool draw = true) override;

    Mpv *mpv;
    std::function<bool()> showGate;
    bool heldBack = false;   // the drawn picture waits for showGate
#ifdef PS4IPTV_HWDEC_VALIDATED
    uint64_t heldFlags = 0;  // NG23: its mpv frame flags, counted as a new picture when it is shown
#endif
    unsigned long framesRendered = 0;
    RenderTiming timing;
};

#endif //PPLAY_VIDEO_TEXTURE_H
