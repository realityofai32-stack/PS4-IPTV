// NG22 (not product code): scene cuts. Two pictures of different shots handed to the CPU engine (the console's GPU
// draws the same bytes) as a pair: analyse() must call them another scene, else a picture made between them shows
// both shots at once ("fast scene transitions" in John Wick 3, NG21). Every ordered pair of clips, at a few offsets.
//   cutcheck <w> <h> <frames per clip to try> <clip.yuv> ...   (I420, the same size)
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#include "player/enhance/motion.h"
using namespace enhance;

static bool readAt(const char *path, long index, const Image &img, long frameBytes) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, index * frameBytes, SEEK_SET);
    bool ok = true;
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height && ok; y++) ok = fread(p.row(y), 1, (size_t) p.width, f) == (size_t) p.width;
    fclose(f);
    return ok;
}

int main(int argc, char **argv) {
    if (argc < 5) return 2;
    const int w = atoi(argv[1]), h = atoi(argv[2]), tries = atoi(argv[3]);
    const long frameBytes = (long) w * h * 3 / 2;
    std::vector<std::string> clips(argv + 4, argv + argc);
    PairMotion m;
    Pyramid pa, pb;
    m.resize(w, h); pa.resize(w, h); pb.resize(w, h);
    const Effort eff = effortOf(Quality::High);
    Buffer a, b, out;
    a.resize(w, h); b.resize(w, h); out.resize(w, h);
    int total = 0, kept = 0, drawn = 0;
    for (size_t i = 0; i < clips.size(); i++) {
        for (size_t j = 0; j < clips.size(); j++) {
            if (i == j) continue;
            for (int k = 0; k < tries; k++) {
                if (!readAt(clips[i].c_str(), k * 7, a.image(), frameBytes) ||
                    !readAt(clips[j].c_str(), k * 5 + 3, b.image(), frameBytes)) continue;
                pa.build(a.image().p[0]);
                pb.build(b.image().p[0]);
                const bool scene = m.analyse(a.image(), pa, b.image(), pb, eff);
                bool made = false;
                if (scene) made = m.render(a.image(), b.image(), 0.5, out.image());
                total++;
                kept += scene;
                drawn += made;
                if (scene)
                    printf("KEPT %s#%d -> %s#%d: residual %.1f, covered %.2f, kept-as-scene %d, %s (uncertain %.2f)\n",
                           clips[i].c_str(), k * 7, clips[j].c_str(), k * 5 + 3, m.residual(), m.covered(),
                           (int) m.keptAsScene(), made ? "DRAWN" : "refused", m.uncertain());
            }
        }
    }
    printf("#RESULT pairs %d kept-as-one-scene %d drawn %d\n", total, kept, drawn);
    return 0;
}
