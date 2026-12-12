// The Validation's one report file: V7-<checkpoint>-Validation-Report.zip (screens/console_test_screen.cpp).
//
// A plain ZIP (stored, CRC-32) that any computer opens. Every text in it went through redact::apply() when it was
// logged; on top of that, maskForReport() cuts every URL to "scheme://[host]" and replaces the host names of the
// user's sources wherever they stand alone (NG8: NG7's report kept one in a sign-in line), so no provider address
// leaves the console. MANIFEST.txt lists each file's size and SHA-256; the screen reads the written file back and compares it
// before it says the export worked. Nothing on the console is deleted by an export.

#ifndef PS4IPTV_APP_VALIDATION_REPORT_H
#define PS4IPTV_APP_VALIDATION_REPORT_H

#include <cstdint>
#include <string>
#include <vector>

namespace report {

    struct File {
        std::string name;   // in the archive: letters, digits, '-', '_', '.', '/' only
        std::string data;
    };

    // Every "scheme://host[:port]/..." becomes "scheme://[host]/...": the path stays (it never carries
    // credentials after redact::apply), the host and port do not. Local paths are left alone.
    // hosts: names that become "[host]" anywhere (any case), e.g. from hostOf() of every source's address.
    std::string maskForReport(const std::string &text, const std::vector<std::string> &hosts = {});

    // The host name of an address ("http://user@Example.net:8080/x" -> "example.net"; "example.net:80" too), "" if
    // there is none.
    std::string hostOf(const std::string &address);

    // The text's last `limit` bytes, from the start of a line (logs are bounded in the report).
    std::string tail(const std::string &text, size_t limit);

    uint32_t crc32(const std::string &data);

    // A ZIP with these files, uncompressed, plus MANIFEST.txt (name, bytes, SHA-256 of each). Names that are not
    // allowed are replaced by "file-<n>". `dosTime`/`dosDate`: the entries' time stamp (MS-DOS format).
    std::string zip(const std::vector<File> &files, uint16_t dosTime = 0, uint16_t dosDate = (1 << 5) | 1);

    // The manifest zip() adds (also for tests)
    std::string manifest(const std::vector<File> &files);
}

#endif // PS4IPTV_APP_VALIDATION_REPORT_H
