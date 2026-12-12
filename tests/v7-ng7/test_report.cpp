// The Validation report: ZIP layout (checked again with Python's zipfile by check_report.sh), CRC-32, masking.
#include <cstdio>
#include <cstdlib>
#include <string>
#include "../../src/app/validation_report.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(int argc, char **argv) {
    using namespace report;
    REQUIRE(crc32("") == 0 && crc32("123456789") == 0xCBF43926u);
    REQUIRE(maskForReport("open http://user.example.net:8080/live/a.ts ok") == "open http://[host]/live/a.ts ok");
    REQUIRE(maskForReport("x https://203.0.113.7/p?q=1 y hls+https://h/x") == "x https://[host]/p?q=1 y hls+https://[host]/x");
    REQUIRE(maskForReport("Playing: /usb0/validation-media-ng7/film.mkv") == "Playing: /usb0/validation-media-ng7/film.mkv");
    REQUIRE(maskForReport("a :// b and file:///data/x") == "a :// b and file:///data/x");
    REQUIRE(maskForReport("'http://h.example'") == "'http://[host]'");
    REQUIRE(tail("one\ntwo\nthree\n", 100) == "one\ntwo\nthree\n");
    REQUIRE(tail("one\ntwo\nthree\n", 8).find("three\n") != std::string::npos && tail("one\ntwo\nthree\n", 8).find("one") == std::string::npos);
    std::string big(70000, 'x');
    big[1000] = '\0';
    const std::string z = zip({{"SUMMARY.txt", "summary\n"}, {"logs/log.txt", big}, {"../bad", "b"}, {"results.json", "{}"}});
    REQUIRE(z.size() > big.size());
    REQUIRE(manifest({{"a", "abc"}}) == std::string("# name, bytes, SHA-256 of every other file in this report\n") +
            "a  3  BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD\n");
    if (argc > 1) {
        FILE *f = fopen(argv[1], "wb");
        REQUIRE(f && fwrite(z.data(), 1, z.size(), f) == z.size() && fclose(f) == 0);
    }
    printf("PASS report: zip %zu bytes, CRC-32, masking, tail, manifest\n", z.size());
}
