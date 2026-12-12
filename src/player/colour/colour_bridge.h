// NG20-FIX1: V7's side of FFmpeg's v7colour filter (v7colour_bridge.h): one session a file, on the console's graphics
// processor (colour_gpu.h); where there is none (the PC: the shader oracle, the host tests) colour.cl runs on the
// processor instead. What the player and the console test read about it is here.
#ifndef PS4IPTV_PLAYER_COLOUR_BRIDGE_H
#define PS4IPTV_PLAYER_COLOUR_BRIDGE_H

#include <cstddef>
#include <string>
#include <vector>

#include "colour_gpu.h"

namespace colourbridge {

    // can pictures be converted at all in this run (the console's graphics processor is there and never failed)?
    // The PC answers what setProcessorForTests() set (false unless a test says so).
    bool usable();

    // the PC's tests and the shader oracle: convert on the processor where there is no graphics processor
    void setProcessorForTests(bool on);

    // NG28: the FFmpeg linked in has the v7colour filter's modes (fit, plain): v7colour_modes() is there. The PC's
    // tests set the answer (false unless a test says so).
    bool modesAvailable();
    void setModesForTests(bool on);

    struct Status {
        bool open = false;               // a session is converting now
        long sessions = 0;               // since the app started
        long converted = 0, described = 0;   // this file's pictures: converted / only described (not converted)
        std::string description;         // what is converted ("bt.2020-ncl/limited/bt.2020/hlg peak 4.926, 10-bit")
        bool fit = false;                // NG28: halved on the way (a picture larger than 1920x1088)
        int outWidth = 0, outHeight = 0; // NG28: the pictures' size out
        std::string refused;             // why this file's pictures are not converted ("" while they are)
        bool slow = false, broken = false;   // the converter's verdict for this file / this run
        colourgpu::Stats gpu;            // the graphics processor's numbers for this file
        bool onProcessor = false;        // the PC's processor converted
    };

    Status status();

    // a few words for logs and reports
    std::string summary(const Status &s);

    // NG20-FIX1 engineering capture (the console test's colour capture steps only): pictures from media time `from`
    // to `to`, each twice: as NG20 drew it (only described: the samples rounded to 8 bits) and converted. Memory for
    // `pairs` pairs of width x height is reserved now. false: no memory.
    struct Captured {
        double time = 0;
        bool converted = false;          // false: the picture only described
        int width = 0, height = 0;
        std::vector<unsigned char> yuv;  // I420, 8-bit
    };
    bool armCapture(double from, double to, int width, int height, int pairs);
    std::vector<Captured> takeCapture();   // and disarms
}

#endif // PS4IPTV_PLAYER_COLOUR_BRIDGE_H
