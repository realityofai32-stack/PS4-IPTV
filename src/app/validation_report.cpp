#include "validation_report.h"

#include <cctype>

#include "../core/hash.h"

namespace report {

    namespace {
        bool schemeChar(char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-'
                   || c == '.';
        }

        bool allowedName(const std::string &name) {
            if (name.empty() || name.size() > 120 || name[0] == '/' || name.find("..") != std::string::npos) {
                return false;
            }
            for (char c: name) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'
                      || c == '_' || c == '.' || c == '/')) {
                    return false;
                }
            }
            return true;
        }

        void le16(std::string &out, uint32_t v) {
            out.push_back((char) (v & 0xff));
            out.push_back((char) ((v >> 8) & 0xff));
        }

        void le32(std::string &out, uint32_t v) {
            le16(out, v & 0xffff);
            le16(out, v >> 16);
        }
    }

    std::string hostOf(const std::string &address) {
        size_t from = address.find("://");
        from = from == std::string::npos ? 0 : from + 3;
        size_t end = address.find_first_of("/?#", from);
        end = end == std::string::npos ? address.size() : end;
        const size_t user = address.rfind('@', end);
        if (user != std::string::npos && user >= from) {
            from = user + 1;
        }
        std::string host = address.substr(from, end - from);
        if (!host.empty() && host[0] == '[') {   // [IPv6]:port
            const size_t close = host.find(']');
            host = close == std::string::npos ? host.substr(1) : host.substr(1, close - 1);
        } else {
            host = host.substr(0, host.find(':'));
        }
        for (char &c: host) {
            c = (char) tolower((unsigned char) c);
        }
        return host;
    }

    namespace {
        std::string masked(const std::string &text, const std::vector<std::string> &hosts) {
            std::string out = text, lower = text;
            for (char &c: lower) {
                c = (char) tolower((unsigned char) c);
            }
            for (const std::string &h: hosts) {
                if (h.size() < 3) {   // too short to be told from ordinary text
                    continue;
                }
                std::string next, nextLower;
                size_t i = 0;
                for (size_t at; (at = lower.find(h, i)) != std::string::npos; i = at + h.size()) {
                    next.append(out, i, at - i);
                    next += "[host]";
                    nextLower.append(lower, i, at - i);
                    nextLower += "[host]";
                }
                next.append(out, i, std::string::npos);
                nextLower.append(lower, i, std::string::npos);
                out.swap(next);
                lower.swap(nextLower);
            }
            return out;
        }
    }

    std::string maskForReport(const std::string &text, const std::vector<std::string> &hosts) {
        if (!hosts.empty()) {
            return masked(maskForReport(text), hosts);   // URLs first: "scheme://[host]" holds no host name any more
        }
        std::string out;
        out.reserve(text.size());
        size_t i = 0;
        while (i < text.size()) {
            const size_t at = text.find("://", i);
            if (at == std::string::npos) {
                out.append(text, i, std::string::npos);
                break;
            }
            size_t s = at;
            while (s > i && schemeChar(text[s - 1])) {
                s--;
            }
            out.append(text, i, at + 3 - i);
            if (s == at) {   // "://" without a scheme: not a URL
                i = at + 3;
                continue;
            }
            size_t e = at + 3;
            while (e < text.size() && text[e] != '/' && text[e] != '?' && text[e] != '#' && text[e] != ' '
                   && text[e] != '\n' && text[e] != '"' && text[e] != '\'' && text[e] != ')' && text[e] != ']') {
                e++;
            }
            out += e > at + 3 ? "[host]" : "";
            i = e;
        }
        return out;
    }

    std::string tail(const std::string &text, size_t limit) {
        if (text.size() <= limit) {
            return text;
        }
        size_t from = text.size() - limit;
        const size_t line = text.find('\n', from);
        if (line != std::string::npos && line + 1 < text.size()) {
            from = line + 1;
        }
        return "[... " + std::to_string(from) + " earlier bytes not included ...]\n" + text.substr(from);
    }

    uint32_t crc32(const std::string &data) {
        struct Table {
            uint32_t v[256];

            Table() {
                for (uint32_t n = 0; n < 256; n++) {
                    uint32_t c = n;
                    for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    v[n] = c;
                }
            }
        };
        static const Table t;
        const uint32_t *table = t.v;
        uint32_t c = 0xffffffffu;
        for (unsigned char b: data) c = table[(c ^ b) & 0xff] ^ (c >> 8);
        return c ^ 0xffffffffu;
    }

    std::string manifest(const std::vector<File> &files) {
        std::string m = "# name, bytes, SHA-256 of every other file in this report\n";
        for (size_t n = 0; n < files.size(); n++) {
            const std::string name = allowedName(files[n].name) ? files[n].name : "file-" + std::to_string(n);
            m += name + "  " + std::to_string(files[n].data.size()) + "  " + hash::sha256Hex(files[n].data) + "\n";
        }
        return m;
    }

    std::string zip(const std::vector<File> &in, uint16_t dosTime, uint16_t dosDate) {
        // NG18-FIX3: names and pointers only (a 130 MB capture set is not copied once more)
        struct Entry {
            std::string name;
            const std::string *data;
        };
        const std::string manifestText = manifest(in);
        std::vector<Entry> files;
        files.reserve(in.size() + 1);
        size_t bytes = manifestText.size() + 22;
        for (size_t n = 0; n < in.size(); n++) {
            files.push_back({allowedName(in[n].name) ? in[n].name : "file-" + std::to_string(n), &in[n].data});
            bytes += in[n].data.size() + 2 * files.back().name.size() + 76;
        }
        files.push_back({"MANIFEST.txt", &manifestText});
        std::string out, central;
        out.reserve(bytes + 128);
        for (const Entry &e: files) {
            struct {
                const std::string &name, &data;
            } f{e.name, *e.data};
            const uint32_t offset = (uint32_t) out.size();
            const uint32_t crc = crc32(f.data), size = (uint32_t) f.data.size();
            le32(out, 0x04034b50);
            le16(out, 10);          // version needed: 1.0
            le16(out, 0);           // flags
            le16(out, 0);           // stored
            le16(out, dosTime);
            le16(out, dosDate);
            le32(out, crc);
            le32(out, size);
            le32(out, size);
            le16(out, (uint32_t) f.name.size());
            le16(out, 0);
            out += f.name;
            out += f.data;

            le32(central, 0x02014b50);
            le16(central, 20);      // made by: MS-DOS, 2.0
            le16(central, 10);
            le16(central, 0);
            le16(central, 0);
            le16(central, dosTime);
            le16(central, dosDate);
            le32(central, crc);
            le32(central, size);
            le32(central, size);
            le16(central, (uint32_t) f.name.size());
            le16(central, 0);       // extra
            le16(central, 0);       // comment
            le16(central, 0);       // disk
            le16(central, 0);       // internal attributes
            le32(central, 0);       // external attributes
            le32(central, offset);
            central += f.name;
        }
        const uint32_t centralAt = (uint32_t) out.size();
        out += central;
        le32(out, 0x06054b50);
        le16(out, 0);
        le16(out, 0);
        le16(out, (uint32_t) files.size());
        le16(out, (uint32_t) files.size());
        le32(out, (uint32_t) central.size());
        le32(out, centralAt);
        le16(out, 0);
        return out;
    }
}
