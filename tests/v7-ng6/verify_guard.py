#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks a linked PS4 program: V7's thread numbers are behind the C++ runtime's guards (src/platform/thread_id.cpp),
and abort() and failed assertions go through the crash record (src/platform/termination.cpp).
Usage: verify_guard.py <unstripped ps4iptv> [objdump]"""
import re, subprocess, sys

elf = sys.argv[1]
objdump = sys.argv[2] if len(sys.argv) > 2 else 'objdump'
function, calls, body = None, {}, {}
with subprocess.Popen([objdump, '-d', '--no-show-raw-insn', elf], stdout=subprocess.PIPE, text=True, errors='replace') as p:
    for line in p.stdout:
        m = re.match(r'[0-9a-f]+ <(.+)>:$', line)
        if m:
            function = m[1]
            continue
        if function in ('syscall', '__wrap_abort', '__assert_fail'):
            body.setdefault(function, []).append(line)
        m = re.search(r'\b(?:call|jmp)q?\s+(?:0x)?[0-9a-f]+ <([^>+]+)>', line)
        if m and m[1] != function and m[1] in ('syscall', 'abort', '__wrap_abort', '__assert_fail'):
            calls.setdefault(m[1], set()).add(function)
assert p.returncode == 0
problems = []
if not any('xadd' in l for l in body.get('syscall', [])):
    problems.append("syscall() is the SDK's: every thread has the same number")
if not any('PlatformThreadID' in f for f in calls.get('syscall', ())):
    problems.append('the C++ runtime does not ask syscall() for the thread: check cxa_guard.cpp.o of this SDK again')
if len(calls.get('syscall', ())) != 1:
    problems.append(f"other callers of syscall(): {sorted(calls.get('syscall', ()))}")
if calls.get('abort', set()) - {'__wrap_abort'}:
    problems.append(f"abort() without a record: {len(calls['abort'] - {'__wrap_abort'})} functions, such as {sorted(calls['abort'] - {'__wrap_abort'})[:3]}")
if '__wrap_abort' not in body:
    problems.append('no __wrap_abort')
if '__assert_fail' not in body or '__assert_fail' not in calls.get('__wrap_abort', ()) and not any('__wrap_abort' in l or 'traceStack' in l for l in body['__assert_fail']):
    problems.append("__assert_fail is not V7's")
for x in problems:
    print('FAIL:', x)
if problems:
    sys.exit(1)
print(f"thread numbers and crash records: PASS ({len(calls['__wrap_abort'])} functions can call abort(), "
      f"{len(calls.get('__assert_fail', ()))} have assertions)")
