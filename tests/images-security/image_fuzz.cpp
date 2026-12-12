// 1.0.0 security check (first written for R100): V7's image decoder (src/images/image_decode.cpp: stb_image for PNG,
// JPEG, GIF and BMP; libwebp for WebP) fed mutated images, built with AddressSanitizer + UndefinedBehaviorSanitizer by
// tests/images-security/check.sh. Posters, logos and backdrops come from providers and add-ons, so these bytes are
// untrusted. A deterministic mutation fuzzer (no libFuzzer on this compiler): bit flips, byte overwrites with
// boundary values, truncation, insertion and duplication of runs, applied to valid seed images of every format.
// Any memory error or undefined behaviour stops the run (sanitizers abort); otherwise the summary counts how many
// mutants decoded and how many were refused.
//
// usage: image_fuzz <seed dir> <iterations> [rng seed]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "images/image_decode.h"

namespace {
    std::string readFile(const std::string &path) {
        std::ifstream f(path, std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    std::string mutate(const std::string &in, std::mt19937_64 &rng) {
        std::string s = in;
        const int edits = 1 + (int) (rng() % 8);
        static const uint8_t special[] = {0x00, 0x01, 0x7f, 0x80, 0xfe, 0xff};
        for (int e = 0; e < edits && !s.empty(); e++) {
            const size_t at = rng() % s.size();
            switch (rng() % 7) {
                case 0:
                    s[at] = (char) (s[at] ^ (1u << (rng() % 8)));
                    break;
                case 1:
                    s[at] = (char) special[rng() % sizeof(special)];
                    break;
                case 2:
                    s[at] = (char) (rng() & 0xff);
                    break;
                case 3:   // truncate
                    s.resize(at);
                    break;
                case 4: {  // insert random bytes
                    std::string add(1 + rng() % 16, '\0');
                    for (char &c : add) {
                        c = (char) (rng() & 0xff);
                    }
                    s.insert(at, add);
                    break;
                }
                case 5: {  // duplicate a run (repeated chunks, frames, segments)
                    const size_t len = 1 + rng() % std::min<size_t>(64, s.size() - at);
                    s.insert(at, s.substr(at, len));
                    break;
                }
                default: {  // a 16- or 32-bit field set to a boundary value (sizes, counts, offsets)
                    if (at + 4 <= s.size()) {
                        const uint32_t v[] = {0, 1, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000u, 0xffffffffu};
                        const uint32_t x = v[rng() % 8];
                        if (rng() & 1) {
                            s[at] = (char) (x >> 24); s[at + 1] = (char) (x >> 16); s[at + 2] = (char) (x >> 8); s[at + 3] = (char) x;
                        } else {
                            s[at] = (char) x; s[at + 1] = (char) (x >> 8);
                        }
                    }
                    break;
                }
            }
        }
        return s;
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: image_fuzz <seed dir> <iterations> [rng seed]\n");
        return 2;
    }
    std::vector<std::pair<std::string, std::string>> seeds;
    if (DIR *d = opendir(argv[1])) {
        while (dirent *e = readdir(d)) {
            if (e->d_name[0] != '.') {
                seeds.emplace_back(e->d_name, readFile(std::string(argv[1]) + "/" + e->d_name));
            }
        }
        closedir(d);
    }
    if (seeds.empty()) {
        std::fprintf(stderr, "no seeds in %s\n", argv[1]);
        return 2;
    }
    const long iterations = std::atol(argv[2]);
    std::mt19937_64 rng(argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 20261210ull);
    long decoded = 0, refused = 0, seedOk = 0;
    for (auto &s : seeds) {
        images::Image img;
        std::string err;
        if (images::decode(s.second, img, &err) && img.valid()) {
            seedOk++;
        } else {
            std::fprintf(stderr, "seed %s does not decode: %s\n", s.first.c_str(), err.c_str());
            return 1;
        }
    }
    for (long i = 0; i < iterations; i++) {
        const auto &seed = seeds[(size_t) (rng() % seeds.size())];
        const std::string m = mutate(seed.second, rng);
        images::Image img;
        std::string err;
        if (images::decode(m, img, &err, 1024)) {
            if (!img.valid()) {
                std::fprintf(stderr, "iteration %ld (%s): decode() succeeded with an invalid image\n", i, seed.first.c_str());
                return 1;
            }
            decoded++;
        } else {
            refused++;
        }
    }
    std::printf("image fuzz: %zu seeds (%ld decode), %ld mutants: %ld decoded, %ld refused, no memory error\n",
                seeds.size(), seedOk, iterations, decoded, refused);
    return 0;
}
