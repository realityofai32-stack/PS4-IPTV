#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Seal a NEW checkpoint only; never replace a previous checkpoint."""
from pathlib import Path
import hashlib
import json
import shutil
import tarfile

repo = Path(__file__).resolve().parents[2]
build = repo / 'build/v7-hwdec-player-2'
dest = repo / 'build/checkpoint-v7-hwdec-player-2'
evidence = repo / 'build/hwdec-investigation-20261130/hw1-physical-results'
assert not dest.exists(), 'checkpoint exists; preserve it and choose a new checkpoint'

def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for part in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(part)
    return h.hexdigest()

integrity = json.loads((build / 'validation/package-checks.json').read_text())
preservation = json.loads((build / 'validation/preservation-checks.json').read_text())
assert integrity['pkg_integrity_checks'] == 29 and preservation['status'] == 'PASS'
pkg = build / integrity['package']
assert sha(pkg) == integrity['sha256']
checks = {}
logs = {
    'regressions': ('v7-hwdec-player-2-regressions-verified.log', '350197 checks, 0 failures'),
    'lifecycle_sanitizers': ('v7-hwdec-player-2-lifecycle-final.log', 'PASS screen/service lifetime'),
    'client_sanitizers': ('v7-hwdec-player-2-client-final.log', 'PASS production client dispatcher'),
    'filesystem_sanitizers': ('v7-hwdec-player-2-filesystem.log', 'PASS actual minimal FFmpeg5'),
    'lifecycle_reader': ('v7-hwdec-player-2-lifecycle-reader.log', 'PASS lifecycle reader:'),
    'preservation': ('v7-hwdec-player-2-preservation.log', 'PASS preservation:'),
}
for name, (file, expected) in logs.items():
    path = repo / 'build' / file
    content = path.read_text()
    assert expected in content and 'ERROR: AddressSanitizer' not in content and 'runtime error:' not in content
    checks[name] = dict(status='PASS', source_log=file, sha256=sha(path))
ffmpeg_log = repo / 'build/v7-hwdec-player-2-host-checks.log'
ffmpeg = next(line for line in ffmpeg_log.read_text().splitlines() if line.startswith('PASS 9 production Broker+FFmpeg5'))
checks['ffmpeg_sanitizers'] = dict(status='PASS', cases=9, frames=535,
                                 source_log=ffmpeg_log.name, sha256=sha(ffmpeg_log),
                                 note='Completed successfully before an unrelated initial filesystem harness assertion; corrected filesystem case passed separately. HAL simulated on host only.')
helper_log = repo / 'build/v7-hwdec-player-2-regressions.log'
assert '38 checks, 0 failures' in helper_log.read_text()
checks['playback_helpers'] = dict(status='PASS', checks=38, source_log=helper_log.name,
                                note='Already passed during initial full run; no relevant code changed afterward.')
software = repo / 'build/v7-hwdec-player-2-software-check'
units = ['main', 'platform/termination', 'app/app', 'player/playback', 'player/pplay/mpv',
         'player/pplay/video_texture', 'media/local_media', 'screens/local_media_screen', 'screens/discover_screen']
for unit in units:
    source = repo / ('src/' + unit + '.cpp')
    obj = software / ('CMakeFiles/ps4iptv.dir/src/' + unit + '.cpp.obj')
    assert obj.stat().st_mtime_ns >= source.stat().st_mtime_ns, unit
renderer = software / 'libcross2d/CMakeFiles/cross2d.dir/__/__/__/src/platform/sdl_renderer.cpp.obj'
assert renderer.stat().st_mtime_ns >= (repo / 'src/platform/sdl_renderer.cpp').stat().st_mtime_ns
checks['software_only_compile'] = dict(status='PASS', changed_translation_units=10,
                                      note='Both hardware CMake options OFF; native adapter excluded. Compile check, not physical software playback proof.')
checks['ps4_experimental_build'] = dict(status='PASS', package_sha256=integrity['sha256'])
checks['physical_HW2'] = dict(status='REQUIRED', note='Shutdown correction, UI, USB enumeration and full-player50/60fps await console testing. CORE matrix is not repeated.')

dest.mkdir()
v = dest / 'validation'
v.mkdir()
shutil.copy2(pkg, dest / 'V7-PLAYER-HW2-EXPERIMENTAL.pkg')
for source, target in [
    ('tests/v7-hwdec-player-2/README.txt', 'README.txt'),
    ('docs/investigation-v7-hw2-20261130.txt', 'INVESTIGATION.txt'),
    ('LICENSE', 'LICENSE.txt'), ('NOTICE', 'NOTICE.txt'),
]:
    shutil.copy2(repo / source, dest / target)
shutil.copy2(evidence / 'source-before.tar.gz', dest / 'source-before-HW2.tar.gz')
for name in ['package-checks.json', 'preservation-checks.json', 'linked-library-sha256.json',
             'pkg-validate.txt', 'credential-guard.txt', 'dynamic.txt', 'dynsyms.txt']:
    shutil.copy2(build / 'validation' / name, v / name)
for _, (name, _) in logs.items():
    shutil.copy2(repo / 'build' / name, v / name)
for name in ['v7-hwdec-player-2-final-build.log', 'v7-hwdec-player-2-software-verified.log']:
    shutil.copy2(repo / 'build' / name, v / name)
# Preserve the passed adapter output without misrepresenting the initial harness
# failure as a fully passed aggregate script. The original full log stays local.
(v / 'ffmpeg-adapter-result.txt').write_text(ffmpeg + '\n')
(v / 'playback-helper-result.txt').write_text('38 checks, 0 failures\n')
(v / 'host-checks.json').write_text(json.dumps(checks, indent=2) + '\n')
for name in ['physical-analysis.json', 'published-release-comparison.json']:
    shutil.copy2(evidence / name, v / name)
shutil.copy2(repo / 'build/v7-hwdec-player-1-media/manifest.json', v / 'validation-media-manifest.json')
shutil.copy2(repo / 'build/v7-hwdec-player-1-media/NOTICE.txt', dest / 'VALIDATION-MEDIA-NOTICE.txt')
shutil.copy2(repo / 'tests/v7-hwdec-player-2/collect_lifecycle.py', dest / 'collect_lifecycle.py')

# Preserve all current application sources and build scripts, including existing
# uncommitted work. Exclude private configuration, recordings, binary fixtures,
# build products and VCS internals. Hardware helper headers/runtime are included.
files = set()
for directory in ['src', 'scripts', 'cmake', 'tests/host', 'tests/v7-hwdec-player-1',
                  'tests/v7-hwdec-player-2', 'external/pplay-reference/libcross2d',
                  'external/pplay-reference/src', 'external/pplay-reference/cmake']:
    for path in (repo / directory).rglob('*'):
        if path.is_file() and '__pycache__' not in path.parts and '.git' not in path.parts:
            files.add(path)
for name in ['CMakeLists.txt', 'LICENSE', 'NOTICE', 'docs/investigation-v7-hw2-20261130.txt',
             'external/pplay-reference/LICENSE', 'external/pplay-reference/CMakeLists.txt',
             'tests/hwdec-suite-1/runtime.inc', 'tests/hwdec-suite-1/NOTICE.txt',
             'tests/hwdec-standalone/diag.h', 'tests/hwdec-standalone/videodec2_abi.h',
             'tests/hwdec-standalone/host_native.h', 'tests/hwdec-integration-3/session.cpp',
             'tests/hwdec-integration-3/native_modules.c']:
    files.add(repo / name)
snapshot = {str(path.relative_to(repo)): sha(path) for path in sorted(files)}
(dest / 'SOURCE-SHA256.json').write_text(json.dumps(snapshot, indent=2) + '\n')
with tarfile.open(dest / 'source-snapshot.tar.gz', 'w:gz') as archive:
    for path in sorted(files):
        archive.add(path, arcname=str(path.relative_to(repo)), recursive=False)
with tarfile.open(dest / 'source-snapshot.tar.gz') as archive:
    assert len(archive.getmembers()) == len(snapshot)
    for member in archive.getmembers():
        assert hashlib.sha256(archive.extractfile(member).read()).hexdigest() == snapshot[member.name]
(dest / 'REBUILD.txt').write_text(
    'Source snapshot preserves the current dirty working tree, not a Git commit.\n'
    'The original source preimages are in source-before-HW2.tar.gz.\n'
    'Rebuild in the preserved PS4-IPTV workspace: scripts/build-v7-hwdec-player-2.sh\n'
    'Requires the existing pinned toolchain, pPlay data/third-party assets and\n'
    'build/v7-hwdec-player-1-media (unchanged videos also extractable from PKG).\n'
    'Host checks: tests/v7-hwdec-player-2/check_host.sh; software oracle fixtures\n'
    'and minimal FFmpeg5 libraries remain in the preserved workspace.\n'
    'All console results are collected in ONE session per README.txt.\n')
all_files = sorted(p for p in dest.rglob('*') if p.is_file())
sumfile = dest / 'SHA256SUMS.txt'
sumfile.write_text(''.join(sha(p) + '  ' + str(p.relative_to(dest)) + '\n' for p in all_files))
# Verify each sealed artifact once more after copy/archive, then make only this
# new checkpoint read-only. Source working tree and previous checkpoints stay.
for path in all_files:
    assert sha(path) + '  ' + str(path.relative_to(dest)) + '\n' in sumfile.read_text()
for path in dest.rglob('*'):
    path.chmod(0o555 if path.is_dir() else 0o444)
dest.chmod(0o555)
print('READY', dest)
print('PKG', integrity['sha256'], integrity['bytes'], 'bytes')
print(len(all_files) + 1, 'sealed files;', len(snapshot), 'source files archived and verified')
