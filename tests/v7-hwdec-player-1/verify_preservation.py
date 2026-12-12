# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import json,hashlib,subprocess,getpass
repo=Path.cwd();base=repo/'build/hwdec-investigation-20261129/integration-3-physical-results'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
old=json.loads((base/'source-before.json').read_text());changes=[]
allowed={'CMakeLists.txt','src/app/app.cpp','src/player/playback.cpp','src/player/playback.h','src/player/pplay/mpv.cpp','src/player/pplay/video_texture.cpp','src/media/local_media.cpp','src/screens/local_media_screen.cpp'}
for name,digest in old.items():
 p=repo/name;assert p.is_file(),name
 if sha(p)!=digest:
  assert name in allowed,name
  backup=base/'preintegration-source'/name;assert backup.is_file() and sha(backup)==digest,name
  changes.append(dict(file=name,before=digest,after=sha(p),preimage_preserved=True))
assert {r['file']for r in changes}==allowed
checkpoints=json.loads((base/'checkpoints-before.json').read_text())
for name,digest in checkpoints.items():assert sha(repo/name)==digest,name
usb=Path('/run/media')/getpass.getuser()/'16 GB';inventory=json.loads((base/'usb-inventory.json').read_text())
for row in inventory:
 p=usb/row['name'];assert p.stat().st_size==row['bytes'] and sha(p)==row['sha256'],row['name']
for p in (base/'usb').rglob('*'):
 if p.is_file():assert p.read_bytes()==(usb/p.relative_to(base/'usb')).read_bytes(),p
head=subprocess.check_output(['git','rev-parse','HEAD'],text=True);reflog=subprocess.check_output(['git','reflog','show','--all','--format=%H %gD %gs'],text=True)
assert head==(base/'start-head').read_text();assert reflog==(base/'start-reflog').read_text()
report=dict(original_source_files=len(old),source_files_changed_with_exact_preimages=changes,other_original_source_and_config_files_unchanged=True,existing_checkpoint_files=len(checkpoints),all_checkpoint_hashes_unchanged=True,USB_files=len(inventory),all_USB_hashes_unchanged=True,all_preserved_diagnostic_copies_byte_equal=True,HEAD_unchanged=True,reflog_unchanged=True,commits_pushes_publishes=False)
(base/'preservation-final.json').write_text(json.dumps(report,indent=2)+'\n');print('PASS preservation:',len(old),'source/config files,',len(changes),'backed-up edits,',len(checkpoints),'checkpoint files,',len(inventory),'USB files; HEAD/reflog unchanged')
