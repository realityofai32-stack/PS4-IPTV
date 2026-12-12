// NG17-FIX3: files that must reach the storage device, written only as NEW files (reports on a USB drive).
//
// createNew() never replaces, truncates or removes anything that existed before it was called:
//   1. <path>.partial is created exclusively (O_EXCL: an existing file of that name is an error, not overwritten)
//   2. every byte is written, then fsync() asks the device to store it (an error there is a failed write)
//   3. the caller's check runs (the drive is still the same drive), then <path> must not exist, then the rename
//   4. the folder is synced (its entry for the new name); a file system that cannot sync a folder says so
// On any failure only its own <path>.partial is removed. A success means the system reported every step done on
// the device; it is not a physical read of the device (the console's cache may serve a later read).

#ifndef PS4IPTV_PLATFORM_DURABLE_FILE_H
#define PS4IPTV_PLATFORM_DURABLE_FILE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace durable {

    // test hooks: failures the console can have (a drive pulled while writing, a full drive, a failing sync)
    struct Faults {
        long long failWriteAfter = -1;     // the write fails (EIO) once this many bytes are written
        long long failReadAfter = -1;      // NG18-FIX3: the source's read fails (EIO) once this many bytes are read
        bool failFileSync = false;         // fsync of the file fails (EIO)
        bool failDirSync = false;          // fsync of the folder fails (EIO)
        std::function<void()> beforeRename;   // runs between the file sync and the rename (e.g. the drive goes)
    };

    struct Outcome {
        bool ok = false;
        int error = 0;                 // errno of the failing step
        std::string step;              // "create", "read source", "write", "sync", "check", "exists", "rename",
                                       // "folder sync"
        uint64_t done = 0, total = 0;  // NG18-FIX3: bytes written when it failed, of how many
        bool folderSynced = false;     // false with ok: the file system cannot sync a folder (EINVAL/ENOTSUP)
        bool partialLeft = false;      // its own .partial could not be removed after a failure
        std::string text() const;      // one line for the log
    };

    // NG18-FIX3: what createNew() writes, read in order in parts (a file on the console: never all in memory).
    // read(buffer, max) returns the bytes it gave (> 0), or -1 with errno set; size is how many there are in all.
    struct Source {
        uint64_t size = 0;
        std::function<long long(char *, size_t)> read;
    };

    // a file read from its start; false with error (errno) when it cannot be opened. The source holds the file open.
    bool fileSource(const std::string &path, Source &out, int &error);

    // check: runs before the rename; false = stop (step "check")
    Outcome createNew(const std::string &path, const Source &source, const std::function<bool()> &check = nullptr,
                      const Faults *faults = nullptr);
    Outcome createNew(const std::string &path, const std::string &data, const std::function<bool()> &check = nullptr,
                      const Faults *faults = nullptr);

    // fsync of a folder (its entries); false with error set. EINVAL/ENOTSUP/EBADF mean "not possible here".
    bool syncFolder(const std::string &dir, int &error);

    // reads a file through a new descriptor (what the system serves now; not proof of what the device holds)
    bool readBack(const std::string &path, std::string &out, size_t maxBytes);

    // NG18-FIX3: a file's SHA-256 and size, read in parts through a new descriptor (no size limit, no copy in memory).
    // false with error (errno; EIO for a short read) and bytes = how far it got.
    bool hashFile(const std::string &path, std::string &sha256, uint64_t &bytes, int &error);
}

#endif // PS4IPTV_PLATFORM_DURABLE_FILE_H
