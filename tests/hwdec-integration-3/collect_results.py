#!/usr/bin/env python3
"""Read only HWDG00013 exports; merge resume runs without promoting unknowns."""
from pathlib import Path
import argparse
import collections
import hashlib
import json
import re

STATUS = ['PENDING', 'RUNNING', 'PASS', 'FAIL', 'SKIP', 'INTERRUPTED']


def checksum(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xffffffff
    return value


def collect(source):
    campaigns, inputs, warnings = {}, {}, []
    for path in sorted(source.rglob('V7-HWDIAG-HWDG00013-*')):
        if not path.is_file():
            continue
        if not re.search(r'(\.case\d\d\.json|\.journal-final\.txt)(?:$|\.recovered)', path.name):
            continue
        data = path.read_bytes()
        inputs[str(path.relative_to(source))] = hashlib.sha256(data).hexdigest()
        if '.case' in path.name:
            try:
                result = json.loads(data)
                engine, index = result['engine'], result['index']
                assert re.fullmatch('[0-9a-f]{64}', engine) and 0 <= index < 13
                assert result['status'] in STATUS[2:]
                campaign = campaigns.setdefault(engine[:16], {'reports': {}, 'journal': {}, 'corrupt': 0})
                old = campaign['reports'].get(index)
                # A terminal scenario is never rerun by this version. Conflicting
                # copies are evidence to inspect, never silently overwrite.
                if old is not None and old != result:
                    warnings.append('conflicting terminal reports: ' + str(path))
                else:
                    campaign['reports'][index] = result
            except (ValueError, KeyError, AssertionError, TypeError):
                warnings.append('invalid case report: ' + str(path))
        else:
            match = re.search(r'\.log\.([0-9a-f]{16})\.journal-final', path.name)
            if not match:
                warnings.append('unidentified journal: ' + str(path))
                continue
            campaign = campaigns.setdefault(match[1], {'reports': {}, 'journal': {}, 'corrupt': 0})
            last, corrupt = 0, 0
            for line in data.splitlines():
                if not line:
                    continue
                try:
                    body, crc = line.rsplit(b'|', 1)
                    assert len(crc) == 8 and checksum(body) == int(crc, 16)
                    row = list(map(int, body.split()))
                    assert len(row) == 30 and row[0] > last and 0 <= row[1] < 32
                    assert row[2] in map(ord, 'BRACX') and 0 <= row[3] < len(STATUS)
                    last = row[0]
                    old = campaign['journal'].get(row[1])
                    if old is None or row[0] > old[0]:
                        campaign['journal'][row[1]] = row
                except (ValueError, AssertionError):
                    corrupt += 1
            campaign['corrupt'] = max(campaign['corrupt'], corrupt)
    output = []
    for engine, campaign in campaigns.items():
        cases = []
        for index in range(13):
            report = campaign['reports'].get(index)
            row = campaign['journal'].get(index + 1)
            status = STATUS[row[3]] if row else report['status'] if report else 'PENDING'
            if row and report and status != report['status']:
                warnings.append(f'{engine} case {index}: journal/report disagreement')
            if status == 'PASS' and report is None:
                warnings.append(f'{engine} case {index}: PASS journal without detailed report')
            cases.append({'index': index, 'status': status, 'details': report})
        output.append({'engine_prefix': engine, 'counts': dict(collections.Counter(c['status'] for c in cases)),
                       'corrupt_journal_records': campaign['corrupt'], 'bootstrap_status': STATUS[campaign['journal'][0][3]] if 0 in campaign['journal'] else 'UNKNOWN', 'native_init_status': STATUS[campaign['journal'][30][3]] if 30 in campaign['journal'] else 'UNKNOWN', 'worker_quarantined': campaign['journal'].get(31, [0,0,0,0])[3] == 3, 'cases': cases})
    return {'schema': 1, 'package': 'HWDG00013', 'production_hardware_enabled': False,
            'campaigns': output, 'inputs': inputs, 'warnings': warnings,
            'normal_menu_return': 'requires physical observation; exit request alone is insufficient',
            'performance_scope': 'render and swap API CPU times, not GPU utilization or confirmed scanout'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new output directory, outside USB')
    args = parser.parse_args()
    result = collect(args.source)
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / 'consolidated.json').write_text(json.dumps(result, indent=2) + '\n')
    lines = ['HWDG00013 results; experimental, stable V7 unchanged.']
    for campaign in result['campaigns']:
        lines.append(f"Engine {campaign['engine_prefix']} {campaign['counts']}")
        for case in campaign['cases']:
            details = case['details'] or {}
            lines.append(f"{case['index']:02} {case['status']:11} {details.get('test', 'report unavailable')} "
                         f"native_frames={details.get('native_frames', 'unknown')} "
                         f"drops={details.get('mpv_frame_drops', 'unknown')} "
                         f"clean={not details['native_ownership_uncertain'] if 'native_ownership_uncertain' in details else 'unknown'}")
    lines += ['WARNING: ' + warning for warning in result['warnings']]
    (args.output / 'consolidated.txt').write_text('\n'.join(lines) + '\n')
    print('\n'.join(lines))


if __name__ == '__main__':
    main()
