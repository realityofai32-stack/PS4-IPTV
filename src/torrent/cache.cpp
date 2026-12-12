#include "cache.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace torrent {
    namespace cache {

        namespace {
            std::string withSlash(const std::string &root) {
                return root.empty() || root.back() == '/' ? root : root + "/";
            }

            bool removeBelow(const std::string &path, int depth) {
                if (depth > 32) {
                    return false;
                }
                struct stat st{};
                if (lstat(path.c_str(), &st) != 0) {
                    return false;
                }
                if (!S_ISDIR(st.st_mode)) {
                    return unlink(path.c_str()) == 0;   // a file or a link (the link, never its target)
                }
                bool ok = true;
                DIR *d = opendir(path.c_str());
                if (d == nullptr) {
                    return false;
                }
                std::vector<std::string> names;
                while (dirent *e = readdir(d)) {
                    std::string n = e->d_name;
                    if (n != "." && n != "..") {
                        names.push_back(n);
                    }
                }
                closedir(d);
                for (const auto &n: names) {
                    ok &= removeBelow(path + "/" + n, depth + 1);
                }
                return rmdir(path.c_str()) == 0 && ok;
            }
        }

        bool isKey(const std::string &name) {
            if (name.size() != 40 && name.size() != 64) {
                return false;
            }
            for (char c: name) {
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                    return false;
                }
            }
            return true;
        }

        std::string dirFor(const std::string &root, const std::string &key) {
            return isKey(key) && !root.empty() ? withSlash(root) + key : "";
        }

        std::string dataDir(const std::string &root, const std::string &key) {
            std::string d = dirFor(root, key);
            return d.empty() ? "" : d + "/data";
        }

        std::string resumeFile(const std::string &root, const std::string &key) {
            std::string d = dirFor(root, key);
            return d.empty() ? "" : d + "/resume.dat";
        }

        int64_t treeBytes(const std::string &path) {
            struct stat st{};
            if (lstat(path.c_str(), &st) != 0) {
                return 0;
            }
            if (!S_ISDIR(st.st_mode)) {
                return S_ISREG(st.st_mode) ? (int64_t) st.st_blocks * 512 : 0;
            }
            int64_t total = 0;
            DIR *d = opendir(path.c_str());
            if (d == nullptr) {
                return 0;
            }
            std::vector<std::string> names;
            while (dirent *e = readdir(d)) {
                std::string n = e->d_name;
                if (n != "." && n != "..") {
                    names.push_back(n);
                }
            }
            closedir(d);
            for (const auto &n: names) {
                total += treeBytes(path + "/" + n);
            }
            return total;
        }

        std::vector<Entry> list(const std::string &root) {
            std::vector<Entry> out;
            DIR *d = opendir(root.c_str());
            if (d == nullptr) {
                return out;
            }
            std::vector<std::string> names;
            while (dirent *e = readdir(d)) {
                if (isKey(e->d_name)) {
                    names.emplace_back(e->d_name);
                }
            }
            closedir(d);
            std::sort(names.begin(), names.end());
            for (const auto &n: names) {
                std::string dir = withSlash(root) + n;
                struct stat st{};
                if (lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
                    continue;
                }
                Entry e;
                e.key = n;
                e.bytes = treeBytes(dir);
                e.lastUsed = (int64_t) st.st_mtime;
                struct stat used{};
                if (lstat((dir + "/used").c_str(), &used) == 0) {
                    e.lastUsed = (int64_t) used.st_mtime;
                }
                out.push_back(e);
            }
            return out;
        }

        void touch(const std::string &root, const std::string &key) {
            std::string d = dirFor(root, key);
            if (d.empty()) {
                return;
            }
            mkdir(withSlash(root).c_str(), 0755);
            mkdir(d.c_str(), 0755);
            if (FILE *f = std::fopen((d + "/used").c_str(), "wb")) {
                std::fprintf(f, "%lld\n", (long long) std::time(nullptr));
                std::fclose(f);
            }
        }

        bool removeTree(const std::string &root, const std::string &key) {
            std::string d = dirFor(root, key);
            if (d.empty()) {
                return false;
            }
            struct stat st{};
            if (lstat(d.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
                return false;   // not there, or a link named like a hash: never followed
            }
            return removeBelow(d, 0);
        }

        std::vector<std::string> evictionOrder(const std::vector<Entry> &entries, int64_t limit, int64_t need,
                                               const std::set<std::string> &keep) {
            std::vector<std::string> out;
            int64_t total = need;
            std::vector<const Entry *> removable;
            for (const auto &e: entries) {
                total += e.bytes;
                if (keep.count(e.key) == 0) {
                    removable.push_back(&e);
                }
            }
            std::stable_sort(removable.begin(), removable.end(), [](const Entry *a, const Entry *b) {
                return a->lastUsed < b->lastUsed;
            });
            for (const Entry *e: removable) {
                if (total <= limit) {
                    break;
                }
                out.push_back(e->key);
                total -= e->bytes;
            }
            return out;
        }
    }
}
