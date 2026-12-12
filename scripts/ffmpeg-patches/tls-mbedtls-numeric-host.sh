#!/usr/bin/env bash
# HTTPS host check for IP-literal hosts (V7 NG26-FIX1). Upstream FFmpeg commit 57a2e704b4a6eda5d061b45aacde6b19c026bfc0
# "avformat/tls_mbedtls: set the expected hostname for numeric hosts" (CWE-297; CVE-2026-107660), applied unchanged
# to an unpacked ffmpeg-5.0 tree (the current directory):
#
#   libavformat/tls_mbedtls.c  tls_open(): mbedtls_ssl_set_hostname() also for numeric hosts
#
# Before, a connection to https://<IP address>/ skipped mbedtls_ssl_set_hostname(), so Mbed TLS checked the chain but
# not the name: any CA-trusted certificate for an unrelated name was accepted. Every TLS connection FFmpeg makes goes
# through this function (the stream itself, each HTTP redirect, HLS playlists, segments and keys), so all of them are
# covered.
#
# With the Mbed TLS 2.16.6 that V7 links, the expected name is matched against the certificate's dNSName entries
# (or, without a subjectAltName extension, its CN). 2.16 does not read iPAddress entries, so a certificate issued for
# the IP address itself is refused as well (CN mismatch). The patch fails closed: there is no fallback without the
# name check. V7's libcurl already behaves this way for IP-literal hosts.
set -euo pipefail
python3 -I - <<'PY'
import sys
path = "libavformat/tls_mbedtls.c"
old = "    if (!shr->listen && !shr->numerichost) {\n        if ((ret = mbedtls_ssl_set_hostname(&tls_ctx->ssl_context, shr->host)) != 0) {\n"
new = "    if (!shr->listen) {   /* also for numeric hosts: FFmpeg 57a2e704, V7 NG26-FIX1 */\n        if ((ret = mbedtls_ssl_set_hostname(&tls_ctx->ssl_context, shr->host)) != 0) {\n"
s = open(path).read()
if new in s:
    sys.exit(0)
if s.count(old) != 1:
    sys.exit(f"{path}: unexpected source")
s = s.replace(old, new)
if "numerichost" in s:
    sys.exit(f"{path}: numerichost still referenced")
open(path, "w").write(s)
PY
