#!/usr/bin/env python3
"""Build finite licensed fixtures and independent FFmpeg SHA-256 oracles.
No FFmpeg library or executable is linked into the console application.
"""
from pathlib import Path
import hashlib,json,re,subprocess,os,sys
here=Path(__file__).resolve().parent;repo=here.parents[1];assets=here/'assets';assets.mkdir(exist_ok=True)
work=repo/'build/hwdec-suite-1-assets';work.mkdir(exist_ok=True)
source=repo/'build/hwdec-investigation-20261128/standalone-hardware-5/sintel-trailer-1080p.mp4'
assert source.is_file()
# Independent existing SPS parser, host-only; stable player source is read only.
cpp=work/'traits.cpp';cpp.write_text('''#include "src/player/hwdec/hwdec_core.h"
#include <fstream>
#include <iterator>
#include <vector>
#include <cstdio>
int main(int n,char**v){std::ifstream f(v[1],std::ios::binary);std::vector<unsigned char>b((std::istreambuf_iterator<char>(f)),{});hwdec::Traits t;if(!hwdec::fromExtradata(b.data(),b.size(),t))return 2;printf("%d %d %d %d %d %d %d %d %d\\n",t.profile,t.level,t.codedWidth,t.codedHeight,t.maxRefFrames,t.bitDepth,t.progressive,t.width,t.height);}
''')
subprocess.run(['g++','-std=c++17','-O2','-I'+str(repo),str(cpp),str(repo/'src/player/hwdec/hwdec_core.cpp'),'-o',str(work/'traits')],check=True)
manifest=[];arrays=[];entries=[]
def add_known():
 old=json.loads((repo/'tests/hwdec-stream-4/assets/manifest.json').read_text())
 header=(repo/'tests/hwdec-stream-4/case.h').read_text();rows=re.findall(r' \{\d+,\d+,-?\d+,-?\d+,\d+,\d+,\{[^}]+\}\}',header);assert len(rows)==720
 arrays.append('static const CasePacket packets_known[] = {\n'+',\n'.join(rows)+'\n};')
 data=dict(id='known_movie24',filename='movie24.h264',sha256=old['movie_sha256'],content='Sintel natural24fps, same physically validated720-frame corpus',width=1920,height=1080,coded_width=1920,coded_height=1088,fps=24,profile=100,level=41,refs=4,bit_depth=8,interlaced=0,codec=1,count=720,bytes=old['movie_bytes'],duration=2700000)
 manifest.append(data);entries.append(entry(data,'packets_known'))
def entry(d,arr):
 fields=[json.dumps(d[n])for n in ['id','filename','sha256','content']]+[str(d[n])for n in ['width','height','coded_width','coded_height','fps','profile','level','refs','bit_depth','interlaced','codec','count','bytes','duration']]+[arr]
 return '{'+','.join(fields)+'}'
def prepare(ident,w,h,fps,prof,level,refs,rate,kind='movie',codec=1,interlaced=0):
 raw=assets/(ident+('.h264' if codec==1 else '.hevc'));mp4=work/(ident+'.mp4');meta=work/(ident+'.json')
 config=dict(id=ident,width=w,height=h,fps=fps,profile=prof,level=level,refs=refs,rate=rate,kind=kind,codec=codec,interlaced=interlaced)
 if not raw.exists() or not meta.exists() or json.loads(meta.read_text()).get('config')!=config:
  args=['ffmpeg','-v','error','-nostdin','-y']
  if kind=='sports':args+=['-f','lavfi','-i',f'testsrc2=size={w}x{h}:rate={fps}']
  else:args+=['-ss','8','-i',str(source)]
  vf=f'scale={w}:{h}:flags=lanczos,fps={fps},setsar=1,format=yuv420p'
  if interlaced:vf+=',setfield=tff'
  args+=['-an','-t','2','-vf',vf,'-threads','2','-pix_fmt','yuv420p','-b:v',str(rate*1000),'-maxrate',str(rate*1000),'-bufsize',str(rate*2000)]
  if codec==1:
   args+=['-c:v','libx264','-preset','veryfast','-profile:v',{66:'baseline',77:'main',100:'high'}[prof],'-level:v',str(level/10),'-x264-params',f'threads=2:ref={refs}:bframes={0 if prof==66 else 3}:b-pyramid=none:keyint={fps}:min-keyint={fps}:scenecut=0:open-gop=0:aud=1:repeat-headers=1:colorprim=bt709:transfer=bt709:colormatrix=bt709:fullrange=off'+(':interlaced=1:tff=1'if interlaced else ''),'-video_track_timescale','90000',str(mp4)]
  else:
   args+=['-c:v','libx265','-preset','ultrafast','-x265-params',f'pools=2:frame-threads=2:ref={refs}:bframes=3:b-pyramid=0:keyint={fps}:min-keyint={fps}:scenecut=0:open-gop=0:aud=1:repeat-headers=1:level-idc={level/30}:high-tier=1:colorprim=bt709:transfer=bt709:colormatrix=bt709:range=limited','-tag:v','hvc1','-video_track_timescale','90000',str(mp4)]
  with (work/(ident+'.encode.log')).open('w') as log:subprocess.run(args,stdout=log,stderr=log,check=True)
  bsf='h264_mp4toannexb' if codec==1 else 'hevc_mp4toannexb'
  subprocess.run(['ffmpeg','-v','error','-nostdin','-y','-i',str(mp4),'-c:v','copy','-bsf:v',bsf,'-f','h264'if codec==1 else'hevc',str(raw)],check=True)
  probe=json.loads(subprocess.check_output(['ffprobe','-v','error','-select_streams','v:0','-show_packets','-show_frames','-show_streams','-of','json',str(mp4)]))
  packets=probe.get('packets',[x for x in probe.get('packets_and_frames',[])if x['type']=='packet']);frames=probe.get('frames',[x for x in probe.get('packets_and_frames',[])if x['type']=='frame'])
  assert len(packets)==len(frames)==fps*2
  data=raw.read_bytes();starts=list(re.finditer(b'\x00\x00(?:\x00)?\x01',data));auds=[m.start() for m in starts if ((data[m.end()]&31)==9 if codec==1 else ((data[m.end()]>>1)&63)==35)]
  assert len(auds)==len(packets),(ident,len(auds),len(packets));auds[0]=0;bounds=auds+[len(data)]
  coded_w=(w+15)//16*16;coded_h=(h+15)//16*16
  actual_refs=refs
  if codec==1:
   traits=list(map(int,subprocess.check_output([str(work/'traits'),str(raw)]).split()));assert traits[0]==prof and traits[1]==level and traits[5]==8 and traits[7:]==[w,h],traits
   coded_w,coded_h,actual_refs=traits[2:5];assert traits[6]==int(not interlaced)
  else:coded_w=(w+63)//64*64;coded_h=(h+63)//64*64
  decoder=subprocess.Popen(['ffmpeg','-v','error','-nostdin','-threads','2','-i',str(raw),'-pix_fmt','yuv420p','-f','rawvideo','-threads','2','pipe:1'],stdout=subprocess.PIPE)
  gold=[];size=w*h*3//2
  for i in frames:
   buf=bytearray()
   while len(buf)<size:
    part=decoder.stdout.read(size-len(buf));assert part;buf.extend(part)
   gold.append(hashlib.sha256(buf).hexdigest())
  assert decoder.stdout.read(1)==b''and decoder.wait()==0
  indexed=[]
  for i,p in enumerate(packets):
   au=data[bounds[i]:bounds[i+1]];nals=[(au[m.end()]&31)if codec==1 else((au[m.end()]>>1)&63)for m in re.finditer(b'\x00\x00(?:\x00)?\x01',au)]
   pts=int(p['pts']);display=round(pts*fps/90000);assert abs(pts-display*90000/fps)<1
   indexed.append(dict(offset=bounds[i],size=len(au),pts=pts,dts=int(p['dts']),display=display,idr=int(5 in nals)if codec==1 else int(any(16<=x<=21 for x in nals)),sha=gold[display]))
  first_idr=next((i for i,p in enumerate(indexed[1:],1)if p['idr']),len(indexed));assert sorted(p['display']for p in indexed[:first_idr])==list(range(first_idr))
  content=('synthetic native-rate moving sports stress; not broadcast sports footage'if kind=='sports'else'Sintel movie excerpt; frame-rate converted for television cadence where needed')
  d=dict(id=ident,filename=raw.name,sha256=hashlib.sha256(data).hexdigest(),content=content,width=w,height=h,coded_width=coded_w,coded_height=coded_h,fps=fps,profile=prof,level=level,refs=actual_refs,bit_depth=8,interlaced=interlaced,codec=codec,count=len(indexed),bytes=len(data),duration=180000,measured_bitrate_bps=len(data)*4,requested_bitrate_bps=rate*1000,first_gop_frames=first_idr,frame_types={x:sum(f.get('pict_type')==x for f in frames)for x in ['I','P','B']})
  meta.write_text(json.dumps(dict(config=config,asset=d,packets=indexed),indent=2)+'\n')
 m=json.loads(meta.read_text());d=m['asset'];assert hashlib.sha256(raw.read_bytes()).hexdigest()==d['sha256']
 arr='packets_'+ident;rs=[]
 for p in m['packets']:rs.append('{'+','.join(str(p[n])for n in ['offset','size','pts','dts','display','idr'])+',{'+','.join(map(str,bytes.fromhex(p['sha'])))+'}}')
 arrays.append('static const CasePacket '+arr+'[] = {\n'+',\n'.join(rs)+'\n};');entries.append(entry(d,arr));manifest.append(d)
 print(ident,d['bytes'],'bytes',d['measured_bitrate_bps'],'bps',flush=True)
add_known()
for h in [720,1080]:
 for fps in [24,25,30,50,60]:
  for band,prof,refs,rate in [('low',66,1,1000),('medium',77,2,4000),('high',100,4,12000)]:
   prepare(f'avc_{h}p{fps}_{band}',h*16//9,h,fps,prof,31 if h==720 and fps<=30 else 32 if h==720 else 41 if fps<=30 else 42,refs,rate*(2 if h==1080 else 1),'sports'if fps>=50 else'movie')
for ident,w,h,fps,lev,refs in [('avc_720p24_ref6',1280,720,24,41,6),('avc_1080p24_ref8',1920,1080,24,51,8),('avc_1440p24',2560,1440,24,51,4),('avc_2160p24',3840,2160,24,51,4)]:prepare(ident,w,h,fps,100,lev,refs,16000)
prepare('avc_1080i50',1920,1080,25,100,41,4,12000,interlaced=1)
for w,h in [(1920,1080),(2560,1440),(3840,2160)]:prepare(f'hevc_{h}p24_main',w,h,24,1,123 if h==1080 else 153,4,8000 if h==1080 else 18000,codec=974921)
(here/'suite_assets.h').write_text('/* Generated: see assets/manifest.json. */\n#pragma once\n#include "dataset.h"\n'+ '\n'.join(arrays)+'\nstatic const SuiteAsset suite_assets[]={\n'+',\n'.join(entries)+'\n};\n#define ASSET_COUNT (sizeof(suite_assets)/sizeof(suite_assets[0]))\n')
provenance={'source':str(source.relative_to(repo)),'source_sha256':hashlib.sha256(source.read_bytes()).hexdigest(),'source_url':'https://download.blender.org/durian/trailer/sintel_trailer-1080p.mp4','license':'CC BY3.0 Blender Foundation; durian.blender.org','synthetic':'FFmpeg testsrc2; procedural native50/60fps stress, not actual sports broadcast','assets':manifest}
(assets/'manifest.json').write_text(json.dumps(provenance,indent=2)+'\n')
print('ASSETS COMPLETE',len(manifest),sum(a['bytes']for a in manifest),flush=True)
