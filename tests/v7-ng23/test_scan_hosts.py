#!/usr/bin/env python3
# NG23: scripts/scan-git-history.py's placeholder rule. Reserved names (RFC 2606 / 6761) and the documented placeholders
# are never findings, in any letter case; any other host is (verify-ps4iptv check 12's three old FAILs were synthetic
# fixtures: Media.Example.com, cdn.test, guard-test.invalid; and example.com matched inside other names before).
import importlib.util
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('scan', os.path.join(here, '..', '..', 'scripts', 'scan-git-history.py'))
scan = importlib.util.module_from_spec(spec)
spec.loader.exec_module(scan)
cases = [(b'http://Media.Example.com:8080', True), (b'https://user:pass@cdn.test', True),
         (b'http://guard-test.invalid:8080', True), (b'http://cdn.example.com', True), (b'http://EXAMPLE.ORG', True),
         (b'http://a.b.example', True), (b'http://host:8080', True), (b'http://127.0.0.1:9', True),
         (b'http://localhost', True), (b'http://notexample.com', False), (b'http://example.com.evil.net', False),
         (b'http://iptv.provider.tv:8080', False), (b'https://cdn.testing.io', False),
         (b'http://u:p@real-host.net', False), (b'http://myhost:8080', False), (b'http://10.0.0.5:8000', False)]
failures = [(u, want) for u, want in cases if scan.placeholder_host(u) != want]
for u, want in failures:
    print('FAIL %s: expected %s' % (u.decode(), 'placeholder' if want else 'reported'))
print('%d checks, %d failures' % (len(cases), len(failures)))
sys.exit(1 if failures else 0)
