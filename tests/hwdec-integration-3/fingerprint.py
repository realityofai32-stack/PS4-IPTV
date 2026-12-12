from pathlib import Path
import hashlib
p=Path(__file__).resolve().parent;repo=p.parents[1];h=hashlib.sha256()
files=[x for x in p.rglob('*')if x.is_file() and '__pycache__'not in x.parts and not x.name.startswith(('test_','check_host'))]
files += [repo/x for x in ['tests/hwdec-suite-1/runtime.inc','tests/hwdec-suite-1/ui.c','tests/hwdec-suite-1/cpu_transfer.c','tests/hwdec-suite-1/journal.c','tests/hwdec-suite-1/suite_assets.h','src/player/hwdec/hwdec_core.cpp','src/player/hwdec/v7hw_bridge.h','scripts/ffmpeg-hwdec/ps4dec.c']]
# Every borrowed ABI/header participates, so a changed decoder layout cannot
# accidentally resume a previous binary's PASS journal.
files += list((repo/'tests/hwdec-suite-1').glob('*.h'))
files += [repo/x for x in ['tests/hwdec-standalone/diag.h','tests/hwdec-standalone/videodec2_abi.h','tests/hwdec-standalone/abi_check.cpp','src/player/hwdec/hwdec_core.h','src/player/hwdec/videodec2_abi.h']]
files += [repo/x for x in (repo/'tests/hwdec-integration-1/linked_libraries.txt').read_text().splitlines() if x]
files += [repo/x for x in ['cmake/ps4-linux.cmake','tests/hwdec-suite-1/assets/font.bin','tests/hwdec-suite-1/assets/ui_v.bin','tests/hwdec-suite-1/assets/ui_f.bin','third_party/fonts-fallback/DejaVuSans.ttf']]
files += list((repo/'external/pplay-reference/cmake').rglob('*.cmake'))
files += [x for x in (repo/'tests/hwdec-integration-1').rglob('*') if x.is_file() and '__pycache__'not in x.parts and not x.name.startswith(('test_', 'check_'))]
files += [x for x in (repo/'tests/hwdec-integration-2').glob('*') if x.is_file() and not x.name.startswith(('test_', 'check_'))]
for f in sorted(set(files)):h.update(str(f.relative_to(repo)).encode()+b'\0'+f.read_bytes()+b'\0')
print(h.hexdigest())

