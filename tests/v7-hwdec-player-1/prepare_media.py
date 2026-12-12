# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import subprocess,json,hashlib,shutil
repo=Path(__file__).resolve().parents[2];source=repo/'tests/hwdec-integration-1/assets';out=repo/'build/v7-hwdec-player-1-media';out.mkdir(exist_ok=True)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def probe(p):return json.loads(subprocess.check_output(['ffprobe','-v','error','-select_streams','v:0','-show_packets','-show_data_hash','sha256','-show_entries','packet=data_hash,pts_time,dts_time','-of','json',str(p)]))['packets']
files={'01 Movie 1080p24 AAC.mp4':'movie24-av.mp4','01 Movie 1080p24 AAC.srt':'captions.srt','05 Software fallback refs8.mp4':'avc_1080p24_ref8.mp4'}
for dest,src in files.items():
 p=out/dest
 if not p.exists():shutil.copy2(source/src,p)
 assert sha(p)==sha(source/src)
manifest=[]
for fps,loops,label in [(30,5,'02 High bitrate 1080p30 AAC.mp4'),(50,15,'03 Sports stress 1080p50 AAC.mp4'),(60,15,'04 Sports stress 1080p60 AAC.mp4')]:
 src=source/f'avc_1080p{fps}_high.mp4';lst=out/f'concat{fps}.txt';lst.write_text(''.join(f"file '{src}'\n"for _ in range(loops)));p=out/label
 if not p.exists():subprocess.run(['ffmpeg','-v','error','-nostdin','-f','concat','-safe','0','-i',str(lst),'-f','lavfi','-i','sine=frequency=440:sample_rate=48000','-map','0:v:0','-map','1:a:0','-c:v','copy','-c:a','aac','-b:a','96k','-af','volume=0.04','-t',str(2*loops),'-movflags','+faststart',str(p)],check=True)
 a=probe(src);b=probe(p);assert len(b)==len(a)*loops==fps*2*loops
 assert [x['data_hash']for x in b]==[x['data_hash']for x in a]*loops
 assert all(float(b[i]['dts_time'])<float(b[i+1]['dts_time'])for i in range(len(b)-1))
 manifest.append(dict(file=label,frames=len(b),fps=fps,coded_packets_identical_to_HWDG13_loop_source=True,continuous_single_mpv_session=True))
 lst.unlink()
for p in sorted(out.glob('*')):
 if p.is_file() and p.suffix in ['.mp4','.srt']:manifest.append(dict(file=p.name,bytes=p.stat().st_size,sha256=sha(p)))
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
shutil.copy2(repo/'tests/hwdec-integration-1/NOTICE.txt',out/'NOTICE.txt')
shutil.copy2(repo/'tests/v7-hwdec-player-1/README.txt',out/'README.txt')
print('Prepared continuous validation fixtures; all video packets identical to existing tested sources')
