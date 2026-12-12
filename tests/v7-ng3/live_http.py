#!/usr/bin/env python3
"""Serve synthetic live HLS and MPEG-TS to the mpv integration test over loopback."""

import functools
import http.server
import os
from pathlib import Path
import subprocess
import sys
import threading
import time


def main(out):
    out = Path(out).resolve()
    out.mkdir()
    media = out / "media"
    media.mkdir()
    subprocess.run([
        "ffmpeg", "-v", "error", "-nostdin", "-n",
        "-f", "lavfi", "-i", "testsrc2=s=384x256:r=25:d=40",
        "-f", "lavfi", "-i", "sine=frequency=500:sample_rate=48000:duration=40",
        "-c:v", "libx264", "-pix_fmt", "yuv420p", "-threads:v", "2", "-g", "25", "-sc_threshold", "0",
        "-c:a", "aac", "-f", "hls", "-hls_time", "1", "-hls_list_size", "0",
        "-hls_segment_filename", str(media / "part%02d.ts"), str(media / "vod.m3u8"),
    ], check=True)
    segments = sorted(media.glob("part*.ts"))
    assert len(segments) >= 40   # NG26-FIX2: 5 live plays (60 FPS and 50 FPS), the window grows 1 s a second
    with (media / "broadcast.ts").open("xb") as broadcast:
        for segment in segments:
            broadcast.write(segment.read_bytes())

    start = None
    requests = []

    class Handler(http.server.SimpleHTTPRequestHandler):
        def do_GET(self):
            nonlocal start
            requests.append(self.path)
            if self.path.split("?", 1)[0] != "/live.m3u8":
                return super().do_GET()
            if start is None:
                start = time.monotonic()
            end = min(len(segments), 8 + int(time.monotonic() - start))
            first = max(0, end - 8)
            manifest = ["#EXTM3U", "#EXT-X-VERSION:3", "#EXT-X-TARGETDURATION:1", f"#EXT-X-MEDIA-SEQUENCE:{first}"]
            for segment in segments[first:end]:
                manifest.extend(["#EXTINF:1.000,", segment.name])
            body = ("\n".join(manifest) + "\n").encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/vnd.apple.mpegurl")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Handler, directory=media)) as server:
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        try:
            script = Path(__file__).with_name("check_mpv.sh")
            env = dict(os.environ, V7_TEST_OUT=os.environ.get("V7_TEST_OUT", str(out / "mpv")), V7_MPV_NETWORK="1")
            subprocess.run(["bash", script, f"http://127.0.0.1:{server.server_port}", "live"], env=env, check=True)
        finally:
            server.shutdown()
            worker.join()
    assert any(p.startswith("/part") for p in requests) and "/broadcast.ts" in requests and "/live.m3u8?reopen=1" in requests
    assert "/live.m3u8?reopen=2" in requests


if __name__ == "__main__":
    main(sys.argv[1])
