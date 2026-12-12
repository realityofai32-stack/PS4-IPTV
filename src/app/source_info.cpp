#include <algorithm>
#include <cmath>
#include <cstdio>

#include "source_info.h"
#include "../i18n/i18n.h"
#include "../player/tracks.h"

using i18n::tr;

namespace {

    const char *const DOT = "  \xC2\xB7  ";
    const char *const TIGHT = " \xC2\xB7 ";   // as quality::summary() joins its parts

    std::string join(const std::vector<std::string> &parts, const char *dot = DOT) {
        std::string out;
        for (const auto &p: parts) {
            if (!p.empty()) {
                out += (out.empty() ? "" : dot) + p;
            }
        }
        return out;
    }

    std::string number(double v, const char *unit) {
        char buf[48];
        snprintf(buf, sizeof(buf), v < 10 ? "%.1f %s" : "%.0f %s", v, unit);
        return buf;
    }

    std::string sizeText(int64_t bytes) {
        double gb = (double) bytes / (1024.0 * 1024 * 1024);
        return gb >= 1 ? number(gb, "GB") : number(std::ceil((double) bytes / (1024.0 * 1024)), "MB");   // i18n-exempt: units
    }

    std::string heightText(int width, int height) {
        // a cinema picture (1920x800) is a 1080p one
        int lines = width > 0 ? std::max(height, (int) std::lround(width * 9.0 / 16)) : height;
        return lines > 2000 ? "4K" : std::to_string(lines >= 1070 && lines <= 1090 ? 1080 : lines) + "p";
    }

    std::string fpsText(double fps) {
        return fps >= 47 ? std::to_string((int) std::lround(fps)) + " fps" : "";   // i18n-exempt: a unit
    }

    const char *codecOfHls(const std::string &codecs) {
        // i18n-exempt-begin: codec names
        return codecs.find("avc") != std::string::npos ? "H.264"
               : codecs.find("hvc1") != std::string::npos || codecs.find("hev1") != std::string::npos ? "HEVC"
               : codecs.find("av01") != std::string::npos ? "AV1" : "";
        // i18n-exempt-end
    }
}

namespace sourceinfo {

    std::string languageCode(const std::string &iso) {
        // i18n-exempt-begin: language codes, the same in every UI language
        static const struct {
            const char *iso;
            const char *code;
        } CODES[] = {{"tur", "TR"}, {"eng", "EN"}, {"deu", "DE"}, {"fra", "FR"}, {"spa", "ES"}, {"ita", "IT"},
                     {"rus", "RU"}, {"ara", "AR"}, {"por", "PT"}, {"pob", "PT-BR"}, {"nld", "NL"}, {"pol", "PL"},
                     {"jpn", "JA"}, {"kor", "KO"}, {"zho", "ZH"}, {"mul", "MULTI"}};
        // i18n-exempt-end
        std::string l = tracks::normalizeLanguage(iso);
        for (const auto &c: CODES) {
            if (l == c.iso) {
                return c.code;
            }
        }
        std::string up = l.empty() ? iso : l;
        for (auto &ch: up) {
            ch = (char) toupper((unsigned char) ch);
        }
        return up.substr(0, 5);
    }

    std::string trustText(streamfacts::Trust trust) {
        switch (trust) {
            case streamfacts::Trust::Measured:
                return tr("source.trust_measured");
            case streamfacts::Trust::Checked:
                return tr("source.trust_checked");
            case streamfacts::Trust::Claimed:
                return tr("source.trust_claimed");
            default:
                return "";
        }
    }

    // Mbit/s from which a stream's bitrate is worth a warning: about twice a 1080p Blu-ray's average, the range of
    // 4K remuxes (UHD Blu-ray 50 - 100)
    constexpr double HIGH_MBPS = 40;

    std::vector<Badge> badges(const std::vector<sources::StreamOption> &options, const std::vector<size_t> &order) {
        std::vector<Badge> out(order.size(), Badge::None);
        if (options.size() < 2 || order.empty()) {
            return out;
        }
        bool recommended = false;
        if (order[0] < options.size()) {
            const sources::StreamOption &o = options[order[0]];
            const quality::Advertised a = quality::parse(o.name, o.description, o.filename);
            const quality::Fit fit = quality::ps4Fit(a);
            if (a.height > 0 && (fit == quality::Fit::Good || fit == quality::Fit::Demanding)) {
                out[0] = Badge::Recommended;
                recommended = true;
            }
        }
        for (size_t r = recommended ? 1 : 0; r < order.size(); r++) {
            if (order[r] >= options.size()) {
                continue;
            }
            const sources::StreamOption &o = options[order[r]];
            const quality::Advertised a = quality::parse(o.name, o.description, o.filename);
            if (a.height >= 2160 && quality::ps4Fit(a) != quality::Fit::Unsupported) {
                out[r] = Badge::Best4K;
                break;
            }
        }
        return out;
    }

    std::string badgeText(Badge badge) {
        switch (badge) {
            case Badge::Recommended:
                return tr("source.recommended");
            case Badge::Best4K:
                return tr("source.best_4k");
            default:
                return "";
        }
    }

    Info describe(const sources::StreamOption &o, const streamchoice::Context &c, const quality::Verified *measured,
                  bool withAddon) {
        Info info;
        const quality::Advertised a = quality::parse(o.name, o.description, o.filename);
        const streamfacts::Check *check = nullptr;
        if (c.checks != nullptr) {
            auto it = c.checks->find(o.url);
            check = it == c.checks->end() ? nullptr : &it->second;
        }
        const int variant = check != nullptr && check->hls ? streamfacts::bestVariant(check->master, 0) : -1;

        // ---- the picture, from one kind of source only
        std::vector<std::string> title;
        bool h264 = false;
        quality::Fit fit = quality::ps4Fit(a);
        if (measured != nullptr) {
            info.trust = streamfacts::Trust::Measured;
            quality::Verified picture = *measured;
            picture.audioCodec.clear();
            title.push_back(quality::summary(picture));
            h264 = quality::codecLabel(measured->videoCodec) == "H.264" && measured->bitDepth <= 8
                   && measured->width <= 1920 && measured->height <= 1088;
            fit = quality::Fit::Good;   // it played here
        } else if (variant >= 0) {
            const streamfacts::HlsVariant &v = check->master.variants[(size_t) variant];
            info.trust = streamfacts::Trust::Checked;
            if (v.height > 0) {
                title.push_back(heightText(v.width, v.height));
            }
            title.push_back(codecOfHls(v.codecs));
            title.push_back(fpsText(v.fps));
            title.push_back(number((double) (v.average > 0 ? v.average : v.bandwidth) / 1e6, "Mbit/s"));   // i18n-exempt
            h264 = streamfacts::variantFit(v) == 2;
            fit = quality::Fit::Good;
        } else {
            quality::Advertised picture;
            picture.height = a.height;
            picture.videoCodec = a.videoCodec;
            picture.bitDepth = a.bitDepth;
            picture.hdr = a.hdr;
            picture.hdr10plus = a.hdr10plus;
            picture.dolbyVision = a.dolbyVision;
            picture.hlg = a.hlg;
            title.push_back(quality::summary(picture));
            title.push_back(fpsText(a.fps));
            double mbps = streamchoice::mbpsOf(o, c);
            if (mbps > 0) {
                // worked out from the size and the runtime, or named by the source itself
                bool computed = c.runtimeSeconds >= 60 && (o.videoSize > 0 || a.sizeBytes > 0
                                                            || (check != nullptr && check->size > 0));
                title.push_back((computed ? "\xE2\x89\x88 " : "") + number(mbps, "Mbit/s"));   // i18n-exempt: a unit
            }
            h264 = a.videoCodec == "H.264" && a.bitDepth < 10 && a.height <= 1080;
        }
        info.title = join(title, TIGHT);
        if (info.title.empty()) {
            info.title = tr("source.quality_unknown");
            info.trust = streamfacts::Trust::Unknown;
        } else if (info.trust == streamfacts::Trust::Unknown) {
            info.trust = streamfacts::Trust::Claimed;
        }

        // ---- what only the source can say before it plays
        std::vector<std::string> detail;
        if (withAddon) {
            detail.push_back(o.addon);
        }
        std::string audio;
        for (const auto &l: a.languages) {
            audio += (audio.empty() ? "" : "/") + languageCode(l);
        }
        if (!audio.empty()) {
            detail.push_back(tr(a.dubbed ? "source.dub" : "source.audio", {audio}));
        }
        std::vector<std::string> subs;
        auto addSub = [&subs](const std::string &l) {
            std::string code = languageCode(l);
            if (!code.empty() && std::find(subs.begin(), subs.end(), code) == subs.end() && subs.size() < 4) {
                subs.push_back(code);
            }
        };
        for (const auto &l: a.subtitleLanguages) {
            addSub(l);
        }
        for (const auto &s: o.subtitles) {
            addSub(s.lang);
        }
        if (check != nullptr) {
            for (const auto &l: check->master.subtitleLanguages) {
                addSub(l);
            }
        }
        if (!subs.empty()) {
            std::string list;
            for (const auto &s: subs) {
                list += (list.empty() ? "" : ", ") + s;
            }
            detail.push_back(tr("source.subs", {list}));
        }
        quality::Advertised sound;
        sound.audioCodec = a.audioCodec;
        sound.audioChannels = a.audioChannels;
        sound.atmos = a.atmos;
        detail.push_back(quality::summary(sound));
        const int64_t size = o.videoSize > 0 ? o.videoSize : a.sizeBytes;
        if (check == nullptr || check->size <= 0) {
            detail.push_back(size > 0 ? sizeText(size) : "");
        }
        detail.push_back(a.lowQuality ? tr("source.low_quality") : a.source);
        info.detail = join(detail);
        if (info.detail.empty()) {
            std::string line = o.description.empty() ? o.name : o.description;
            info.detail = line.substr(0, line.find('\n'));   // its own words (the list shortens them)
        }

        // ---- the server's answer and this console
        std::vector<std::string> status;
        if (check != nullptr) {
            switch (check->state) {
                case streamfacts::Check::State::Available:
                    if (streamchoice::statusClipSize(*check)) {
                        status.push_back(tr("source.status_clip_size", {sizeText(check->size)}));   // NG21
                        info.problem = true;
                        break;
                    }
                    status.push_back(tr("source.available")
                                     + (check->size > 0 ? " (" + sizeText(check->size) + ")" : ""));
                    break;
                case streamfacts::Check::State::Refused:
                    status.push_back(tr("source.refused"));
                    info.problem = true;
                    break;
                case streamfacts::Check::State::Gone:
                    status.push_back(tr("source.gone"));
                    info.problem = true;
                    break;
                default:
                    break;
            }
        }
        // NG27: a torrent: played peer to peer (its seeders as the add-on states them; few or none: a problem)
        if (o.isTorrent()) {
            if (a.seeders >= 0) {
                status.push_back(i18n::count("source.torrent_seeders", a.seeders));
                info.problem |= a.seeders == 0;
            } else {
                status.push_back(tr("source.torrent"));
            }
        }
        // NG21: a debrid add-on's cache mark
        if (a.cache > 0) {
            status.push_back(tr("source.cached"));
        } else if (a.cache < 0) {
            status.push_back(tr("source.not_cached"));
            info.problem = true;
        }
        switch (fit) {
            case quality::Fit::Uncertain:
                status.push_back(tr("quality.uncertain"));
                break;
            case quality::Fit::Unlikely:
                // NG21: Dolby Vision without an HDR10 base is not too heavy: its colours cannot be shown
                status.push_back(tr(a.dolbyVision && !a.hdr && !a.hlg && a.height < 2160 ? "quality.dv_only"
                                                                                           : "quality.unlikely"));
                break;
            case quality::Fit::Unsupported:
                status.push_back(tr("quality.unsupported"));
                info.problem = true;
                break;
            default:
                status.push_back(h264 ? tr("quality.hardware") : "");
                break;
        }
        // 1.0.0: a stream this heavy needs a fast, steady connection (a warning: it stays playable)
        if (streamchoice::mbpsOf(o, c) >= HIGH_MBPS) {
            status.push_back(tr("source.high_bitrate"));
        }
        info.status = join(status);
        return info;
    }
}
