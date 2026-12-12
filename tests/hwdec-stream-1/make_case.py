#!/usr/bin/env python3
"""Host-only: index the prepared movie, verify SPS, derive SHA-256 frame oracles.
No software codec is linked into the PS4 diagnostic.
"""
from pathlib import Path
import hashlib, json, re, subprocess, sys, tempfile

here = Path(__file__).resolve().parent
repo = here.parents[1]
movie = Path(sys.argv[1]).resolve()
assets = here / 'assets'
raw = assets / 'movie24.h264'
subprocess.run(['ffmpeg', '-v', 'error', '-nostdin', '-i', str(movie), '-map', '0:v:0',
                '-c:v', 'copy', '-bsf:v', 'h264_mp4toannexb,h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1:video_full_range_flag=0', '-f', 'h264', str(raw)], check=True)
probe = json.loads(subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0',
    '-show_packets', '-show_streams', '-show_frames', '-of', 'json', str(movie)]))
stream = probe['streams'][0]
packets = probe.get('packets', [x for x in probe.get('packets_and_frames', []) if x['type'] == 'packet'])
frames = probe.get('frames', [x for x in probe.get('packets_and_frames', []) if x['type'] == 'frame'])
assert stream['width'] == 1920 and stream['height'] == 1080 and stream['pix_fmt'] == 'yuv420p'
assert stream['r_frame_rate'] == '24/1' and stream['time_base'] == '1/90000'
assert len(packets) == len(frames) == 720 and any(x['pict_type'] == 'B' for x in frames)
data = raw.read_bytes()
starts = list(re.finditer(b'\x00\x00(?:\x00)?\x01', data))
auds = [m.start() for m in starts if data[m.end()] & 31 == 9]
assert len(auds) == len(packets)
auds[0] = 0
bounds = auds + [len(data)]
pts = sorted(int(x['pts']) for x in packets)
assert pts == [i * 3750 for i in range(720)]
with tempfile.TemporaryDirectory() as temp:
    tool = Path(temp) / 'sps'
    cpp = Path(temp) / 'sps.cpp'
    cpp.write_text('''#include "src/player/hwdec/hwdec_core.h"
#include <fstream>
#include <iterator>
#include <vector>
#include <cstdio>
int main(int n,char**v){std::ifstream f(v[1],std::ios::binary);
std::vector<unsigned char>b((std::istreambuf_iterator<char>(f)),{});
hwdec::Traits t;if(!hwdec::fromExtradata(b.data(),b.size(),t))return 2;
printf("%d %d %d %d %d %d %d %d %d %d %d\\n",t.profile,t.level,t.codedWidth,t.codedHeight,t.width,t.height,t.maxRefFrames,t.bitDepth,t.chroma,t.progressive,t.cropTop);}
''')
    subprocess.run(['g++', '-std=c++17', '-O2', '-I'+str(repo), str(cpp),
                    str(repo/'src/player/hwdec/hwdec_core.cpp'), '-o', str(tool)], check=True)
    traits = list(map(int, subprocess.check_output([str(tool), str(raw)]).split()))
assert traits == [100,41,1920,1088,1920,1080,4,8,1,1,0], traits
decoder = subprocess.Popen(['ffmpeg', '-v', 'error', '-nostdin', '-threads', '2', '-i', str(raw),
    '-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-threads', '2', 'pipe:1'], stdout=subprocess.PIPE)
golden = []
size = 1920*1080*3//2
for i in range(len(packets)):
    buf = bytearray()
    while len(buf) < size:
        part = decoder.stdout.read(size-len(buf))
        assert part, (i, len(buf))
        buf.extend(part)
    golden.append(hashlib.sha256(buf).digest())
assert decoder.stdout.read(1) == b'' and decoder.wait() == 0
rows=[]
for i,p in enumerate(packets):
    au=data[bounds[i]:bounds[i+1]]
    kinds=[au[m.end()]&31 for m in re.finditer(b'\x00\x00(?:\x00)?\x01',au)]
    assert any(n in (1,5) for n in kinds)
    display=int(p['pts'])//3750
    digest=','.join(str(b) for b in golden[display])
    rows.append(f' {{{bounds[i]},{len(au)},{int(p["pts"])},{int(p["dts"])},{display},{int(5 in kinds)},{{{digest}}}}},')
(here/'case.h').write_text('''/* Generated from host-decoded Sintel excerpt; see assets/manifest.json. */
#pragma once
#include <stdint.h>
#define CASE_WIDTH 1920
#define CASE_HEIGHT 1080
#define CASE_CODED_HEIGHT 1088
#define CASE_COUNT 720
#define CASE_PASSES 2
#define CASE_DURATION 2700000ULL
#define CASE_AU_BYTES '''+str(len(data))+'''
#define CASE_HASH "'''+hashlib.sha256(data).hexdigest()+'''"
typedef struct { uint32_t offset,size; int64_t pts,dts; uint32_t display,idr; uint8_t sha[32]; } CasePacket;
static const CasePacket case_packets[CASE_COUNT] = {
'''+ '\n'.join(rows)+'\n};\n')
manifest={'source':'https://download.blender.org/durian/trailer/sintel_trailer-1080p.mp4',
 'license':'CC BY 3.0; Blender Foundation, durian.blender.org',
 'excerpt':'source seconds 6..36, re-encoded High 4.1, refs4, B3, CABAC, no B pyramid; Annex-B VUI normalized to BT.709 limited',
 'dimensions':[1920,1080], 'coded_dimensions':[1920,1088], 'sps_traits':traits,
 'frames':720,'passes':2,'nominal_seconds':60,'frame_types':{k:sum(f['pict_type']==k for f in frames) for k in ['I','P','B']},
 'movie_bytes':len(data),'movie_sha256':hashlib.sha256(data).hexdigest(),
 'first_frame_sha256':golden[0].hex(),'last_frame_sha256':golden[-1].hex(),
 'packet_reference':[{'display':int(p['pts'])//3750,'sha256':golden[int(p['pts'])//3750].hex()} for p in packets]}
manifest['prepared_mp4_sha256']=hashlib.sha256(movie.read_bytes()).hexdigest()
original=movie.parent/'sintel-trailer-1080p.mp4'
if original.exists():manifest['source_sha256']=hashlib.sha256(original.read_bytes()).hexdigest()
(assets/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
(movie.parent/'movie24-probe.json').write_text(json.dumps(probe))
print(json.dumps(manifest,indent=2))
