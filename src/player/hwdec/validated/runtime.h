/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <string>
#include <mpv/client.h>
#include <mpv/render.h>
namespace v7hw {
std::string presentationSummary(double screenHz);
std::string presentationTiming(double screenHz);
// NG12: how far each new picture's swap return lies from mpv's target, and how many broke the rhythm their
// timestamps ask for (app swap returns on the CPU clock: not HDMI scanout)
std::string presentationRhythm(double screenHz);
uint64_t swappedPictures();
// NG15: the same as numbers. gaps[0..3]: new pictures that followed the one before after 1, 2, 3, 4+ refreshes
struct Presentation {
    uint64_t presents = 0, gaps[4] = {}, rhythmSamples = 0, offRhythm = 0;
    uint64_t cadenceHolds = 0;   // NG17-FIX1: not in offRhythm, held exactly the refreshes their own rate needs
    double seconds = 0, longestGapMs = 0;
};
Presentation presentationCounts(double screenHz);
double longestSwapGapMs(); // between two new pictures, 0 = fewer than two
void beginPlayback();
void endPlayback();
void setRefreshHz(double hz);
int64_t swapLeadUs();
void rendered(uint64_t flags, int64_t targetTime, int64_t startTime, int64_t completeTime);
void afterSwap();
void stopServices();void shutdownClientService();
void pump(); // GL/main owner only, outside mpv render
void registerRender(mpv_render_context*);
void unregisterRender(mpv_render_context*);
void quiesce(mpv_handle*);
[[noreturn]] void fatal(const char*);
}
