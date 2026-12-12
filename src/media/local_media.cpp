#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <map>

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#endif

#include "local_media.h"
#include "../platform/fs.h"

namespace localmedia {

    std::vector<Root> candidateRoots(const std::string &base) {
        std::vector<Root> roots;
        roots.push_back({base + "/data/", false, 0, false});
        for (bool outside: {false, true}) {   // the app's sandbox view first, then the outside view
            for (int i = 0; i < 8; i++) {
                roots.push_back({base + (outside ? "/mnt/usb" : "/usb") + std::to_string(i) + "/", true, i + 1, outside});
            }
        }
        return roots;
    }

    std::vector<Root> rootsFrom(const std::vector<Probe> &probes) {
        std::vector<Root> out;
        for (const auto &p: probes) {
            if (p.access == Access::Available && !p.root.usb) {
                out.push_back(p.root);
            }
        }
        // one view only: /usbN and /mnt/usbN show the same drives, so mixing them could list a drive twice (under two
        // numbers if the views ever numbered them differently). The sandbox view wins when it holds any drive.
        bool sandboxDrive = false;
        for (const auto &p: probes) {
            sandboxDrive = sandboxDrive || (p.access == Access::Available && p.root.usb && !p.root.outside);
        }
        for (int n = 1; n <= 8; n++) {
            for (const auto &p: probes) {
                if (p.access == Access::Available && p.root.usb && p.root.outside != sandboxDrive && p.root.number == n) {
                    out.push_back(p.root);
                    break;   // each number once
                }
            }
        }
        return out;
    }

    std::vector<Root> detectRoots(const std::string &base) {
        return rootsFrom(probeRoots(base));
    }

    const char *accessName(Access a) {
        switch (a) {
            case Access::Available:
                return "ok";
            case Access::Missing:
                return "missing";
            case Access::Empty:
                return "empty";
            case Access::Denied:
                return "denied";
            case Access::NotDirectory:
                return "not-a-folder";
            default:
                return "error";
        }
    }

    namespace {
        Access classify(int e) {
            if (e == ENOENT || e == ENOTDIR) {
                return Access::Missing;
            }
            if (e == EACCES || e == EPERM) {
                return Access::Denied;
            }
            return Access::Error;
        }

        Probe probeOne(const Root &r) {
            Probe p;
            p.root = r;
            std::string dir;
            if (!normalize(r.path, dir)) {
                p.access = Access::Error;
                p.error = EINVAL;
                return p;
            }
#ifndef _WIN32
            struct stat st{};
            errno = 0;
            if (stat(dir.c_str(), &st) != 0) {
                p.error = errno;
                p.access = classify(p.error);
                return p;
            }
            if (!S_ISDIR(st.st_mode)) {
                p.access = Access::NotDirectory;
                return p;
            }
            errno = 0;
            DIR *d = opendir(dir.c_str());
            if (d == nullptr) {
                p.error = errno;
                p.access = classify(p.error);
                return p;
            }
            // a USB / disc mount point without a drive / disc is an empty folder: a drive lists at least one entry
            bool any = !r.usb && !r.disc;
            while (!any) {
                struct dirent *de = readdir(d);
                if (de == nullptr) {
                    break;
                }
                any = strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0;
            }
            closedir(d);
            p.access = any ? Access::Available : Access::Empty;
#else
            p.access = fs::isDir(dir) ? ((!r.usb && !r.disc) || !fs::listDir(dir).empty() ? Access::Available : Access::Empty)
                                      : Access::Missing;
#endif
            return p;
        }

        // shaped like the console's own mount point names ("usb0", "app0", "system_ex", "sandbox"): nothing a person
        // would type (upper case, spaces, punctuation) and not the sandbox's random word (mixed case)
        bool printableName(const std::string &n) {
            if (n.empty() || n.size() > 24) {
                return false;
            }
            for (char c: n) {
                if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_' && c != '-' && c != '.') {
                    return false;
                }
            }
            return true;
        }

#ifndef _WIN32
        // PacBrew musl1.5: PS4 lstat->fstatat always returns ENOSYS.
        // Open without following the final component and inspect the descriptor.
        // The fixed system root may be an alias; each component BELOW it is checked.
        // Host keeps lstat; the second host build exercises the PS4-compatible path.
        int inspectNode(const std::string &path, struct stat &st) {
#if defined(__PS4__) || defined(LOCALMEDIA_NO_LSTAT)
            struct stat probe{};
            if (stat(path.c_str(), &probe) != 0) return -1;
            if (!S_ISREG(probe.st_mode) && !S_ISDIR(probe.st_mode)) { errno = EINVAL; return -1; }
            int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
            if (fd < 0) return -1;
            int result = fstat(fd, &st), saved = errno;
            close(fd); errno = saved; return result;
#else
            return lstat(path.c_str(), &st);
#endif
        }

#endif

        // every folder between the root and `dir` (both normalized, `dir` inside the root) is a real folder, never a
        // symbolic link: list() never follows one, even when asked for a path through a link directly. The root
        // itself is a fixed system path (in the sandbox it may be a link) and is not checked.
        bool realFolders(const std::string &rootDir, const std::string &dir, int &error) {
#ifndef _WIN32
            size_t at = rootDir == "/" ? 0 : rootDir.size();
            while (at < dir.size()) {
                size_t next = dir.find('/', at + 1);
                std::string prefix = dir.substr(0, next);
                struct stat st{};
                if (inspectNode(prefix, st) != 0) {
                    error = errno;
                    return false;
                }
                if (S_ISLNK(st.st_mode)) {
                    error = ELOOP;
                    return false;
                }
                if (!S_ISDIR(st.st_mode)) {
                    error = ENOTDIR;
                    return false;
                }
                if (next == std::string::npos) {
                    break;
                }
                at = next;
            }
#else
            (void) rootDir;
            (void) dir;
            (void) error;
#endif
            return true;
        }
    }

    std::vector<Root> discCandidates(const std::string &base) {
        Root inside{base + "/disc/", false, 0, false};
        inside.disc = true;
        Root outsideView{base + "/mnt/disc/", false, 0, true};
        outsideView.disc = true;
        return {inside, outsideView};
    }

    std::vector<Probe> probeDiscs(const std::string &base) {
        std::vector<Probe> out;
        for (const auto &r: discCandidates(base)) {
            out.push_back(probeOne(r));
        }
        return out;
    }

    std::vector<Root> discsFrom(const std::vector<Probe> &probes) {
        for (const auto &p: probes) {
            if (p.access == Access::Available && p.root.disc) {
                return {p.root};   // one disc: the app's view first
            }
        }
        return {};
    }

    bool protectedBluray(const Root &disc) {
        std::string top;
        if (!normalize(disc.path, top)) {
            return false;
        }
        for (const char *name: {"AACS", "aacs"}) {
            if (fs::isDir(top + "/" + name)) {
                return true;
            }
        }
        return false;
    }

    std::vector<Probe> probeRoots(const std::string &base) {
        std::vector<Probe> out;
        for (const auto &r: candidateRoots(base)) {
            out.push_back(probeOne(r));
        }
        return out;
    }

    std::string probeSummary(const std::vector<Probe> &probes) {
        std::string s;
        for (const auto &p: probes) {
            std::string name = p.root.usb ? (p.root.outside ? "mnt/usb" : "usb") + std::to_string(p.root.number - 1)
                                          : p.root.disc ? (p.root.outside ? "mnt/disc" : "disc") : "data";
            s += (s.empty() ? "" : ", ") + name + " " + accessName(p.access);
            if (p.access != Access::Available && p.access != Access::NotDirectory && p.error != 0
                && !(p.access == Access::Missing && p.error == ENOENT)) {
                s += " (" + std::to_string(p.error) + ")";
            }
        }
        return s;
    }

    MountList mountPoints(const std::string &base, const std::string &folder) {
        MountList m;
        m.dir = folder;
#ifndef _WIN32
        std::string dir = base + (folder == "/" ? std::string("/") : folder);
        errno = 0;
        DIR *d = opendir(dir.c_str());
        if (d == nullptr) {
            m.error = errno;
            return m;
        }
        int scanned = 0;
        while (struct dirent *de = readdir(d)) {
            if (++scanned > 256) {
                m.hidden++;
                break;
            }
            std::string n = de->d_name;
            if (n == "." || n == "..") {
                continue;
            }
            if (printableName(n) && m.names.size() < 32) {
                m.names.push_back(n);
            } else {
                m.hidden++;
            }
        }
        closedir(d);
        std::sort(m.names.begin(), m.names.end());
        m.ok = true;
#else
        (void) base;
#endif
        return m;
    }

    std::string mountSummary(const MountList &m) {
        if (!m.ok) {
            return m.dir + " not readable (" + std::to_string(m.error) + ")";
        }
        std::string s = m.dir + ": ";
        for (size_t i = 0; i < m.names.size(); i++) {
            s += (i ? " " : "") + m.names[i];
        }
        if (m.names.empty()) {
            s += "(empty)";
        }
        if (m.hidden > 0) {
            s += " +" + std::to_string(m.hidden) + " other";
        }
        return s;
    }

    UsbHint usbHint(const std::vector<Probe> &probes) {
        bool denied = false;
        bool mountPointSeen = false;
        for (const auto &p: probes) {
            if (!p.root.usb) {
                continue;
            }
            if (p.access == Access::Available) {
                return UsbHint::None;
            }
            if (p.access == Access::Empty) {
                mountPointSeen = true;   // the app does see the USB mount points: simply no drive in them
            }
            if (p.access == Access::Denied || p.access == Access::Error || p.access == Access::NotDirectory) {
                denied = true;
            }
        }
        return denied && !mountPointSeen ? UsbHint::Denied : UsbHint::NoDrive;
    }

    bool normalize(const std::string &path, std::string &out) {
        if (path.empty() || path[0] != '/' || path.find('\0') != std::string::npos) {
            return false;
        }
        std::vector<std::string> parts;
        size_t start = 1;
        while (start <= path.size()) {
            size_t slash = path.find('/', start);
            std::string seg = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
            if (seg == "..") {
                return false;   // never climbs, even when it would stay inside
            }
            if (!seg.empty() && seg != ".") {
                parts.push_back(seg);
            }
            if (slash == std::string::npos) {
                break;
            }
            start = slash + 1;
        }
        out.clear();
        for (const auto &p: parts) {
            out += "/" + p;
        }
        if (out.empty()) {
            out = "/";
        }
        return true;
    }

    bool within(const Root &root, const std::string &path) {
        std::string r, p;
        if (!normalize(root.path, r) || !normalize(path, p)) {
            return false;
        }
        return p == r || (p.size() > r.size() && p.compare(0, r.size(), r) == 0 && p[r.size()] == '/');
    }

    const Root *rootOf(const std::vector<Root> &roots, const std::string &path) {
        for (const auto &r: roots) {
            if (within(r, path)) {
                return &r;
            }
        }
        return nullptr;
    }

    bool safeName(const std::string &name) {
        return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos
               && name.find('\0') == std::string::npos;
    }

    std::string extensionOf(const std::string &name) {
        size_t dot = name.rfind('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= name.size()) {
            return "";
        }
        std::string ext = name.substr(dot + 1);
        for (char &c: ext) {
            c = (char) std::tolower((unsigned char) c);
        }
        return ext;
    }

    const std::set<std::string> &Formats::excludedDemuxers() {
        // subtitles, images, text art, playlists / manifests, metadata and generated signals: FFmpeg can read
        // them, but none is a video or audio file to play from a folder
        static const std::set<std::string> excluded = {
                "aqtitle", "ass", "jacosub", "lrc", "microdvd", "mpl2", "mpsub", "pjs", "realtext", "sami", "scc",
                "srt", "stl", "subviewer", "subviewer1", "vplayer", "webvtt", "vobsub", "sup", "tedcaptions",
                "dvbsub", "dvbtxt",
                "image2", "image2pipe", "gif", "apng", "ico", "alias_pix", "brender_pix", "fits", "bitpacked",
                "tty", "bintext", "adf", "idf", "xbin",
                "hls", "dash", "concat", "ffmetadata", "sbg", "data", "lavfi", "loas_text"};
        return excluded;
    }

    const std::map<std::string, std::string> &Formats::probedExtensions() {
        // demuxers FFmpeg 5.0 finds by probing the content: no extension list of their own. Their usual file names,
        // used only when the demuxer is in the build.
        static const std::map<std::string, std::string> probed = {
                {"mpegts", "ts,m2t,m2ts,mts,tp,trp"}, {"mpeg", "mpg,mpeg,vob,m2p"}, {"asf", "asf,wmv,wma"},
                {"wav", "wav"}, {"w64", "w64"}, {"rm", "rm,rmvb,ra"}, {"ogg", "oga,ogv,opus,ogm"}};
        return probed;
    }

    void Formats::addDemuxer(const std::string &name, const std::string &listed) {
        std::string extensions = listed;
        auto probed = probedExtensions().find(name);
        if (probed != probedExtensions().end()) {
            extensions += (extensions.empty() ? "" : ",") + probed->second;
        }
        if (extensions.empty()) {
            return;
        }
        // a demuxer name may list aliases ("matroska,webm"); image demuxers are "<format>_pipe"
        size_t start = 0;
        while (start <= name.size()) {
            size_t comma = name.find(',', start);
            std::string n = name.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            if (excludedDemuxers().count(n) || (n.size() > 5 && n.compare(n.size() - 5, 5, "_pipe") == 0)) {
                return;
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        start = 0;
        while (start <= extensions.size()) {
            size_t comma = extensions.find(',', start);
            std::string e = extensions.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            for (char &c: e) {
                c = (char) std::tolower((unsigned char) c);
            }
            e.erase(std::remove_if(e.begin(), e.end(), [](char c) { return std::isspace((unsigned char) c); }), e.end());
            if (!e.empty()) {
                exts.insert(e);
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
    }

    bool Formats::supported(const std::string &extension) const {
        std::string e = extension;
        for (char &c: e) {
            c = (char) std::tolower((unsigned char) c);
        }
        return !e.empty() && exts.count(e) > 0;
    }

    bool naturalLess(const std::string &a, const std::string &b) {
        size_t i = 0, j = 0;
        while (i < a.size() && j < b.size()) {
            unsigned char ca = (unsigned char) a[i];
            unsigned char cb = (unsigned char) b[j];
            if (std::isdigit(ca) && std::isdigit(cb)) {
                size_t ei = i, ej = j;
                while (ei < a.size() && std::isdigit((unsigned char) a[ei])) {
                    ei++;
                }
                while (ej < b.size() && std::isdigit((unsigned char) b[ej])) {
                    ej++;
                }
                // compare the numbers without leading zeros: by length, then digit by digit
                size_t si = i, sj = j;
                while (si + 1 < ei && a[si] == '0') {
                    si++;
                }
                while (sj + 1 < ej && b[sj] == '0') {
                    sj++;
                }
                if (ei - si != ej - sj) {
                    return ei - si < ej - sj;
                }
                int c = a.compare(si, ei - si, b, sj, ej - sj);
                if (c != 0) {
                    return c < 0;
                }
                i = ei;
                j = ej;
                continue;
            }
            int la = std::tolower(ca);
            int lb = std::tolower(cb);
            if (la != lb) {
                return la < lb;
            }
            i++;
            j++;
        }
        if ((a.size() - i) != (b.size() - j)) {
            return a.size() - i < b.size() - j;
        }
        return a < b;   // equal ignoring case: a stable, deterministic order
    }

    bool isStreamLink(const std::string &name) {
        return extensionOf(name) == "strm" && name.size() > 5;
    }

    bool parseStreamLink(const std::string &text, std::string &url, std::string &error) {
        url.clear();
        size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        while (pos < text.size()) {
            // lines end with \n, \r\n or a lone \r (old Mac files)
            size_t nl = text.find_first_of("\r\n", pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = nl == std::string::npos ? text.size() : nl + 1;
            size_t b = line.find_first_not_of(" \t");
            if (b == std::string::npos) {
                continue;
            }
            size_t e = line.find_last_not_of(" \t");
            line = line.substr(b, e - b + 1);
            if (line[0] == '#') {
                continue;
            }
            std::string lower = line.substr(0, 8);
            for (char &c: lower) {
                c = (char) std::tolower((unsigned char) c);
            }
            bool http = lower.compare(0, 7, "http://") == 0 || lower.compare(0, 8, "https://") == 0;
            bool clean = true;   // no spaces and no control characters inside the address
            for (unsigned char c: line) {
                clean &= c > 0x20 && c != 0x7F;
            }
            if (!http || line.size() < 10 || !clean) {
                error = "not an http(s) address";
                return false;
            }
            url = line;
            return true;
        }
        error = "empty";
        return false;
    }

    bool readStreamLink(const std::string &path, std::string &url, std::string &error) {
        std::string text;
        if (!fs::readFile(path, text, MAX_STREAM_LINK_BYTES)) {
            error = fs::fileSize(path) > (int64_t) MAX_STREAM_LINK_BYTES ? "too large" : "unreadable";
            return false;
        }
        return parseStreamLink(text, url, error);
    }

    std::vector<Entry> prepare(std::vector<Entry> raw, const Formats &formats) {
        std::vector<Entry> dirs, files;
        for (auto &e: raw) {
            if (!safeName(e.name) || e.name[0] == '.') {
                continue;
            }
            if (e.directory) {
                dirs.push_back(std::move(e));
            } else if (formats.supported(extensionOf(e.name)) || isStreamLink(e.name)) {
                files.push_back(std::move(e));
            }
        }
        auto byName = [](const Entry &x, const Entry &y) { return naturalLess(x.name, y.name); };
        std::sort(dirs.begin(), dirs.end(), byName);
        std::sort(files.begin(), files.end(), byName);
        dirs.insert(dirs.end(), std::make_move_iterator(files.begin()), std::make_move_iterator(files.end()));
        return dirs;
    }

    Listing list(const Root &root, const std::string &folder, const Formats &formats) {
        Listing out;
        std::string dir;
        std::string rootDir;
        if (!normalize(folder, dir) || !within(root, dir) || !normalize(root.path, rootDir)) {
            out.error = EINVAL;
            return out;   // outside the root: refused
        }
        if (!realFolders(rootDir, dir, out.error)) {
            return out;   // a symbolic link (or not a folder) on the way: refused
        }
        std::vector<Entry> raw;
        int total = 0;
#ifndef _WIN32
        errno = 0;
        DIR *d = opendir(dir.c_str());
        if (d == nullptr) {
            out.error = errno;
            return out;
        }
        while (struct dirent *de = readdir(d)) {
            std::string name = de->d_name;
            if (name == "." || name == "..") {
                continue;
            }
            if (++total > (int) MAX_SCANNED) {
                out.truncated = true;   // a folder of hundreds of thousands of files: never read to its end
                break;
            }
            if (!safeName(name) || name[0] == '.') {
                continue;   // hidden or unsafe
            }
            // the entry's own type from the directory (FreeBSD / Linux d_type: a link is DT_LNK, never its target):
            // skipped entries cost no lstat; DT_UNKNOWN (some file systems) falls back to lstat
            bool knownDir = false;
            bool knownFile = false;
#ifdef DT_LNK
            if (de->d_type == DT_LNK || de->d_type == DT_FIFO || de->d_type == DT_SOCK || de->d_type == DT_CHR
                || de->d_type == DT_BLK) {
                continue;   // symbolic links are never followed; devices / sockets / pipes are never opened
            }
            knownDir = de->d_type == DT_DIR;
            knownFile = de->d_type == DT_REG;
#endif
            if (knownFile && !formats.supported(extensionOf(name)) && !isStreamLink(name)) {
                continue;   // not playable: no lstat
            }
            if ((knownDir || knownFile) && raw.size() >= MAX_ENTRIES) {
                out.truncated = true;   // only what is shown counts, so a folder of pictures never hides its videos
                continue;
            }
            Entry e;
            e.name = name;
            e.path = (dir == "/" ? "" : dir) + "/" + name;
            if (knownDir) {
                e.directory = true;
            } else {
                struct stat st;
                if (inspectNode(e.path, st) != 0 || S_ISLNK(st.st_mode)) {
                    continue;   // symbolic links are never followed (they could point outside the root)
                }
                if (S_ISDIR(st.st_mode)) {
                    e.directory = true;
                } else if (S_ISREG(st.st_mode) && (formats.supported(extensionOf(name)) || isStreamLink(name))) {
                    e.size = (int64_t) st.st_size;
                } else {
                    continue;   // not playable, or a device / socket / pipe
                }
                if (raw.size() >= MAX_ENTRIES) {
                    out.truncated = true;
                    continue;
                }
            }
            raw.push_back(std::move(e));
        }
        closedir(d);
#else
        // host tests on Windows (the console and Linux use the branch above)
        if (!fs::isDir(dir)) {
            out.error = ENOENT;
            return out;
        }
        for (const auto &fe: fs::listDir(dir)) {
            if (++total > (int) MAX_SCANNED) {
                out.truncated = true;
                break;
            }
            if (!safeName(fe.name) || fe.name[0] == '.'
                || (!fe.dir && !formats.supported(extensionOf(fe.name)) && !isStreamLink(fe.name))) {
                continue;
            }
            if (raw.size() >= MAX_ENTRIES) {
                out.truncated = true;
                continue;
            }
            Entry e;
            e.name = fe.name;
            e.path = dir + "/" + fe.name;
            e.directory = fe.dir;
            e.size = fe.dir ? -1 : fe.size;
            raw.push_back(std::move(e));
        }
#endif
        out.entries = prepare(std::move(raw), formats);
        out.skipped = std::min(total, (int) MAX_SCANNED) - (int) out.entries.size();
        out.ok = true;
        return out;
    }

    bool available(const Root &root) {
        return probeOne(root).access == Access::Available;
    }
}
