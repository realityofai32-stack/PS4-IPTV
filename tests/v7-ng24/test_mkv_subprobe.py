#!/usr/bin/env python3
"""NG24, PC: self-test of tests/v7-ng24/mkv_subprobe.py.
    test_mkv_subprobe.py <layouts dir> <fake server dir>
<layouts dir>: the files tests/v7-ng24/mkv_layouts.py wrote from build/v7-ng22-work/submedia/ng22-subs-normal.mkv
(ng22-subs-normal-<layout>.mkv). <fake server dir>: a folder whose only use is to hold 80105.mkv for a local HTTP
server (tests/v7-ng22/serve_range.py serves any path by its last part); this test makes 80105.mkv there as a
symbolic link to the subs-at-start layout if it is missing, and writes nothing else anywhere.

1. Verdicts: each layout's two subtitle tracks (numbers 4 and 5) get the verdict that layout is.
2. Privacy, through --xtream with a server address, user name and password given in the environment, as the
   viewer would type them: the report (text and JSON), an HTTP 404 and an unreachable server never show the
   address, the port, the user name or the password, and the report names the film only as "Xtream movie <id>".
Exit status 0 = all passed.
"""
import json
import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE = os.path.join(HERE, 'mkv_subprobe.py')
SERVER = os.path.join(HERE, '..', 'v7-ng22', 'serve_range.py')

EXPECT = {
    'interleaved': 'IN PLACE',
    'subs-at-start': 'AT THE START',
    'subs-at-end': 'AT THE END',
    'subs-early-60': 'EARLY',
    'subs-late-60': 'LATE',
    'undeclared': 'UNDECLARED',
    'empty': 'EMPTY',
}

failures = []


def check(ok, what):
    print('%s %s' % ('ok  ' if ok else 'FAIL', what))
    if not ok:
        failures.append(what)


def run_probe(args, env=None):
    p = subprocess.run([sys.executable, '-I', PROBE] + args, capture_output=True, text=True, timeout=600,
                       env=env, stdin=subprocess.DEVNULL)
    return p.returncode, p.stdout, p.stderr


def free_port():
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    port = s.getsockname()[1]
    s.close()
    return port


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    layouts, fake = (os.path.abspath(a) for a in sys.argv[1:])

    # 1. verdicts
    for layout, want in EXPECT.items():
        path = os.path.join(layouts, 'ng22-subs-normal-%s.mkv' % layout)
        if not os.path.isfile(path):
            check(False, '%s: %s is missing (run mkv_layouts.py first)' % (layout, path))
            continue
        code, out, err = run_probe([path, '--json'])
        if code != 0:
            check(False, '%s: the probe failed: %s' % (layout, err.strip()[-300:]))
            continue
        verdicts = json.loads(out)['verdicts']
        for track in ('4', '5'):
            got = verdicts.get(track, '')
            check(got.startswith(want + ':'), '%s track %s: %s (wanted %s)' % (layout, track, got[:60], want))

    # 2. privacy through --xtream
    if not os.path.isdir(fake):
        raise SystemExit('no such folder: %s' % fake)
    film = os.path.join(fake, '80105.mkv')
    if not os.path.exists(film):
        os.symlink(os.path.join(layouts, 'ng22-subs-normal-subs-at-start.mkv'), film)
    port = free_port()
    server = subprocess.Popen([sys.executable, '-I', SERVER, fake, str(port)], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                socket.create_connection(('127.0.0.1', port), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.1)
        user, password = 'probeuser7731', 'probepass9265'
        secrets = ['127.0.0.1', str(port), user, password]
        env = dict(os.environ, V7_PROBE_SERVER='http://127.0.0.1:%d' % port, V7_PROBE_USER=user,
                   V7_PROBE_PASSWORD=password)

        def private(name, text):
            leaked = [s for s in secrets if s in text]
            check(not leaked, '%s: nothing private shown%s' % (name, ' (leaked: %s)' % leaked if leaked else ''))

        code, out, err = run_probe(['--xtream', '80105', '--windows', '6'], env)
        check(code == 0 and 'AT THE START' in out, 'report over HTTP: the subs-at-start verdict')
        private('text report', out + err)
        code, out, err = run_probe(['--xtream', '80105', '--windows', '6', '--json'], env)
        ok = code == 0 and json.loads(out).get('source') == 'Xtream movie 80105.mkv'
        check(ok, 'JSON report: the film named only as "Xtream movie 80105.mkv"')
        private('JSON report', out + err)
        code, out, err = run_probe(['--xtream', '99999'], env)
        check(code != 0 and 'HTTP 404' in out + err, 'missing film: "HTTP 404" reported')
        private('HTTP 404', out + err)
    finally:
        server.terminate()
        server.wait(timeout=10)
    closed = free_port()
    env = dict(os.environ, V7_PROBE_SERVER='http://127.0.0.1:%d' % closed, V7_PROBE_USER='probeuser7731',
               V7_PROBE_PASSWORD='probepass9265')
    code, out, err = run_probe(['--xtream', '80105'], env)
    check(code != 0 and 'could not reach the server' in out + err, 'server down: "could not reach the server"')
    leaked = [s for s in ('127.0.0.1', str(closed), 'probeuser7731', 'probepass9265') if s in out + err]
    check(not leaked, 'server down: nothing private shown%s' % (' (leaked: %s)' % leaked if leaked else ''))

    print('%d failure(s)' % len(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
