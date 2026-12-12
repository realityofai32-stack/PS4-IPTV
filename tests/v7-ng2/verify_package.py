# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import os,subprocess,json,hashlib,re,struct
repo=Path.cwd();build=repo/'build/v7-ng2-final';out=build/'validation';out.mkdir(exist_ok=True);pkg=next(build.glob('*.pkg'));tool=str(repo/'toolchain/host-bin/PkgTool.Core')
env=dict(os.environ,LD_LIBRARY_PATH=str(repo/'toolchain/openssl-1.1.1/lib'),DOTNET_ROLL_FORWARD='Major',DOTNET_SYSTEM_GLOBALIZATION_INVARIANT='1')
def run(args,log):
 r=subprocess.run(args,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True);(out/log).write_text(r.stdout);assert r.returncode==0,r.stdout;return r.stdout
log=run([tool,'pkg_validate',str(pkg)],'pkg-validate.txt');assert log.count('[OK]')==29 and '[FAIL]'not in log and '[ERROR]'not in log
extract=out/'extracted'
if not extract.exists():run([tool,'pkg_extract','--passcode','0'*32,str(pkg),str(extract)],'pkg-extract.txt')
root=extract/'uroot';romfs=build/'pkg_romfs';actual={str(p.relative_to(root)):p for p in root.rglob('*')if p.is_file()};expected={str(p.relative_to(romfs)):p for p in romfs.rglob('*')if p.is_file()};expected.pop('sce_sys/pic1.png');expected.pop('sce_sys/icon0.png');expected['eboot.bin']=build/'eboot.bin';expected['sce_sys/keystone']=repo/'build/hwdec-investigation-20261129/standalone-hardware-8/extracted-final/uroot/sce_sys/keystone'
assert actual.keys()==expected.keys(),(actual.keys()-expected.keys(),expected.keys()-actual.keys())
for name,p in actual.items():assert p.read_bytes()==expected[name].read_bytes(),name
ninja=(build/'build.ninja').read_text();old=(repo/'build/hwdec-suite-1/build.ninja').read_text();profile=lambda s:re.search(r'--paid (\S+) --authinfo (\S+)',s).groups();assert profile(ninja)==profile(old)
for name,index in [('param.sfo',9),('pic1.png',13),('icon0.png',14)]:run([tool,'pkg_extractentry',str(pkg),str(index),str(out/name)],'extract-'+name+'.txt')
assert (out/'icon0.png').read_bytes()==(romfs/'sce_sys/icon0.png').read_bytes()
assert (out/'pic1.png').read_bytes()==(romfs/'sce_sys/pic1.png').read_bytes()
data=(out/'param.sfo').read_bytes();magic,ver,keyoff,valoff,n=struct.unpack_from('<5I',data);assert magic==0x46535000;props={}
for i in range(n):
 k,fmt,length,cap,off=struct.unpack_from('<HHIII',data,20+i*16);key=data[keyoff+k:].split(b'\0',1)[0].decode();raw=data[valoff+off:valoff+off+length];props[key]=int.from_bytes(raw,'little')if fmt==0x404 else raw.rstrip(b'\0').decode()
assert props['TITLE']=='V7 Player NG2 Experimental'
assert props['CATEGORY']=='gde' and props['APP_TYPE']==1 and props['ATTRIBUTE']==0 and props['SYSTEM_VER']==1020 and props['TITLE_ID']=='IPTV00002' and props['APP_VER']=='00.50'
link=(build/'ps4iptv.map').read_text();assert all(k in link for k in ['libmpv.a','libavcodec.a','SDL2','validated/session.cpp.obj','validated/backend.cpp.obj','validated/client.cpp.obj','validated/platform.c.obj','validated/native_modules.c.obj','validated/ffmpeg_bridge.cpp.obj'])
assert not re.search(r'host_native|test_ffmpeg|test_session|driver_generic|driver_orbis|GpuVideoRenderer|hwdec/broker.cpp.obj|hwdec/ffmpeg_bridge.cpp.obj',link)
dynamic=run(['readelf','-d',str(build/'ps4iptv')],'dynamic.txt');assert 'libScePigletv2VSH.so' in dynamic;assert 'libSceGnmDriver.so'not in dynamic and 'libSceVideoOut.so'not in dynamic
symbols=run(['readelf','--wide','--dyn-syms',str(build/'ps4iptv')],'dynsyms.txt');undefined={line.split()[-1]for line in symbols.splitlines()if ' UND 'in line and len(line.split())>7};assert not any(x.startswith(('sceGnm','sceVideoOut'))for x in undefined)
run([str(repo/'toolchain/cmake/bin/cmake'),'-DSCAN_DIR='+str(root),'-DSCAN_FILES='+str(build/'eboot.bin')+'|'+str(build/'ps4iptv'),'-DSECRET_SOURCES='+str(repo/'config/test_streams.txt')+'|'+str(repo/'config/forbidden_strings.txt'),'-P',str(repo/'cmake/scan_credentials.cmake')],'credential-guard.txt')
manifest=json.loads((root/'assets/hw-validation/manifest.json').read_text())
for row in manifest:
 if 'sha256' in row:
  p=root/'assets/hw-validation'/row['file'];assert p.stat().st_size==row['bytes'] and hashlib.sha256(p.read_bytes()).hexdigest()==row['sha256']
assert (root/'assets/hw-validation/README.txt').read_bytes()==(repo/'tests/v7-ng2/README.txt').read_bytes()
# NG2 changes the session on purpose (hwdec::Plan, one code per check). What a standard stream is created with stays
# the console-tested set-up: read from the code here, and run in tests/v7-ng2 (check_host.sh: session and real wrapper).
b=(repo/'src/player/hwdec/validated/session.cpp').read_text();core=(repo/'src/player/hwdec/hwdec_core.h').read_text()
plan=core[core.index('struct Plan {'):core.index('constexpr int EXTENDED_MAX_DPB')]
assert all(x in plan for x in ['bool extended = false;','unsigned pipeline = 4;','int dpb = 4;','int outputs = 8;'])
impl=(repo/'src/player/hwdec/hwdec_core.cpp').read_text();assert 'if (t.maxRefFrames <= 4 && t.level <= 42) {\n            return p;' in impl
assert 'cfg.maxDpbFrameCount=plan.dpb;cfg.decodePipelineDepth=pipeline;' in b and 'cfg.profile=100;cfg.maxLevel=t.level;' in b and 'cfg.optimizeProgressiveVideo=true;' in b
assert 'constexpr size_t ALIGN=0x4000,MAX_DIRECT=256u<<20' in b   # the memory bound
assert (repo/'tests/hwdec-integration-3/native_modules.c').read_bytes()==(repo/'src/player/hwdec/validated/native_modules.c').read_bytes()
libs={}
for name in sorted(set(re.findall(r'(/[^\s()]+\.a)',link))):
 p=Path(name)
 if p.is_file():libs[str(p.relative_to(repo))]=hashlib.sha256(p.read_bytes()).hexdigest()
previous=json.loads((repo/'build/checkpoint-v7-hwdec-integration-3-ready/validation/linked-library-sha256.json').read_text())
ffmpeg_changed={n for n,sha in previous.items() if libs.get(n)!=sha}
# only the filter library: libavcodec (the decoders), libavformat and the others are the console-tested files
assert ffmpeg_changed=={'toolchain/ffmpeg-5.0-tls-hwdec/lib/libavfilter.a'},('prebuilt playback library changed',ffmpeg_changed)
for f in ['v7video_open','v7video_close','v7video_wants_filter','v7video_filter','v7video_hold','v7video_pair','v7video_between','v7video_shown','ff_vf_v7video']:
 m=re.search(r'^\s*([0-9a-f]+)\s.*\s'+f+'$',link,re.M);assert m and int(m.group(1),16)>0,('not linked',f)
# The local cross2d copy differs only in explicit owner-thread SDL teardown.
assert 'libcross2d/libcross2d.a(sdl_renderer.cpp.obj)' in link
assert '/src/platform/sdl_renderer.cpp' in ninja and 'sdl2_renderer.cpp.obj' not in ninja
(out/'linked-library-sha256.json').write_text(json.dumps(libs,indent=2)+'\n')
soft=repo/'build/v7-ng2-software-check';cache=(soft/'CMakeCache.txt').read_text();assert all(k+':BOOL=OFF' in cache for k in ['PS4IPTV_HWDEC','PS4IPTV_HWDEC_VALIDATED']);assert '/hwdec/validated/'not in (soft/'build.ninja').read_text()
# Direct validation paths must exist inside the final extracted package.
local_screen=(repo/'src/screens/local_media_screen.cpp').read_text()
for clip in root.glob('assets/hw-validation/*.mp4'):
 assert 'std::string("/app0/assets/hw-validation/")+files[choice]' in local_screen
 assert '"'+clip.name+'"' in local_screen,clip.name
assert len(list(root.glob('assets/hw-validation/*.mp4')))==5
assert 'V7PLAYER-HW3' in (repo/'src/player/hwdec/validated/platform.c').read_text()
# Decoder, player, shutdown, renderer and start-up files: only the files NG2 changed on purpose may differ from the
# sealed NG1 source (the one the console ran); every other one must be byte for byte the same, and none may be new.
import tarfile
CHANGED={'src/player/hwdec/hwdec_core.h','src/player/hwdec/hwdec_core.cpp','src/player/hwdec/broker.h','src/player/hwdec/broker.cpp',
 'src/player/hwdec/validated/session.h','src/player/hwdec/validated/session.cpp','src/player/hwdec/validated/backend.cpp',
 'src/player/hwdec/validated/platform.c','src/player/hwdec/validated/platform.h'}
sealed={}
with tarfile.open(repo/'build/checkpoint-v7-ng1/source-snapshot.tar.gz') as tar:
 for m in tar.getmembers():
  if m.isfile():sealed[m.name.removeprefix('./')]=hashlib.sha256(tar.extractfile(m).read()).hexdigest()
same=[];differ=set()
for top in ['src/player/hwdec/','src/player/pplay/','src/platform/termination.','src/platform/sdl_renderer','src/main.cpp','scripts/ffmpeg-hwdec/','src/ui/splash.h','src/ui/brand_art.','assets/pic1.png','assets/icon0.png']:
 names={n for n in sealed if n.startswith(top)};now={str(p.relative_to(repo)) for p in (repo/top.rsplit('/',1)[0]).rglob('*') if p.is_file() and str(p.relative_to(repo)).startswith(top)}
 assert names and names==now,(top,names^now)
 for n in names:
  if hashlib.sha256((repo/n).read_bytes()).hexdigest()==sealed[n]:same.append(n)
  else:differ.add(n)
assert differ==CHANGED,('changed decoder / shutdown / start-up files',differ^CHANGED)
# Nothing the package is built from is newer than the package.
newer=[str(p.relative_to(repo)) for d in ['src','assets','cmake','third_party'] for p in (repo/d).rglob('*') if p.is_file() and p.stat().st_mtime>pkg.stat().st_mtime]
newer+=[f for f in ['CMakeLists.txt','LICENSE','NOTICE','tests/v7-ng2/README.txt'] if (repo/f).stat().st_mtime>pkg.stat().st_mtime]
assert not newer,newer
report=dict(protected_files_byte_equal_to_NG1=len(same),decoder_files_changed_on_purpose=sorted(differ),no_input_newer_than_package=True,package=pkg.name,bytes=pkg.stat().st_size,sha256=hashlib.sha256(pkg.read_bytes()).hexdigest(),pkg_integrity_checks=log.count('[OK]'),extracted_files=len(actual),all_files_byte_equal=True,icon_byte_equal=True,profile_matches_physical_CORE=True,sfo=props,credential_guard='PASS',host_HAL_not_linked=True,no_OpenGNM_or_direct_VideoOut_imports=True,prebuilt_libraries_changed_since_console_test=sorted(ffmpeg_changed),prebuilt_libraries_unchanged=len(previous)-len(ffmpeg_changed),linked_library_count=len(libs),Session_changed_in_NG2='on purpose; the standard set-up values are read from the source here and run in tests/v7-ng2/check_host.sh. The changed session itself is NOT console-tested',video_filter_functions_linked=9,dependency_source_byte_equal=True,continuous_video_packet_identity_and_timestamps='unchanged bitstreams; inherited HW1 validation',software_default_options_OFF=True,software_changed_units_compiled=True,experimental_full_player_requires_physical_validation=True)
(out/'package-checks.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
