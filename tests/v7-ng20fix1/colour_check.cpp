// NG20-FIX1, PC: how close colour.cl (as its processor twin, colour_cpu.h) comes to mpv 0.34.1's own colour mapping.
//   colour_check <raw yuv420p / yuv420p10le frames> <w> <h> <depth> <frames> <hlg|pq1000|pq|p3|bt2020> [out prefix]
// The reference is the GLSL mpv generates for the case (dumped by tests/v7-ng20/shader_oracle), in double precision,
// per pixel, with the chroma handled as colour.cl does (each pixel its chroma sample, the output chroma from the mean
// R'G'B' of its four pixels, no dither), so the difference is the tables, single precision and the dither.
// Every output is compared as the console shows it (BT.709 limited -> R'G'B' 0..255, mpv's default shader): PSNR,
// p99.9 and the largest difference in 8-bit levels. Also: "relabel", the picture only described as BT.709 SDR (NG20's
// Approx), and for PQ "console HDR shader" (NG20's Hdr10: mpv's mapping for a 10000 nit peak).
// Exit 0 when colour.cl meets the limits (PSNR >= 45 dB, p99.9 <= 4, max <= 8).
// With an out prefix it writes <prefix>.ref.yuv, <prefix>.colour.yuv, <prefix>.relabel.yuv (8-bit 4:2:0, the middle
// frame) for a look.
//   colour_check <raw source frame> <w> <h> <depth> 1 <case> console=<8-bit 4:2:0 frame>
// a picture the console converted (its Validation's colour capture, the same source frame decoded here): exit 0 when it
// equals colour.cl's processor twin within the converter's own check (2 levels) and meets the limits above against
// mpv's mapping (check_console_captures.py).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "player/colour/colour_cpu.h"
#include "player/colour/colour_tables.h"
#include "colour_reference.h"

using namespace colourmap;
using namespace colourref;

int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: colour_check <raw> <w> <h> <depth> <frames> <hlg|pq1000|pq|p3|bt2020> [out prefix]\n");
        return 2;
    }
    W = atoi(argv[2]);
    H = atoi(argv[3]);
    D = atoi(argv[4]);
    const int N = atoi(argv[5]);
    const std::string cs = argv[6];
    const size_t fsz = (size_t) W * H * 3 / 2 * (D > 8 ? 2 : 1), osz = (size_t) W * H * 3 / 2;
    const std::string extra = argc > 7 ? argv[7] : "";
    std::vector<uint8_t> console;
    if (extra.rfind("console=", 0) == 0) {
        console.resize(osz);
        FILE *c = fopen(extra.c_str() + 8, "rb");
        if (!c || fread(console.data(), 1, osz, c) != osz) {
            fprintf(stderr, "cannot read the console's picture\n");
            return 1;
        }
        fclose(c);
    }
    std::vector<uint8_t> frames(fsz * N);
    FILE *fp = fopen(argv[1], "rb");
    if (!fp || fread(frames.data(), 1, frames.size(), fp) != frames.size()) {
        fprintf(stderr, "cannot read %d frames\n", N);
        return 1;
    }
    fclose(fp);

    static const double P2020[8] = {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290};
    static const double PP3[8] = {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290};
    Source s;
    s.depth = D;
    if (cs == "p3") {
        std::memcpy(s.prim, PP3, sizeof(PP3));
    } else {
        s.kr = 0.2627;
        s.kb = 0.0593;
        std::memcpy(s.prim, P2020, sizeof(P2020));
        s.trc = cs == "hlg" ? Trc::Hlg : cs.rfind("pq", 0) == 0 ? Trc::Pq : Trc::Bt1886;
        s.peak = cs == "pq1000" ? 1000.0 / 203.0 : 0;
    }
    Tables tb, shader;
    std::string error;
    if (!build(s, tb, error)) {
        fprintf(stderr, "tables: %s\n", error.c_str());
        return 1;
    }
    Source s10000 = s;
    s10000.peak = 10000.0 / 203.0;
    const bool pq = s.trc == Trc::Pq;
    if (pq) build(s10000, shader, error);

    std::vector<uint8_t> ref(osz), out(osz), rel(osz), sh(osz);
    Err eC, eRel, eSh;
    double ms = 0;
    for (int f = 0; f < N; f++) {
        const uint8_t *in = frames.data() + fsz * f;
        reference(s, tb, in, ref.data());
        Planes src, dst;
        src.base = const_cast<uint8_t *>(in);
        src.pitchY = (uint32_t) W * (D > 8 ? 2 : 1);
        src.pitchC = src.pitchY / 2;
        src.offU = (uint32_t) (src.pitchY * H);
        src.offV = src.offU + src.pitchC * (H / 2);
        dst.base = out.data();
        dst.pitchY = (uint32_t) W;
        dst.pitchC = (uint32_t) W / 2;
        dst.offU = (uint32_t) (W * H);
        dst.offV = dst.offU + (uint32_t) (W / 2 * (H / 2));
        const auto t0 = std::chrono::steady_clock::now();
        convertRows(tb.data.data(), tb.flags, src, dst, (uint32_t) W, 0, (uint32_t) H / 2);
        ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        eC.add(ref.data(), out.data());
        for (size_t i = 0; i < osz; i++)
            rel[i] = D > 8 ? (uint8_t) ((((const uint16_t *) in)[i] + (1 << (D - 9))) >> (D - 8)) : in[i];
        eRel.add(ref.data(), rel.data());
        if (pq) {
            reference(s10000, shader, in, sh.data());
            eSh.add(ref.data(), sh.data());
        }
        if (!console.empty() && f == 0) {
            int worst = 0;
            size_t at = 0;
            for (size_t i = 0; i < osz; i++) {
                const int d = std::abs((int) console[i] - (int) out[i]);
                if (d > worst) {
                    worst = d;
                    at = i;
                }
            }
            Err eConsole;
            eConsole.add(ref.data(), console.data());
            printf("console's picture against colour.cl's processor twin: largest difference %d level(s) (byte %zu)\n",
                   worst, at);
            eConsole.print("console (GPU) vs mpv");
            eRel.print("relabel (NG20 Approx)");
            const bool same = worst <= 2;
            const bool close = eConsole.psnr() >= 45 && eConsole.p999() <= 4 && eConsole.mx <= 8;
            printf("%s\n", same && close ? "OK" : "FAIL: the console's picture is not colour.cl's or not mpv's mapping");
            return same && close ? 0 : 1;
        }
        if (f == N / 2 && argc > 7 && console.empty()) {
            const std::string prefix = argv[7];
            for (auto &[name, data]: {std::pair<const char *, std::vector<uint8_t> *>{".ref.yuv", &ref},
                                      {".colour.yuv", &out}, {".relabel.yuv", &rel}}) {
                FILE *w = fopen((prefix + name).c_str(), "wb");
                fwrite(data->data(), 1, osz, w);
                fclose(w);
            }
        }
    }
    printf("%s %dx%d %d-bit, %d frame(s), against mpv 0.34.1's mapping in double precision:\n", cs.c_str(), W, H, D, N);
    eC.print("colour.cl (processor)");
    eRel.print("relabel (NG20 Approx)");
    if (pq) eSh.print("console HDR shader");
    printf("  colour.cl on the processor: %.1f ms a frame (PC, one thread; reference only)\n", ms / N);
    const bool ok = eC.psnr() >= 45 && eC.p999() <= 4 && eC.mx <= 8;
    printf("%s\n", ok ? "OK" : "FAIL: colour.cl is further from mpv's mapping than allowed");
    return ok ? 0 : 1;
}
