#!/usr/bin/env python3
"""NG25, PC: serves one folder of films the ways providers do, for the subtitle check's HTTP test
(tests/v7-ng25/subcheck_http_it.cpp). Loopback only: 127.0.0.1 and 127.0.0.2 (another host for redirects).

    serve_films.py <folder> <port file> [<bytes per second>]

Paths (on either address):
  /plain/<name>    byte ranges ("bytes=a-b", "bytes=a-"): 206 + Content-Range; else 200 with the whole file
  /redir/<name>    302 to http://127.0.0.2:<port>/plain/<name>?token=t (a provider's streaming server)
  /norange/<name>  ignores Range: 200 with the whole file
  /forbid/<name>   403
  /slow/<name>     as /plain, sent at 4 MB/s (a check that is still reading when a stream opens)
  /_log            the requests so far as JSON (path, range, user agent, X-V7-Test header); /_reset clears it
With a rate, file bodies are sent at that speed (a home connection).
"""

import http.server
import json
import os
import re
import socketserver
import sys
import threading
import time

ROOT = os.path.abspath(sys.argv[1])
PORT_FILE = sys.argv[2]
RATE = float(sys.argv[3]) if len(sys.argv) > 3 else 0.0
LOG = []
LOCK = threading.Lock()
PORT = [0]


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        pass

    def reply(self, code, body=b'', ctype='text/plain', headers=()):
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split('?', 1)[0]
        if path == '/_log':
            with LOCK:
                self.reply(200, json.dumps(LOG).encode(), 'application/json')
            return
        if path == '/_reset':
            with LOCK:
                LOG.clear()
            self.reply(204)
            return
        parts = path.strip('/').split('/')
        rng = self.headers.get('Range', '')
        with LOCK:
            LOG.append({'host': self.server.server_address[0], 'path': path, 'range': rng,
                        'agent': self.headers.get('User-Agent', ''), 'test': self.headers.get('X-V7-Test', '')})
        if len(parts) != 2:
            self.reply(404)
            return
        mode, name = parts
        full = os.path.join(ROOT, os.path.basename(name))
        if not os.path.isfile(full):
            self.reply(404)
            return
        if mode == 'redir':
            self.reply(302, headers=[('Location', 'http://127.0.0.2:%d/plain/%s?token=t' % (PORT[0], name))])
            return
        if mode == 'forbid':
            self.reply(403)
            return
        size = os.path.getsize(full)
        start, end, ranged = 0, size - 1, False
        m = re.match(r'bytes=(\d+)-(\d*)$', rng)
        if m and mode in ('plain', 'slow'):
            start = int(m.group(1))
            if m.group(2):
                end = min(int(m.group(2)), size - 1)
            if start >= size:
                self.reply(416, headers=[('Content-Range', 'bytes */%d' % size)])
                return
            ranged = True
        self.send_response(206 if ranged else 200)
        self.send_header('Content-Type', 'video/x-matroska')
        self.send_header('Accept-Ranges', 'bytes' if mode in ('plain', 'slow') else 'none')
        if ranged:
            self.send_header('Content-Range', 'bytes %d-%d/%d' % (start, end, size))
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        try:
            with open(full, 'rb') as f:
                f.seek(start)
                left = end - start + 1
                while left > 0:
                    piece = f.read(min(left, 256 * 1024))
                    if not piece:
                        break
                    self.wfile.write(piece)
                    left -= len(piece)
                    rate = 4e6 if mode == 'slow' else RATE
                    if rate > 0:
                        time.sleep(len(piece) / rate)
        except (BrokenPipeError, ConnectionResetError):
            pass


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


first = Server(('127.0.0.1', 0), Handler)
PORT[0] = first.server_address[1]
second = Server(('127.0.0.2', PORT[0]), Handler)
threading.Thread(target=second.serve_forever, daemon=True).start()
with open(PORT_FILE + '.tmp', 'w') as f:
    f.write(str(PORT[0]))
os.replace(PORT_FILE + '.tmp', PORT_FILE)
first.serve_forever()
