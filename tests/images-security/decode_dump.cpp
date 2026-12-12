// 1.0.0: decodes every image named on the command line with V7's decoder (src/images/image_decode.cpp) and prints
// its size and a 64-bit FNV-1a hash of its RGBA pixels, or the refusal. tests/images-security/check.sh builds it once
// with libcross2d's stb_image v2.23 and once with third_party/stb's v2.34 and compares the two outputs.
// With DUMP_RAW_DIR set, each decoded image's RGBA pixels are also written there (<file name>.rgba).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include "images/image_decode.h"

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        std::ifstream f(argv[i], std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        images::Image img;
        std::string err;
        if (images::decode(s.str(), img, &err)) {
            uint64_t h = 1469598103934665603ull;
            for (unsigned char c: img.rgba) {
                h = (h ^ c) * 1099511628211ull;
            }
            std::printf("%s\t%dx%d\t%016llx\n", argv[i], img.w, img.h, (unsigned long long) h);
            if (const char *dir = std::getenv("DUMP_RAW_DIR")) {
                std::string name = argv[i];
                name = name.substr(name.find_last_of('/') + 1);
                std::ofstream(std::string(dir) + "/" + name + ".rgba", std::ios::binary)
                        .write((const char *) img.rgba.data(), (std::streamsize) img.rgba.size());
            }
        } else {
            std::printf("%s\trefused\n", argv[i]);
        }
    }
    return 0;
}
