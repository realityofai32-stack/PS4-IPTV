#!/usr/bin/env python3
"""Resume merge, torn record and missing-detail checks; no console claims."""
import importlib.util
import json
import tempfile
from pathlib import Path
spec=importlib.util.spec_from_file_location('collector', Path(__file__).with_name('collect_results.py'))
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
with tempfile.TemporaryDirectory(prefix='hwdg11-collector-') as d:
 p=Path(d);engine='a'*64
 def row(seq,index,status):
  b=(' '.join(map(str,[seq,index,ord('R'),status,0,0]+[0]*24))).encode()
  return b+b'|'+f'{m.checksum(b):08x}'.encode()+b'\n'
 (p/f'V7-HWDIAG-HWDG00013-run000001.log.{engine[:16]}.journal-final.txt').write_bytes(row(1,1,2)+row(2,2,5)+row(3,30,1)+b'torn')
 (p/'V7-HWDIAG-HWDG00013-run000001.log.case00.json').write_text(json.dumps(dict(engine=engine,index=0,status='PASS',test='software',native_frames=0)))
 (p/f'V7-HWDIAG-HWDG00013-run000002.log.{engine[:16]}.journal-final.txt').write_bytes(row(1,1,2)+row(2,2,5)+row(3,30,1)+row(4,30,5)+row(5,3,2))
 r=m.collect(p);c=r['campaigns'][0]
 assert c['counts']=={'PASS':2,'INTERRUPTED':1,'PENDING':10}
 assert c['native_init_status']=='INTERRUPTED' and not c['worker_quarantined']
 assert c['corrupt_journal_records']==1 and c['cases'][2]['details'] is None
 assert any('without detailed report' in w for w in r['warnings'])
 assert not r['production_hardware_enabled']
print('PASS collector resume/torn record/native-init boundary/missing-detail checks')
