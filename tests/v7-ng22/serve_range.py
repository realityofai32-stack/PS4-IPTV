#!/usr/bin/env python3
"""NG22, PC: serves one folder over HTTP with byte ranges, as an Xtream provider serves a film file.

    serve_range.py <folder> <port> [<bytes per second>]

Content-Length, Accept-Ranges, 206 + Content-Range for "bytes=a-" and "bytes=a-b". With a rate, every answer is
sent at that speed (a home connection to a provider), so a re-read after a track switch costs what it costs there.
"""
import http.server
import os
import re
import socketserver
import sys
import time

ROOT = os.path.abspath(sys.argv[1])
PORT = int(sys.argv[2])
RATE = float(sys.argv[3]) if len(sys.argv) > 3 else 0.0


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        sys.stderr.write('%s %s\n' % (self.command, fmt % args))

    def do_GET(self):
        name = os.path.basename(self.path.split('?', 1)[0])
        path = os.path.join(ROOT, name)
        if not name or not os.path.isfile(path):
            self.send_error(404)
            return
        size = os.path.getsize(path)
        start, end = 0, size - 1
        m = re.match(r'bytes=(\d+)-(\d*)$', self.headers.get('Range', ''))
        if m:
            start = int(m.group(1))
            if m.group(2):
                end = min(int(m.group(2)), size - 1)
            if start >= size:
                self.send_response(416)
                self.send_header('Content-Range', 'bytes */%d' % size)
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
            self.send_response(206)
            self.send_header('Content-Range', 'bytes %d-%d/%d' % (start, end, size))
        else:
            self.send_response(200)
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Type', 'video/x-matroska')
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        with open(path, 'rb') as f:
            f.seek(start)
            left = end - start + 1
            began = time.monotonic()
            sent = 0
            try:
                while left > 0:
                    chunk = f.read(min(65536, left))
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    left -= len(chunk)
                    sent += len(chunk)
                    if RATE > 0:
                        due = began + sent / RATE
                        wait = due - time.monotonic()
                        if wait > 0:
                            time.sleep(wait)
            except (BrokenPipeError, ConnectionResetError):
                pass


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


if __name__ == '__main__':
    Server(('127.0.0.1', PORT), Handler).serve_forever()
