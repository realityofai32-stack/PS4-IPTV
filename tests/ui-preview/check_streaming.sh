#!/usr/bin/env bash
# End-to-end checks of the real player (PC's mpv) against a local server that misbehaves. About 5 minutes.
#   gap       an HLS film with a missing piece must go on (a single 404 once stopped it before the first picture)
#   switch    the best source dies for good: what is buffered plays first, then V7 goes on with the next source at the
#             same position
#   recovery  a link expires: the same, with a fresh link from the add-on
# It reads V7's own log and the server's list of requests. Usage: check_streaming.sh [gap|switch|recovery]
set -euo pipefail
export LC_ALL=C
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
b="${V7_TEST_OUT:-$repo/build/ui-preview${PREVIEW_SAN:+-san}}"; out="$b/streaming"; mkdir -p "$out"
for kind in ${1:-gap switch recovery}; do
    PREVIEW_GAP_SEGMENT=good3.ts PREVIEW_TIMEOUT=200 "$here/session.sh" "$kind" "$here/scripts/$kind.txt" "$out/$kind/" tr \
        > "$out/$kind.log" 2>&1 || { tail -5 "$out/$kind.log"; echo "FAIL $kind: the session did not finish"; exit 1; }
    python3 -I - "$kind" "$b/data/logs/log.txt" "$b/server.log" <<'PY'
import re, sys
kind, log, server = sys.argv[1:4]
text = open(log, encoding='utf-8', errors='replace').read()
requests = open(server, encoding='utf-8', errors='replace').read()
bad = []

def need(ok, what):
    if not ok:
        bad.append(what)

def player(pattern):
    return re.findall(r'\[\s*([\d.]+)\] \w player\s+' + pattern, text)

failed = player(r'a request failed \(.*playback goes on while there is data')
need(failed, 'no failed request was noticed (the test did nothing)')
if kind == 'gap':
    need('HLSGAP good3.ts -> 404' in requests, 'the missing piece was never asked for')
    need('HLSGAP good7.ts' in requests, 'the pieces after it were not loaded')
    need(player(r'pvm0 finished'), 'the film did not reach its end')
    need(not player(r'status \w+ -> (?:reconnecting|failed)'), 'it reconnected or gave up')
    need(not re.search(r'\] E player', text), 'the player reported an error')
else:
    at = [float(x) for x in re.findall(r'resuming at ([\d.]+)s', text)]
    need(at and all(x > 12 for x in at), f'it did not go on where the buffer ended (resumed at {at})')
    need(not player(r'add-on stream \d+ could not be opened') or kind == 'switch', 'it switched to another source')
    first = float(failed[0]) if failed else 0
    stopped = [float(t) for t, *_ in re.findall(r'\[\s*([\d.]+)\] \w player\s+(?:status playing -> reconnecting|'
                                                r'the stream.s link was refused)()', text)]
    need(stopped and stopped[0] - first > 5, f'it stopped {stopped[0] - first if stopped else 0:.1f} s after the '
                                             f'failed request: the buffer was not used')
    mid = [int(x) for x in re.findall(r'(?:BACKUP|EXP 3 key=.*?) range=bytes=(\d+)-', requests)]
    need(any(4_000_000 < x < 14_000_000 for x in mid), f'the new source was not asked for the middle of the file ({mid})')
if kind == 'switch':
    need(player(r'add-on stream 1 could not be opened'), 'the dead source was not left')
    need(player(r'stream ended \(EOF\) after 29\.\d'), 'the film did not play to its end')
    need(player(r'pvm0 finished'), 'the film did not finish')
if kind == 'recovery':
    need(player(r"the stream's link was refused or is gone: asking for a fresh one"), 'no fresh link was asked for')
for what in bad:
    print(f'  FAIL {kind}: {what}')
print(f'{"FAIL" if bad else "PASS"} {kind} (PC, the real player and interface; not the console\'s mpv)')
sys.exit(1 if bad else 0)
PY
done
echo "PASS the streaming checks: ${1:-gap switch recovery}"
