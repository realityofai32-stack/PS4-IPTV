// NG17-FIX3: the engineering frame capture (player/enhance/capture.h)
#include "check.h"

#include <cmath>
#include <cstring>

#include "player/enhance/capture.h"

using namespace enhance;

namespace {
    struct Picture {
        int w, h;
        std::vector<uint8_t> y, u, v;
        Picture(int width, int height, uint8_t value) : w(width), h(height), y((size_t) width * height, value),
                                                       u((size_t) width * height / 4, 128), v((size_t) width * height / 4, 64) {}
    };
    int view(void *, void *frame, V7VideoPicture *p) {
        Picture *pic = static_cast<Picture *>(frame);
        p->data[0] = pic->y.data();
        p->data[1] = pic->u.data();
        p->data[2] = pic->v.data();
        p->stride[0] = pic->w;
        p->stride[1] = p->stride[2] = pic->w / 2;
        p->width = pic->w;
        p->height = pic->h;
        return 1;
    }
    V7VideoFrames frames() {
        V7VideoFrames f{};
        f.view = view;
        return f;
    }
}

TEST(capture_unarmed_window_and_budget) {
    const V7VideoFrames f = frames();
    Picture a(16, 8, 10), b(16, 8, 20), other(32, 8, 30);
    // unarmed: nothing is copied
    capture::offer(f, &a, 1.0, capture::Source, 0, 0, 0, false);
    CHECK(capture::take().empty());
    const size_t one = 16 * 8 * 3 / 2;
    CHECK(capture::arm(1.0, 2.0, 16, 8, 3 * one));
    capture::offer(f, &a, 0.9, capture::Source, 1, 0, 2, false);       // before the window
    capture::offer(f, &a, 1.0, capture::Source, 1, 0, 2, false);
    capture::offer(f, &other, 1.01, capture::Source, 1, 0, 2, false);  // another size: left out
    capture::offer(f, &b, 1.02, capture::Made, 1, 0.5, 2, true);
    capture::offer(f, &a, 1.03, capture::Substitute, 2, 0.5, 2, false);
    capture::offer(f, &b, 1.04, capture::Made, 2, 0.5, 2, true);       // over the budget: disarmed
    const std::vector<capture::Frame> got = capture::take();
    CHECK(got.size() == 3);
    CHECK(got[0].kind == capture::Source && got[1].kind == capture::Made && got[2].kind == capture::Substitute);
    CHECK(got[1].yuv[0] == 20 && got[1].yuv[16 * 8] == 128 && got[1].yuv.back() == 64 && got[1].elsewhere);
    CHECK(std::fabs(got[1].phase - 0.5) < 1e-9 && got[1].pair == 1);
    // the files: one Y4M header, a FRAME per picture, one index line per picture
    const std::string y4m = capture::y4m(got, 60);
    CHECK(y4m.compare(0, 24, "YUV4MPEG2 W16 H8 F60000:") == 0);
    CHECK(y4m.size() == y4m.find('\n') + 1 + 3 * (6 + one));
    const std::string index = capture::index(got);
    size_t lines = 0;
    for (char c: index) lines += c == '\n';
    CHECK(lines == 4 && index.find("made") != std::string::npos);
    // after take(): disarmed, nothing more
    capture::offer(f, &a, 1.5, capture::Source, 3, 0, 2, false);
    CHECK(capture::take().empty());
    // a budget below one picture arms nothing
    CHECK(!capture::arm(0, 1, 16, 8, one - 1));
}

// NG18-FIX5: the two sources of a captured made picture (PairSource), once each, whatever their own time
TEST(capture_pair_sources) {
    const V7VideoFrames f = frames();
    Picture a(16, 8, 10), b(16, 8, 20), made(16, 8, 15);
    const size_t one = 16 * 8 * 3 / 2;
    CHECK(!capture::wanted(1.0));   // unarmed
    CHECK(capture::arm(1.0, 2.0, 16, 8, 5 * one));
    CHECK(!capture::wanted(0.9) && capture::wanted(1.0) && !capture::wanted(2.0));
    capture::offer(f, &a, 1.0, capture::Source, 0, 0, 2, false);
    // pair 1: sources at 1.0 (also shown and captured as a source: kept, the pair's own) and 1.04
    capture::offerSource(f, &a, 1.0, 1, 0);
    capture::offerSource(f, &b, 1.04, 1, 1);
    capture::offer(f, &made, 1.02, capture::Made, 1, 0.5333333, 2, true);
    capture::offerSource(f, &b, 1.04, 2, 0);   // pair 2's first is pair 1's second: once only
    const std::vector<capture::Frame> got = capture::take();   // 5 places, 4 used
    CHECK(got.size() == 4);
    CHECK(got[0].kind == capture::Source && got[1].kind == capture::PairSource && got[2].kind == capture::PairSource
          && got[3].kind == capture::Made);
    CHECK(got[1].pair == 1 && got[1].phase == 0 && got[1].yuv[0] == 10 && std::fabs(got[1].time - 1.0) < 1e-9);
    CHECK(got[2].pair == 1 && got[2].phase == 1 && got[2].yuv[0] == 20 && std::fabs(got[2].time - 1.04) < 1e-9);
    const std::string index = capture::index(got);
    CHECK(index.find("pair-source") != std::string::npos && index.find("0.533333") != std::string::npos);
    // disarmed: nothing more, and not wanted
    capture::offerSource(f, &a, 1.5, 3, 0);
    CHECK(!capture::wanted(1.5) && capture::take().empty());
}
