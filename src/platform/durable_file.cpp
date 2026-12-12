#include "durable_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>

#include "../core/hash.h"

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace durable {

    namespace {

#ifdef _WIN32
        int openNew(const std::string &p) { return _open(p.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, 0600); }
        long long writeSome(int fd, const char *d, size_t n) { return _write(fd, d, (unsigned) n); }
        int syncFd(int fd) { return _commit(fd); }
        int closeFd(int fd) { return _close(fd); }
#else
        int openNew(const std::string &p) { return open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644); }
        long long writeSome(int fd, const char *d, size_t n) { return (long long) write(fd, d, n); }
        int syncFd(int fd) { return fsync(fd); }
        int closeFd(int fd) { return close(fd); }
#endif

        bool exists(const std::string &p) {
            struct stat st{};
            return stat(p.c_str(), &st) == 0;
        }

        std::string folderOf(const std::string &path) {
            const size_t slash = path.find_last_of('/');
            return slash == std::string::npos ? std::string(".") : path.substr(0, slash == 0 ? 1 : slash);
        }

        Outcome fail(Outcome o, const char *step, int error, const std::string &partial) {
            if (error == 0) error = EIO;   // a failing step always names an error
            o.ok = false;
            o.step = step;
            o.error = error;
            if (!partial.empty() && remove(partial.c_str()) != 0 && errno != ENOENT) {
                o.partialLeft = true;
            }
            return o;
        }
    }

    std::string Outcome::text() const {
        if (ok) {
            return folderSynced ? "written, file and folder synced" : "written, file synced (this file system cannot sync a folder)";
        }
        std::string at;
        if (step == "write" || step == "read source") {
            at = " at byte " + std::to_string(done) + " of " + std::to_string(total);
        }
        return "failed at " + step + " (errno " + std::to_string(error) + (error ? std::string(": ") + strerror(error) : "")
               + ")" + at + (partialLeft ? ", its .partial could not be removed" : "");
    }

    bool syncFolder(const std::string &dir, int &error) {
        error = 0;
#ifdef _WIN32
        (void) dir;
        error = ENOTSUP;   // NTFS has no folder fsync; MoveFileEx is write-through
        return false;
#else
        const int fd = open(dir.c_str(), O_RDONLY);
        if (fd < 0) {
            error = errno;
            return false;
        }
        const bool ok = fsync(fd) == 0;
        if (!ok) error = errno;
        close(fd);
        return ok;
#endif
    }

    bool fileSource(const std::string &path, Source &out, int &error) {
        error = 0;
        std::shared_ptr<FILE> f(fopen(path.c_str(), "rb"), [](FILE *p) { if (p) fclose(p); });
        if (f == nullptr) {
            error = errno ? errno : EIO;
            return false;
        }
        struct stat st{};
        if (fstat(fileno(f.get()), &st) != 0) {
            error = errno ? errno : EIO;
            return false;
        }
        out.size = (uint64_t) st.st_size;
        out.read = [f](char *buffer, size_t max) -> long long {
            const size_t n = fread(buffer, 1, max, f.get());
            if (n > 0) return (long long) n;
            if (!ferror(f.get())) errno = EIO;   // the file ended before its size: it changed under us
            return -1;
        };
        return true;
    }

    Outcome createNew(const std::string &path, const std::string &data, const std::function<bool()> &check,
                      const Faults *faults) {
        size_t at = 0;
        Source source;
        source.size = data.size();
        source.read = [&data, &at](char *buffer, size_t max) -> long long {
            const size_t n = std::min(max, data.size() - at);
            memcpy(buffer, data.data() + at, n);
            at += n;
            return (long long) n;
        };
        return createNew(path, source, check, faults);
    }

    Outcome createNew(const std::string &path, const Source &source, const std::function<bool()> &check,
                      const Faults *faults) {
        Outcome o;
        o.total = source.size;
        const std::string partial = path + ".partial";
        const int fd = openNew(partial);
        if (fd < 0) {
            return fail(o, "create", errno, "");   // never removes a .partial it did not create
        }
        constexpr size_t CHUNK = 1u << 20;
        std::unique_ptr<char[]> buffer(new char[CHUNK]);
        uint64_t done = 0;
        while (done < source.size) {
            size_t want = (size_t) std::min<uint64_t>(CHUNK, source.size - done);
            if (faults && faults->failReadAfter >= 0 && (long long) done >= faults->failReadAfter) {
                closeFd(fd);
                o.done = done;
                return fail(o, "read source", EIO, partial);
            }
            const long long got = source.read(buffer.get(), want);
            if (got <= 0) {
                const int e = errno;
                closeFd(fd);
                o.done = done;
                return fail(o, "read source", e, partial);
            }
            size_t off = 0;
            while (off < (size_t) got) {
                size_t n = (size_t) got - off;
                if (faults && faults->failWriteAfter >= 0) {
                    const long long left = faults->failWriteAfter - (long long) (done + off);
                    if (left <= 0) {
                        closeFd(fd);
                        o.done = done + off;
                        return fail(o, "write", EIO, partial);
                    }
                    n = std::min(n, (size_t) left);
                }
                const long long w = writeSome(fd, buffer.get() + off, n);
                if (w < 0 && errno == EINTR) continue;
                if (w <= 0) {
                    const int e = w < 0 ? errno : ENOSPC;
                    closeFd(fd);
                    o.done = done + off;
                    return fail(o, "write", e, partial);
                }
                off += (size_t) w;
            }
            done += (uint64_t) got;
        }
        o.done = done;
        if ((faults && faults->failFileSync) || syncFd(fd) != 0) {
            const int e = faults && faults->failFileSync ? EIO : errno;
            closeFd(fd);
            return fail(o, "sync", e, partial);
        }
        if (closeFd(fd) != 0) {
            return fail(o, "sync", errno, partial);
        }
        if (faults && faults->beforeRename) faults->beforeRename();
        if (check && !check()) {
            return fail(o, "check", ENODEV, partial);
        }
        if (exists(path)) {
            return fail(o, "exists", EEXIST, partial);   // never renamed over: the caller picks another name
        }
#ifdef _WIN32
        const bool renamed = MoveFileExA(partial.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH) != 0;   // no REPLACE
        if (!renamed) return fail(o, "rename", EEXIST, partial);
#else
        if (rename(partial.c_str(), path.c_str()) != 0) {
            return fail(o, "rename", errno, partial);
        }
#endif
        int e = 0;
        if (faults && faults->failDirSync) {
            e = EIO;
        } else if (syncFolder(folderOf(path), e)) {
            o.folderSynced = true;
        }
        if (!o.folderSynced && e != EINVAL && e != ENOTSUP && e != EBADF && e != EISDIR && e != EPERM && e != EACCES) {
            // the file is there under its name but its folder entry was not confirmed: it stays (it is new and the
            // caller's), the export is reported as not durable
            o.step = "folder sync";
            o.error = e;
            return o;
        }
        o.ok = true;
        return o;
    }

    bool readBack(const std::string &path, std::string &out, size_t maxBytes) {
        out.clear();
        FILE *f = fopen(path.c_str(), "rb");
        if (f == nullptr) return false;
        char buf[65536];
        size_t n;
        bool ok = true;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
            if (out.size() + n > maxBytes) {
                ok = false;
                break;
            }
            out.append(buf, n);
        }
        ok = ok && !ferror(f);
        fclose(f);
        return ok;
    }

    bool hashFile(const std::string &path, std::string &sha256, uint64_t &bytes, int &error) {
        sha256.clear();
        bytes = 0;
        error = 0;
        FILE *f = fopen(path.c_str(), "rb");
        if (f == nullptr) {
            error = errno ? errno : EIO;
            return false;
        }
        constexpr size_t CHUNK = 1u << 20;
        std::unique_ptr<char[]> buffer(new char[CHUNK]);
        hash::Sha256 h;
        size_t n;
        while ((n = fread(buffer.get(), 1, CHUNK, f)) > 0) {
            h.update(buffer.get(), n);
            bytes += n;
        }
        const bool ok = !ferror(f);
        if (!ok) error = errno ? errno : EIO;
        fclose(f);
        if (ok) sha256 = h.hex();
        return ok;
    }
}
