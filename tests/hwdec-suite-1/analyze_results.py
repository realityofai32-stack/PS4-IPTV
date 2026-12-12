#!/usr/bin/env python3
"""Read-only USB collector. Merge resumable core/GPU evidence into a new folder.
Queries, native pixel results, timing and rendered RGB checks remain separate.
No generated capability enables the stable player.
"""
from pathlib import Path
import argparse,json,re,hashlib
METRICS=['submitted','frames','pixel_hashes','elapsed_us','decode_us','decode_p95_us','decode_max_us','input_to_return_p95_us','input_to_return_max_us','copy_us','sha256_us','render_us','render_p95_us','late_frames','direct_memory_bytes','sessions','process_cpu_us','peak_rss_native_units','flush_calls','resets','input_to_render_completion_p95_us','input_to_render_completion_max_us','observed_video_flips','validated_NV12_layout_mask']
STATUS=['PENDING','RUNNING','PASS','FAIL','SKIP','INTERRUPTED']
REASONS=['none','experimental_disabled','prerequisite_not_passed','interrupted_on_previous_run','native_or_validation_error','resource_budget','PS4_Pro_not_confirmed','unverified_API_or_output_path','below_target_rate','host_validation_only','unsupported_output_layout','persistent_storage_failure','restart_required_ownership_uncertain','family_quarantined_after_unsafe_interruption']
def checksum(b):
 h=2166136261
 for c in b:h=((h^c)*16777619)&0xffffffff
 return h
def journal_records(data):
 result=[];last=0;corrupt=0
 for line in data.splitlines():
  if not line:continue
  try:
   body,crc=line.rsplit(b'|',1)
   if len(crc)!=8 or checksum(body)!=int(crc,16):raise ValueError()
   v=list(map(int,body.split()))
   if len(v)!=6+len(METRICS) or v[0]<=last or v[2]not in map(ord,'BRACX') or not 0<=v[3]<len(STATUS):raise ValueError()
   last=v[0];result.append(v)
  except (ValueError,IndexError):corrupt+=1
 return result,corrupt

def collect(source):
 inputs={};campaigns={};warnings=[]
 for p in sorted(source.glob('V7-HWDIAG-HWDG000*.log.*.json')):
  if not (p.name.endswith('.summary.json')or p.name.endswith('.plan.json')):continue
  try:
   d=json.loads(p.read_text());assert d['schema']==1 and d['package']in ['HWDG00009','HWDG00010'];assert isinstance(d['results'],list)
  except (ValueError,KeyError,AssertionError):warnings.append('invalid or unrelated report '+p.name);continue
  inputs[p.name]=hashlib.sha256(p.read_bytes()).hexdigest();key=d['campaign'];rank=(int(re.search(r'-run(\d+)',p.name)[1]),p.name.endswith('.summary.json'))
  if key not in campaigns or rank>campaigns[key][0]:campaigns[key]=(rank,d,p)
 runs=[]
 for key,(rank,d,p)in campaigns.items():
  prefix=p.name.split('.log.',1)[0]+'.log';state=d['results'];journal_best=[];bad=0;journal_final=False
  for j in source.glob(prefix+'.journal-*.txt'):
   rows,corrupt=journal_records(j.read_bytes());bad+=corrupt;inputs[j.name]=hashlib.sha256(j.read_bytes()).hexdigest()
   if rows and (not journal_best or rows[-1][0]>journal_best[-1][0]):journal_best=rows;journal_final='journal-final'in j.name
  for row in journal_best:
   seq,index,kind,status,reason,rc,*metrics=row
   if index>=len(state)or kind in [ord('A'),ord('X')]:continue
   if status>=len(STATUS):continue
   r=state[index];r['status']=STATUS[status];r['reason']=REASONS[reason]if reason<len(REASONS)else'unknown_reason';r['rc']=rc if rc<2**31 else rc-2**32
   r['metrics']={name:(None if n==2**64-1 else n)for name,n in zip(METRICS,metrics)}
  authoritative={i for i,r in enumerate(state)if r['status']in ['PASS','FAIL','SKIP','INTERRUPTED']}
  finalization=source/(prefix+'.finalization.json')
  if finalization.exists():
   try:
    final=json.loads(finalization.read_text());assert final['campaign']==key
    d['finalization']=final;inputs[finalization.name]=hashlib.sha256(finalization.read_bytes()).hexdigest()
   except (ValueError,KeyError,AssertionError):warnings.append('invalid finalization '+finalization.name)
  # If no final summary exists, the mirrored log can provide incremental ends
  # after the initial exported plan. This is a recovery view, not a PASS for
  # unfinished scenarios. Relaunch remains the way to export internal records.
  log=source/prefix
  if log.exists():
   inputs[log.name]=hashlib.sha256(log.read_bytes()).hexdigest()
   name_to_result={r['test']:r for r in state}
   for line in log.read_text(errors='replace').splitlines():
    start=re.search(r'SCENARIO BEGIN (\d+) (\S+)',line)
    if start and not p.name.endswith('.summary.json') and not journal_final and int(start[1])<len(state) and int(start[1])not in authoritative:
     r=state[int(start[1])];assert r['test']==start[2];r.update(status='RUNNING',reason='no_durable_terminal_result')
    progress=re.search(r'PROGRESS phase=(\S+).*verified=(\d+)/\d+ submitted=(\d+).*elapsed_us=(\d+)',line)
    if progress and progress[1]in name_to_result and name_to_result[progress[1]]['status']in ['PENDING','RUNNING']:
     name_to_result[progress[1]]['metrics'].update(frames=int(progress[2]),submitted=int(progress[3]),elapsed_us=int(progress[4]))
    m=re.search(r'SUITE RESULT index=(\d+) id=(\S+) status=(\S+) reason=(\S+) rc=(-?\d+).*frames=(\d+) hashes=(\d+) elapsed_us=(\d+)',line)
    if m and int(m[1])<len(state) and int(m[1])not in authoritative:
     r=state[int(m[1])];assert r['test']==m[2];r.update(status=m[3],reason=m[4],rc=int(m[5]));r['metrics'].update(frames=int(m[6]),pixel_hashes=int(m[7]),elapsed_us=int(m[8]))
  d['results']=state;d['journal_corrupt_or_torn_lines']=bad;d['normal_exit']='requires_physical_observation';d['stable_player_hardware_enabled']=False;d['pass']=sum(r['status']=='PASS'for r in state);d['fail_or_interrupted']=sum(r['status']in ['FAIL','INTERRUPTED']for r in state);d['skip']=sum(r['status']=='SKIP'for r in state);d['complete']=all(r['status']in ['PASS','FAIL','SKIP','INTERRUPTED']for r in state);runs.append(d)
 evidence={}
 for d in runs:
  for r in d['results']:
   if r['scope']in ['not_tested','graphics_and_services_initialization']:continue
   key=(d['firmware_raw'],d['authentic_neo'],r['asset'],d['renderer_environment']);e=evidence.setdefault(key,dict(firmware_raw=key[0],authentic_neo=key[1],asset=key[2],renderer_environment=key[3],pixel_samples_verified=False,sustained_decoding_verified=False,rendered_RGB_verified=False,real_time_test_passed=False,stable_player_hardware_enabled=False,tests=[]))
   e['tests'].append(dict(test=r['test'],status=r['status'],reason=r['reason'],package=d['package']))
   if r['status']!='PASS':continue
   if r['scope']=='sampled_full_pixel_correctness'and r['metrics'].get('pixel_hashes',0)>0:e['pixel_samples_verified']=True
   if 'speed'in r['test']or'native_known_1440'in r['test']:e['sustained_decoding_verified']=r['metrics'].get('frames',0)>0 or e['sustained_decoding_verified']
   if r['scope']=='full_frame_RGB_correctness':e['rendered_RGB_verified']=True
   if 'paced'in r['test']:e['real_time_test_passed']=True
 return dict(schema=1,runs=runs,evidence=list(evidence.values()),input_sha256=inputs,warnings=warnings,stable_player_hardware_enabled=False,limitations=['Queries are not decode support.','Correctness covers sampled whole frames; throughput does not hash all frames.','Real sports broadcasts, network delivery, audio/subtitles and HDR output remain untested.','Exit requests require physical confirmation; no automatic production enable.'])

def main():
 parser=argparse.ArgumentParser();parser.add_argument('usb',type=Path);parser.add_argument('--output',type=Path,required=True);a=parser.parse_args();d=collect(a.usb)
 if not d['runs']:raise SystemExit('No suite reports found. Preserve logs and relaunch the app to export internal state.')
 a.output.mkdir(parents=True,exist_ok=False);(a.output/'consolidated.json').write_text(json.dumps(d,indent=2)+'\n')
 lines=['V7 hardware suite consolidated results','Stable V7 hardware acceleration remains OFF.']
 for run in d['runs']:
  lines.append('\n'+run['package']+' '+run['campaign'])
  for r in run['results']:lines.append(r['status']+' '+r['test']+' reason='+r['reason']+' frames='+str(r['metrics'].get('frames',0)))
 lines.extend(['\nLimitations:',*d['limitations']]);(a.output/'consolidated.txt').write_text('\n'.join(lines)+'\n');print(str(a.output/'consolidated.txt'))
if __name__=='__main__':main()
