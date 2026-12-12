// NG22 copy: FIELD=x0,y0,x1,y1 prints the searched 16x16 vectors (forward | backward) and costs there.
// NG18-FIX4 (NG18-FIX5 copy: BC=1 the live rules, and the agreed camera) (not product code): the motion engine's own decisions for one pair and phase, as pictures (PGM, 8x8 blocks
// scaled up): trust 0..16, and the forward vectors' x and y. Built like repro.cpp (DIAG=1 tools/build.sh).
//   diag <w> <h> <sources.yuv> <first> <src> <phase> <outprefix>
#include <cstdio>
#include <map>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
#define private public
#include "player/enhance/motion.h"
#undef private
using namespace enhance;

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}
static void pgm(const std::string &path, int cw, int ch, int scale, const std::vector<int> &v, int lo, int hi) {
    FILE *f = fopen(path.c_str(), "wb");
    fprintf(f, "P5 %d %d 255\n", cw * scale, ch * scale);
    for (int y = 0; y < ch * scale; y++)
        for (int x = 0; x < cw * scale; x++) {
            const int s = v[(size_t) (y / scale * cw + x / scale)];
            fputc(std::max(0, std::min(255, (s - lo) * 255 / std::max(1, hi - lo))), f);
        }
    fclose(f);
}
int main(int argc, char **argv) {
    if (argc < 8) return 2;
    const int w = atoi(argv[1]), h = atoi(argv[2]), first = atoi(argv[4]), src = atoi(argv[5]) - first;
    const double phase = atof(argv[6]);
    const std::string out = argv[7];
    FILE *f = fopen(argv[3], "rb");
    std::vector<std::unique_ptr<Buffer>> frames;
    for (;;) {
        frames.emplace_back(new Buffer);
        frames.back()->resize(w, h);
        if (!readFrame(f, frames.back()->image())) { frames.pop_back(); break; }
    }
    PairMotion m;
    Pyramid pa, pb;
    m.resize(w, h); pa.resize(w, h); pb.resize(w, h);
    const Image &a = frames[(size_t) src]->image(), &b = frames[(size_t) src + 1]->image();
    pa.build(a.p[0]); pb.build(b.p[0]);
    Effort eff = effortOf(Quality::High);
    eff.broadcast = getenv("BC") != nullptr;   // NG18-FIX5: the live rules
    const bool scene = m.analyse(a, pa, b, pb, eff);
    Buffer made; made.resize(w, h);
    const bool ok = scene && m.render(a, b, phase, made.image());
    const int fc = m.cols * 2, fr = m.rows * 2;
    std::vector<int> t, vx, vy, fx, fy;
    long low = 0;
    for (int i = 0; i < fc * fr; i++) { t.push_back(m.smooth[(size_t) i]); vx.push_back(m.fine[(size_t) i].x); vy.push_back(m.fine[(size_t) i].y); low += m.trust[(size_t) i] < 8; }
    for (int i = 0; i < m.cols * m.rows; i++) { fx.push_back(m.field[0].v[(size_t) i].x); fy.push_back(m.field[0].v[(size_t) i].y); }
    if (getenv("REGION")) {   // x0 y0 x1 y1 in pixels: 8x8 blocks' vector (half pixels) and trust, every other block
        int x0, y0, x1, y1;
        sscanf(getenv("REGION"), "%d,%d,%d,%d", &x0, &y0, &x1, &y1);
        const int st = getenv("STEP") ? atoi(getenv("STEP")) : 2;
        for (int r = y0 / 8; r < y1 / 8; r += st) {
            for (int c = x0 / 8; c < x1 / 8; c += st) {
                const size_t i = (size_t) (r * fc + c);
                printf("%4d,%-4d%2d ", m.fine[i].x, m.fine[i].y, m.smooth[i]);
            }
            printf("\n");
        }
    }
    if (getenv("FIELD")) {
        int x0, y0, x1, y1;
        sscanf(getenv("FIELD"), "%d,%d,%d,%d", &x0, &y0, &x1, &y1);
        for (int r = y0 / 16; r < y1 / 16; r++) {
            for (int c = x0 / 16; c < x1 / 16; c++) {
                const size_t i = (size_t) (r * m.cols + c);
                printf("%4d,%-4d/%3d ", m.field[0].v[i].x, m.field[0].v[i].y, m.field[0].cost[i] / 16);
            }
            printf("   |   ");
            for (int c = x0 / 16; c < x1 / 16; c++) {
                const size_t i = (size_t) (r * m.cols + c);
                printf("%4d,%-4d/%3d ", m.field[1].v[i].x, m.field[1].v[i].y, m.field[1].cost[i] / 16);
            }
            printf("\n");
        }
    }
    if (getenv("CAMX")) {   // 8x8 blocks: 255 = within 4 half pixels of the given camera vector, 0 = not
        const int cx = atoi(getenv("CAMX")), cy = atoi(getenv("CAMY"));
        std::vector<int> near;
        for (int i = 0; i < fc * fr; i++) near.push_back(std::abs(m.fine[(size_t) i].x - cx) <= 4 && std::abs(m.fine[(size_t) i].y - cy) <= 4 ? 255 : 0);
        pgm(out + "-cam.pgm", fc, fr, 4, near, 0, 255);
    }
    pgm(out + "-trust.pgm", fc, fr, 4, t, 0, 16);
    pgm(out + "-vx.pgm", fc, fr, 4, vx, -120, 120);
    pgm(out + "-vy.pgm", fc, fr, 4, vy, -120, 120);
    pgm(out + "-fx.pgm", m.cols, m.rows, 8, fx, -120, 120);
    pgm(out + "-fy.pgm", m.cols, m.rows, 8, fy, -120, 120);
    std::map<std::pair<int,int>,int> hist;
    for (int i = 0; i < m.cols * m.rows; i++) hist[{m.field[0].v[(size_t) i].x / 4, m.field[0].v[(size_t) i].y / 4}]++;
    std::vector<std::pair<int,std::pair<int,int>>> top;
    for (auto &e: hist) top.push_back({e.second, e.first});
    std::sort(top.rbegin(), top.rend());
    double ma = 0, mb = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { ma += a.p[0].row(y)[x]; mb += b.p[0].row(y)[x]; }
    printf("mean %.1f -> %.1f; forward vectors (2 px bins, of %d):", ma / w / h, mb / w / h, m.cols * m.rows);
    for (size_t i = 0; i < top.size() && i < 6; i++) printf(" (%d,%d)px x%d", top[i].second.first * 2, top[i].second.second * 2, top[i].first);
    printf("\n");
    printf("NG18-FIX5 broadcast %d agreed camera (%d,%d) half px\n", (int) eff.broadcast, m.agreedCamera.x, m.agreedCamera.y);
    printf("light pair %d strong %d far %d camera (%d,%d) half px, share %.3f\n", m.lightPair, m.strongLight, m.lightFar,
           m.camera.x, m.camera.y, m.lightShare);
    printf("scene %d made %d residual %.2f uncertain %.3f low-trust 8x8 %.3f\n", scene, ok, m.residual(), m.uncertain(), (double) low / (fc * fr));
    return 0;
}
