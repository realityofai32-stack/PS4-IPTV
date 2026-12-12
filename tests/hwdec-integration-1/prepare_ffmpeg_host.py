#!/usr/bin/env python3
"""Focused host FFmpeg5 wrapper checks, separate from all PS4 toolchain builds."""
from pathlib import Path
import tarfile,hashlib,shutil,subprocess,json
repo=Path(__file__).resolve().parents[2];out=repo/'build/hwdec-integration-1-host';out.mkdir(exist_ok=True);source=out/'ffmpeg-5.0';archive=repo/'toolchain/downloads/ffmpeg-5.0.tar.xz'
assert hashlib.sha256(archive.read_bytes()).hexdigest()=='51e919f7d205062c0fd4fae6243a84850391115104ccf1efc451733bc0ac7298'
if not source.exists():
 with tarfile.open(archive)as t:t.extractall(out,filter='data')
for original in ['scripts/ffmpeg-hwdec/ps4dec.c','src/player/hwdec/v7hw_bridge.h']:shutil.copy2(repo/original,source/'libavcodec'/Path(original).name)
p=source/'libavcodec/allcodecs.c';s=p.read_text()
if 'extern const AVCodec ff_h264_ps4_decoder;'not in s:p.write_text(s.replace('extern const AVCodec ff_vp9_qsv_encoder;','extern const AVCodec ff_vp9_qsv_encoder;\nextern const AVCodec ff_h264_ps4_decoder;'))
p=source/'libavcodec/Makefile'
if 'CONFIG_H264_PS4_DECODER'not in p.read_text():p.write_text(p.read_text()+'\nOBJS-$(CONFIG_H264_PS4_DECODER) += ps4dec.o\n')
args=['./configure','--disable-everything','--disable-programs','--disable-doc','--disable-debug','--disable-shared','--enable-static','--disable-asm','--disable-pthreads','--disable-autodetect','--enable-gpl','--enable-version3','--enable-decoder=h264,h264_ps4','--enable-bsf=h264_mp4toannexb','--enable-parser=h264,aac','--enable-demuxer=mov,mpegts,hls','--enable-protocol=file']
marker=source/'.hwi-host-config';value=json.dumps(args)
if not marker.exists()or marker.read_text()!=value:
 with (out/'ffmpeg-configure.log').open('w')as f:subprocess.run(args,cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
 marker.write_text(value)
with(out/'ffmpeg-build.log').open('w')as f:subprocess.run(['make','-j2'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
print('Focused host FFmpeg5 library ready; assembly disabled for GCC15 compatibility; PS4 toolchain untouched')
