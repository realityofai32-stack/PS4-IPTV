#include "season_plan.h"

#include <set>
#include <unordered_map>

namespace dl {

    SeasonStatus seasonStatus(const std::vector<Item> &items, const LiveProgress &live, const std::string &profileId,
                              const std::vector<std::string> &episodeIds) {
        std::unordered_map<std::string, const Item *> byKey;
        for (const Item &it: items) {
            byKey[it.key] = &it;
        }
        SeasonStatus s;
        std::set<std::string> seen;
        for (const std::string &id: episodeIds) {
            const std::string key = makeKey(profileId, Kind::Episode, id);
            if (id.empty() || !seen.insert(key).second) {
                continue;
            }
            s.total++;
            auto found = byKey.find(key);
            if (found == byKey.end() || found->second->state == State::Cancelled) {
                s.missing++;
                continue;
            }
            const Item &it = *found->second;
            s.doneBytes += it.key == live.key && it.state == State::Downloading ? live.bytes : it.downloadedBytes;
            if (it.state == State::Completed) {
                s.completed++;
                continue;
            }
            s.unfinished.push_back(key);
            if (it.state == State::Paused || it.state == State::Failed) {
                (it.state == State::Paused ? s.paused : s.failed)++;
                s.restartNeeded += it.problem == Problem::RestartNeeded ? 1 : 0;
            } else {
                s.running++;
                s.active.push_back(key);
            }
        }
        return s;
    }

    SeasonQueued queueSeason(DownloadManager &manager, const std::vector<Item> &episodes) {
        SeasonQueued q;
        for (const Item &ep: episodes) {
            if (ep.contentId.empty()) {
                continue;
            }
            Item existing;
            if (manager.find(ep.profileId, Kind::Episode, ep.contentId, existing)
                && existing.problem == Problem::RestartNeeded) {
                continue;
            }
            switch (manager.enqueue(ep)) {
                case DownloadManager::Enqueue::Added:
                    q.added++;
                    break;
                case DownloadManager::Enqueue::Resumed:
                    q.resumed++;
                    break;
                case DownloadManager::Enqueue::NoSpace:
                    q.noSpace = true;
                    return q;
                case DownloadManager::Enqueue::NoProfile:
                    q.noProfile = true;
                    return q;
                case DownloadManager::Enqueue::Exists:
                case DownloadManager::Enqueue::Completed:
                    break;
            }
        }
        return q;
    }
}
