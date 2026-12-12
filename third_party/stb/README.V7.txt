stb_image (public domain or MIT, Sean Barrett and contributors: https://github.com/nothings/stb)

V7 Player 1.0.0: this stb_image.h replaces the stb_image v2.23 (2019) that libcross2d (external/pplay-reference)
carries. stb_image decodes the posters, logos and backdrops that providers and add-ons serve (PNG, JPEG, GIF, BMP;
WebP goes to libwebp), so it reads untrusted bytes from the network. v2.23 has the published stb_image issues since
2019 (among them CVE-2021-28021, CVE-2021-37789, CVE-2022-28041, CVE-2022-28042 and the GHSL-2023-145..151 set:
CVE-2023-45661/45662/45663/45664/45666/45667); a mutation fuzzer finds an out-of-bounds read in its JPEG decoder
(tests/images-security/check.sh).

  stb_image.h   v2.34  nothings/stb 1da9ade1e66195252114f5da497f244704a6c58d (2026-11-19)
                       sha256 dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020 as released
                       with one upstream change reverted (patches/revert-3f9200a-progressive-jpeg-early-out.patch):
                       sha256 1c7d18066c11f2b977cef806422970e283161d6b2f0da12fa893ac787026dc50 as used

Why the revert: 3f9200aa ("Early-out in progressive JPEG decode", 2026-11-02) skips the remaining blocks of a
progressive JPEG scan once the bit reader has reached the scan's end marker; that also happens in valid files, whose
last blocks then decode wrongly. Against libjpeg (Pillow) as reference it changed 59 of 886 valid test images, all
progressive JPEGs (up to 3.4 % of pixels, mean error 0.002 -> 2.7 on one image). Every version up to 3f9200aa's
parent decodes the whole corpus exactly as v2.23. The commit only made malformed files faster to refuse (no memory
safety change: the fuzz run below passes with it reverted).

It is found through the include path before libcross2d's own copy ("cross2d/skeleton/stb_image.h"), by the
PS4 build (CMakeLists.txt) and the host tests (scripts/test-host.sh), so libcross2d's implementation (gl_texture.cpp)
and V7's decoder (src/images/image_decode.cpp) compile against it. Only this header is replaced: stb_image_write.h
(which writes V7's own pictures, never untrusted input) and the set of compiled formats stay as libcross2d has them.
tests/images-security/check.sh shows that valid images decode to the same pixels with v2.23 and v2.34.
