#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Explains a lifecycle record (V7-Player-HW3-lifecycle-runNNNNNN.bin) with the program that wrote it.

Usage: read_crash.py <unstripped ps4iptv of the same checkpoint> <record.bin>...

The stack part is a scan, not an unwinding: every value that points behind a call instruction of the program. Old
values of earlier calls can be among them, and calls into system libraries are missing. The first entries are the
newest. The program must be the one that ran: compare the checkpoint first."""
import bisect, os, re, struct, subprocess, sys

RECORD, TEXT = 0x56375832, 0x56375854
KINDS = {1: 'start', 2: 'before', 3: 'after', 4: 'close signal', 5: 'fatal signal', 6: 'atexit',
         7: 'graphics exit from another thread', 8: 'context', 9: 'handler not installed', 10: 'C++ terminate',
         11: 'abort() called', 12: 'stack of thread', 13: 'address', 14: 'end of stack scan', 15: 'assertion failed',
         16: 'step'}
STEPS = [None, 'playback open', 'file loaded', 'first picture shown', 'filter open', 'pool: create', 'pool: ready',
         'pool: worker starts', 'filter session ready', 'first input', 'feeder: create', 'feeder: starts',
         'feeder: first picture', 'first pair', 'first pull', 'first picture returned to mpv', 'filter close',
         'renderer: create', 'renderer: first picture']
ROLES = ['main', 'codec worker', 'client worker', 'other']


class Program:
    def __init__(self, path):
        self.names, self.starts = [], []
        out = subprocess.run(['nm', '-C', '-n', '--defined-only', path], capture_output=True, text=True, check=True).stdout
        self.anchor = None
        for line in out.splitlines():
            m = re.match(r'([0-9a-f]+) ([TtWw]) (.*)', line)
            if m:
                self.starts.append(int(m[1], 16))
                self.names.append(m[3])
                if m[3].startswith('exitflow::initialize('):
                    self.anchor = int(m[1], 16)
        if self.anchor is None:
            raise SystemExit('this program has no exitflow::initialize: stripped, or not V7 Player')
        # the bytes of the executable segments, to see whether a value points behind a call
        self.code = []
        heads = subprocess.run(['readelf', '-lW', path], capture_output=True, text=True, check=True).stdout
        with open(path, 'rb') as f:
            data = f.read()
        for m in re.finditer(r'^\s+LOAD\s+0x(\w+)\s+0x(\w+)\s+0x\w+\s+0x(\w+)\s+0x\w+\s+(.{3})\s', heads, re.M):
            if 'E' in m[4]:
                offset, start, size = (int(m[i], 16) for i in (1, 2, 3))
                self.code.append((start, data[offset:offset + size]))

    def address(self, value):
        return (self.anchor + struct.unpack('<i', struct.pack('<I', value))[0]) & 0xffffffffffffffff

    def after_call(self, address):
        for start, code in self.code:
            i = address - start
            if 7 <= i <= len(code):
                if code[i - 5] == 0xe8:
                    return True
                for n in (2, 3, 4, 6, 7):   # call *reg / *mem, with the length that its ModRM byte gives
                    at = i - n
                    if code[at] == 0xff and (code[at + 1] >> 3) & 7 == 2 and self.length(code, at) == n:
                        return True
                    if n > 2 and 0x40 <= code[at] <= 0x4f and code[at + 1] == 0xff and (code[at + 2] >> 3) & 7 == 2 \
                            and self.length(code, at + 1) == n - 1:
                        return True
        return False

    @staticmethod
    def length(code, at):
        mod, rm = code[at + 1] >> 6, code[at + 1] & 7
        if mod == 3:
            return 2
        n = 2 + (rm == 4)
        if mod == 1:
            return n + 1
        if mod == 2 or rm == 5 or (rm == 4 and code[at + 2] & 7 == 5):
            return n + 4
        return n

    def name(self, address):
        i = bisect.bisect_right(self.starts, address - 1) - 1
        return f'{self.names[i]}+0x{address - self.starts[i]:x}' if i >= 0 else f'0x{address:x}'


def explain(program, path):
    data = open(path, 'rb').read()
    lines, text = [], b''
    for at in range(0, len(data) - 19, 20):
        magic, kind, value, role, stage = struct.unpack_from('<5I', data, at)
        if magic == TEXT:
            part = data[at + 4:at + 20]
            lines.append('    ' + part.rstrip(b'\0').decode('utf8', 'replace') if lines and not text else
                         lines.pop() + part.rstrip(b'\0').decode('utf8', 'replace'))
            text = part if part[-1] else b''
            continue
        text = b''
        if magic != RECORD or kind not in KINDS:
            lines.append(f'? unknown record at {at}')
            continue
        what, who = KINDS[kind], ROLES[role] if role < len(ROLES) else f'role {role}'
        if kind == 16:
            number, thread = value & 0xffff, value >> 16
            lines.append(f'step: {STEPS[number] if 0 < number < len(STEPS) else number} (thread {thread}, {who})')
        elif kind == 11:
            lines.append(f'{what} by {program.name(program.address(value))} ({who})')
        elif kind == 13:
            address = program.address(value)
            if program.after_call(address):
                lines.append('    ' + program.name(address))
        elif kind == 14:
            lines.append(f'{what}' + (' (the thread\'s stack ended there)' if value else ''))
        elif kind == 15:
            lines.append(f'{what}, line {value} ({who}): file, function, expression:')
        else:
            lines.append(f'{what}: {value} ({who}, stage {stage})')
    if len(data) % 20:
        lines.append(f'? {len(data) % 20} bytes of an unfinished record')
    return lines


if __name__ == '__main__':
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    prog = Program(sys.argv[1])
    for f in sys.argv[2:]:
        print('==', os.path.basename(f))
        print('\n'.join(explain(prog, f)))
