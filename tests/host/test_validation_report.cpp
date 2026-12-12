// The Validation's report file (src/app/validation_report): a ZIP any computer opens, its manifest, and no provider
// host in it. tests/v7-ng7/test_report.cpp also checks the ZIP with Python's zipfile.

#include <string>

#include "check.h"
#include "../../src/app/validation_report.h"
#include "../../src/core/hash.h"

TEST(validation_report_masks_every_host) {
    using report::maskForReport;
    CHECK(maskForReport("open http://user.example.net:8080/live/a.ts ok") == "open http://[host]/live/a.ts ok");
    CHECK(maskForReport("x https://203.0.113.7/p?q=1 y hls+https://h/x") == "x https://[host]/p?q=1 y hls+https://[host]/x");
    CHECK(maskForReport("Playing: /usb0/validation-media-ng7/film.mkv") == "Playing: /usb0/validation-media-ng7/film.mkv");
    CHECK(maskForReport("a :// b and file:///data/x") == "a :// b and file:///data/x");
    CHECK(maskForReport("'http://h.example'") == "'http://[host]'");
    // NG8: NG7's report kept a source's host in a sign-in line ("auth <host>:8080: HTTP 200 ...")
    const std::vector<std::string> hosts = {report::hostOf("http://User:pw@TV.Example.net:8080/get.php?x=1"),
                                            report::hostOf("203.0.113.7:8000"), report::hostOf("https://[2001:db8::1]:443/a"),
                                            report::hostOf("")};
    CHECK(hosts[0] == "tv.example.net" && hosts[1] == "203.0.113.7" && hosts[2] == "2001:db8::1" && hosts[3].empty());
    CHECK(maskForReport("I xtream auth tv.example.NET:8080: HTTP 200, Connected", hosts)
          == "I xtream auth [host]:8080: HTTP 200, Connected");
    CHECK(maskForReport("to 203.0.113.7:8000 and http://tv.example.net/live/a.ts", hosts)
          == "to [host]:8000 and http://[host]/live/a.ts");
    CHECK(maskForReport("Playing: /usb0/validation-media-ng7/film-1080p24.mkv", hosts)
          == "Playing: /usb0/validation-media-ng7/film-1080p24.mkv");
}

TEST(validation_report_zip_layout) {
    CHECK(report::crc32("") == 0 && report::crc32("123456789") == 0xCBF43926u);
    const std::string z = report::zip({{"SUMMARY.txt", "s\n"}, {"../escape", "x"}});
    CHECK(z.compare(0, 4, "PK\x03\x04") == 0);
    CHECK(z.find("file-1") != std::string::npos && z.find("../escape") == std::string::npos);   // no path leaves the archive
    CHECK(z.find("MANIFEST.txt") != std::string::npos && z.find(hash::sha256Hex("s\n")) != std::string::npos);
    CHECK(z.compare(z.size() - 22, 4, "PK\x05\x06") == 0);   // end of central directory, no comment
    CHECK(report::tail("a\nb\nc\n", 3).find("c\n") != std::string::npos && report::tail("a\nb\nc\n", 3).find("a\n") == std::string::npos);
}
