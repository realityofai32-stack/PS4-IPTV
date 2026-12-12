// Advertised stream quality (iptv/stream_quality.h): what Stremio stream names / descriptions / file names say, the
// console fit, the automatic choice and the verified summary.

#include <string>
#include <vector>

#include "check.h"
#include "../../src/iptv/stream_quality.h"

using quality::Advertised;
using quality::Fit;

TEST(quality_parses_typical_stream_texts) {
    Advertised a = quality::parse("Addon\n4k DV | HDR",
                                  "Movie.2023.2160p.WEB-DL.DDP5.1.Atmos.DV.HDR.H.265-GRP\n\xF0\x9F\x92\xBE 15.2 GB "
                                  "\xF0\x9F\x87\xAC\xF0\x9F\x87\xA7 / \xF0\x9F\x87\xB9\xF0\x9F\x87\xB7", "");
    CHECK_EQ(a.height, 2160);
    CHECK(a.dolbyVision && a.hdr && !a.hdr10plus);
    CHECK_EQ(a.videoCodec, std::string("HEVC"));
    CHECK_EQ(a.audioCodec, std::string("DD+"));
    CHECK(a.atmos && a.audioChannels == 6);
    CHECK(a.sizeBytes > (int64_t) 16000000000ll && a.sizeBytes < (int64_t) 16500000000ll);   // 15.2 GiB
    CHECK_EQ(a.source, std::string("WEB-DL"));
    CHECK(a.languages == std::vector<std::string>({"eng", "tur"}));
    CHECK(quality::ps4Fit(a) == Fit::Unlikely);
    CHECK_EQ(quality::summary(a), std::string("4K \xC2\xB7 HEVC \xC2\xB7 DV/HDR10 \xC2\xB7 DD+ 5.1 Atmos \xC2\xB7 "
                                              "15.2 GB \xC2\xB7 WEB-DL"));

    Advertised b = quality::parse("1080p", "", "Film.2021.1080p.WEB-DL.AAC2.0.H.264-GRP.mkv");
    CHECK(b.height == 1080 && b.videoCodec == "H.264" && b.audioCodec == "AAC" && b.audioChannels == 2);
    CHECK(quality::ps4Fit(b) == Fit::Good);

    Advertised c = quality::parse("720p HEVC 10bit", "Anime.S01E01.720p.x265.10bit-GRP", "");
    // NG21: 10-bit HEVC up to 1080p at film rates is software decoding with room to spare (console-measured)
    CHECK(c.height == 720 && c.bitDepth == 10 && quality::ps4Fit(c) == Fit::Demanding);
    CHECK(quality::ps4Fit(quality::parse("1080p AV1", "", "")) == Fit::Unsupported);
    CHECK(quality::ps4Fit(quality::parse("1080p x265", "", "")) == Fit::Demanding);
    CHECK(quality::ps4Fit(quality::parse("", "", "")) == Fit::Good);   // nothing said: nothing held against it

    // a size is not a channel layout; a channel layout is not a size
    Advertised d = quality::parse("", "\xF0\x9F\x92\xBE 5.1 GB", "");
    CHECK(d.audioChannels == 0 && d.sizeBytes > 5000000000ll);
    Advertised e = quality::parse("", "DTS-HD MA 7.1 | 700 MB", "");
    CHECK(e.audioCodec == "DTS-HD" && e.audioChannels == 8 && e.sizeBytes == 700ll * 1024 * 1024);
    CHECK(quality::parse("", "2,5 GB", "").sizeBytes == (int64_t) (2.5 * 1024 * 1024 * 1024));

    // Turkish dub, multi audio, low-quality rips, no false hits inside words
    Advertised f = quality::parse("Film (2021) TR Dublaj 1080p", "", "");
    CHECK(f.dubbed && f.languages == std::vector<std::string>({"tur"}));
    CHECK(quality::parse("MULTi 1080p", "", "").languages == std::vector<std::string>({"mul"}));
    CHECK(quality::parse("Movie.2024.HDCAM.x264", "", "").lowQuality);
    CHECK(!quality::parse("Mastodon.2024.1080p", "", "").lowQuality);   // "ts" only as a word
    CHECK(quality::parse("Film.DVDRip.XviD", "", "").videoCodec == "MPEG-4");
    CHECK(quality::parse("", "HDR10+ 2160p", "").hdr10plus);
}

TEST(quality_automatic_choice) {
    std::vector<Advertised> list = {
            quality::parse("4K DV HDR", "2160p H.265 DDP5.1 Atmos 22 GB", ""),           // 0: the add-on's first
            quality::parse("1080p", "Film.1080p.WEB-DL.H.264.AAC2.0 English", ""),        // 1
            quality::parse("1080p", "Film.1080p.WEB-DL.x265 TR Dublaj", ""),               // 2
            quality::parse("1080p AV1", "", ""),                                           // 3
            quality::parse("1080p", "Film.2024.HDCAM.x264", ""),                           // 4
            quality::parse("1080p HDR", "Film.1080p.HDR.10bit.x265 Turkish", "")};          // 5
    CHECK_EQ(quality::chooseAuto(list, ""), (size_t) 1);       // what the console plays best
    CHECK_EQ(quality::chooseAuto(list, "tur"), (size_t) 2);    // the Turkish dub wins over H.264 vs HEVC...
    list.erase(list.begin() + 2);
    // NG21: ...and over a 1080p HDR10 one as well: 10-bit HEVC and its colours are proven on the console since NG20
    // (before NG21 an "uncertain" HDR picture lost to the English H.264 stream)
    CHECK_EQ(quality::chooseAuto(list, "tr"), (size_t) 4);
    CHECK_EQ(quality::chooseAuto(list, ""), (size_t) 1);       // without a language: H.264 (hardware) still first
    CHECK_EQ(quality::chooseAuto({}, "tur"), (size_t) 0);
    // equal streams: the add-on's order
    std::vector<Advertised> same = {quality::parse("720p", "", ""), quality::parse("720p", "", "")};
    CHECK_EQ(quality::chooseAuto(same, ""), (size_t) 0);
}

TEST(quality_verified_values) {
    CHECK_EQ(quality::bitDepthOf("yuv420p"), 8);
    CHECK_EQ(quality::bitDepthOf("yuv420p10"), 10);
    CHECK_EQ(quality::bitDepthOf("yuv420p10le"), 10);
    CHECK_EQ(quality::bitDepthOf("p010"), 10);
    CHECK_EQ(quality::bitDepthOf("gbrp12le"), 12);
    CHECK_EQ(quality::bitDepthOf("nv12"), 8);
    CHECK_EQ(quality::bitDepthOf(""), 0);
    quality::Verified v;
    v.width = 1920;
    v.height = 1080;
    v.videoCodec = "hevc";
    v.bitDepth = 10;
    v.transfer = "pq";
    v.audioCodec = "eac3";
    v.audioChannels = 6;
    CHECK_EQ(quality::summary(v), std::string("1920\xC3\x97" "1080 \xC2\xB7 HEVC \xC2\xB7 10-bit \xC2\xB7 HDR (PQ) "
                                              "\xC2\xB7 E-AC-3 5.1"));
    CHECK_EQ(quality::summary(quality::Verified()), std::string(""));
    CHECK_EQ(quality::streamKey("a", "b", "c"), quality::streamKey("a", "b", "c"));
    CHECK(quality::streamKey("a", "b", "c") != quality::streamKey("ab", "", "c"));
    CHECK_EQ(quality::streamKey("a", "b", "c").size(), (size_t) 16);
}
