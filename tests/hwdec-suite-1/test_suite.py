#!/usr/bin/env python3
"""Actual suite runner + native mocks. Tests persistence, recovery, ownership,
profiles, reordered frames, independent SHA and finite job scheduling.
No host result is a claim about physical PS4/GPU support.
"""
from pathlib import Path
import json,hashlib,tempfile,subprocess,os,re
here=Path(__file__).resolve().parent;repo=here.parents[1];records=[]
with tempfile.TemporaryDirectory(prefix='hw-suite-') as temp:
 root=Path(temp);assets=root/'assets';assets.mkdir();data=root/'data';data.mkdir()
 order=[0,3,1,2,4,5];w,h=128,72
 def picture(frame):
  y=bytes(16+(x+2*row+frame*7)%180 for row in range(h)for x in range(w))
  u=bytes((128 if frame==0 else 80+(x+row+frame*3)%80)for row in range(h//2)for x in range(w//2))
  v=bytes((128 if frame==0 else 96+(2*x+row+frame*5)%100)for row in range(h//2)for x in range(w//2));return y+u+v
 raw=bytes(range(72));(assets/'movie24.h264').write_bytes(raw);sha=hashlib.sha256(raw).hexdigest()
 rows=[]
 for i,d in enumerate(order):rows.append('{'+f'{i*12},12,{d*3750},{(i-1)*3750},{d},{int(i in (0,4))},'+ '{'+','.join(map(str,hashlib.sha256(picture(d)).digest()))+'}}')
 descriptors=[]
 for ident,profile,fps,codec,coded,refs in [('known_movie24',100,24,1,80,4),('avc_720p24_low',66,24,1,80,1),('avc_1080p60_high',100,60,1,80,4),('hevc_1080p24_main',1,24,974921,128,4)]:
  descriptors.append('{'+','.join([json.dumps(ident),'"movie24.h264"',json.dumps(sha),'"host synthetic oracle"',f'128,72,128,{coded},{fps},{profile},{41 if codec==1 else 123},{refs},8,0,{codec},6,72,22500,host_packets'])+'}')
 (root/'host_suite_assets.h').write_text('#pragma once\n#include "dataset.h"\nstatic const CasePacket host_packets[]={'+','.join(rows)+'};\nstatic const SuiteAsset suite_assets[]={'+','.join(descriptors)+'};\n#define ASSET_COUNT (sizeof(suite_assets)/sizeof(suite_assets[0]))\n')
 def build(name,gpu=False):
  binary=root/name;flags=['-fsanitize=address,undefined','-fno-omit-frame-pointer']if os.environ.get('HWDIAG_SANITIZE')else[]
  command=['cc','-std=c11','-O2','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-misleading-indentation','-DHWDIAG_HOST_TEST','-DHWDIAG_TITLE_ID="'+('HWDG00010'if gpu else'HWDG00009')+'"',f'-DHWDIAG_DATA_DIR="{data}"',f'-DHWDIAG_ASSETS="{assets}"','-I'+str(root),'-I'+str(here),'-fno-pie','-no-pie','-pthread']
  if gpu:command+=['-DSUITE_GPU']
  command +=[str(here/x)for x in ['main.c','host_native.c','ui.c','journal.c']]+['-I'+str(repo/'toolchain/openssl-1.1.1/include'),'-L'+str(repo/'toolchain/openssl-1.1.1/lib'),'-Wl,-rpath,'+str(repo/'toolchain/openssl-1.1.1/lib'),'-lcrypto','-o',str(binary)]+flags
  subprocess.run(command,check=True);return binary
 core=build('core');gpu=build('gpu',True)
 def run(binary=core,fault='',extra=None,new=True,usb=None):
  if new:
   for p in list(data.iterdir()):p.rename(root/('saved-'+str(len(records))+'-'+p.name))
  old={p:p.read_bytes()for p in data.glob('*.log')}
  env=dict(os.environ,HWDIAG_FAULT=fault,HWDIAG_TEST_FRAME_CAP='48',HWDIAG_TEST_ADVANCED='1')
  if extra:env.update(extra)
  if usb:env['HWDIAG_USB']=str(usb)
  proc=subprocess.run([str(binary)],env=env,timeout=30)
  logs=[p for p in data.glob('*.log')if p not in old];assert len(logs)==1
  assert all(p.read_bytes()==b for p,b in old.items())
  log=logs[0].read_text();summaries=list(data.glob(logs[0].name+'.summary.json'))
  summary=json.loads(summaries[0].read_text())if summaries else None
  records.append(dict(case=fault or 'success',exit=proc.returncode,gpu=binary==gpu,summary=summary is not None))
  return proc.returncode,log,summary
 code,log,report=run();assert code==0 and report['complete'],(code,log[-2000:])
 assert report['fail_or_interrupted']==0,[(r['test'],r['status'],r['rc'])for r in report['results']]
 assert sum(r['metrics']['pixel_hashes']for r in report['results'])>0
 assert any('seek_Reset' in r['test']and r['status']=='PASS'and r['metrics']['resets']==1 for r in report['results'])
 assert all(r['status']!='PASS'for r in report['results']if r['scope']=='not_tested')
 assert log.count('AFTER DeleteDecoder')==log.count('AFTER ReleaseComputeQueue')
 code,log,again=run(new=False);assert code==0 and 'BEFORE AllocateComputeQueue'not in log and again['complete']
 assert [(x['test'],x['status'])for x in again['results']]==[(x['test'],x['status'])for x in report['results']]
 code,log,report=run(fault='later-queue-crash');assert code==77 and report is None
 code,log,report=run(new=False);assert code==0 and report['complete']
 assert any(r['status']=='INTERRUPTED'for r in report['results'])
 assert any(r['status']=='PASS'and r['asset']=='avc_1080p60_high'for r in report['results'])
 assert 'native_known_1440'not in '\n'.join(l for l in log.splitlines()if 'SCENARIO BEGIN'in l)
 code,log,report=run(fault='later-decode-crash');assert code==77
 code,log,report=run(new=False);assert code==0 and report['complete']
 assert any(r['status']=='INTERRUPTED'and r['metrics']['frames']>=24 for r in report['results']),report
 code,log,report=run(extra={'HWDIAG_TEST_ADVANCED':''});assert code==0 and any(r['reason']=='experimental_disabled'for r in report['results'])
 code,log,report=run(new=False);assert code==0 and 'SCENARIO BEGIN'in log and 'native_known_1440'not in '\n'.join(l for l in log.splitlines()if 'SCENARIO BEGIN'in l)
 for fault in ['wrong-pixels','wrong-timestamp','out-of-order','metadata-overrun','wrong-colour','error-picture','foreign-picture','decode-error','flush-error','reset-error','RGB-mismatch','visible-storage','padded-pitch','observed-start']:
  code,log,report=run(fault=fault);assert code==0 and report is not None,(fault,code,log[-1000:])
  if fault not in ['visible-storage','padded-pitch','observed-start']:assert report['fail_or_interrupted']>0,fault
 for fault in ['create-error','delete-error','release-error','render-error']:
  code,log,report=run(fault=fault);assert code==0 and report is not None and not report['complete'],(fault,code,log[-1000:])
  assert 'RESTART REQUIRED'in log
  if fault!='render-error':assert 'BEFORE sceKernelMunmap'not in log or fault in ['delete-error','release-error']
 code,log,report=run(extra={'HWDIAG_TEST_RUN_LIMIT_US':'1'});assert code==0 and 'TIMEOUT phase=whole-run'in log and report['complete']
 code,log,report=run(fault='decode-slow',extra={'HWDIAG_TEST_API_LIMIT_US':'1000'});assert code==0 and 'TIMEOUT phase=Decode'in log
 code,log,report=run(gpu,extra={'HWDIAG_TEST_PRO':'1'});assert code==0 and report['complete']
 assert any(r['asset']=='hevc_1080p24_main'and r['status']=='PASS'and r['metrics']['frames']>0 for r in report['results']),report
 assert all(r['status']!='PASS'for r in report['results']if r['scope']=='query_only')
 code,log,report=run(gpu);assert code==0 and any(r['reason']=='PS4_Pro_not_confirmed'for r in report['results'])
 code,log,report=run(gpu,fault='hevc-byte-pitch',extra={'HWDIAG_TEST_PRO':'1'});assert code==0 and report['complete']
 assert any(r['asset']=='hevc_1080p24_main'and r['status']=='PASS'for r in report['results'])
 usb=root/'usb';usb.mkdir()
 code,log,report=run(usb=usb);assert code==0 and report['complete']
 for p in data.glob('*.summary.json'):assert (usb/p.name).read_bytes()==p.read_bytes()
 assert list(usb.glob('*.journal-final.txt')) and list(usb.glob('*.plan.json'))
 before_usb={p.name:p.read_bytes()for p in usb.iterdir()if p.is_file()}
 code,log,report=run(new=False,usb=usb);assert code==0 and 'BEFORE AllocateComputeQueue'not in log
 assert all((usb/n).read_bytes()==b for n,b in before_usb.items())
 import importlib.util
 spec=importlib.util.spec_from_file_location('collector',here/'analyze_results.py');collector=importlib.util.module_from_spec(spec);spec.loader.exec_module(collector)
 merged=collector.collect(usb);assert merged['runs'] and not merged['stable_player_hardware_enabled']
 assert all(r['finalization']['graphics_teardown_rc']==0 for r in merged['runs'])
 assert [(r['test'],r['status'],r['metrics']['frames'])for r in merged['runs'][0]['results']]==[(r['test'],r['status'],r['metrics']['frames'])for r in report['results']]
 assert all(r['status']!='PASS'for run_data in merged['runs']for r in run_data['results']if r['scope']=='not_tested')
 config_usb=root/'config-usb';config_usb.mkdir();(config_usb/'V7-HWDIAG-SUITE-1-options.txt').write_text('advanced=0\n')
 code,log,report=run(usb=config_usb,extra={'HWDIAG_TEST_ADVANCED':''});assert code==0 and not report['experimental_enabled']
 (config_usb/'V7-HWDIAG-SUITE-1-options.txt').write_text('advanced=1\n')
 code,log,report=run(new=False,usb=config_usb,extra={'HWDIAG_TEST_ADVANCED':''});assert code==0 and report['experimental_enabled']
 code,log,report=run(fault='log-fsync');assert code==98 and report is None
 # Damaged trailing bytes are retained and cannot turn an unfinished test PASS.
 code,log,report=run(fault='later-queue-crash');assert code==77
 journal=next(data.glob('*.journal'));before=journal.read_bytes();journal.write_bytes(before+b'partial torn record')
 code,log,report=run(new=False);assert code==0 and report['complete'] and any(r['status']=='INTERRUPTED'for r in report['results'])
 assert journal.read_bytes().startswith(before+b'partial torn record')
print(json.dumps(dict(result='PASS',scenarios=len(records),native_calls_mocked=True,cases=records),indent=2))
