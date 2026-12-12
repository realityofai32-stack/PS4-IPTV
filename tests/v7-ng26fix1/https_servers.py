#!/usr/bin/env python3
"""NG26-FIX1 PC test: three local HTTPS servers on 127.0.0.1 that log every request reaching HTTP, i.e. every
connection whose TLS handshake the client accepted (and so every URL, credentials in its path included, that the
client sent over it).

  host    certificate for DNS:localhost (the real server, reached by host name)
  rogue   certificate for DNS:attacker.example from the same trusted CA (an interceptor's valid certificate)
  ipcert  certificate for IP:127.0.0.1 only (a genuine certificate for the IP address, as CAs issue them)

Usage: https_servers.py <cert dir> <segment.ts> <log file> <port host> <port rogue> <port ipcert>
"""
import http.server
import ssl
import sys
import threading

cert_dir, segment, log_path, p_host, p_rogue, p_ip = sys.argv[1:7]
p_host, p_rogue, p_ip = int(p_host), int(p_rogue), int(p_ip)
media = open(segment, 'rb').read()
lock = threading.Lock()


def playlist(segment_url, key_url=None):
    lines = ['#EXTM3U', '#EXT-X-VERSION:3', '#EXT-X-TARGETDURATION:4', '#EXT-X-MEDIA-SEQUENCE:0']
    if key_url:
        lines.append('#EXT-X-KEY:METHOD=AES-128,URI="%s"' % key_url)
    lines += ['#EXTINF:2.0,', segment_url, '#EXT-X-ENDLIST', '']
    return '\n'.join(lines).encode()


def make_handler(name):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, *args):
            pass

        def send(self, body, ctype, status=200, location=None):
            self.send_response(status)
            if location:
                self.send_header('Location', location)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            with lock, open(log_path, 'a') as log:
                log.write('%s %s\n' % (name, self.path))
            host = 'https://localhost:%d' % p_host
            rogue = 'https://127.0.0.1:%d' % p_rogue
            ip = 'https://127.0.0.1:%d' % p_ip
            path = self.path.split('?')[0]
            routes = {
                '/redirect-rogue': (b'', 'text/plain', 302, rogue + '/live/exampleuser/examplepass/1.ts'),
                '/redirect-ipcert': (b'', 'text/plain', 302, ip + '/live/exampleuser/examplepass/1.ts'),
                '/good.m3u8': (playlist(host + '/good.ts'), 'application/vnd.apple.mpegurl', 200, None),
                '/segment-rogue.m3u8': (playlist(rogue + '/segment.ts?token=exampletoken'),
                                        'application/vnd.apple.mpegurl', 200, None),
                '/key-rogue.m3u8': (playlist(host + '/good.ts', rogue + '/key?token=exampletoken'),
                                    'application/vnd.apple.mpegurl', 200, None),
            }
            if name == 'host' and path in routes:
                self.send(*routes[path])
            elif path == '/key':
                self.send(bytes(16), 'application/octet-stream')
            else:
                self.send(media, 'video/mp2t')
    return Handler


for name, port, cert in (('host', p_host, 'host'), ('rogue', p_rogue, 'rogue'), ('ipcert', p_ip, 'ipcert')):
    server = http.server.ThreadingHTTPServer(('127.0.0.1', port), make_handler(name))
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain('%s/%s.crt' % (cert_dir, cert), '%s/%s.key' % (cert_dir, cert))
    server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
print('ready', flush=True)
threading.Event().wait()
