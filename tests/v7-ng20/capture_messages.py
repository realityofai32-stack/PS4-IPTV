#!/usr/bin/env python3
"""NG20, PC: capture what the console's mpv 0.34.1 + FFmpeg 5.0 tells a client in network situations.

Serves (loopback, standard library only):
  /status/<code>            that HTTP status
  /vod/<name>               a file from the media folder (Range supported)
  /live.ts                  a TS file sent at its real-time rate (the bitrate is given), looped
  /drop.ts                  the same, connection closed after 4 s, then 403 for every later request
  /hls/live.m3u8            a live HLS list over the media folder's seg*.ts (1 s segments), segment 3 answers 404
  /slow.ts                  the TS at 70 % of its real-time rate
Runs tests/v7-ng20/check_messages.sh for each scenario and writes <out>/<scenario>.tsv.

Usage: capture_messages.py <out dir> <TS file> <TS bitrate bit/s> <HLS segment dir> <mkv file> <bad subtitle file>
"""
import functools
import http.server
import os
from pathlib import Path
import socketserver
import subprocess
import sys
import threading
import time

REPO = Path(__file__).resolve().parents[2]


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def handler(ts, rate, segs, mkv):
    state = {"dropped": False, "start": time.time()}
    segments = sorted(p for p in Path(segs).glob("seg*.ts"))

    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *a):
            pass

        def status(self, code):
            self.send_response(code)
            self.send_header("Content-Length", "0")
            self.end_headers()

        def paced(self, data, speed, close_after=None):
            self.send_response(200)
            self.send_header("Content-Type", "video/mp2t")
            self.end_headers()
            chunk = max(1, int(rate * speed / 8 / 20))   # 50 ms of data
            pos, t0 = 0, time.time()
            try:
                while True:
                    if close_after is not None and time.time() - t0 > close_after:
                        state["dropped"] = True
                        self.close_connection = True
                        return
                    if pos >= len(data):
                        pos = 0
                    self.wfile.write(data[pos:pos + chunk])
                    pos += chunk
                    time.sleep(0.05)
            except (BrokenPipeError, ConnectionResetError):
                return

        def do_GET(self):
            path = self.path.split("?", 1)[0]
            if path.startswith("/status/"):
                return self.status(int(path.split("/")[2]))
            if path == "/live.ts":
                return self.paced(Path(ts).read_bytes(), 1.0)
            if path == "/slow.ts":
                return self.paced(Path(ts).read_bytes(), 0.7)
            if path == "/drop.ts":
                if state["dropped"]:
                    return self.status(403)
                return self.paced(Path(ts).read_bytes(), 1.0, close_after=4)
            if path == "/hls/live.m3u8":
                now = int(time.time() - state["start"])
                first = max(0, now - 5)
                lines = ["#EXTM3U", "#EXT-X-VERSION:3", "#EXT-X-TARGETDURATION:1", f"#EXT-X-MEDIA-SEQUENCE:{first}"]
                for n in range(first, now + 1):
                    lines += ["#EXTINF:1.000,", f"seg{n}.ts"]
                body = ("\n".join(lines) + "\n").encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/vnd.apple.mpegurl")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                return self.wfile.write(body)
            if path.startswith("/hls/seg"):
                n = int(path[len("/hls/seg"):-3])
                if n == 3:
                    return self.status(404)
                body = segments[n % len(segments)].read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "video/mp2t")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                return self.wfile.write(body)
            if path == "/vod/film.mkv":
                data = Path(mkv).read_bytes()
                start, end = 0, len(data) - 1
                rng = self.headers.get("Range")
                if rng and rng.startswith("bytes="):
                    a, _, b = rng[6:].partition("-")
                    start = int(a or 0)
                    end = int(b) if b else end
                body = data[start:end + 1]
                self.send_response(206 if rng else 200)
                self.send_header("Accept-Ranges", "bytes")
                self.send_header("Content-Length", str(len(body)))
                if rng:
                    self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
                self.end_headers()
                return self.wfile.write(body)
            return self.status(404)

    return H


def main(out, ts, rate, segs, mkv, badsub):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    srv = Server(("127.0.0.1", 0), handler(ts, int(rate), segs, mkv))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{srv.server_address[1]}"
    scenarios = [
        ("http-403", f"{base}/status/403", 8, "live", None),
        ("http-404", f"{base}/status/404", 8, "live", None),
        ("http-401", f"{base}/status/401", 8, "live", None),
        ("http-500", f"{base}/status/500", 12, "live", None),
        ("http-503", f"{base}/status/503", 12, "live", None),
        ("dns", "http://v7-ng20-no-such-host.invalid/live.ts", 12, "live", None),
        ("refused", "http://127.0.0.1:1/live.ts", 12, "live", None),
        ("live-ts", f"{base}/live.ts", 10, "live", None),
        ("live-slow", f"{base}/slow.ts", 14, "live", None),
        ("live-drop-403", f"{base}/drop.ts", 30, "live", None),
        ("hls-seg404", f"{base}/hls/live.m3u8", 14, "live", None),
        ("vod-http", f"{base}/vod/film.mkv", 6, "vod", None),
        ("vod-badsub", f"{base}/vod/film.mkv", 6, "vod", badsub),
    ]
    only = os.environ.get("V7_ONLY")
    for name, url, secs, mode, sub in scenarios:
        if only and name not in only.split(","):
            continue
        args = [str(REPO / "tests/v7-ng20/check_messages.sh"), url, str(secs), mode] + ([sub] if sub else [])
        t0 = time.time()
        with (out / f"{name}.tsv").open("w") as f:
            subprocess.run(args, stdout=f, stderr=subprocess.STDOUT, check=False)
        text = (out / f"{name}.tsv").read_text(errors="replace")
        end = [l for l in text.splitlines() if l.startswith("#END")]
        print(f"{name}: {time.time() - t0:.1f} s, {text.count(chr(10))} lines, {end[0] if end else 'no end'}")
        sys.stdout.flush()
    srv.shutdown()


if __name__ == "__main__":
    main(*sys.argv[1:])
