#!/usr/bin/env python3
"""Run startup-test (test_startup.cpp) many times, each in a new process, over a loopback HTTP server whose speed and
latency change from run to run. Prints every abnormal end with its signal and output.
Usage: startup_matrix.py <startup-test> <media file> <start seconds> <runs per case> [cpu list]"""
import collections, http.server, os, random, re, signal, subprocess, sys, threading, time


def main():
    program, media, start, runs = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
    cpus = sys.argv[5] if len(sys.argv) > 5 else None
    size = os.path.getsize(media)
    speed = {"latency": 0.0, "rate": 0.0}

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *_):
            pass

        def do_GET(self):
            first, last = 0, size - 1
            match = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
            if match:
                first = int(match[1])
                last = int(match[2]) if match[2] else last
            time.sleep(random.uniform(0, speed["latency"]))
            self.send_response(206 if match else 200)
            self.send_header("Content-Type", "video/x-matroska")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(last - first + 1))
            if match:
                self.send_header("Content-Range", f"bytes {first}-{last}/{size}")
            self.end_headers()
            try:
                with open(media, "rb") as f:
                    f.seek(first)
                    left = last - first + 1
                    while left > 0:
                        chunk = f.read(min(65536, left))
                        self.wfile.write(chunk)
                        left -= len(chunk)
                        if speed["rate"]:
                            time.sleep(len(chunk) / speed["rate"])
            except (BrokenPipeError, ConnectionResetError):
                self.close_connection = True

    class Server(http.server.ThreadingHTTPServer):
        daemon_threads = True

        def handle_error(self, *_):
            pass

    cases = [(p, s, hz, w) for w in ("start", "seek", "toggle", "enable") for hz in (0, 59.94)
             for p, s in ((1, 1), (1, 2), (1, 0), (0, 1), (2, 1))]
    result, bad = collections.Counter(), 0
    with Server(("127.0.0.1", 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = f"http://127.0.0.1:{server.server_port}/episode.mkv"
        for n in range(runs):
            for case in cases:
                speed["latency"] = random.choice([0, 0.05, 0.4])
                speed["rate"] = random.choice([0, 0, 8e6, 3e6])
                picture, smooth, hz, what = case
                cmd = [program, url, str(picture), str(smooth), start, str(hz), "1.6", what]
                if cpus:
                    cmd = ["taskset", "-c", cpus] + cmd
                try:
                    r = subprocess.run(cmd, capture_output=True, text=True, timeout=90)
                    code, text = r.returncode, r.stdout + r.stderr
                except subprocess.TimeoutExpired as e:
                    code, text = "hang", (e.stdout or b"").decode() + (e.stderr or b"").decode()
                ok = code == 0
                result[(case, ok)] += 1
                if not ok:
                    bad += 1
                    name = signal.Signals(-code).name if isinstance(code, int) and code < 0 else code
                    print(f"FAILED {case} latency {speed['latency']} rate {speed['rate']}: {name}\n{text[-1500:]}", flush=True)
    for (case, ok), count in sorted(result.items(), key=str):
        if not ok:
            print("bad", case, count)
    print(f"{sum(result.values())} starts, {bad} bad")
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
