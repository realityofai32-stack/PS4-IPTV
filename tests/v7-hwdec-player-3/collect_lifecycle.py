#!/usr/bin/env python3
"""Decode fixed records, preserving partial/corrupt data as failure evidence."""
from pathlib import Path
import argparse,json,struct
STAGES=['running','requested','save_progress','mpv_stop','mpv_idle','mpv_render_free','mpv_terminate_destroy','native_cleanup','stop_jobs','join_workers','graphics_teardown','system_service_exit','atexit','native_decode','native_drain','native_copy','native_reset','destroy_screens','destroy_application','stop_downloads','network_shutdown']
ROLES=['main','codec_worker','client_worker','other']
KINDS={1:'start',2:'before',3:'after',4:'close_signal',5:'fatal_signal',6:'atexit',7:'foreign_thread_graphics_exit',8:'context',9:'handler_installation_failed',10:'cpp_terminate',11:'abort_call',12:'stack_thread',13:'stack_address',14:'stack_end',15:'assertion',16:'step'}  # 11-16 and text records since NG6: tests/v7-ng6/read_crash.py explains them
def collect(path):
 data=Path(path).read_bytes();rows=[];corrupt=[]
 for offset in range(0,len(data)-19,20):
  magic,kind,value,role,stage=struct.unpack_from('<5I',data,offset)
  if magic==0x56375854:continue
  if magic!=0x56375832 or kind not in KINDS or role>=len(ROLES) or stage>=len(STAGES):corrupt.append(offset);continue
  rows.append(dict(offset=offset,kind=KINDS[kind],value=value,role=ROLES[role],stage=STAGES[stage]))
  if kind==8:rows[-1]['state']=dict(hardware_setting=bool(value&1),native_modules=bool(value&2),video_player=bool(value&4))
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
 # the state the app was in when the trace ended: tells the close cases apart (None: ended before the main loop)
 final=next((r['state']for r in reversed(rows)if r['kind']=='context'),None)
 return dict(file=str(path),final_context=final,bytes=len(data),partial_tail_bytes=len(data)%20,corrupt_offsets=corrupt,pair_errors=pair_errors,pending_by_thread=pending,failed_handler_signals=failed_handlers,records=rows,
  status='FAULT'if fault else'INCOMPLETE'if foreign or not closed or len(data)%20 or corrupt or pair_errors or failed_handlers else'EXIT_REQUESTED',
  note='EXIT_REQUESTED records cleanup through the exit request; physical menu return still requires observation.')
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('directory');a=p.parse_args();print(json.dumps([collect(f)for f in sorted(Path(a.directory).rglob('V7-Player-HW3-lifecycle-run*.bin'))],indent=2))
