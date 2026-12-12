#include <cerrno>
#include <cstdio>
#include <map>

#include "torrent_download.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../player/subtitle_files.h"
#include "../torrent/cache.h"
#include "../torrent/engine.h"
#include "../torrent/magnet.h"

namespace torrentdl {

    namespace {
        const char *TAG = "downloads";

        std::string baseName(const std::string &path) {
            size_t slash = path.find_last_of('/');
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        std::string dirName(const std::string &path) {
            size_t slash = path.find_last_of('/');
            return slash == std::string::npos ? "." : path.substr(0, slash);
        }

        std::string extensionOf(const std::string &name) {
            size_t dot = name.rfind('.');
            std::string ext = dot == std::string::npos ? "" : name.substr(dot + 1);
            for (char &c: ext) {
                c = (char) (c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            }
            return ext;
        }

        // the language a subtitle file's name says: a dot tag ("Film.tr.srt"), else one of its words
        // ("2_English.srt", "Turkish.srt")
        std::string languageOf(const std::string &name) {
            std::string lang = subfiles::languageOfName(name);
            if (!lang.empty()) {
                return lang;
            }
            std::string stem = name.substr(0, name.rfind('.'));
            std::string word;
            for (size_t i = 0; i <= stem.size(); i++) {
                char ch = i < stem.size() ? stem[i] : ' ';
                if (ch == '_' || ch == ' ' || ch == '-' || ch == '.' || ch == '[' || ch == ']' || ch == '(' || ch == ')') {
                    if (!word.empty() && lang.empty()) {
                        lang = subfiles::languageOfTag(word);
                    }
                    word.clear();
                } else {
                    word += ch;
                }
            }
            return lang;
        }

        dl::TorrentResult ended(dl::TorrentResult::End end, dl::Problem problem, const torrent::Progress &p) {
            dl::TorrentResult r;
            r.end = end;
            r.problem = problem;
            r.done = p.fileDone;
            r.total = p.fileSize > 0 ? p.fileSize : -1;
            return r;
        }
    }

    std::vector<std::string> sidecarNames(const std::string &finalPath, const std::vector<std::string> &subtitleFiles) {
        std::string name = baseName(finalPath);
        std::string stem = name.substr(0, name.rfind('.'));
        std::vector<std::string> out;
        std::map<std::string, int> used;
        for (const auto &f: subtitleFiles) {
            std::string ext = extensionOf(baseName(f));
            std::string lang = languageOf(baseName(f));
            int n = ++used[lang];
            std::string tag = lang.empty() ? std::to_string(n) : n == 1 ? lang : lang + "." + std::to_string(n);
            out.push_back(stem + "." + tag + "." + (ext.empty() ? "srt" : ext));
        }
        return out;
    }

    int sweepOrphans(const std::string &root, const std::vector<std::string> &hashes) {
        int removed = 0;
        for (const auto &e: torrent::cache::list(root)) {
            bool known = false;
            for (const auto &h: hashes) {
                known |= h == e.key;
            }
            if (!known && torrent::cache::removeTree(root, e.key)) {
                removed++;
                LOG_I(TAG, "orphan torrent folder removed (%lld MB)", (long long) (e.bytes >> 20));
            }
        }
        return removed;
    }

    dl::TorrentResult run(torrent::Engine &engine, const std::string &root, const dl::TorrentJob &job,
                          const std::string &finalPath, std::function<double()> clock,
                          std::function<void(double)> sleep, const Limits &limits) {
        torrent::Progress none;
        torrent::Ref ref;
        if (!torrent::parseMagnet(job.item.torrent, ref) || !ref.valid()) {
            LOG_W(TAG, "%s: not a torrent address", job.item.fileName.c_str());
            return ended(dl::TorrentResult::End::Fail, dl::Problem::TorrentInvalid, none);
        }
        torrent::Want want;
        want.fileIdx = job.item.torrentFile;
        want.filename = job.item.torrentName;
        if (job.item.kind == dl::Kind::Episode) {
            want.season = job.item.season;
            want.episode = job.item.episode;
        }
        torrent::OpenOptions options;
        options.root = root;
        options.wholeFile = true;
        std::string error;
        std::shared_ptr<torrent::Stream> s = engine.open(ref, want, error, options);
        if (!s) {
            LOG_W(TAG, "%s: the torrent engine could not start: %s", job.item.fileName.c_str(), error.c_str());
            return ended(dl::TorrentResult::End::Retry, dl::Problem::Network, none);
        }
        LOG_I(TAG, "%s: torrent download from %lld bytes", job.item.fileName.c_str(), (long long) job.item.downloadedBytes);
        double progressAt = clock();
        int64_t lastDone = -1;
        torrent::Progress p;
        while (true) {
            p = s->progress();
            if (p.fileDone != lastDone) {
                lastDone = p.fileDone;
                progressAt = clock();
                if (job.progress) {
                    job.progress(p.fileDone, p.fileSize > 0 ? p.fileSize : -1, (double) p.downBps);
                }
            } else if (job.progress && p.downBps > 0) {
                job.progress(p.fileDone, p.fileSize > 0 ? p.fileSize : -1, (double) p.downBps);
            }
            if (job.cancel && job.cancel->load()) {
                s->close();   // resume data written: the next run goes on from here
                return ended(dl::TorrentResult::End::Stopped, dl::Problem::None, p);
            }
            if (p.phase == torrent::Phase::Failed) {
                s->close();
                LOG_W(TAG, "%s: torrent error %d (%s)", job.item.fileName.c_str(), (int) p.error, p.detail.c_str());
                switch (p.error) {
                    case torrent::Error::NoVideo:
                    case torrent::Error::EpisodeMissing:
                    case torrent::Error::BadTorrent:
                        return ended(dl::TorrentResult::End::Fail, dl::Problem::TorrentInvalid, p);
                    case torrent::Error::DiskFull:
                        return ended(dl::TorrentResult::End::Fail, dl::Problem::NoSpace, p);
                    case torrent::Error::Storage:
                        return ended(dl::TorrentResult::End::Fail, dl::Problem::Storage, p);
                    default:
                        return ended(dl::TorrentResult::End::Retry, dl::Problem::Network, p);
                }
            }
            if (p.fileSize > 0 && p.fileDone >= p.fileSize) {
                break;
            }
            if (p.secondsWithoutPeers > limits.noPeersSeconds || clock() - progressAt > limits.noDataSeconds) {
                s->close();
                LOG_W(TAG, "%s: no data from the torrent (%d peers, %.0f s without any)", job.item.fileName.c_str(),
                      p.peers, p.secondsWithoutPeers);
                return ended(dl::TorrentResult::End::Retry, dl::Problem::NoPeers, p);
            }
            sleep(limits.tick);
        }

        // complete: the file out of the torrent's folder, its subtitle files beside the final file, the folder removed
        std::string file = s->filePath();
        std::vector<std::string> subs = s->subtitleFiles();
        s->close();
        fs::removeFile(job.partPath);
        if (file.empty() || std::rename(file.c_str(), job.partPath.c_str()) != 0) {
            int e = errno;
            LOG_E(TAG, "%s: the finished file could not be moved: errno %d", job.item.fileName.c_str(), e);
            return ended(dl::TorrentResult::End::Fail, dl::Problem::Storage, p);
        }
        std::vector<std::string> names = sidecarNames(finalPath, subs);
        fs::ensureDir(dirName(finalPath));
        for (size_t i = 0; i < subs.size() && i < names.size(); i++) {
            std::string to = fs::join(dirName(finalPath), names[i]);
            fs::removeFile(to);
            if (std::rename(subs[i].c_str(), to.c_str()) != 0) {
                LOG_W(TAG, "%s: a subtitle file could not be kept: errno %d", job.item.fileName.c_str(), errno);
            }
        }
        engine.discard(ref, root);
        LOG_I(TAG, "%s: torrent download complete (%lld bytes, %zu subtitle files)", job.item.fileName.c_str(),
              (long long) p.fileSize, subs.size());
        return ended(dl::TorrentResult::End::Completed, dl::Problem::None, p);
    }
}
