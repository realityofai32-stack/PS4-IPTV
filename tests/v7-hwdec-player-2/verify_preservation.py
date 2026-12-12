#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only audit against the inventory captured before HW2 changes."""
from pathlib import Path
import getpass
import hashlib
import json
import subprocess
import tarfile

repo = Path(__file__).resolve().parents[2]
evidence = repo / 'build/hwdec-investigation-20261130/hw1-physical-results'
out = repo / 'build/v7-hwdec-player-2/validation'
out.mkdir(exist_ok=True)

def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()

previous = json.loads((evidence / 'checkpoints-before.json').read_text())
for name, sha in previous.items():
    assert digest(repo / name) == sha, name
usb = Path('/run/media') / getpass.getuser() / '16 GB'
inventory = json.loads((evidence / 'usb-inventory.json').read_text())
for entry in inventory:
    path = usb / entry['name']
    assert path.stat().st_size == entry['bytes'] and digest(path) == entry['sha256'], entry['name']
copied = list((evidence / 'usb').rglob('*'))
copied = [p for p in copied if p.is_file()]
for path in copied:
    original = usb / path.relative_to(evidence / 'usb')
    assert digest(path) == digest(original), path.name
before = json.loads((evidence / 'source-before.json').read_text())
changed = []
for name, sha in before.items():
    assert (repo / name).is_file(), 'existing source removed: ' + name
    now = digest(repo / name)
    if now != sha:
        changed.append(dict(file=name, before=sha, after=now))
with tarfile.open(evidence / 'source-before.tar.gz') as archive:
    for entry in changed:
        content = archive.extractfile(entry['file']).read()
        assert hashlib.sha256(content).hexdigest() == entry['before'], entry['file']
# Keep the hardware-proven decoding, Onion/SSE transfer and FFmpeg glue exact.
native_unchanged = [
    'src/player/hwdec/validated/session.cpp',
    'src/player/hwdec/validated/session.h',
    'src/player/hwdec/validated/native_modules.c',
    'src/player/hwdec/validated/ffmpeg_bridge.cpp',
    'src/player/hwdec/hwdec_core.cpp',
    'src/player/hwdec/hwdec_core.h',
    'scripts/ffmpeg-hwdec/ps4dec.c',
    'tests/host/test_i18n.cpp',
]
for name in native_unchanged:
    assert digest(repo / name) == before[name], 'verified code/test changed: ' + name
def git(*args):
    return subprocess.check_output(['git', *args], cwd=repo, text=True)
assert git('rev-parse', 'HEAD') == (evidence / 'start-head').read_text()
assert git('reflog', 'show', '--all', '--format=%H %gD %gs') == (evidence / 'start-reflog').read_text()
release = json.loads((evidence / 'published-release-comparison.json').read_text())
assert digest(repo / 'build/release-v0.5.0/IV0001-IPTV00002_00-IPTV000020002000.pkg') == release['cached_published_package_sha256']
report = dict(status='PASS', existing_checkpoint_files_unchanged=len(previous),
              usb_files_unchanged=len(inventory), preserved_diagnostic_files=copied.__len__(),
              existing_source_files=len(before), changed_files_with_exact_preserved_preimages=changed,
              verified_decoder_and_original_regression_test_unchanged=native_unchanged,
              published_release_preserved=True, HEAD_and_all_reflogs_unchanged=True,
              note='No commits, pushes, publication or user-data edits. USB was read-only.')
(out / 'preservation-checks.json').write_text(json.dumps(report, indent=2) + '\n')
print('PASS preservation:', len(previous), 'checkpoint files,', len(inventory), 'USB files,',
      len(copied), 'copied diagnostics;', len(changed), 'changed existing sources have exact preimages; native decoder/test and Git history unchanged')
