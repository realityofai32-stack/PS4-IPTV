#!/usr/bin/env python3
"""Reuse validated compressed video; remux only, add procedural quiet audio.
No new video encoder settings or replacement pixel references.
"""
from pathlib import Path
import subprocess,json,hashlib,shutil,re
repo=Path(__file__).resolve().parents[2];out=Path(__file__).resolve().parent/'assets';out.mkdir(exist_ok=True)
def run(args):subprocess.run(['ffmpeg','-v','error','-nostdin','-y',*args],check=True)
source=repo/'build/hwdec-investigation-20261128/standalone-hardware-5/movie24.mp4'
run(['-i',str(source),'-map','0:v:0','-c:v','copy','-bsf:v','h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1:video_full_range_flag=0','-color_primaries','bt709','-color_trc','bt709','-colorspace','bt709','-color_range','tv',str(out/'movie24.mp4')])
source=out/'movie24.mp4'
run(['-i',str(source),'-map','0:v:0','-frames:v','47','-c:v','copy',str(out/'gop24.mp4')])
run(['-i',str(source),'-f','lavfi','-i','sine=frequency=440:sample_rate=48000:duration=30','-map','0:v:0','-map','1:a:0','-filter:a','volume=0.04','-c:v','copy','-c:a','aac','-b:a','96k','-ac','2','-shortest',str(out/'movie24-av.mp4')])
for name in ['avc_720p30_medium','avc_1080p25_medium','avc_1080p30_high','avc_1080p50_high','avc_1080p60_high','avc_1080p24_ref8']:
 shutil.copy2(repo/'build/hwdec-suite-1-assets'/(name+'.mp4'),out/(name+'.mp4'))
hls=out/'hls';hls.mkdir(exist_ok=True)
run(['-i',str(out/'movie24-av.mp4'),'-c','copy','-hls_time','2','-hls_playlist_type','vod','-hls_segment_filename',str(hls/'segment%03d.ts'),'-f','hls',str(hls/'fixture.txt')])
(out/'captions.srt').write_text('1\n00:00:02,000 --> 00:00:05,000\nV7 hardware integration - audio and subtitle check\n\n2\n00:00:10,000 --> 00:00:14,000\nExisting mpv / libass / Piglet graphics path\n')
rows=[]
for p in sorted(out.rglob('*')):
 if p.is_file() and p.name!="manifest.json":rows.append(dict(file=str(p.relative_to(out)),bytes=p.stat().st_size,sha256=hashlib.sha256(p.read_bytes()).hexdigest()))
# Full 720-frame compressed video identity remains exactly the CORE corpus.
raw=subprocess.check_output(['ffmpeg','-v','error','-nostdin','-i',str(out/'movie24-av.mp4'),'-map','0:v:0','-c:v','copy','-bsf:v','h264_mp4toannexb','-f','h264','pipe:1'])
def nals(data):
 matches=list(re.finditer(b'\x00\x00(?:\x00)?\x01',data));return[data[m.end():(matches[i+1].start()if i+1<len(matches)else len(data))].rstrip(b'\x00')for i,m in enumerate(matches)]
original=(repo/'tests/hwdec-suite-1/assets/movie24.h264').read_bytes()
# MP4 remux can insert/remove duplicate parameter sets and change start-code
# lengths. Verify ALL coded slice payloads, order and parameter sets exactly.
a=nals(raw);b=nals(original);vcl=lambda n:[x for x in n if(x[0]&31)in(1,5)];ps=lambda n:{x for x in n if(x[0]&31)in(7,8)}
assert vcl(a)==vcl(b) and ps(a)==ps(b)
assert len(vcl(a))==720
manifest=dict(coded_video_slices_equal_CORE=True,all_720_coded_slices_compared=True,video='Sintel CC BY3.0 Blender Foundation; remuxed unchanged CORE video',audio='Procedural 440Hz tone at0.04 gain, no external recording',hls='Local file HLS demux validation; HTTP/TLS transport remains untested',files=rows)
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n');print('Assets ready:',len(rows),'files',sum(r['bytes']for r in rows),'bytes')
