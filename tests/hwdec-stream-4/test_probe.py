#!/usr/bin/env python3
"""Focused actual-stream-control tests with miniature reordered host fixtures."""
from pathlib import Path
import hashlib, json, os, re, subprocess, tempfile

here=Path(__file__).resolve().parent
report=[]
with tempfile.TemporaryDirectory(prefix='hw-stream-') as temp:
    root=Path(temp);data=root/'data';data.mkdir();assets=root/'assets';assets.mkdir()
    width,height,coded,count=128,72,80,6
    order=[0,3,1,2,4,5]
    def picture(frame):
        y=bytes(16+(x+2*row+frame*7)%180 for row in range(height) for x in range(width))
        u=bytes((128 if frame==0 else 80+(x+row+frame*3)%80) for row in range(height//2) for x in range(width//2))
        v=bytes((128 if frame==0 else 96+(2*x+row+frame*5)%100) for row in range(height//2) for x in range(width//2))
        return y+u+v
    raw=bytes(range(72));(assets/'movie24.h264').write_bytes(raw)
    rows=[]
    for i,display in enumerate(order):
        sha=','.join(map(str,hashlib.sha256(picture(display)).digest()))
        rows.append(f'{{{i*12},12,{display*3750},{(i-1)*3750},{display},{int(i in (0,4))},{{{sha}}}}}')
    (root/'host_case.h').write_text('''#pragma once
#include <stdint.h>
#define CASE_WIDTH 128
#define CASE_HEIGHT 72
#define CASE_CODED_HEIGHT 80
#define CASE_COUNT 6
#define CASE_PASSES 2
#define CASE_DURATION 22500ULL
#define CASE_AU_BYTES 72
#define CASE_HASH "'''+hashlib.sha256(raw).hexdigest()+'''"
typedef struct {uint32_t offset,size;int64_t pts,dts;uint32_t display,idr;uint8_t sha[32];}CasePacket;
static const CasePacket case_packets[6]={'''+','.join(rows)+'};\n')
    binary=root/'probe'
    flags=['-fsanitize=address,undefined','-fno-omit-frame-pointer'] if os.environ.get('HWDIAG_SANITIZE') else []
    subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror','-Wno-unused-parameter',
        '-DHWDIAG_HOST_TEST','-DHWDIAG_PIGLET','-DHWDIAG_TITLE_ID="HWDG00008"',
        f'-DHWDIAG_DATA_DIR="{data}"',f'-DHWDIAG_ASSETS="{assets}"','-I'+str(root),
        '-fno-pie','-no-pie','-pthread',str(here/'main.c'),str(here/'host_native.c'),
        '-I'+str(here.parents[1]/'toolchain/openssl-1.1.1/include'),'-L'+str(here.parents[1]/'toolchain/openssl-1.1.1/lib'),'-Wl,-rpath,'+str(here.parents[1]/'toolchain/openssl-1.1.1/lib'),'-lcrypto','-o',str(binary)]+flags,check=True)
    def run(fault='',usb=None,extra=None):
        saved={p:p.read_bytes() for p in data.iterdir() if p.is_file()}
        env=dict(os.environ,HWDIAG_FAULT=fault,HWDIAG_TEST_MODE='shutdown')
        if extra:env.update(extra)
        if usb:env['HWDIAG_USB']=str(usb)
        p=subprocess.run([str(binary)],env=env,timeout=20)
        logs=list(set(data.glob('*.log'))-set(saved));assert len(logs)==1
        assert all(p.read_bytes()==b for p,b in saved.items())
        text=logs[0].read_text()
        numbers=[int(x.split()[0]) for x in text.splitlines()]
        assert numbers==list(range(1,len(numbers)+1)), 'out-of-order or lost log lines'
        report.append({'case':fault or 'success','exit':p.returncode})
        return p.returncode,text,logs[0]
    for fault in ('','visible-height','visible-storage','padded-pitch','pixel-span','sps-omitted','observed-start','log-burst'):
        code,log,p=run(fault)
        assert 'CALL TIMING operation=Decode' in log and 'FRAME LATENCY id=' in log
        assert 'CALL TIMING SUMMARY decode_calls=4' in log
        assert code==0 and 'STREAM PASS frames=4 submitted=4' in log and 'RESULT PASS' in log,(fault,code,log[-1200:])
        assert 'BEFORE Flush' in log and 'IDR_advisories=1' in log and 'FLUSH DRAIN PASS' in log
        if fault=='observed-start':assert 'SUBMIT RESULT call=0 rc=0x00000000 accepted=0 valid=0' in log
        images=list(data.glob(p.name+'.frame*.yuv'));assert len(images)==2
        for image in images:
            ident=int(re.search(r'\.frame(\d+)-',image.name)[1])-1
            assert image.read_bytes()==picture(order[ident%count])
        assert log.index('AFTER DeleteDecoder')<log.index('BEFORE ReleaseComputeQueue')<log.index('BEFORE sceKernelMunmap')
        assert log.count('AFTER sceKernelReleaseDirectMemory rc=0x0000000000000000')==13
    for fault in ('decode-error','flush-error','no-picture','foreign-picture','oversized-pitch',
                  'oversized-output','undersized-output','wrong-colour','wrong-crop','error-picture','picture-info-error','wrong-timestamp',
                  'duplicate-picture','out-of-order','extra-flush-picture','wrong-profile','wrong-dimensions','metadata-overrun','wrong-pixels'):
        code,log,p=run(fault)
        assert code==0 and 'RESULT FAIL' in log and 'CLEANUP PASS' in log,(fault,code,log[-1200:])
        if fault=='wrong-pixels':assert list(data.glob(p.name+'.mismatch*.yuv'))
        if fault in ('foreign-picture','oversized-pitch','oversized-output','undersized-output'):
            assert 'BEFORE GetPictureInfo' not in log
    for fault,last in [('queue-crash','AllocateComputeQueue'),('create-crash','CreateDecoder'),
                       ('decode-crash','Decode'),('picture-info-crash','GetPictureInfo')]:
        code,log,crash=run(fault)
        assert code==77 and log.rstrip().endswith('BEFORE '+last) and 'BEFORE sceKernelMunmap' not in log
    for fault in ('create-error','delete-error','release-error'):
        code,log,_=run(fault)
        assert code==0 and 'RESULT FAIL' in log and 'BEFORE sceKernelMunmap' not in log
    usb=root/'usb';usb.mkdir()
    code,log,current=run(usb=usb);assert code==0 and 'RESULT PASS' in log
    assert (usb/current.name).read_bytes()==current.read_bytes()
    assert (usb/crash.name).read_bytes()==crash.read_bytes()
    for p in data.glob(current.name+'.frame*.yuv'):assert (usb/p.name).read_bytes()==p.read_bytes()
    for fault,extra,phase in [('',{'HWDIAG_TEST_RUN_LIMIT_US':'1'},'whole-run'),
                              ('decode-slow',{'HWDIAG_TEST_API_LIMIT_US':'1000'},'Decode'),
                              ('metadata-slow',{'HWDIAG_TEST_API_LIMIT_US':'1000'},'GetPictureInfo')]:
        code,log,_=run(fault,extra=extra)
        assert code==0 and 'TIMEOUT phase='+phase in log and 'RESULT FAIL' in log and 'CLEANUP PASS' in log
    code,log,_=run('exit-returns');assert code==97 and 'EXIT RETURNED' in log
    code,log,_=run('log-fsync');assert code==98 and 'BEFORE AllocateComputeQueue' not in log
    failure_usb=root/'failure-usb';failure_usb.mkdir()
    code,log,p=run('log-fsync-late',usb=failure_usb)
    assert code==98 and 'BEFORE DeleteDecoder' not in log
    assert 'FATAL LOG_IO rc=-73' in (failure_usb/p.name).read_text()
    config_usb=root/'config-usb';config_usb.mkdir()
    for value,valid in [('mode=shutdown\r\n',True),('mode=throughput\n',True),('mode=invalid\n',False),('x'*80,False),('',False)]:
        (config_usb/'V7-HWDIAG-STREAM-4.txt').write_text(value)
        code,log,_=run(usb=config_usb,extra={'HWDIAG_TEST_MODE':''})
        assert code==0 and ('RESULT PASS' in log if valid else 'RESULT FAIL' in log)
        if not valid:assert 'BEFORE AllocateComputeQueue' not in log
    # Existing shorter USB copies must remain untouched; recover fuller internal
    # copies under exclusive aliases, and skip redundant decoding on a claimed
    # full prior result (which still requires independent PC verification).
    recovery_usb=root/'recovery-usb';recovery_usb.mkdir()
    oldname='V7-HWDIAG-HWDG00006-run000001.log'
    internal=b'original full internal trace, no completion summary\n'
    (data/oldname).write_bytes(internal);(recovery_usb/oldname).write_bytes(b'older short mirror\n')
    code,log,p=run(usb=recovery_usb)
    assert code==0 and 'RESULT RECOVERY_ONLY' in log and 'BEFORE AllocateComputeQueue' not in log
    assert (recovery_usb/oldname).read_bytes()==b'older short mirror\n'
    assert (recovery_usb/(oldname+'.recovered-by-'+p.name)).read_bytes()==internal
    complete='V7-HWDIAG-HWDG00006-run000002.log'
    original=(b'x'*8180+b'STREAM PASS frames=1440 submitted=1440\nCLEANUP PASS: all released\nRESULT PASS rc=0\n')
    (data/complete).write_bytes(original);(recovery_usb/complete).write_bytes(b'partial\n')
    code,log,p=run(usb=recovery_usb)
    assert code==0 and 'RESULT RECOVERY_ONLY' in log and 'BEFORE AllocateComputeQueue' not in log
    assert (recovery_usb/(complete+'.recovered-by-'+p.name)).read_bytes()==original
    assert (recovery_usb/complete).read_bytes()==b'partial\n'
    for test_mode in ('validate','throughput'):
        code,log,_=run(extra={'HWDIAG_TEST_MODE':test_mode})
        assert code==0 and 'RESULT PASS' in log,(test_mode,code,log[-2000:])
        assert 'PHASE PASS name=sustained-metadata frames=12 pixel_SHA256=0' in log
        assert 'BATCH BEGIN phase=sustained-metadata' in log
        assert log.count('CLEANUP PASS')==(2 if test_mode=='validate' else 1)
        if test_mode=='validate':assert 'PHASE PASS name=correctness-shutdown frames=4 pixel_SHA256=1' in log
    code,log,_=run('wrong-pixels',extra={'HWDIAG_TEST_MODE':'throughput'})
    assert code==0 and 'RESULT PASS' in log and 'FRAME SHA256' not in log
    for fault in ('wrong-timestamp','out-of-order','decode-error','flush-error'):
        code,log,_=run(fault,extra={'HWDIAG_TEST_MODE':'throughput'})
        assert code==0 and 'RESULT FAIL' in log and 'CLEANUP PASS' in log
    for fault,extra,phase in [('',{'HWDIAG_TEST_RUN_LIMIT_US':'1','HWDIAG_TEST_MODE':'throughput'},'whole-run'),('decode-slow',{'HWDIAG_TEST_API_LIMIT_US':'1000','HWDIAG_TEST_MODE':'throughput'},'Decode')]:
        code,log,_=run(fault,extra=extra)
        assert code==0 and 'TIMEOUT phase='+phase in log and 'CLEANUP PASS' in log and 'RESULT FAIL' in log
    # Recover the immediately preceding STREAM-3 title too, without replacing
    # its existing shorter USB mirror or attempting new decoding.
    prior7='V7-HWDIAG-HWDG00007-run000001.log'
    (data/prior7).write_bytes(b'full internal stream-3 trace\n')
    (recovery_usb/prior7).write_bytes(b'short\n')
    code,log,p=run(usb=recovery_usb)
    assert code==0 and 'RESULT RECOVERY_ONLY' in log and 'BEFORE AllocateComputeQueue' not in log
    assert (recovery_usb/(prior7+'.recovered-by-'+p.name)).read_bytes()==(data/prior7).read_bytes()
    assert (recovery_usb/prior7).read_bytes()==b'short\n'
    code,log,_=run(extra={'HWDIAG_TEST_MODE':'invalid'})
    assert code==0 and 'INVALID MODE' in log and 'BEFORE AllocateComputeQueue' not in log
print(json.dumps({'result':'PASS' ,'scenarios':len(report),'native_calls_mocked':True,'cases':report},indent=2))
