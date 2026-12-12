#!/usr/bin/env bash
# Crash records on the PC: what a failed program leaves behind, and what read_crash.py makes of it.
# Usage: check_crash.sh [output folder]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${1:-$repo/build/v7-ng6-work/crash-check}"
mkdir -p "$out"
g++ -std=c++17 -O2 -g -Wall -Wextra -pthread -pie -fPIE -DV7_CRASH_HOOKS -Wl,--wrap=abort \
    "$repo/tests/v7-ng6/test_crash.cpp" "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" -o "$out/crash"
python3 -I - "$repo/tests/v7-ng6/read_crash.py" "$out" <<'PY'
import importlib.util, os, pathlib, signal, subprocess, sys, tempfile
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('read_crash', sys.argv[1])
reader = importlib.util.module_from_spec(spec)
spec.loader.exec_module(reader)
out = pathlib.Path(sys.argv[2])
program = reader.Program(str(out / 'crash'))
for mode, code, wanted, never in [
        ('abort', signal.SIGABRT, ['abort() called by innerAbort()', '    innerAbort()', '    outerAbort()', 'fatal signal: 6'], ['fatal signal: 11']),
        ('assert', signal.SIGABRT, ['assertion failed, line 321', 'queue.c', 'queue_add', 'queue->count <= queue->limit_of_this_long_expression', 'failedCheck()', 'fatal signal: 6'], ['secret', 'somebody']),
        ('segv', signal.SIGSEGV, ['fatal signal: 11', 'outerWrite()'], ['abort() called']),
        ('shallow', signal.SIGABRT, ['abort() called by innerAbort()', '    outerAbort()', "the thread's stack ended there"], ['fatal signal: 11'])]:
    with tempfile.TemporaryDirectory(dir=out) as folder:
        done = subprocess.run([str(out / 'crash'), mode, folder], timeout=20, capture_output=True)
        record = os.path.join(folder, 'V7-Player-HW3-lifecycle-run000001.bin')
        raw = open(record, 'rb').read()
        lines = reader.explain(program, record)
    text = '\n'.join(lines)
    if '-v' in os.environ.get('V7_SHOW', '') or done.returncode != -code or any(w not in text for w in wanted) or any(n in text or n.encode() in raw for n in never):
        print(f'--- {mode}: exit {done.returncode}\n{text}')
    assert done.returncode == -code, (mode, done.returncode)
    assert 'step: pool: create (thread 1, main)' in text and 'step: pool: worker starts (thread 2, other)' in text, mode
    for w in wanted:
        assert w in text, (mode, w)
    for n in never:
        assert n not in text and n.encode() not in raw, (mode, n)
    print(f'{mode}: PASS ({len(lines)} lines)')
PY
echo "crash record check: PASS"
