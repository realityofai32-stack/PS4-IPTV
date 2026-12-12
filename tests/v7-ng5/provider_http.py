#!/usr/bin/env python3
"""Serve a synthetic dual-audio Matroska fixture with HTTP range support."""

from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from shutil import copyfileobj
import re
import subprocess
import sys
import threading


class RangeServer(SimpleHTTPRequestHandler):
    def send_head(self):
        request = self.headers.get("Range", "")
        match = re.fullmatch(r"bytes=(\d+)-", request)
        if self.path != "/episode.mkv" or not match:
            return super().send_head()
        path = Path(self.translate_path(self.path))
        size, start = path.stat().st_size, int(match[1])
        if start >= size:
            self.send_error(416)
            return None
        self.server.nonzero_ranges += start > 0
        self.send_response(206)
        self.send_header("Content-Type", "video/x-matroska")
        self.send_header("Content-Range", f"bytes {start}-{size-1}/{size}")
        self.send_header("Content-Length", str(size-start))
        self.end_headers()
        stream = path.open("rb")
        stream.seek(start)
        return stream

    def copyfile(self, source, outputfile):
        try:
            copyfileobj(source, outputfile)
        except (BrokenPipeError, ConnectionResetError):
            pass  # mpv cancels the probe or its lookahead when seeking


def main(out, runner):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    part, movie = out / "clip.mkv", out / "episode.mkv"
    ff = ["ffmpeg", "-v", "error", "-nostdin", "-n"]
    if not part.exists():
        subprocess.run(ff + ["-f", "lavfi", "-i", "testsrc2=s=1920x1080:r=24000/1001:d=8",
                             "-c:v", "libx264", "-threads", "3", "-preset", "veryfast", "-g", "48",
                             "-b:v", "550k", "-pix_fmt", "yuv420p", str(part)], check=True)
    if not movie.exists():
        subprocess.run(ff + [
            "-stream_loop", "-1", "-i", str(part),
            "-f", "lavfi", "-i", "sine=f=440:r=48000",
            "-f", "lavfi", "-i", "sine=f=640:r=48000",
            "-map", "0:v", "-map", "1:a", "-map", "2:a", "-t", "712", "-c:v", "copy", "-c:a", "ac3",
            "-ac", "2", "-b:a", "96k", "-metadata:s:a:0", "language=eng", "-metadata:s:a:1", "language=tur",
            "-disposition:a:0", "default", "-disposition:a:1", "0", str(movie),
        ], check=True)
    with ThreadingHTTPServer(("127.0.0.1", 0), partial(RangeServer, directory=str(out))) as server:
        server.nonzero_ranges = 0
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        try:
            subprocess.run([*runner, f"http://127.0.0.1:{server.server_port}/episode.mkv", "provider"], check=True)
        finally:
            server.shutdown()
            worker.join()
        assert server.nonzero_ranges, "mpv did not exercise an HTTP range seek"


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2:])
