# V7 Player 1.0.0: security applicability of the bundled libraries (2026-12-09, final build 2026-12-11)

This is a targeted review of FFmpeg 5.0, libcurl 7.80.0, Mbed TLS 2.16.6 and the other bundled libraries against their projects' own security
advisories, as linked into the 1.0.0 packages. It asks one question per advisory: can it be reached in V7 Player as
built and used? It is an engineering review: nothing here was tested with exploit code.

**Result: no applicable advisory blocks the release, and no library is upgraded to a new version for 1.0.0.** The
libraries stay the releases the console validation ran with. Applicable, reachable advisories are fixed by targeted
upstream patches on those same versions:

- FFmpeg 5.0 did not check the host of HTTPS addresses written as an IP number (§2.1): fixed by a backport of FFmpeg
  commit 57a2e704 (NG26-FIX1).
- **Final build (2026-12-11):** twelve upstream FFmpeg fixes (§4), FreeType, FriBidi and libass fixes for crafted
  subtitles and embedded fonts (§5), and the poster decoder stb_image (§6). The FFmpeg and subtitle fixes were
  each proved isolated: rebuilt unpatched, the library is identical to the one the console validated, object file by
  object file (`.comment` aside); patched, only the objects the fix touches differ. stb_image was proved to decode
  valid images as before (§6).

Updating FFmpeg, libcurl and Mbed TLS to maintained releases stays recommended for a later release, with a new console
validation (§8). An attempt to do it for 1.0.0 (NG28-FIX2/FIX3) broke networking and playback on the console and was
withdrawn.

## 1. How the libraries are built and used (checked in the sources and the toolchain)

| Library | Build (source in `V7-Player-1.0.0-source.tar.xz`) | How V7 Player uses it |
|---|---|---|
| FFmpeg 5.0 (`ffmpeg-5.0.tar.xz`, PacBrew recipe + `scripts/build-ffmpeg-tls.sh`) | static; all demuxers, decoders and parsers; **no encoders, muxers, devices or hwaccels**; protocols `file,http,https,tls,ftp,tcp,udp,rtmp`; TLS through Mbed TLS | libmpv opens every stream and file the user plays. mpv sets `tls-verify=yes` and the CA bundle, and passes them to HLS segments and keys (`playback.cpp`) |
| libcurl 7.80.0 (PacBrew `libcurl` recipe: `--with-mbedtls`, otherwise default) | static, Mbed TLS backend, no HTTP/2 (no nghttp2), no SSH, no IDN | catalogue, EPG, images and downloads. Every handle is limited to `CURLPROTO_HTTP \| CURLPROTO_HTTPS` (redirects too, and an HTTPS download may only redirect to HTTPS). Peer and host are verified. No proxy, cookies, netrc, HSTS, HTTP authentication, MIME or CERTINFO is used. `NOSIGNAL` is set |
| Mbed TLS 2.16.6 (PacBrew recipe, default `config.h`) | TLS 1.0-1.2 client and server code, renegotiation and session tickets compiled in; **no** `SSL_VARIABLE_BUFFER_LENGTH`, NULL ciphers or RC4 suites (`MBEDTLS_REMOVE_ARC4_CIPHERSUITES`); PSK key exchanges compiled in | TLS client only, under curl and FFmpeg. No PSK, client certificate, CRL, DTLS or server role is configured. curl enables renegotiation and disables session tickets. FFmpeg uses the library defaults |

## 2. Mbed TLS 2.16.6

Sources: the advisory index at mbed-tls.readthedocs.io (security-advisories) and the individual advisory pages for
every item since 2020 that names 2.x, all versions, or an open-ended range.

### 2.1 Applied, fixed in 1.0.0: HTTPS host not checked for IP addresses (FFmpeg 57a2e704; CWE-297)

- **The flaw:** a TLS client that never calls `mbedtls_ssl_set_hostname()` does not check the certificate's name
  (Mbed TLS CVE-2025-27809 describes the same pattern). Every certificate from a trusted CA is then accepted.
- **curl:** always sets the host name (`lib/vtls/mbedtls.c`). **Not affected.**
- **FFmpeg 5.0 as shipped:** `libavformat/tls_mbedtls.c` set the host name only when the host was not a numeric IP
  address (`if (!shr->listen && !shr->numerichost)`).
  - For an `https://` stream addressed by IP number, the chain was verified against the CA bundle, but the address
    was not.
  - A network attacker holding any certificate from a trusted CA could intercept such a stream, including any user
    name and password in its path. The same code shipped in v0.5.0.
  - FFmpeg's `verifyhost` option cannot work around this: `tls.c` decides `numerichost` from the address itself.
- **The fix in 1.0.0:** `scripts/ffmpeg-patches/tls-mbedtls-numeric-host.sh`, applied by `scripts/build-ffmpeg-tls.sh`.
  It is upstream's one-line change, `if (!shr->listen) {`, so the host name, or the IP address as written, is always
  given to Mbed TLS. Mbed TLS also sends it as SNI, as curl already does.
  - Every TLS connection FFmpeg makes goes through this code: the stream, every HTTP redirect (`http.c` reuses the
    options), HLS playlists, segments and `EXT-X-KEY` keys. mpv passes `tls_verify=1` and the CA bundle to each
    nested open (`demux_lavf.c` `nested_io_open`).
  - **Fails closed.** A mismatch ends the handshake with `-0x2700` before any HTTP request is sent. V7 maps it to
    `PlaybackError::TlsCertificate`, shows "The stream's HTTPS certificate could not be verified, so it was not
    opened." and does not retry. There is no fallback: `tls-verify` stays on, and nothing retries without
    verification or over `http://`.
  - **Scope:** the change is one line in one FFmpeg object. In the rebuilt FFmpeg, only `libavformat.a`'s
    `tls_mbedtls.o` differs from the NG26 build; headers and configuration are identical. libmpv and every V7
    object are unchanged, apart from the embedded release ID.
- **Mbed TLS 2.16 limitation (remaining, by design of the old library):** `x509_crt_verify_name()` in 2.16 compares
  the host only with `dNSName` entries of the subjectAltName, or with the CN when there is no subjectAltName. It does
  not parse `iPAddress` entries. Mbed TLS added that in 3.5.0 (ChangeLog: "X.509 hostname verification now
  supports IPAddress Subject Alternate Names."), so the 3.6 LTS branch has it.
  - A certificate issued for the IP address (an `iPAddress` entry, as CAs issue them) is therefore **refused**. HTTPS
    streams addressed by IP number do not play in 1.0.0, unless the certificate also lists the address as a
    `dNSName`, which is not standard. Even then, the certificate must still name that address and chain to a trusted
    CA.
  - An attacker's certificate for any other name is refused.
  - Host-name addresses are checked exactly as before.
  - This is documented as a known limitation in the release notes. Accepting IP certificates would need a newer
    Mbed TLS. Skipping the check for IP addresses would bring the flaw back, so it is not offered.
- **PC test** (`tests/v7-ng26fix1/run_tls_ip_test.sh`): Mbed TLS 2.16.6 and FFmpeg 5.0 with V7's patches, built
  for the PC without and with the backport. A client opens each address as mpv 0.34.1 does. Three local HTTPS servers
  log every request that passed TLS. **PASS:**

  | Scenario | Without the fix | With the fix |
  |---|---|---|
  | Host name (stream, HLS) | plays | plays |
  | IP address, attacker's certificate (another name, same trusted CA) | request reached it | refused (`-0x2700`), no request |
  | IP address, genuine IP certificate (`iPAddress`) | request reached it | refused (`-0x2700`), no request |
  | Redirect from a host name to an IP address (both certificates) | request reached it | refused, no request |
  | HLS playlist with a segment on an IP address | request reached it | refused, no request |
  | HLS playlist with an AES-128 key on an IP address | request reached it | refused, no request |

- **Verdict:** fixed. The flaw was not a release blocker by its reach, but the fix is one upstream line with no
  effect on other connections, so it is in 1.0.0. The PC test covers the behaviour; the console procedure includes
  an HTTPS playback check.

### 2.2 Affect 2.16.6 by version, but not reachable in V7 Player

| Advisory | Why it is not reachable |
|---|---|
| CVE-2026-50580, ECDHE-PSK client buffer overflow (2026-07) | Needs an oversized PSK identity configured on the client. No PSK is configured. A server choosing a PSK suite stops the handshake at "got no private key for PSK" (`ssl_cli.c`) before an identity is written |
| CVE-2026-49300, X.509 CA bit forgery via malformed basicConstraints (2026-07) | Needs a certificate with malformed basicConstraints to chain to a trusted CA. V7 trusts only the Mozilla CA bundle, whose CAs do not issue such certificates. The advisory's scenario is systems that accept uploaded certificates |
| CVE-2026-93844, renegotiation use-after-free (2026-11) | Needs `MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH`, which is not compiled in |
| CVE-2025-27810, authentication bypass after an allocation failure (2025-03) | Needs an attacker who can make an allocation or driver call fail at one specific handshake step |
| CVE-2023-43615, stream-cipher overread (2023-10) | Only NULL and RC4 suites. NULL is not compiled in, and RC4 is removed from the suite list |
| CVE-2021-44732, double free in `mbedtls_ssl_set_session()` (2021-12) | curl calls it for session reuse, but the flaw needs an out-of-memory failure inside it. That is a crash at most, and it is not attacker-controlled |
| CVE-2026-50581, extended master secret failure ignored (2026-07) | Needs a hash or allocation failure. For 2.16 the impact is master-secret uniqueness only, and only when both peers are affected |
| CVE-2026-54441, signature-algorithm restrictions on the chain (2026-07) | Only for applications that set `mbedtls_ssl_conf_sig_algs()`. Neither curl nor FFmpeg does |
| CVE-2026-50586, NewSessionTicket disclosure (2026-07) | TLS server only |
| CVE-2026-35336, `mbedtls_ecdh_calc_secret()` overflow (2026-07) | Direct API misuse with a too-small buffer. TLS's own use is not affected |
| CVE-2026-50585, incomplete session reset (2026-07) | `badmac_seen` matters only with a DTLS bad-MAC limit. V7 uses no DTLS |
| 2020-07, 2020-09 (×3), 2021-07 (×2), CVE-2025-59438 | Local side channels (attacker on the same device), private-key import, DHE-PSK or CBC-padding timing through local measurement. V7 holds no private keys and uses no PSK |

Not affecting 2.16 at all, by the advisories' own version ranges: CVE-2026-50587, CVE-2026-115488, CVE-2026-50583,
CVE-2026-90471, CVE-2023-45199, CVE-2026-73064, and every TLS 1.3 / PSA / LMS / PKCS7 advisory. 2.16 has none of that
code.

**2.16 is an old LTS branch** that receives no further fixes. This is the main reason to move to a maintained Mbed TLS
in the next release.

## 3. libcurl 7.80.0

Source: curl.se/docs/vuln-7.80.0.html. It lists 80 published problems that affect 7.80.0: 1 high, 17 medium and 62
low. Each was matched against the build and use in §1.

- **The only high one, CVE-2023-38545 (SOCKS5 heap overflow):** needs a SOCKS5 proxy. V7 sets no proxy, and the
  console has no proxy environment. **Not reachable.**
- **Reachable, denial of service only:**
  - **CVE-2023-23916** (medium; fixed 7.88.0) and **CVE-2022-32206** (medium; fixed 7.83.1): an unbounded chain of
    content encodings (`Accept-Encoding` is on for catalogue requests).
  - A server the user added could make the app use a lot of memory or close. It cannot read or change data. This is
    the same trust a user already gives that server's catalogue.
- **Not reachable** (the feature is not used, not built, or not allowed by V7's settings):
  - Every FTP, SFTP/SCP/SSH, TELNET, TFTP, IMAP, SMB, LDAP and SMTP issue (the protocols are limited to HTTP and
    HTTPS).
  - Every cookie, HSTS, netrc, proxy, Digest / Negotiate / NTLM / bearer authentication, MIME, IDN, HTTP/2,
    CERTINFO, SigV4 and `-J`/`-O` (curl tool) issue.
  - Connection-reuse issues that need those features or changing TLS options between transfers.
  - TLS-backend issues of GnuTLS, OpenSSL, wolfSSL or Schannel.
  - CVE-2023-28320 (needs signal-based timeouts; V7 sets `NOSIGNAL`).
  - CVE-2025-0725 (needs zlib older than 1.2.0.3).
  - CVE-2022-27774 / 27776 (credentials or cookies sent along a redirect). V7 sends no `Authorization` or
    `Cookie` headers through curl's redirect following. Catalogue requests follow redirects themselves and check
    each one.
- **Low, noted:** CVE-2026-94266 (a password in the effective URL). V7 never writes URLs with credentials to logs
  or diagnostics (host test `privacy_log_statements_never_pass_secrets`).

## 4. FFmpeg 5.0

Sources: ffmpeg.org/security.html and the fixing commits on github.com/FFmpeg/FFmpeg. The 5.0 branch ended with
5.0.3; its 6 CVEs, and the 24 CVEs listed as fixed only in 5.1.x, were each checked: is the code built into V7's
FFmpeg, and does the upstream fix apply to 5.0 unchanged?

**Fixed in the final build** (`scripts/ffmpeg-patches/cve-backports-5.0.sh`, upstream commits unchanged):

| CVE | Component | Upstream | Reach in V7 Player |
|---|---|---|---|
| CVE-2022-1475 | G.729 parser, integer overflow | 95322e07 | a stream with G.729 audio |
| CVE-2022-3109 | VP3 decoder, unchecked allocation | 2cdddcd6 | only after an out-of-memory failure |
| CVE-2022-3341 | NUT demuxer, unchecked allocation | 481e81be | only after an out-of-memory failure |
| CVE-2023-49502 | bwdif filter, small chroma planes | 8e6c82ce | V7 deinterlaces with bwdif |
| CVE-2025-22919 | audio buffer source, sample rate 0 | 1446e37d | every audio filter chain V7 builds |
| CVE-2024-35366 | SBG demuxer, negative duration | 0bed22d5 | a crafted file |
| CVE-2024-36616 | Westwood VQA demuxer, overflow | 86f73277 | a crafted file |
| CVE-2024-36617 | CAF demuxer, overflow | d973fcbc | a crafted file |
| CVE-2023-47342 | RTSP, stream index | e4d5ac8d | built, but the `rtsp` protocol is not |
| CVE-2025-59731/59732/59733 | EXR decoder, out-of-bounds | ec959281, 20708b95, 0469d68a | a crafted file |

Isolation: libavcodec differs from the validated build only in `exr.o`, `g729_parser.o` and `vp3.o`; libavformat only
in `cafdec.o`, `nutdec.o`, `rtsp.o`, `sbgdec.o` and `westwood_vqa.o`; libavfilter only in `buffersrc.o` and
`vf_bwdif.o`; libavutil, libswresample and libswscale are identical (`scripts/compare-static-libs.py`).

**Open, with the reason:**

| CVE | Component | Why not fixed |
|---|---|---|
| CVE-2022-48434 | frame threading with an FFmpeg hwaccel | not reachable: `--disable-hwaccels` (V7's PS4 decoder is its own decoder) |
| CVE-2022-3964/3965 | RPZA / SMC encoders | not built (`--disable-encoders`) |
| CVE-2022-2566 | MP4 demuxer (`mov.c`) | the fix does not apply to 5.0; a hand port into the most-used demuxer is not worth the risk for an out-of-bounds read |
| CVE-2024-7055 | PNM decoder | the fix does not apply to 5.0 |
| CVE-2024-36613 | DXA demuxer | the fix does not apply to 5.0 |
| CVE-2025-9951 | JPEG 2000 decoder | only one of its two parts applies; not applied half |
| CVE-2023-50007, CVE-2023-50008, CVE-2024-31582, CVE-2025-0518 | afwtdn, colorcorrect, codecview, pan filters | built, but V7 never places these filters (it uses bwdif, aresample, equalizer, acompressor, alimiter) |
| CVE-2023-6602 / CVE-2023-6604 | HLS demuxer: a playlist that makes FFmpeg probe a segment as an unexpected format | applies, but deliberately not applied: the fix (91d96dc8, `extension_picky`) refuses every HLS segment whose file name does not match its format, and live IPTV streams commonly serve segments named `.php`, `.html` or `.jpg`. It would stop such channels playing. What it guards against (a segment decoded as a text or XBIN picture) costs memory and processor time on that channel, a denial of service of the channel, not a memory error |
| CVE-2023-6605, CVE-2025-59728 (DASH), CVE-2024-7272 (swresample layouts), others | various | not built (DASH, PPC, Rockchip), or the 5.1 fix depends on code 5.0 does not have |

- **The realistic risk** that remains is a malformed file or stream that makes V7 Player close. Such a file can only
  come from a source the user added themselves or from local media. The app's crash guard and data recovery keep user
  data safe when it closes.

## 5. Subtitles: libass 0.14.0, FreeType 2.10.1, FriBidi 1.0.4

PacBrew's prebuilt copies are replaced by the same releases rebuilt with PacBrew's recipe flags and four fixes
(`scripts/build-media-libs-patched.sh`, patches in `scripts/media-libs-patches/`). Rebuilt without the fixes, all 76
objects are identical to PacBrew's, so the recipe is exact.

| CVE | Library | Issue | Reach |
|---|---|---|---|
| CVE-2020-15999 | FreeType | heap overflow on a PNG glyph in a font | fonts embedded in a Matroska file |
| CVE-2025-27363 | FreeType | out-of-bounds write on composite glyphs (actively exploited elsewhere) | fonts embedded in a Matroska file |
| CVE-2019-18397 | FriBidi | stack/heap overflow on long right-to-left text | any subtitle |
| CVE-2020-24994 | libass | stack overflow on nested `\t` tags | any ASS subtitle |

Differing objects: FreeType `truetype.o`, `sfnt.o`; FriBidi `fribidi-bidi.o`; libass `ass_render.o`,
`ass_render_api.o`, `ass_parse.o`, `ass_bitmap.o` (one structure grew). `tests/media-libs-security/check.sh` renders
ordinary subtitles with the old and new libraries at 19 times (identical pixels), and shows the crafted cases
crashing the old libraries and not the new ones (libass: 100,000 nested `\t`; FriBidi under AddressSanitizer). The
PS4 build refuses to link the sysroot's copies (linker map check in the build scripts).

## 6. Posters: stb_image

stb_image decodes the PNG, JPEG, GIF and BMP posters, logos and backdrops that providers and add-ons serve. libcross2d
carries v2.23 (2019). A mutation fuzzer under AddressSanitizer finds an out-of-bounds read in its JPEG decoder within
200,000 mutants (CVE-2021-37789 class), and v2.23 has the published issues since 2019 (CVE-2021-28021,
CVE-2022-28041/28042, CVE-2023-45661/45662/45663/45664/45666/45667).

The final build uses stb_image **v2.34** (`third_party/stb`) with one upstream change reverted. Commit 3f9200aa (a
speed-up for malformed progressive JPEGs) also cuts short valid progressive JPEGs: 59 of 886 test images decoded
differently from libjpeg's reference. `tests/images-security/check.sh` decodes 1,496 valid images (the repository's
pictures and real screens, plus generated JPEG / PNG / GIF / BMP variants) with both versions: all decode to
identical pixels except two BMPs that v2.23 decoded wrongly. The fuzzer passes 200,000 mutants on the new decoder.
libcross2d's `stb_image_write.h` is unchanged (it writes V7's own pictures only).

## 7. Torrents: libtorrent-rasterbar 2.0.16 (with Boost 1.86, headers only)

Built by `scripts/build-libtorrent.sh` from the pinned 2.0.16 release (SHA-256 checked). It uses libtorrent's own
peer encryption (`pe_crypto`), with **no** OpenSSL or other TLS library. Torrent peers, DHT nodes and trackers are
untrusted network input, so this library was checked like the others (2026-12-11):

- The only advisory naming the 2.0 series, CVE-2023-30801, is fixed from 2.0.9 on. 2.0.16 is not affected.
- The other advisories (CVE-2009-1760, path traversal; CVE-2016-5301, denial of service) concern 0.14 and 1.1 only.
- Boost is used as headers only (Asio, System, Multiprecision, Pool, CRC). No Boost advisory concerns these parts.

Nothing to apply.
- A torrent plays only when the user opens it.
- Its files go into a folder of V7's own torrent cache (`save_path`, `src/torrent/engine.cpp`).
- libtorrent removes `..` and absolute parts from the file names in torrent metadata. This is its fix for
  CVE-2009-1760.

## 8. Recommendation

1. Release 1.0.0 with the libraries as validated on the console, carrying the targeted fixes above. **Done on the
   console on 2026-12-11:**
   - The final engineering build NG28FIX1R-1ebcd99bf771 passed Full Validation 116 of 116, with no warnings,
     failures, crashes or time-outs (`play-sub-sami` and `play-restore-60` pass too).
   - The owner played their own IPTV, Stremio, torrent and 4K sources normally.
   - Its log has the same kinds of warnings and errors as NG28-FIX1's, all from deliberately broken test media.
2. For a later release, one library at a time, each with a full console validation:
   - libcurl content-encoding fixes CVE-2022-32206 and CVE-2023-23916 (a malicious server can exhaust memory);
   - Mbed TLS 2.28 LTS or 3.6 LTS (3.6 lifts the IP-address limitation of §2.1);
   - a maintained FFmpeg release with a matching libmpv.
