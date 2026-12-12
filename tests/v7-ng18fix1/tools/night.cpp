// NG18-FIX1: a night version of a real camera master: the exposure lowered (luma (Y - 16) * k + 16, colour
// (C - 128) * k + 128) with a fixed per-pixel dither of +-0.5 level, so the lowering adds no banding of its own. The
// camera's texture and noise stay real (scaled with the light).   night <in.yuv> <out.yuv> <W> <H> <k>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

int main(int argc, char **argv) {
    if (argc != 6) return 2;
    const int W = atoi(argv[3]), H = atoi(argv[4]);
    const double k = atof(argv[5]);
    const size_t size = (size_t) W * H * 3 / 2;
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    if (!in || !out) return 1;
    std::vector<unsigned char> f(size);
    std::vector<float> dither(size);
    std::mt19937 rng(18);
    std::uniform_real_distribution<float> u(-0.5f, 0.5f);
    for (auto &d: dither) d = u(rng);
    while (fread(f.data(), 1, size, in) == size) {
        for (size_t i = 0; i < size; i++) {
            const double base = i < (size_t) W * H ? 16 : 128;
            f[i] = (unsigned char) std::lround(std::fmin(255, std::fmax(0, base + (f[i] - base) * k + dither[i])));
        }
        fwrite(f.data(), 1, size, out);
    }
    fclose(out);
    return 0;
}
