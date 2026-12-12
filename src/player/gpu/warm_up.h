// NG17-FIX2: the graphics processor's checks before playback needs them.
//
// Every opened painter starts Checking: its first MOTION_CHECKS motion searches and CHECKS pictures are made by the
// processor as well and compared, and only then is the graphics processor's work used. On the console's demanding
// files those checks ran in the first 1.2 s of playback: a pair took 200-550 ms instead of about 110, so mpv dropped
// 91 (whitewater) and 138 (lights at night) pictures and sound and picture drifted up to 306 ms apart (NG17-FIX1
// report). The painter is opened about 1.5 s before the first pair (the file opens, the decoder starts), while the
// video processing's threads are idle.
//
// start() spends that time on the same checks, on made-up pictures (a textured scene in motion, 1920x1080): the same
// analyse() and render() of PairMotion, the same painter, the same comparisons; nothing is shown. The jobs run on the
// processing's own threads (TaskPool::shared()) after anything else they have to do, so a video that starts sooner
// takes over at once and its own pairs finish the checks as before. The comparisons are not fewer or smaller, and
// the painter's later checks (RECHECK) stay on the real pictures.

#ifndef PS4IPTV_PLAYER_GPU_WARM_UP_H
#define PS4IPTV_PLAYER_GPU_WARM_UP_H

#include <string>

namespace gpu {

    class Painter;

    namespace warmup {

        // after a successful open(): starts the checks (nothing when off, or when its work of an earlier start runs)
        void start(Painter &painter, int width = 1920, int height = 1080);

        // before close(): stops the checks and waits for its jobs (at most a few seconds)
        void stop();

        // On in playback; off only for the Validation's before steps (no setting)
        void setEnabled(bool on);

        bool enabled();

        // finished made-up pairs since the last start() (tests, diagnostics)
        int pairsDone();

        // the last start()'s result, as logged ("" before it ended or with no start since the last stop())
        std::string lastReport();
    }
}

#endif // PS4IPTV_PLAYER_GPU_WARM_UP_H
