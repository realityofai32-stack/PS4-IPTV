#!/usr/bin/env python3
"""Decode fixed records, preserving partial/corrupt data as failure evidence."""
from pathlib import Path
import argparse,json,struct
STAGES=['running','requested','save_progress','mpv_stop','mpv_idle','mpv_render_free','mpv_terminate_destroy','native_cleanup','stop_jobs','join_workers','graphics_teardown','system_service_exit','atexit','native_decode','native_drain','native_copy','native_reset','destroy_screens','destroy_application']
ROLES=['main','codec_worker','client_worker','other']
KINDS={1:'start',2:'before',3:'after',4:'close_signal',5:'fatal_signal',6:'atexit',7:'foreign_thread_graphics_exit',9:'handler_installation_failed'}
def collect(path):
 data=Path(path).read_bytes();rows=[];corrupt=[]
 for offset in range(0,len(data)-19,20):
  magic,kind,value,role,stage=struct.unpack_from('<5I',data,offset)
  if magic!=0x56375832 or kind not in KINDS or role>=len(ROLES) or stage>=len(STAGES):corrupt.append(offset);continue
  rows.append(dict(offset=offset,kind=KINDS[kind],value=value,role=ROLES[role],stage=STAGES[stage]))
 pending={role:[] for role in ROLES};pair_errors=[]
 for row in rows:
  stack=pending[row['role']]
  if row['kind']=='before':stack.append(row['stage'])
  if row['kind']=='after':
   if not stack or stack[-1]!=row['stage']:pair_errors.append(row['offset'])
   else:stack.pop()
 fault=any(r['kind']=='fatal_signal'for r in rows);foreign=any(r['kind']=='foreign_thread_graphics_exit'for r in rows)
 closed=pending['main']==['system_service_exit'] and all(not stack for role,stack in pending.items()if role!='main')
 failed_handlers=[r['value']for r in rows if r['kind']=='handler_installation_failed']
 return dict(file=str(path),bytes=len(data),partial_tail_bytes=len(data)%20,corrupt_offsets=corrupt,pair_errors=pair_errors,pending_by_thread=pending,failed_handler_signals=failed_handlers,records=rows,
  status='FAULT'if fault else'INCOMPLETE'if foreign or not closed or len(data)%20 or corrupt or pair_errors or failed_handlers else'EXIT_REQUESTED',
  note='EXIT_REQUESTED records cleanup through the exit request; physical menu return still requires observation.')
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('directory');a=p.parse_args();print(json.dumps([collect(f)for f in sorted(Path(a.directory).rglob('V7-Player-HW2-lifecycle-run*.bin'))],indent=2))
