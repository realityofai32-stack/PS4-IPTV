"""Copies the start of a public HLS test stream (its real playlists, shortened, and the pieces that are asked for).
mirror.py <folder> <master address> <pieces> <playlist to fetch pieces of> ..."""
import os, re, subprocess, sys, urllib.parse
out, master_url, pieces, wanted = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4:]
base = master_url.rsplit('/', 1)[0] + '/'

def get(rel, first=None, last=None):
    path = os.path.join(out, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    cmd = ['curl', '-sS', '-f', '-L', '-A', 'media-test-script/1.0', '--max-time', '240', '-o', path]
    if first is not None:
        cmd += ['-r', '%d-%d' % (first, last)]
    subprocess.run(cmd + [base + rel], check=True)
    return os.path.getsize(path)

def text(rel):
    return open(os.path.join(out, rel), encoding='utf-8').read()

get(os.path.basename(master_url))
os.replace(os.path.join(out, os.path.basename(master_url)), os.path.join(out, 'master.m3u8')) if os.path.basename(master_url) != 'master.m3u8' else None
master = text('master.m3u8')
playlists = [l for l in master.splitlines() if l and not l.startswith('#')]
playlists += re.findall(r'URI="([^"]+)"', ''.join(l for l in master.splitlines() if l.startswith('#EXT-X-MEDIA')))
total = 0
for rel in dict.fromkeys(playlists):
    get(rel)
    folder = os.path.dirname(rel)
    keep, count, files, ranges, end, position = [], 0, [], [], 0, None
    for line in text(rel).splitlines():
        if line.startswith('#EXT-X-ENDLIST'):
            continue
        most = pieces if rel in wanted else 2   # (the pieces that are really copied)
        if line and not line.startswith('#'):
            if count >= most:
                break
            count += 1
            files.append(line)
        if line.startswith('#EXTINF') and count >= most:
            break
        m = re.search(r'#EXT-X-BYTERANGE:(\d+)(?:@(\d+))?', line)
        if m:
            start = int(m[2]) if m[2] else end
            end = start + int(m[1])
            ranges.append(end)
        m = re.search(r'BYTERANGE="(\d+)@(\d+)"', line)
        if m:
            end = max(end, int(m[1]) + int(m[2]))
        keep.append(line)
    open(os.path.join(out, rel), 'w', encoding='utf-8').write('\n'.join(keep) + '\n#EXT-X-ENDLIST\n')
    # (FFmpeg opens the first piece of every version, also of the ones it does not play)
    some = list(dict.fromkeys(files)) if rel in wanted else list(dict.fromkeys(files[:2]))
    upto = end if rel in wanted else (ranges[min(1, len(ranges) - 1)] if ranges else 0)
    for name in some:
        target = os.path.join(folder, name) if folder else name
        total += get(target, 0, upto - 1) if ranges else get(target)
    print('%-40s %d pieces%s' % (rel, count, ', all fetched' if rel in wanted else ', only the first 2 fetched'))
print('fetched %.1f MB' % (total / 1e6))
