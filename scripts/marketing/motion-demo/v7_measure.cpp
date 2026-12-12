// V7 Player 1.0.0 launch material (not product code): V7 Player's own picture measurement (restoration::measure, the
// numbers Picture Restoration decides from) averaged over every picture of a y4m file.
//   v7_measure <in.y4m>   prints: pictures, blocking (levels), flat share, grain (levels)
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "player/enhance/restoration.h"
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    std::string head;
    std::getline(in, head);
    int w = 0, h = 0;
    std::istringstream p(head);
    for (std::string t; p >> t;) {
        if (t[0] == 'W') w = std::stoi(t.substr(1));
        if (t[0] == 'H') h = std::stoi(t.substr(1));
    }
    std::vector<char> frame((size_t) w * h * 3 / 2);
    double b = 0, f = 0, g = 0;
    int n = 0;
    for (std::string tag; std::getline(in, tag) && in.read(frame.data(), (std::streamsize) frame.size());) {
        auto d = restoration::measure(reinterpret_cast<const uint8_t *>(frame.data()), w, w, h);
        if (!d.valid) continue;
        b += d.blocking; f += d.flat; g += d.grain; n++;
    }
    if (n == 0) return 1;
    printf("%d %.4f %.4f %.4f\n", n, b / n, f / n, g / n);
    return 0;
}
