#include "source_switch.h"

#include "../core/utf8.h"

namespace sourceswitch {

    bool listed(const iptv::Profile &p) {
        if (p.type == iptv::SourceType::Stremio) {
            return p.isStremioSource();   // never a single add-on, never a helper add-on
        }
        return true;
    }

    std::vector<Entry> entries(const std::vector<iptv::Profile> &profiles, const std::string &activeId) {
        std::vector<Entry> out;
        for (const iptv::Profile &p: profiles) {
            if (!listed(p)) {
                continue;
            }
            Entry e;
            e.id = p.id;
            e.name = p.name;
            e.type = p.type;
            e.active = !activeId.empty() && p.id == activeId;
            e.stremio = p.isStremioSource();
            e.signedIn = p.stremioSignedIn();
            out.push_back(e);
        }
        return out;
    }

    int activeIndex(const std::vector<Entry> &list) {
        for (size_t i = 0; i < list.size(); i++) {
            if (list[i].active) {
                return (int) i;
            }
        }
        return 0;
    }

    namespace {
        bool letterOrDigit(char32_t c) {
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                return true;
            }
            // Latin-1 letters and Latin Extended-A (Turkish, most European names), Greek, Cyrillic
            return (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) || (c >= 0x370 && c <= 0x3FF)
                   || (c >= 0x400 && c <= 0x4FF);
        }

        char32_t upper(char32_t c) {
            if (c >= 'a' && c <= 'z') {
                return c - 32;
            }
            if (c == 0x131) {   // ı -> I
                return 'I';
            }
            if ((c >= 0xE0 && c <= 0xFE) && c != 0xF7) {   // Latin-1 lower -> upper
                return c - 32;
            }
            if (c >= 0x100 && c <= 0x17F && (c & 1) && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F) {
                // Latin Extended-A pairs (Ğğ Şş Çç...): odd = lower in most of the block
                if (!((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E))) {
                    return c - 1;
                }
            }
            if (((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) && !(c & 1)) {
                return c - 1;   // in these runs the lower case is the even one
            }
            if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) {   // Greek
                return c - 32;
            }
            if (c >= 0x430 && c <= 0x44F) {   // Cyrillic
                return c - 32;
            }
            return c;
        }
    }

    std::string initials(const std::string &name) {
        const std::u32string text = utf8::decode(name);
        std::string out;
        int taken = 0;
        bool inWord = false;
        for (char32_t c: text) {
            if (!letterOrDigit(c)) {
                inWord = false;
                continue;
            }
            if (!inWord) {
                inWord = true;
                out += utf8::encode(upper(c));
                if (++taken == 2) {
                    break;
                }
            }
        }
        return out.empty() ? "?" : out;
    }

    std::string shortName(const std::string &name, size_t maxChars) {
        if (maxChars == 0) {
            return "";
        }
        const std::u32string text = utf8::decode(name);
        if (text.size() <= maxChars) {
            return name;
        }
        std::string out;
        size_t keep = maxChars > 1 ? maxChars - 1 : 0;
        while (keep > 0 && text[keep - 1] == ' ') {
            keep--;   // no space before the ellipsis
        }
        for (size_t i = 0; i < keep; i++) {
            out += utf8::encode(text[i]);
        }
        return out + "\xE2\x80\xA6";
    }

    Action choose(const std::vector<Entry> &list, const std::string &activeId, const std::string &id) {
        for (const Entry &e: list) {
            if (e.id == id) {
                return id == activeId ? Action::Stay : Action::Switch;
            }
        }
        return Action::Gone;
    }
}
