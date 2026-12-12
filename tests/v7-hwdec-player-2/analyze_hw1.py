from pathlib import Path
import json,re,hashlib,collections
r=Path.cwd();b=r/'build/hwdec-investigation-20261130/hw1-physical-results';u=b/'usb'
out={'native_runs':[],'application_runs':[],'user_observations':{'real_IPTV_movies_series_H264_1080p2398':'works; zero reported drops in observed session','audio_tracks_Turkish_subtitles_seeking_switching':'worked','visible_compression_artifacts':'identical in HW/SW, user attributes to provider','sports50_60':'NOT TESTED: local media inaccessible','system_close':'CE-34878-0 observed'}}
for p in sorted(u.glob('*V7PLAYER-HW1*.log')):
 lines=p.read_text().splitlines();begin=[l for l in lines if 'HW1_SESSION_BEGIN'in l];end=[l for l in lines if 'HW1_SESSION_END'in l];summaries=[]
 for l in end:
  stats={k:int(v)for k,v in re.findall(r'(\w+)=(\d+)',l)};assert 'cleanup=PASS'in l and stats['error']==0
  stats['decode_ms_per_picture']=stats['decode_us']/stats['frames']/1000;stats['copy_ms_per_picture']=stats['copy_us']/stats['copied']/1000;summaries.append(stats)
 stack=[];ops=collections.Counter()
 for l in lines:
  if ' BEFORE 'in l:stack.append(l.split(' BEFORE ',1)[1])
  if ' AFTER 'in l:
   m=re.search(r' AFTER (.+) rc=0x([0-9a-f]+)',l);assert stack.pop()==m[1];ops[m[1]]+=1
 assert not stack
 out['native_runs'].append(dict(file=p.name,sha256=hashlib.sha256(p.read_bytes()).hexdigest(),begun_sessions=len(begin),cleaned_sessions=len(end),sessions=summaries,last_record=lines[-1],unreturned_traced_operations=stack,operations=dict(ops),note='No shutdown entry. Session active at end.'if len(begin)>len(end)else'All native resources cleaned before final application record.'))
for p in sorted(u.glob('V7-Player-log-*')):
 if 'hwdec-crash'in p.name:continue # historical old standalone queue crash, not HW1
 lines=p.read_text().splitlines();perf=[l for l in lines if 'HW1_PLAYBACK 'in l];hardware=[l for l in perf if 'hwdec=ps4-copy'in l];errs=[l for l in lines if 'localmedia' in l and 'errno'in l]
 out['application_runs'].append(dict(file=p.name,lines=len(lines),hardware_property_samples=len(hardware),observed_drop_counters=sorted({int(re.search(r'(?<!decoder_)drops=(\d+)',l)[1])for l in hardware}),filesystem_errors=errs,shutdown_entries=[l for l in lines if any(x in l for x in ['quit event','main loop ended','shutting down','HW1_RESTART_REQUIRED'])],last_record=lines[-1],maximum_reported_AV_ms=max([float(re.search(r'AV_max_ms=([\d.]+)',l)[1])for l in hardware]or[0])))
out['conclusions']=['Working depth4 WB Onion decoder retained unchanged.','No evidence that system Close failed inside queue release/DeleteDecoder: a run already cleaned both sessions before termination.','Logs cannot identify the fatal instruction/signal: no crash capture or shutdown entry exists.','lstat/fstatat ENOSYS in exact pinned PacBrew libc explains inaccessible packaged AND USB files.','No sports playback validation can be claimed.','Published v0.5.0 UI/hero/gradient sources identical to HW1; only Home navigation changed. Existing gradient first-vertex blend gate is a separate reproducible defect.']
(b/'physical-analysis.json').write_text(json.dumps(out,indent=2)+'\n');print('HW1 physical analysis:',[(x['begun_sessions'],x['cleaned_sessions'])for x in out['native_runs']]);print('native pictures in completed sessions:',sum(s['frames']for x in out['native_runs']for s in x['sessions']))
