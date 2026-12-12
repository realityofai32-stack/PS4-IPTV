// NG26-FIX2 (subtitle_font_cache.h): the default subtitle font kept in memory for FreeType.

#include "subtitle_font_cache.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>

#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"

namespace subfontcache {

    namespace {
        std::atomic<const Font *> g_font{nullptr};
        std::atomic<const Folder *> g_folder{nullptr};
        std::mutex g_loading;   // one reader at a time; find() never takes it
    }

    std::string normalize(const std::string &path) {
        std::string out;
        out.reserve(path.size());
        for (size_t i = 0; i < path.size(); i++) {
            const char c = path[i];
            if (c == '/' && !out.empty() && out.back() == '/') {
                continue;   // "//"
            }
            if (c == '.' && !out.empty() && out.back() == '/' && (i + 1 == path.size() || path[i + 1] == '/')) {
                i++;        // "/./" (or a final "/.")
                continue;
            }
            out += c;
        }
        while (out.size() > 1 && out.back() == '/') {
            out.pop_back();
        }
        return out;
    }

    bool preload(const std::string &path, size_t maxBytes, std::string *error) {
        std::lock_guard<std::mutex> lock(g_loading);
        if (g_font.load(std::memory_order_acquire) != nullptr) {
            return true;
        }
        std::string bytes, err;
        const int64_t size = fs::fileSize(path);
        if (size <= 0 || (uint64_t) size > maxBytes) {
            err = size <= 0 ? "no font file" : "the font file is larger than expected";
        } else if (!fs::readFile(path, bytes, maxBytes, &err) || (int64_t) bytes.size() != size) {
            if (err.empty()) err = "short read";
        }
        if (!err.empty()) {
            if (error != nullptr) *error = err;
            return false;
        }
        // kept until the app ends (FreeType reads it for as long as a face made of it lives)
        auto *data = new unsigned char[bytes.size()];
        std::copy(bytes.begin(), bytes.end(), data);
        auto *font = new Font();
        font->path = normalize(path);
        font->data = data;
        font->size = bytes.size();
        g_font.store(font, std::memory_order_release);
        return true;
    }

    bool preloadFolder(const std::string &dir, size_t maxBytesEach, size_t maxTotal, std::string *error) {
        std::lock_guard<std::mutex> lock(g_loading);
        if (g_folder.load(std::memory_order_acquire) != nullptr) {
            return true;
        }
        const auto fail = [error](const std::string &why) {
            if (error != nullptr) *error = why;
            return false;
        };
        if (!fs::isDir(dir)) {
            return fail("no fonts folder");
        }
        std::vector<fs::Entry> entries = fs::listDir(dir);
        std::sort(entries.begin(), entries.end(), [](const fs::Entry &a, const fs::Entry &b) { return a.name < b.name; });
        std::vector<std::pair<std::string, std::string>> read;
        size_t total = 0;
        for (const auto &e: entries) {
            if (e.name.empty() || e.name[0] == '.') {
                continue;   // libass's load_fonts_from_dir skips these
            }
            if (e.dir) {
                return fail("a folder inside the fonts folder: " + e.name);   // libass would try to read it
            }
            const std::string path = fs::join(dir, e.name);
            const int64_t size = fs::fileSize(path);
            if (size <= 0 || (uint64_t) size > maxBytesEach || total + (size_t) size > maxTotal) {
                return fail(size <= 0 ? "an empty or unreadable font file: " + e.name : "the fonts are larger than expected");
            }
            std::string bytes, err;
            if (!fs::readFile(path, bytes, maxBytesEach, &err) || (int64_t) bytes.size() != size) {
                return fail("could not read " + e.name + (err.empty() ? "" : ": " + err));
            }
            total += bytes.size();
            read.emplace_back(e.name, std::move(bytes));
        }
        auto *folder = new Folder();
        folder->path = normalize(dir);
        folder->bytes = total;
        for (auto &r: read) {
            auto *data = new unsigned char[r.second.size()];   // kept until the app ends (as the default font)
            std::copy(r.second.begin(), r.second.end(), data);
            FolderFont f;
            f.name = r.first;
            f.data = data;
            f.size = r.second.size();
            folder->fonts.push_back(f);
        }
        g_folder.store(folder, std::memory_order_release);
        return true;
    }

    const Folder *findFolder(const char *dir) {
        const Folder *f = g_folder.load(std::memory_order_acquire);
        if (f == nullptr || dir == nullptr) {
            return nullptr;
        }
        return normalize(dir) == f->path ? f : nullptr;
    }

    const Folder *keptFolder() {
        return g_folder.load(std::memory_order_acquire);
    }

    void preloadInBackground(const std::string &fontPath, size_t maxBytes, const std::string &folderPath,
                             size_t maxFolderBytes) {
        try {
            std::thread([fontPath, maxBytes, folderPath, maxFolderBytes]() {
                double start = clockx::monotonic();
                std::string error;
                if (preload(fontPath, maxBytes, &error)) {
                    const Font *f = kept();
                    LOG_I("player", "subtitle font kept in memory for libass: %s, %zu bytes, read in %.1f ms "
                                    "(NG26-FIX2: no font file read while a picture is drawn)",
                          f->path.c_str(), f->size, (clockx::monotonic() - start) * 1000);
                } else {
                    LOG_W("player", "subtitle font not kept in memory (%s): libass opens the file as before",
                          error.c_str());
                }
                start = clockx::monotonic();
                error.clear();
                if (preloadFolder(folderPath, maxBytes, maxFolderBytes, &error)) {
                    const Folder *f = keptFolder();
                    LOG_I("player", "subtitle fonts folder kept in memory for libass: %s, %zu font(s), %zu bytes, read "
                                    "in %.1f ms (NG28-FIX1A: no font file read when a subtitle track starts)",
                          f->path.c_str(), f->fonts.size(), f->bytes, (clockx::monotonic() - start) * 1000);
                } else {
                    LOG_W("player", "subtitle fonts folder not kept in memory (%s): libass reads it as before",
                          error.c_str());
                }
            }).detach();
        } catch (const std::exception &) {
            LOG_W("player", "subtitle fonts not kept in memory (no thread): libass reads them as before");
        }
    }

    const Font *find(const char *path) {
        const Font *f = g_font.load(std::memory_order_acquire);
        if (f == nullptr || path == nullptr) {
            return nullptr;
        }
        return normalize(path) == f->path ? f : nullptr;
    }

    const Font *kept() {
        return g_font.load(std::memory_order_acquire);
    }
}
