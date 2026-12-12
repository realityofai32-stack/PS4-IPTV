// Channel logo pipeline: URL keys, disk cache bounds/integrity, decoding, resizing, job scheduling,
// memory LRU and failure fallbacks.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "check.h"
#include "cross2d/skeleton/stb_image_write.h"
#include "../../src/images/art_sizes.h"
#include "../../src/images/disk_cache.h"
#include "../../src/images/image_decode.h"
#include "../../src/images/image_key.h"
#include "../../src/images/image_pipeline.h"
#include "../../src/images/image_scheduler.h"
#include "../../src/images/lru_cache.h"
#include "../../src/platform/fs.h"
#include "../../src/storage/catalog_cache.h"
#include "webp_samples.h"

using namespace images;

namespace {
    std::string emptyDir(const char *name) {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        std::string d = fs::join(base ? base : ".", name);
        fs::ensureDir(d);
        for (const auto &e: fs::listDir(d)) {
            if (e.dir) {
                for (const auto &f: fs::listDir(fs::join(d, e.name))) {
                    fs::removeFile(fs::join(fs::join(d, e.name), f.name));
                }
            } else {
                fs::removeFile(fs::join(d, e.name));
            }
        }
        return d;
    }

    void appendBytes(void *ctx, void *data, int size) {
        ((std::string *) ctx)->append((const char *) data, (size_t) size);
    }

    // RGBA test image: opaque red square on a transparent background
    std::vector<uint8_t> pixels(int w, int h) {
        std::vector<uint8_t> px((size_t) w * h * 4, 0);
        for (int y = h / 4; y < h * 3 / 4; y++) {
            for (int x = w / 4; x < w * 3 / 4; x++) {
                uint8_t *p = &px[((size_t) y * w + x) * 4];
                p[0] = 230;
                p[3] = 255;
            }
        }
        return px;
    }

    std::string png(int w, int h) {
        std::string out;
        std::vector<uint8_t> px = pixels(w, h);
        stbi_write_png_to_func(appendBytes, &out, w, h, 4, px.data(), w * 4);
        return out;
    }

    std::string jpeg(int w, int h) {
        std::string out;
        std::vector<uint8_t> px((size_t) w * h * 3, 128);
        stbi_write_jpg_to_func(appendBytes, &out, w, h, 3, px.data(), 90);
        return out;
    }

    const std::vector<Box> BOXES = {{100, 54}, {256, 150}};
}

TEST(image_url_normalize_and_cache_key) {
    CHECK(normalizeUrl("https://img.example.com/images/live/sd-1.png") == "https://img.example.com/images/live/sd-1.png");
    // the provider really sends a URL with a space before ".png"
    CHECK(normalizeUrl("https://img.example.com/images/live/5544f7b3 .png") == "https://img.example.com/images/live/5544f7b3%20.png");
    CHECK(normalizeUrl("  http://h/a b.png\n") == "http://h/a%20b.png");
    CHECK(normalizeUrl("HTTP://h/x.png") == "HTTP://h/x.png");
    CHECK(normalizeUrl("http://h/%C3%A7.png") == "http://h/%C3%A7.png");       // existing escapes kept
    CHECK(normalizeUrl("http://h/\xC3\xA7|.png") == "http://h/%C3%A7%7C.png");  // raw UTF-8 + '|'
    CHECK(normalizeUrl("").empty());
    CHECK(normalizeUrl("null").empty());
    CHECK(normalizeUrl("ftp://h/x.png").empty());
    CHECK(normalizeUrl("file:///etc/passwd").empty());
    CHECK(normalizeUrl("http://").empty());
    CHECK(normalizeUrl("http://h/" + std::string(MAX_URL_LENGTH, 'a')).empty());

    std::string k = cacheKey("https://img.example.com/images/live/sd-1.png");
    CHECK_EQ(k.size(), (size_t) 16);
    CHECK(k.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(k == cacheKey("https://img.example.com/images/live/sd-1.png"));   // deterministic
    CHECK(k != cacheKey("https://img.example.com/images/live/sd-2.png"));
    // credentials in a URL never reach the file name
    std::string withCreds = cacheKey("http://host/logo.php?username=alice&password=secret");
    CHECK(withCreds.find("alice") == std::string::npos && withCreds.find("secret") == std::string::npos);
    CHECK(verifyHash("http://a/1.png") != fnv1a64("http://a/1.png"));
}

TEST(image_disk_cache_roundtrip_and_integrity) {
    std::string dir = emptyDir("img-cache-integrity");
    DiskCache::Config cfg;
    cfg.dir = dir;
    DiskCache cache(cfg);
    const std::string url = "https://img.example.com/images/live/sd-1.png";
    std::string bytes;
    CHECK(cache.get(url, 1000, bytes) == DiskCache::Lookup::Miss);
    std::string data = png(16, 16);
    CHECK(cache.put(url, data, 1000));
    CHECK(cache.get(url, 1001, bytes) == DiskCache::Lookup::Fresh);
    CHECK(bytes == data);
    // the file name is the hash, the URL is nowhere on disk
    auto files = fs::listDir(dir);
    CHECK_EQ(files.size(), (size_t) 1);
    CHECK(files[0].name == cacheKey(url) + ".img");
    std::string raw;
    fs::readFile(fs::join(dir, files[0].name), raw, 1 << 20);
    CHECK(raw.find("img.example") == std::string::npos);

    // a bit flip in the payload: Corrupt, file removed, then Miss
    raw[raw.size() - 5] ^= 0x40;
    fs::writeFileReplace(fs::join(dir, files[0].name), raw);
    CHECK(cache.get(url, 1002, bytes) == DiskCache::Lookup::Corrupt);
    CHECK(bytes.empty());
    CHECK(!fs::exists(fs::join(dir, files[0].name)));
    CHECK(cache.get(url, 1003, bytes) == DiskCache::Lookup::Miss);

    // a header written for another URL (hash collision) never returns that URL's bytes
    std::string payload;
    int64_t at = 0;
    CHECK(DiskCache::decode(url, DiskCache::encode(url, "abc", 5), payload, at) && payload == "abc" && at == 5);
    CHECK(!DiskCache::decode(url, DiskCache::encode(url + "x", "abc", 5), payload, at));
    CHECK(!DiskCache::decode(url, DiskCache::encode(url, "abc", 5).substr(0, 20), payload, at));   // truncated
    CHECK(!DiskCache::decode(url, "", payload, at));

    // a fresh instance (next app start) finds the file again and cleans an interrupted write
    CHECK(cache.put(url, data, 1000));
    fs::writeFileReplace(fs::join(dir, "0123456789abcdef.img.tmp"), "partial");
    DiskCache again(cfg);
    CHECK(again.get(url, 1004, bytes) == DiskCache::Lookup::Fresh && bytes == data);
    CHECK(!fs::exists(fs::join(dir, "0123456789abcdef.img.tmp")));
    CHECK_EQ(again.fileCount(), 1);
    // empty and oversized payloads are not stored
    CHECK(!cache.put(url, "", 1000));
    CHECK(!cache.put(url, std::string(cfg.maxFileBytes + 1, 'x'), 1000));
}

TEST(image_disk_cache_bounds_lru) {
    std::string dir = emptyDir("img-cache-bounds");
    DiskCache::Config cfg;
    cfg.dir = dir;
    cfg.maxBytes = 10 * 1000;
    cfg.trimTo = 6 * 1000;
    DiskCache cache(cfg);
    std::string blob(1000 - 28, 'p');   // 1000 bytes per file with the header
    for (int i = 0; i < 10; i++) {
        CHECK(cache.put("http://h/" + std::to_string(i) + ".png", blob, 100));
    }
    CHECK_EQ(cache.totalBytes(), (int64_t) 10000);
    std::string bytes;
    // touch 0 and 1: most recently used
    CHECK(cache.get("http://h/0.png", 100, bytes) == DiskCache::Lookup::Fresh);
    CHECK(cache.get("http://h/1.png", 100, bytes) == DiskCache::Lookup::Fresh);
    // one more: over the bound -> trimmed to <= 6000 bytes, least recently used first
    CHECK(cache.put("http://h/new.png", blob, 100));
    CHECK(cache.totalBytes() <= cfg.trimTo);
    CHECK_EQ(cache.fileCount(), 6);
    CHECK_EQ((int) fs::listDir(dir).size(), 6);
    CHECK(cache.get("http://h/new.png", 100, bytes) == DiskCache::Lookup::Fresh);
    CHECK(cache.get("http://h/0.png", 100, bytes) == DiskCache::Lookup::Fresh);
    CHECK(cache.get("http://h/1.png", 100, bytes) == DiskCache::Lookup::Fresh);
    CHECK(cache.get("http://h/2.png", 100, bytes) == DiskCache::Lookup::Miss);
    CHECK(cache.get("http://h/9.png", 100, bytes) == DiskCache::Lookup::Fresh);
}

TEST(image_disk_cache_stale_and_clear) {
    std::string dir = emptyDir("img-cache-stale");
    DiskCache::Config cfg;
    cfg.dir = dir;
    cfg.maxAgeSeconds = 100;
    DiskCache cache(cfg);
    CHECK(cache.put("http://h/a.png", "AAAA", 1000));
    std::string bytes;
    CHECK(cache.get("http://h/a.png", 1100, bytes) == DiskCache::Lookup::Fresh);
    CHECK(cache.get("http://h/a.png", 1101, bytes) == DiskCache::Lookup::Stale);
    CHECK(bytes == "AAAA");   // stale bytes are still returned
    CHECK(cache.put("http://h/b.png", "BBBB", 1000));
    // unrelated files in the directory are left alone
    fs::writeFileReplace(fs::join(dir, "readme.txt"), "keep");
    CHECK(cache.clear() > 0);
    CHECK_EQ(cache.fileCount(), 0);
    CHECK_EQ(cache.totalBytes(), (int64_t) 0);
    CHECK(cache.get("http://h/a.png", 1000, bytes) == DiskCache::Lookup::Miss);
    CHECK(fs::exists(fs::join(dir, "readme.txt")));
}

TEST(image_decode_formats_and_failures) {
    Image img;
    std::string err;
    std::string p = png(40, 20);
    CHECK(sniff(p) == Format::Png);
    CHECK(decode(p, img, &err));
    CHECK(img.valid() && img.w == 40 && img.h == 20);
    CHECK(img.rgba[(10 * 40 + 20) * 4 + 0] == 230 && img.rgba[(10 * 40 + 20) * 4 + 3] == 255);  // red, opaque
    CHECK(img.rgba[3] == 0);                                                                    // corner clear
    std::string j = jpeg(24, 24);
    CHECK(sniff(j) == Format::Jpeg);
    CHECK(decode(j, img, &err) && img.w == 24 && img.rgba[3] == 255);
    // failures: never a half-filled image
    CHECK(!decode("", img, &err) && !img.valid());
    CHECK(!decode("<html><body>404 Not Found</body></html>", img, &err) && !img.valid());
    CHECK(!decode(p.substr(0, p.size() / 2), img, &err) && !img.valid());   // truncated download
    // NG28: a WebP header with no picture after it: refused, never half-filled
    std::string webp = std::string("RIFF\x10\0\0\0WEBPVP8 ", 16) + std::string(32, '\0');
    CHECK(sniff(webp) == Format::Webp && decodable(Format::Webp));
    CHECK(!decode(webp, img, &err) && err.find("WebP") != std::string::npos && !img.valid());
    std::string corrupt = p;
    for (size_t i = 60; i < corrupt.size() - 12; i++) {
        corrupt[i] = (char) (corrupt[i] ^ 0x5A);
    }
    CHECK(!decode(corrupt, img, &err) && !img.valid());
    // content types
    CHECK(acceptableContentType("image/png"));
    CHECK(acceptableContentType("Image/JPEG; charset=binary"));
    CHECK(acceptableContentType(""));
    CHECK(acceptableContentType("application/octet-stream"));
    CHECK(!acceptableContentType("text/html; charset=UTF-8"));
    CHECK(!acceptableContentType("application/json"));
    CHECK(!acceptableContentType("image/svg+xml"));
}

// NG28: still WebP through libwebp (the samples are Pillow's encoder output: tests/host/make_webp_samples.py)
TEST(image_decode_webp) {
    using namespace webpsamples;
    Image img;
    std::string err;
    // lossy, opaque: red left half, blue right half (lossy: within a few levels away from the edge)
    CHECK(sniff(LOSSY_24X16) == Format::Webp);
    CHECK(decode(LOSSY_24X16, img, &err) && img.valid() && img.w == 24 && img.h == 16);
    auto near = [](int a, int b) { return a - b <= 12 && b - a <= 12; };
    const uint8_t *l = &img.rgba[(8 * 24 + 3) * 4], *r = &img.rgba[(8 * 24 + 20) * 4];
    CHECK(near(l[0], 220) && near(l[1], 30) && near(l[2], 30) && l[3] == 255);
    CHECK(near(r[0], 30) && near(r[1], 30) && near(r[2], 220) && r[3] == 255);
    // lossless with alpha (colour kept under transparent pixels: exact): every pixel exact, straight alpha
    CHECK(decode(LOSSLESS_20X10, img, &err) && img.w == 20 && img.h == 10);
    bool exact = img.valid();
    for (int y = 0; y < 10 && exact; y++) {
        for (int x = 0; x < 20; x++) {
            const uint8_t *p = &img.rgba[(y * 20 + x) * 4];
            const int want[4] = {x * 12, y * 25, (x + y) * 5, x < 2 ? 0 : 255 - y * 10};
            exact = exact && p[0] == want[0] && p[1] == want[1] && p[2] == want[2] && p[3] == want[3];
        }
    }
    CHECK(exact);
    // above the limit: refused from the header, before any pixel (and with a caller's smaller limit)
    CHECK(!decode(LOSSLESS_4097X2, img, &err) && !img.valid() && err.find("4097x2") != std::string::npos);
    CHECK(!decode(LOSSLESS_20X10, img, &err, 16) && !img.valid() && err.find("out of range") != std::string::npos);
    // animated: refused as such
    CHECK(!decode(ANIMATED_8X8, img, &err) && !img.valid() && err.find("animated WebP") != std::string::npos);
    // damaged: every truncation and a flipped bitstream fail cleanly
    bool clean = true;
    for (const std::string *s: {&LOSSY_24X16, &LOSSLESS_20X10}) {
        for (size_t n = 0; n < s->size(); n++) {
            Image part;
            if (decode(s->substr(0, n), part) || part.valid()) {
                clean = false;
            }
        }
        std::string bad = *s;
        for (size_t i = 24; i < bad.size(); i++) {
            bad[i] = (char) (bad[i] ^ 0xA5);
        }
        Image part;
        if (decode(bad, part) && !part.valid()) {
            clean = false;
        }
    }
    CHECK(clean);
    // the size in the RIFF header larger than the file: refused
    std::string lie = LOSSY_24X16;
    lie[4] = (char) 0xFF;
    lie[5] = (char) 0xFF;
    CHECK(!decode(lie, img, &err) && !img.valid());
    // decodes run in parallel (no shared state): four threads, the same exact result
    std::atomic<int> good{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++) {
        threads.emplace_back([&good] {
            for (int i = 0; i < 50; i++) {
                Image mine;
                if (decode(LOSSLESS_20X10, mine) && mine.rgba[(9 * 20 + 19) * 4 + 3] == 255 - 90) {
                    good++;
                }
            }
        });
    }
    for (auto &t: threads) {
        t.join();
    }
    CHECK(good == 200);
}

TEST(image_fit_and_alpha_correct_resize) {
    Size s = fitInside(128, 128, 100, 54, false);
    CHECK(s.w == 54 && s.h == 54);                 // square logo in a wide box
    s = fitInside(192, 128, 100, 54, false);
    CHECK(s.w == 81 && s.h == 54);                 // aspect ratio kept
    s = fitInside(434, 434, 256, 150, false);
    CHECK(s.w == 150 && s.h == 150);
    s = fitInside(64, 40, 256, 150, false);
    CHECK(s.w == 64 && s.h == 40);                 // small images are not upscaled on the CPU
    s = fitInside(64, 40, 256, 150, true);
    CHECK(s.w == 240 && s.h == 150);
    s = fitInside(1000, 1, 100, 54, false);
    CHECK(s.w == 100 && s.h == 1);                 // never 0
    CHECK(fitInside(0, 10, 10, 10, false).w == 0);

    // white opaque pixel next to a transparent BLACK pixel: the average must stay white, half transparent
    Image src;
    src.w = 2;
    src.h = 1;
    src.rgba = {255, 255, 255, 255, 0, 0, 0, 0};
    Image half = resizeArea(src, 1, 1);
    CHECK(half.valid());
    CHECK(half.rgba[0] == 255 && half.rgba[1] == 255 && half.rgba[2] == 255);
    CHECK(half.rgba[3] == 128);
    // fully transparent stays fully transparent
    src.rgba = {9, 9, 9, 0, 7, 7, 7, 0};
    CHECK(resizeArea(src, 1, 1).rgba[3] == 0);

    Image logo;
    CHECK(decode(png(256, 256), logo));
    Image small = prepare(logo, 100, 54);
    CHECK(small.w == 54 && small.h == 54 && small.valid());
    CHECK(small.rgba[(27 * 54 + 27) * 4 + 0] == 230 && small.rgba[(27 * 54 + 27) * 4 + 3] == 255);
    CHECK(small.rgba[3] == 0);
}

TEST(image_scheduler_dedup_priority_and_obsolete_jobs) {
    Scheduler::Config cfg;
    cfg.maxInFlight = 2;
    cfg.maxQueue = 5;
    Scheduler s(cfg);
    // duplicates and empty URLs are dropped; order = priority
    s.want({"sel", "a", "", "a", "b", "sel", "c"}, 0);
    CHECK_EQ(s.queued(), (size_t) 4);
    CHECK(s.next() == "sel");
    CHECK(s.next() == "a");
    CHECK(s.next().empty());              // in-flight limit
    CHECK_EQ(s.inFlight(), 2);
    // scrolling on: the old queue (b, c) is discarded, loads in flight are not started twice
    s.want({"x", "a", "y"}, 0);
    CHECK_EQ(s.queued(), (size_t) 2);
    CHECK(s.state("b") == Scheduler::State::Unknown);
    CHECK(s.state("a") == Scheduler::State::Loading);
    s.finished("sel", Scheduler::Result::Ok, 0);
    CHECK(s.state("sel") == Scheduler::State::Ready);
    CHECK(s.next() == "x");
    CHECK(s.next().empty());
    // Ready images are not requested again until the memory cache forgets them
    s.want({"sel"}, 0);
    CHECK_EQ(s.queued(), (size_t) 0);
    s.forget("sel");
    s.want({"sel"}, 0);
    CHECK_EQ(s.queued(), (size_t) 1);
    // a stale completion for something not loading is ignored
    s.finished("never", Scheduler::Result::Ok, 0);
    CHECK_EQ(s.inFlight(), 2);
    // the queue is bounded
    std::vector<std::string> many;
    for (int i = 0; i < 50; i++) {
        many.push_back("m" + std::to_string(i));
    }
    s.want(many, 0);
    CHECK_EQ(s.queued(), cfg.maxQueue);
    s.reset();
    CHECK_EQ(s.queued(), (size_t) 0);
    CHECK_EQ(s.inFlight(), 2);            // loads in flight still complete normally
    s.finished("a", Scheduler::Result::Ok, 0);
    s.finished("x", Scheduler::Result::Ok, 0);
    CHECK_EQ(s.inFlight(), 0);
}

TEST(image_scheduler_failure_backoff) {
    Scheduler::Config cfg;
    cfg.retryAfter = 60;
    cfg.quickRetries.clear();             // the long back-off alone (NG28's quick retries: the next test)
    Scheduler s(cfg);
    s.want({"net", "gone"}, 0);
    CHECK(s.next() == "net");
    CHECK(s.next() == "gone");
    s.finished("net", Scheduler::Result::RetryLater, 10);
    s.finished("gone", Scheduler::Result::Permanent, 10);
    CHECK(s.state("net") == Scheduler::State::Failed);
    s.want({"net", "gone"}, 30);
    CHECK_EQ(s.queued(), (size_t) 0);     // too early / permanent
    s.want({"net", "gone"}, 71);
    CHECK_EQ(s.queued(), (size_t) 1);     // the network failure is retried after the backoff
    CHECK(s.next() == "net");
}

// NG28: network failures are retried after 2 / 10 / 60 s, then every 120 s; a permanent one never by itself
TEST(image_scheduler_quick_retries_and_refresh) {
    Scheduler s;   // the app's configuration
    CHECK_EQ(s.inFlight(), 0);
    double t = 0;
    const double expect[] = {2, 10, 60, 120, 120};
    for (double delay: expect) {
        s.want({"net"}, t);
        CHECK(s.next() == "net");
        s.finished("net", Scheduler::Result::RetryLater, t);
        s.want({"net"}, t + delay - 0.01);
        CHECK_EQ(s.queued(), (size_t) 0);   // not before its delay
        t += delay;
    }
    CHECK_EQ(s.failures("net"), 5);
    // a retry that scrolls away before its turn keeps its count (no new quick retries by scrolling back and forth)
    s.want({"net"}, t);
    CHECK_EQ(s.queued(), (size_t) 1);
    s.want({"other"}, t);
    CHECK(s.state("net") == Scheduler::State::Failed && s.failures("net") == 5);
    s.want({"net"}, t);
    CHECK(s.next() == "net");
    s.finished("net", Scheduler::Result::RetryLater, t);
    s.want({"net"}, t + 119);
    CHECK(s.state("net") == Scheduler::State::Failed);
    // a load that succeeds clears the count
    s.want({"net"}, t + 120);
    CHECK(s.next() == "net");
    s.finished("net", Scheduler::Result::Ok, t + 120);
    CHECK(s.state("net") == Scheduler::State::Ready && s.failures("net") == 0);
    // Refresh: failed images (permanent too) are tried once more; ready ones are not loaded again
    CHECK_EQ(s.inFlight(), 0);
    s.want({"gone", "flaky"}, 0);
    CHECK(s.next() == "gone" && s.next() == "flaky");
    s.finished("gone", Scheduler::Result::Permanent, 0);
    s.finished("flaky", Scheduler::Result::RetryLater, 0);
    s.want({"gone", "flaky", "net"}, 1);
    CHECK_EQ(s.queued(), (size_t) 0);
    CHECK_EQ(s.retryFailed(), 2);
    s.want({"gone", "flaky", "net"}, 1);
    CHECK_EQ(s.queued(), (size_t) 2);       // net stays ready
    CHECK_EQ(s.failures("flaky"), 0);       // its quick retries start over
}

// NG28: loads of images scrolled away can be cancelled; their place is free and they may be wanted again
TEST(image_scheduler_cancel_unwanted_loads) {
    Scheduler::Config cfg;
    cfg.maxInFlight = 3;
    Scheduler s(cfg);
    s.want({"a", "b", "c", "d"}, 0);
    CHECK(s.next() == "a" && s.next() == "b" && s.next() == "c");
    CHECK(s.next().empty());
    // fast scrolling: the screen now wants x, y, b
    s.want({"x", "y", "b"}, 0);
    std::vector<std::string> gone = s.unwanted({"x", "y", "b"});
    std::sort(gone.begin(), gone.end());
    CHECK(gone == std::vector<std::string>({"a", "c"}));
    for (const auto &u: gone) {
        s.cancel(u);
    }
    CHECK_EQ(s.inFlight(), 1);
    CHECK(s.state("a") == Scheduler::State::Unknown);
    CHECK(s.next() == "x" && s.next() == "y");
    CHECK(s.next().empty());
    // a late completion of a cancelled load is ignored; the count stays right
    s.finished("a", Scheduler::Result::Ok, 0);
    CHECK_EQ(s.inFlight(), 3);
    CHECK(s.state("a") == Scheduler::State::Unknown);
    // wanted again: loaded again
    s.finished("x", Scheduler::Result::Ok, 0);
    s.want({"a"}, 0);
    CHECK(s.next() == "a");
    // a cancelled retry keeps its failure count
    s.finished("a", Scheduler::Result::RetryLater, 0);
    s.finished("b", Scheduler::Result::Ok, 0);
    s.finished("y", Scheduler::Result::Ok, 0);
    CHECK_EQ(s.inFlight(), 0);
    s.want({"a"}, 3);
    CHECK(s.next() == "a");
    s.cancel("a");
    CHECK(s.state("a") == Scheduler::State::Failed && s.failures("a") == 1);
    // rapid scrolling over a 10 000 item grid: never more than the limit in flight, the queue bounded
    Scheduler r;
    for (int pos = 0; pos < 10000; pos += 7) {
        std::vector<std::string> view;
        for (int i = 0; i < 21; i++) {
            view.push_back("p" + std::to_string(pos + i));
        }
        r.want(view, pos * 0.01);
        for (const auto &u: r.unwanted(view)) {
            r.cancel(u);
        }
        for (std::string u = r.next(); !u.empty(); u = r.next()) {
        }
        CHECK(r.inFlight() <= 3 && r.queued() <= Scheduler::Config().maxQueue);
    }
}

TEST(image_memory_lru_bounds) {
    LruCache<int> lru(3, 1000);
    CHECK(lru.put("a", 1, 100).empty());
    CHECK(lru.put("b", 2, 100).empty());
    CHECK(lru.put("c", 3, 100).empty());
    CHECK(lru.get("a") != nullptr);       // a is now most recent
    std::vector<std::string> ev = lru.put("d", 4, 100);
    CHECK(ev.size() == 1 && ev[0] == "b");
    CHECK(!lru.contains("b") && lru.contains("a"));
    ev = lru.put("big", 5, 900);          // byte bound: evicts least recent (c, then a) until <= 1000
    CHECK(ev.size() == 2 && ev[0] == "c" && ev[1] == "a");
    CHECK_EQ(lru.bytes(), (int64_t) 1000);
    CHECK(lru.contains("big") && lru.contains("d"));
    lru.put("big", 6, 50);                // replace keeps the byte count right
    CHECK_EQ(lru.bytes(), (int64_t) 150);
    CHECK(*lru.get("big") == 6);
    lru.clear();
    CHECK(lru.size() == 0 && lru.bytes() == 0);
}

TEST(image_pipeline_fallbacks) {
    std::string dir = emptyDir("img-pipeline");
    DiskCache::Config cfg;
    cfg.dir = dir;
    cfg.maxAgeSeconds = 1000;
    DiskCache disk(cfg);
    int fetches = 0;
    FetchResponse next;
    Fetcher fetch = [&](const std::string &) {
        fetches++;
        return next;
    };
    const std::string url = "https://img.example.com/images/live/a.png";

    next.networkError = true;
    next.detail = "Server timeout";
    LoadOutcome o = loadImage(url, disk, fetch, 100, BOXES);
    CHECK(o.result == Scheduler::Result::RetryLater && o.variants.empty());

    next = FetchResponse();
    next.status = 404;
    CHECK(loadImage(url, disk, fetch, 100, BOXES).result == Scheduler::Result::Permanent);
    next.status = 503;
    CHECK(loadImage(url, disk, fetch, 100, BOXES).result == Scheduler::Result::RetryLater);

    next.status = 200;
    next.contentType = "text/html";
    next.body = "<html>blocked</html>";
    CHECK(loadImage(url, disk, fetch, 100, BOXES).result == Scheduler::Result::Permanent);
    next.contentType = "image/png";
    next.body = "\x89PNG\r\n\x1a\n garbage";
    CHECK(loadImage(url, disk, fetch, 100, BOXES).result == Scheduler::Result::Permanent);
    CHECK_EQ(disk.fileCount(), 0);        // nothing undecodable is cached

    next.body = png(128, 128);
    fetches = 0;
    o = loadImage(url, disk, fetch, 100, BOXES);
    CHECK(o.result == Scheduler::Result::Ok && !o.fromDisk && fetches == 1);
    CHECK(o.variants.size() == 2 && o.variants[0].w == 54 && o.variants[1].w == 128);
    CHECK(o.sourceW == 128 && o.sourceH == 128);   // the source size reaches the log, not only the variants
    CHECK_EQ(disk.fileCount(), 1);
    // second load: from disk, no network
    o = loadImage(url, disk, fetch, 200, BOXES);
    CHECK(o.result == Scheduler::Result::Ok && o.fromDisk && fetches == 1);

    // cached file damaged -> removed and downloaded again
    std::string path = disk.pathFor(url);
    std::string raw;
    fs::readFile(path, raw, 1 << 20);
    raw[40] ^= 0x21;
    fs::writeFileReplace(path, raw);
    o = loadImage(url, disk, fetch, 300, BOXES);
    CHECK(o.result == Scheduler::Result::Ok && !o.fromDisk && fetches == 2);

    // stale cache + download failure -> the stale copy is still shown
    next = FetchResponse();
    next.networkError = true;
    o = loadImage(url, disk, fetch, 300 + 5000, BOXES);
    CHECK(o.result == Scheduler::Result::Ok && o.staleUsed && o.variants.size() == 2);
}

TEST(image_large_art_sizes_and_gpu_budget) {
    using namespace images::art;
    const int64_t MiB = 1024 * 1024;
    // the real landscape backdrop: 1280 x 720 (v3: 1024 x 576), 16:9, in an exact-size texture
    CHECK(BACKDROP.w == 1280 && BACKDROP.h == 720);
    Page bd = page(BACKDROP.w, BACKDROP.h, true);
    CHECK(bd.w == 1280 && bd.h == 720 && bd.bytes == 1280ll * 720 * 4);   // 3.52 MiB
    CHECK(bd.bytes < 4 * MiB);                     // below v3's single 1024 x 1024 page
    CHECK(page(1280, 720, false).w == 2048 && page(1280, 720, false).bytes == 8 * MiB);   // why exact
    // at most two in memory: <= 7.03 MiB, never more than v3's 2 x 4 MiB, ~15 % of the 48 MiB image budget
    CHECK(MAX_BACKDROPS == 2 && MAX_BACKDROPS * bd.bytes <= 8 * MiB);
    CHECK(MAX_BACKDROPS * bd.bytes * 100 / (48 * MiB) < 15);
    // drawn over the 1320 x 800 Home hero (cover): 1.11x (v3: 1.39x)
    float cover = std::max(1320.0f / BACKDROP.w, 800.0f / BACKDROP.h);
    CHECK(cover > 1.10f && cover < 1.12f);
    // the transient decode buffer of the largest accepted source stays bounded (worker, freed at once)
    CHECK((int64_t) BACKDROP_MAX_SOURCE * BACKDROP_MAX_SOURCE * 4 <= 16 * MiB);
    // the hero poster: 512 x 768 (2:3) exact = 1.5 MiB, less than v3's 400 x 600 PosterLarge page (512 x 1024)
    CHECK(HERO_POSTER.w * 3 == HERO_POSTER.h * 2);
    Page hp = page(HERO_POSTER.w, HERO_POSTER.h, true);
    CHECK(hp.bytes == 512ll * 768 * 4 && hp.bytes < page(400, 600, false).bytes);
    CHECK(page(400, 600, false).w == 512 && page(400, 600, false).h == 1024);
    // the Home hero holds one of them at a time: <= 3.52 MiB (v3: 4 MiB backdrop page + 2 MiB poster page)
    CHECK(std::max(bd.bytes, hp.bytes) < 4 * MiB);
    // prepare() never enlarges: a 300 x 450 provider poster stays 300 x 450 in the 512 x 768 box
    Size kept = fitInside(300, 450, HERO_POSTER.w, HERO_POSTER.h, false);
    CHECK(kept.w == 300 && kept.h == 450);
    Size big = fitInside(600, 900, HERO_POSTER.w, HERO_POSTER.h, false);
    CHECK(big.w == 512 && big.h == 768);
    Size wide = fitInside(1920, 1080, BACKDROP.w, BACKDROP.h, false);
    CHECK(wide.w == 1280 && wide.h == 720);
    CHECK(page(0, 10, true).bytes == 0);
}

TEST(image_average_color) {
    Image img;
    img.w = 200;
    img.h = 300;
    img.rgba.assign((size_t) img.w * img.h * 4, 0);
    for (int y = 0; y < img.h; y++) {
        for (int x = 0; x < img.w; x++) {
            uint8_t *p = &img.rgba[((size_t) y * img.w + x) * 4];
            bool left = x < img.w / 2;
            p[0] = left ? 200 : 100;
            p[1] = left ? 100 : 50;
            p[2] = 20;
            p[3] = 255;
        }
    }
    Average a = averageColor(img);
    CHECK(std::fabs(a.r - 150) < 3 && std::fabs(a.g - 75) < 2 && std::fabs(a.b - 20) < 0.5f);
    // transparent pixels do not count (a logo's empty margin does not darken it)
    for (int y = 0; y < img.h; y++) {
        for (int x = img.w / 2; x < img.w; x++) {
            img.rgba[((size_t) y * img.w + x) * 4 + 3] = 0;
        }
    }
    a = averageColor(img);
    CHECK(std::fabs(a.r - 200) < 0.5f && std::fabs(a.g - 100) < 0.5f);
    Average none = averageColor(Image());
    CHECK(none.r == 0 && none.g == 0 && none.b == 0);
}

TEST(image_real_provider_logos) {
    // optional: logos captured from the real provider (build/icon-samples, never committed)
    const char *dir = std::getenv("PS4IPTV_ICON_SAMPLES");
    if (dir == nullptr) {
        std::printf("  (skipped: PS4IPTV_ICON_SAMPLES not set)\n");
        return;
    }
    int ok = 0;
    int total = 0;
    for (const auto &e: fs::listDir(dir)) {
        std::string bytes;
        if (e.dir || !fs::readFile(fs::join(dir, e.name), bytes, 4 << 20)) {
            continue;
        }
        total++;
        Image img;
        std::string err;
        if (decode(bytes, img, &err) && prepare(img, 100, 54).valid() && prepare(img, 256, 150).valid()) {
            ok++;
        } else {
            std::printf("  %s: %s\n", e.name.c_str(), err.c_str());
        }
    }
    std::printf("  decoded %d of %d provider logos\n", ok, total);
    CHECK(total > 0);
    CHECK_EQ(ok, total);
}

TEST(catalog_cache_clear_keeps_image_cache) {
    std::string root = emptyDir("catalog-vs-images");
    std::string images = fs::join(fs::join(root, "cache"), CatalogCache::IMAGE_DIR);
    emptyDir("catalog-vs-images/cache/p1");
    fs::ensureDir(images);
    CatalogCache cc(root);
    CHECK(cc.save("p1", "live_streams", "[]", 1));
    fs::writeFileReplace(fs::join(images, "0123456789abcdef.img"), "img");
    cc.clearAll();
    std::string body;
    int64_t at;
    CHECK(!cc.load("p1", "live_streams", body, at));
    CHECK(fs::exists(fs::join(images, "0123456789abcdef.img")));
}
