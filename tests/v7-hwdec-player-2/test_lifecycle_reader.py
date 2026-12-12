#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A cleanup request is not evidence that a process actually returned to menu."""
import struct
import tempfile
from pathlib import Path
from collect_lifecycle import collect

def row(kind, stage, role=0, value=None):
    return struct.pack('<5I', 0x56375832, kind,
                       stage if value is None else value, role, stage)

with tempfile.TemporaryDirectory(prefix='v7-hw2-reader-') as directory:
    path = Path(directory) / 'V7-Player-HW2-lifecycle-run000001.bin'
    complete = row(1, 0) + row(2, 18) + row(2, 3) + row(2, 4)
    complete += row(3, 4) + row(3, 3) + row(3, 18)
    complete += row(2, 10) + row(3, 10) + row(2, 11)
    for data, expected in [
        (complete, 'EXIT_REQUESTED'),
        (complete + row(5, 13, role=1, value=11), 'FAULT'),
        (complete + row(7, 10, role=2), 'INCOMPLETE'),
        (complete + row(9, 0, value=15), 'INCOMPLETE'),
        (complete + b'partial', 'INCOMPLETE'),
        (complete + bytes(20), 'INCOMPLETE'),
        (row(1, 0) + row(2, 18) + row(2, 3) + row(2, 11), 'INCOMPLETE'),
        (complete + row(2, 13, role=1), 'INCOMPLETE'),
        (complete + row(3, 10), 'INCOMPLETE'),
    ]:
        path.write_bytes(data)
        result = collect(path)
        assert result['status'] == expected, result
    print('PASS lifecycle reader: nested cleanup, exit request, fatal/foreign exit, handler failures, torn/corrupt/unpaired records and unfinished worker operation')
