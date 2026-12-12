#include <algorithm>

#include "stream_choice.h"
#include "../torrent/magnet.h"
#include "../iptv/stream_quality.h"

namespace streamchoice {

    std::string keyOf(const sources::StreamOption &o) {
        return quality::streamKey(o.name, o.description, o.filename);
    }

    std::string pickKey(const sources::StreamOption &o) {
        return o.addonId + "\x1F" + keyOf(o);
    }

    Remembered remember(const sources::StreamOption &o, bool manual, int64_t now) {
        Remembered r;
        r.addon = o.addonId;
        r.key = keyOf(o);
        r.bingeGroup = o.bingeGroup;
        r.torrent = o.isTorrent() ? torrent::torrentKey(o.torrent) : "";
        r.manual = manual;
        r.at = now;
        return r;
    }

    std::vector<size_t> keepBalanced(const std::vector<sources::StreamOption> &options, size_t cap) {
        std::vector<size_t> kept;
        if (options.size() <= cap) {
            for (size_t i = 0; i < options.size(); i++) kept.push_back(i);
            return kept;
        }
        enum { FHD, UHD, HD, SD, UNKNOWN, CLASSES };          // a round takes them in this order
        static const size_t SHARE[CLASSES] = {3, 2, 2, 1, 1};
        std::vector<size_t> byClass[CLASSES];
        for (size_t i = 0; i < options.size(); i++) {
            const int h = quality::parse(options[i].name, options[i].description, options[i].filename).height;
            byClass[h >= 1440 ? UHD : h >= 1000 ? FHD : h >= 700 ? HD : h > 0 ? SD : UNKNOWN].push_back(i);
        }
        size_t next[CLASSES] = {};
        while (kept.size() < cap) {
            const size_t before = kept.size();
            for (int c = 0; c < CLASSES; c++) {
                for (size_t k = 0; k < SHARE[c] && next[c] < byClass[c].size() && kept.size() < cap; k++) {
                    kept.push_back(byClass[c][next[c]++]);
                }
            }
            if (kept.size() == before) {
                break;
            }
        }
        std::sort(kept.begin(), kept.end());
        return kept;
    }

    void merge(std::vector<sources::StreamOption> &all, const std::vector<sources::StreamOption> &found) {
        for (const auto &o: found) {
            bool known = false;
            for (auto &a: all) {
                if (a.url == o.url) {
                    known = true;
                    // NG27: the same torrent file from another add-on: its trackers and peers count too
                    for (const auto &t: o.torrent.trackers) {
                        torrent::addTracker(a.torrent, t);
                    }
                    for (const auto &p: o.torrent.peers) {
                        if (a.torrent.peers.size() < torrent::MAX_PEERS
                            && std::find(a.torrent.peers.begin(), a.torrent.peers.end(), p) == a.torrent.peers.end()) {
                            a.torrent.peers.push_back(p);
                        }
                    }
                }
            }
            if (!known) {
                all.push_back(o);
            }
        }
        if (all.size() > MAX_OPTIONS) {   // 1.0.0: a share of each resolution, not the first ones
            std::vector<sources::StreamOption> kept;
            for (size_t i: keepBalanced(all, MAX_OPTIONS)) {
                kept.push_back(std::move(all[i]));
            }
            all = std::move(kept);
        }
    }

    void Reliability::failed(const std::string &addonId) {
        int &n = failures[addonId];
        n = std::min(n + 1, 3);
    }

    void Reliability::played(const std::string &addonId) {
        auto it = failures.find(addonId);
        if (it != failures.end() && --it->second <= 0) {
            failures.erase(it);
        }
    }

    double Reliability::penalty(const std::string &addonId) const {
        auto it = failures.find(addonId);
        return it == failures.end() ? 0 : it->second * 1.5;
    }

    void Reliability::stalled(double mbps, double now) {
        if (mbps >= 0.3 && (limitMbps(now) <= 0 || mbps < limit)) {
            limit = mbps;
            limitAt = now;
        }
    }

    double Reliability::limitMbps(double now) const {
        return limit > 0 && now - limitAt <= NETWORK_MEMORY ? limit : 0;
    }

    bool Relinks::allow(bool linkLost, double playedSeconds) {
        if (!linkLost || playedSeconds < RELINK_AFTER || used >= MAX_RELINKS) {
            return false;
        }
        used++;
        return true;
    }

    namespace {
        const streamfacts::Check *checkFor(const sources::StreamOption &o, const Context &c) {
            if (c.checks == nullptr) {
                return nullptr;
            }
            auto it = c.checks->find(o.url);
            return it == c.checks->end() ? nullptr : &it->second;
        }
    }

    double mbpsOf(const sources::StreamOption &o, const Context &c) {
        const streamfacts::Check *check = checkFor(o, c);
        if (check != nullptr && check->hls) {
            int best = streamfacts::bestVariant(check->master, 0);
            if (best >= 0) {
                const streamfacts::HlsVariant &v = check->master.variants[(size_t) best];
                return (double) (v.average > 0 ? v.average : v.bandwidth) / 1e6;
            }
        }
        return quality::estimateMbps(quality::parse(o.name, o.description, o.filename),
                                     check != nullptr && check->size > 0 ? check->size : o.videoSize, c.runtimeSeconds);
    }

    double torrentPenalty(const sources::StreamOption &o, const quality::Advertised &a) {
        if (!o.isTorrent()) {
            return 0;
        }
        // a direct link of the same quality first: a torrent needs peers and takes longer to start
        double p = 6;
        if (a.seeders < 0) {
            p += 4;
        } else if (a.seeders == 0) {
            p += 30;   // nobody has the whole file (as stated; often stale): just above a debrid link that is not
                       // cached (-40: that one only plays the service's "downloading" clip)
        } else if (a.seeders < 5) {
            p += 15;
        } else if (a.seeders < 20) {
            p += 3;
        }
        return p;
    }

    std::vector<size_t> order(const std::vector<sources::StreamOption> &options, const Context &c) {
        std::vector<quality::Advertised> advertised;
        quality::RankOptions r;
        r.audioLanguage = c.audioLanguage;
        r.subtitleLanguage = c.subtitleLanguage;
        r.preference = c.preference;
        r.limitMbps = c.reliability != nullptr ? c.reliability->limitMbps(c.now) : 0;
        for (const auto &o: options) {
            advertised.push_back(quality::parse(o.name, o.description, o.filename));
            std::vector<std::string> langs;
            for (const auto &s: o.subtitles) {
                langs.push_back(s.lang);
            }
            r.attached.push_back(std::move(langs));
            r.mbps.push_back(mbpsOf(o, c));
            double penalty = c.reliability != nullptr ? c.reliability->penalty(o.addonId) : 0;
            penalty += torrentPenalty(o, advertised.back());
            if (o.countryLimited) {
                penalty += 4;   // NG27: the add-on says only some countries may open it (this one may not be one)
            }
            const streamfacts::Check *check = checkFor(o, c);
            if (check != nullptr && (check->state == streamfacts::Check::State::Gone
                                     || check->state == streamfacts::Check::State::Refused || statusClipSize(*check))) {
                penalty += 300;   // below everything that may play (NG21: an add-on's status clip as well)
            }
            r.penalties.push_back(penalty);
        }
        return quality::rank(advertised, r);
    }

    std::set<size_t> triedOptions(const std::vector<sources::StreamOption> &options,
                                  const std::set<std::string> &urls, const std::set<std::string> &keys) {
        std::map<std::string, int> count;
        for (const auto &o: options) {
            count[pickKey(o)]++;
        }
        std::set<size_t> out;
        for (size_t i = 0; i < options.size(); i++) {
            std::string key = pickKey(options[i]);
            if (urls.count(options[i].url) > 0 || (keys.count(key) > 0 && count[key] == 1)) {
                out.insert(i);
            }
        }
        return out;
    }

    namespace {
        bool sameStream(const sources::StreamOption &o, const Remembered &r) {
            return !r.key.empty() && o.addonId == r.addon && keyOf(o) == r.key;
        }
    }

    bool hasRemembered(const std::vector<sources::StreamOption> &options, const Remembered *item) {
        if (item == nullptr) {
            return false;
        }
        for (const auto &o: options) {
            if (sameStream(o, *item)) {
                return true;
            }
        }
        return false;
    }

    size_t choose(const std::vector<sources::StreamOption> &options, const std::vector<size_t> &order,
                  const Remembered *item, const Remembered *series) {
        if (options.empty()) {
            return 0;
        }
        if (item != nullptr) {
            for (size_t i = 0; i < options.size(); i++) {
                if (sameStream(options[i], *item)) {
                    return i;
                }
            }
        }
        if (series != nullptr && !series->bingeGroup.empty()) {
            // the best of that release, in the automatic order
            for (size_t i: order) {
                if (i < options.size() && options[i].addonId == series->addon
                    && options[i].bingeGroup == series->bingeGroup) {
                    return i;
                }
            }
        }
        if (series != nullptr && !series->torrent.empty()) {
            // NG27: the same season pack (its torrent is already there, often with the episode's data); any add-on
            for (size_t i: order) {
                if (i < options.size() && options[i].isTorrent() && torrent::torrentKey(options[i].torrent) == series->torrent) {
                    return i;
                }
            }
        }
        return order.empty() || order[0] >= options.size() ? 0 : order[0];
    }

    size_t nextFallback(const std::vector<size_t> &order, const std::set<size_t> &tried, size_t count) {
        for (size_t i: order) {
            if (i < count && tried.count(i) == 0) {
                return i;
            }
        }
        return count;
    }

    bool readyToStart(bool allAnswered, size_t playable, bool rememberedFound, double sinceFirstPlayable) {
        if (allAnswered || rememberedFound) {
            return true;
        }
        return playable > 0 && sinceFirstPlayable >= START_GRACE;
    }

    bool statusClipSize(const streamfacts::Check &check) {
        return check.state == streamfacts::Check::State::Available && !check.hls && check.size > 0
               && check.size < STATUS_CLIP_BYTES;
    }

    bool statusClipLength(double durationSeconds, double runtimeSeconds) {
        if (durationSeconds <= 0) {
            return false;   // not known yet (or a live stream)
        }
        // an unknown runtime: only clearly short ones (a title's own runtime makes the longer limit safe)
        return runtimeSeconds <= 0 ? durationSeconds < STATUS_CLIP_SECONDS / 2
                                   : runtimeSeconds >= 600 && durationSeconds < STATUS_CLIP_SECONDS;
    }
}
