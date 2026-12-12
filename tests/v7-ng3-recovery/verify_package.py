#!/usr/bin/env python3
"""Verify a new PS4 PKG against the exact staged files and compiler output."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import xml.etree.ElementTree as ET


REPO = Path(__file__).resolve().parents[2]
TOOLS = REPO / "toolchain"
PROG = struct.Struct("<II6Q")
SECTION = struct.Struct("<II4QII2Q")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def programs(data):
    require(data[:6] == b"\x7fELF\x02\x01", "expected a little-endian ELF64 header")
    start, = struct.unpack_from("<Q", data, 32)
    size, count = struct.unpack_from("<HH", data, 54)
    require(size == PROG.size, "unexpected program header size")
    return [PROG.unpack_from(data, start + i * size) for i in range(count)]


def sections(data):
    start, = struct.unpack_from("<Q", data, 40)
    size, count, string_index = struct.unpack_from("<HHH", data, 58)
    require(size == SECTION.size and string_index < count, "invalid ELF64 section table")
    table = [SECTION.unpack_from(data, start + index * size) for index in range(count)]
    strings = table[string_index][4]
    for section in table:
        name, kind, flags, va, offset, length = section[:6]
        name = data[strings + name:data.index(0, strings + name)].decode()
        yield name, kind, flags, va, offset, length


def self_segments(self_bytes, oelf):
    require(self_bytes[:4] == b"\x4f\x15\x3d\x1d", "expected a SELF header")
    count, = struct.unpack_from("<H", self_bytes, 24)
    elf_start = 32 + count * 32
    p_headers = programs(oelf)
    require(programs(self_bytes[elf_start:]) == p_headers, "embedded program headers differ from OELF")
    chunks = {}
    for i in range(count):
        flags, offset, size, original = struct.unpack_from("<4Q", self_bytes, 32 + i * 32)
        if not flags & 0x800:
            continue
        ph = flags >> 20
        require(ph < len(p_headers) and ph not in chunks, "invalid SELF program segment index")
        _, _, at, va, _, length, _, _ = p_headers[ph]
        require(size == original == length and offset + size <= len(self_bytes), "bad SELF segment length")
        packaged = self_bytes[offset:offset + size]
        require(packaged == oelf[at:at + size], f"SELF segment {ph} differs from OELF")
        chunks[ph] = (va, packaged)
    require(set(chunks) >= {i for i, p in enumerate(p_headers) if p[0] == 1}, "missing PT_LOAD payload")
    return chunks


def virtual_bytes(segments, address, size):
    for va, data in segments.values():
        if va <= address and address - va + size <= len(data):
            return data[address - va:address - va + size]
    return None


def find_missing_data(link, segments):
    result = []
    for name, kind, flags, va, offset, size in sections(link):
        if name.startswith(".data") and kind == 1 and flags & 3 == 3 and size:
            if virtual_bytes(segments, va, size) != link[offset:offset + size]:
                result.append(name)
    return result


def sfo_fields(data):
    magic, _, key_base, val_base, count = struct.unpack_from("<5I", data)
    require(magic == 0x46535000, "invalid SFO magic")
    entries = {}
    for i in range(count):
        offset, kind, length, _, value_offset = struct.unpack_from("<HHIII", data, 20 + i * 16)
        key = data[key_base + offset:data.index(0, key_base + offset)].decode()
        val = data[val_base + value_offset:val_base + value_offset + length]
        entries[key] = struct.unpack("<I", val)[0] if kind == 0x404 else val.rstrip(b"\0").decode()
    return entries


def run(args, output, env=None):
    p = subprocess.run(args, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    output.write_text(p.stdout)
    require(p.returncode == 0, f"{args[0]} exited {p.returncode}; see {output}")
    return p.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("role", choices=("player", "gpu"))
    parser.add_argument("checkpoint")
    parser.add_argument("build", type=Path)
    parser.add_argument("pkg", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    build, pkg, out = (p.resolve() for p in (args.build, args.pkg, args.out))
    out.mkdir(parents=True)
    work_pkg = out / pkg.name
    shutil.copyfile(pkg, work_pkg)
    original_digest = digest(pkg)
    require(digest(work_pkg) == original_digest, "package copy failed")

    pkg_tool = TOOLS / "host-bin/PkgTool.Core"
    env = dict(os.environ, DOTNET_SYSTEM_GLOBALIZATION_INVARIANT="1",
               LD_LIBRARY_PATH=str(TOOLS / "openssl-1.1.1/lib"))
    def pkg_run(command, *params):
        return run([pkg_tool, command, *params], out / (command + "-" + str(params[-1]).split("/")[-1] + ".txt"), env)

    checked = pkg_run("pkg_validate", work_pkg)
    require(re.findall(r"^\[(?!OK\])[^\]]+\]", checked, re.M) == [] and checked.count("[OK]") >= 28,
            "package integrity or signature check failed")
    listed = pkg_run("pkg_listentries", work_pkg)
    indices = {col[-1]: col[3] for line in listed.splitlines() if (col := line.split()) and col[0].startswith("0x")}
    extracted = out / "extracted"
    pkg_run("pkg_extract", "--passcode", "0" * 32, work_pkg, extracted)
    payload = extracted / "uroot"
    stage = build / "pkg_romfs"
    expected = {p.relative_to(stage).as_posix(): p for p in stage.rglob("*") if p.is_file()}
    expected["eboot.bin"] = build / "eboot.bin"
    expected["sce_sys/param.sfo"] = build / "package-metadata/param.sfo"
    project = "ps4iptv" if args.role == "player" else "v7gpulab"
    gp4 = build / f"package-metadata/{project}.gp4"
    layout = ET.parse(gp4)
    require(set(expected) == {f.attrib["targ_path"] for f in layout.findall("./files/file")}, "GP4 inventory differs")

    meta = {"sce_sys/param.sfo": "PARAM_SFO", "sce_sys/icon0.png": "ICON0_PNG"}
    if "sce_sys/pic1.png" in expected:
        meta["sce_sys/pic1.png"] = "PIC1_PNG"
    for name, entry in meta.items():
        target = payload / name
        pkg_run("pkg_extractentry", work_pkg, indices[entry], target)
    actual = {p.relative_to(payload).as_posix(): p for p in payload.rglob("*") if p.is_file()}
    generated = set(actual) - set(expected)
    require(generated <= {"sce_sys/keystone"}, f"unexpected entries: {generated}")
    require(set(expected) <= set(actual), f"missing entries: {set(expected) - set(actual)}")
    hashes = {name: digest(path) for name, path in sorted(actual.items())}
    for name in set(expected) - {"sce_sys/param.sfo"}:
        require(hashes[name] == digest(expected[name]), f"package payload differs at {name}")
    meta_fields = sfo_fields(actual["sce_sys/param.sfo"].read_bytes())
    staged_fields = sfo_fields(expected["sce_sys/param.sfo"].read_bytes())
    require(all(meta_fields.get(k) == v for k, v in staged_fields.items()), "PKG changed staged SFO entries")
    followup = args.checkpoint.startswith("NG3F-")
    # NG26-FIX2: NG26-FIX1 + the subtitle font from memory, 50 / 60 FPS targets, Validation's split verdict
    # NG27: NG26-FIX2 + Stremio maturity and V7's own BitTorrent engine (torrent streams over v7t://, downloads)
    # NG27-FIX1: NG27 + the Stremio account (QR / e-mail sign-in, sync, one Stremio source), torrent engine fixes
    # NG28: NG27-FIX1 + WebP posters, paged Stremio catalogs, image retries, 4K halved on the GPU, torrent fixes
    # NG28-FIX1: NG28 + films' smoothed pictures due on time (pull clock), drops after a wait, Home's source selector
    # NG28-FIX1A / B (2026-12-11, the restored NG28-FIX1 baseline): A = + the subtitle fonts folder from memory;
    # B = A + NG28-FIX2's adaptive film deadline (a console measurement)
    ng28fix1b = args.checkpoint.startswith("NG28FIX1B-")
    # S = A against FFmpeg 5.0 with three upstream CVE fixes (the engine sources are A's)
    # R = the 1.0.0 engineering build: A + the processing watchdog fix (playback.cpp) + the security-fixed libraries
    # K = the 4K candidate: R + FFmpeg's HEVC decoder speed-ups + decoder frame dropping for 4K + Validation's 4K scope
    # K2 = the final 4K candidate: K + SDL's sound thread at V7's priority and its feed counted (platform/audio_watch),
    # halved 4K pictures kept on the graphics processor, its conversion tried again after processing, media time
    # against real time (log, Stream information, Validation)
    ng28fix1k3 = args.checkpoint.startswith("NG28FIX1K3-")
    ng28fix1k2 = ng28fix1k3 or args.checkpoint.startswith("NG28FIX1K2-")
    ng28fix1k = ng28fix1k2 or args.checkpoint.startswith("NG28FIX1K-")
    ng28fix1r = ng28fix1k or args.checkpoint.startswith("NG28FIX1R-")
    ng28fix1a = ng28fix1b or ng28fix1r or args.checkpoint.startswith("NG28FIX1A-") or args.checkpoint.startswith("NG28FIX1S-")
    ng28fix1 = ng28fix1a or args.checkpoint.startswith("NG28FIX1-")
    ng28 = ng28fix1 or args.checkpoint.startswith("NG28-")
    ng27fix1 = ng28 or args.checkpoint.startswith("NG27FIX1-")
    ng27 = ng27fix1 or args.checkpoint.startswith("NG27-")
    ng26fix2 = ng27 or args.checkpoint.startswith("NG26FIX2-")
    ng26fix1 = ng26fix2 or args.checkpoint.startswith("NG26FIX1-")   # NG26 + FFmpeg's HTTPS host check for IP hosts
    ng26 = ng26fix1 or args.checkpoint.startswith("NG26-")
    ng25 = ng26 or args.checkpoint.startswith("NG25-")
    ng24 = ng25 or args.checkpoint.startswith("NG24-")
    ng23 = ng24 or args.checkpoint.startswith("NG23-")
    ng22 = ng23 or args.checkpoint.startswith("NG22-")
    ng21 = ng22 or args.checkpoint.startswith("NG21-")
    ng20fix2 = ng21 or args.checkpoint.startswith("NG20FIX2-")
    ng20fix1 = ng20fix2 or args.checkpoint.startswith("NG20FIX1-")
    ng20 = ng20fix1 or args.checkpoint.startswith("NG20-")
    ng19fix1 = ng20 or args.checkpoint.startswith("NG19FIX1-")
    ng19 = ng19fix1 or args.checkpoint.startswith("NG19-")
    ng18fix5 = ng19 or args.checkpoint.startswith("NG18FIX5-")
    ng18fix4 = ng18fix5 or args.checkpoint.startswith("NG18FIX4-")
    ng18fix3 = ng18fix4 or args.checkpoint.startswith("NG18FIX3-")
    ng18fix2 = ng18fix3 or args.checkpoint.startswith("NG18FIX2-")
    ng18fix1 = ng18fix2 or args.checkpoint.startswith("NG18FIX1-")
    ng18 = ng18fix1 or args.checkpoint.startswith("NG18-")
    ng17fix4 = ng18 or args.checkpoint.startswith("NG17FIX4-")
    ng17fix3 = ng17fix4 or args.checkpoint.startswith("NG17FIX3-")
    ng17fix2 = ng17fix3 or args.checkpoint.startswith("NG17FIX2-")
    ng17fix1 = ng17fix2 or args.checkpoint.startswith("NG17FIX1-")
    ng17 = ng17fix1 or args.checkpoint.startswith("NG17-")
    ng16fix1 = ng17 or args.checkpoint.startswith("NG16FIX1-")
    ng16 = ng16fix1 or args.checkpoint.startswith("NG16-")
    ng15 = ng16 or args.checkpoint.startswith("NG15-")
    # NG15 retired these steps, names and breadcrumbs (Double, the ladder, the decoder trial): the older checks skip
    # them, the NG15 block below requires them gone and their successors present
    retired = {b"play-pitch-1080-double\0", b"play-live-1080\0", b"play-50fps-auto\0", b"play-start-double\0",
               b"play-gpu-hardware\0", b"play-2997-double\0", b"ladder %s to step %d of %d",
               b"play-gpu-screen-cpu-me\0", b"Motion pictures vs real ones\0",
               "Ara kareler ve gerçekleri\0".encode()} if ng15 else set()
    if ng17fix3:
        # NG17-FIX3: one fixed report name became unique names (V7-<build>-<kind>-run<N>-<session>-<HHMMSS>.zip)
        retired = retired | {b"-Validation-Report.zip\0"}
    def present(items):
        return all(item in self_bytes for item in items if item not in retired)
    ng14fix3 = args.checkpoint.startswith("NG14FIX3-")
    fix3 = ng15 or ng14fix3 or args.checkpoint.startswith("NG13FIX3-")
    fix2 = fix3 or args.checkpoint.startswith("NG13FIX2-")
    fix1 = fix2 or args.checkpoint.startswith("NG13FIX1-")
    ng13 = fix1 or args.checkpoint.startswith("NG13-")
    ng12 = ng13 or args.checkpoint.startswith("NG12-")
    ng11 = ng12 or args.checkpoint.startswith("NG11-")
    ng10 = ng11 or args.checkpoint.startswith("NG10-")
    ng9 = ng10 or args.checkpoint.startswith("NG9-")
    ng8 = ng9 or args.checkpoint.startswith("NG8-")
    ng7 = ng8 or args.checkpoint.startswith("NG7-")
    ng6 = ng7 or args.checkpoint.startswith("NG6-")
    ng5 = ng6 or args.checkpoint.startswith("NG5-")
    measured = ng5 or args.checkpoint.startswith("NG4-")
    if args.role == "player":
        version, title, content = ("00.99" if ng27fix1 else "00.98" if ng27 else "00.97" if ng26fix2 else "00.96" if ng26fix1 else "00.95" if ng26 else "00.94" if ng25 else "00.93" if ng24 else "00.92" if ng23 else "00.91" if ng22 else "00.90" if ng21 else "00.89" if ng20fix2 else "00.88" if ng20fix1 else "00.87" if ng20 else "00.86" if ng19fix1 else "00.85" if ng19 else "00.84" if ng18fix5 else "00.83" if ng18fix4 else "00.82" if ng18fix3 else "00.81" if ng18fix2 else "00.80" if ng18fix1 else "00.79" if ng18 else "00.78" if ng17fix4 else "00.77" if ng17fix3 else "00.76" if ng17fix2 else "00.75" if ng17fix1 else "00.74" if ng17 else "00.73" if ng16fix1 else "00.72" if ng16 else "00.71" if ng15 else "00.70" if ng14fix3 else "00.69" if fix3 else "00.68" if fix2 else "00.67" if fix1 else "00.65" if ng13 else "00.64" if ng12 else "00.63" if ng11 else "00.62" if ng10 else "00.59" if ng9 else "00.58" if ng8 else "00.57" if ng7 else "00.56" if ng6 else "00.55" if ng5 else "00.54" if measured else "00.53" if followup else "00.52"), "V7 Player ", "IV0001-IPTV00002_00-IPTV000020002000"
    else:
        version, title, content = ("01.04" if ng5 else "01.03" if measured else "01.02" if followup else "01.01"), "V7 GPU Lab ", "IV0001-VGPU00001_00-VGPU000010100000"
    require(meta_fields.get("TITLE") == title + args.checkpoint, "package title/checkpoint mismatch")
    require(meta_fields.get("CONTENT_ID") == content and meta_fields.get("TITLE_ID") == content[7:16], "wrong title identity")
    require(meta_fields.get("APP_VER") == meta_fields.get("VERSION") == version, "wrong update version")

    exe = build / project
    oelf = build / f"{project}.oelf"
    self_bytes = actual["eboot.bin"].read_bytes()
    if args.role == "player" and (args.checkpoint.startswith("NG27-") or args.checkpoint.startswith("NG27FIX1-")
                                  or args.checkpoint.startswith("NG28-") or args.checkpoint.startswith("NG28FIX1-") or ng28fix1a):
        # NG27: no folder of the build machine in the executable (__FILE__ paths are repository-relative)
        require(str(REPO).encode() not in self_bytes and (str(Path.home()) + "/").encode() not in self_bytes,
                "the build machine's folder names are in the executable")
    segments = self_segments(self_bytes, oelf.read_bytes())
    missing_sections = find_missing_data(exe.read_bytes(), segments)
    require(not missing_sections, f"initialized data lost in SELF conversion: {missing_sections}")
    require(args.checkpoint.encode() + b"\0" in self_bytes, "checkpoint identity missing from the executable")
    raw_symbols = run(["nm", "-P", "--defined-only", exe], out / "symbols.txt")
    symbols = {name: int(address, 16) for n in raw_symbols.splitlines() if len(parts := n.split()) >= 3
               for name, _, address, *_ in (parts,)}
    if args.role == "player":
        names = ("_ZN7screens15makeConsoleTestER3App", "ff_vf_v7video", "ff_h264_ps4_decoder", "ff_hls_demuxer",
                 "_ZN8Playback11onPreloadedEm", "_ZN8Playback18watchHardwareSpeedEv")
        for name in names:
            require(name in symbols and virtual_bytes(segments, symbols[name], 1) is not None,
                    f"feature symbol missing from loadable package bytes: {name}")
        settings = build / "CMakeFiles/ps4iptv.dir/src/screens/settings_screens.cpp.obj"
        menu = run(["objdump", "-dr", settings], out / "settings-object.txt")
        require(re.search(r"R_X86_64_\w+\s+_ZN7screens15makeConsoleTestER3App", menu),
                "Settings object has no reference to the console test screen")
        if ng7:   # NG7 renamed the page
            require("Validation\0".encode() in self_bytes and "Doğrulama\0".encode() in self_bytes,
                    "Validation menu translations missing")
        else:
            require(b"Console test\0" in self_bytes and b"Konsol testi\0" in self_bytes, "console menu translations missing")
        if followup or measured:
            require(present((b"play-50fps-software\0", b"play-pitch-1080-double\0",
                                                         b"play-hls-fmp4\0", b"ng3f-hls/master.m3u8\0", b"play-high10\0",
                                                         b"play-live-1080\0", b"play-live-hls\0")),
                    "follow-up console stages missing")
        if measured:
            require(present((
                b"play-gpu-upscale\0", b"play-50fps-auto\0",
                b"validation-media-ng7\0" if ng7 else b"validation-media-ng4\0",
                b"audio-5.1-pcm.mkv\0", b"interpolation-quilez\0", b"ctest.state.timed-out\0")),
                "NG4 recovery, playback or media preflight markers missing")
            require(any("VideoTexture13tryGpuUpscale" in name and virtual_bytes(segments, va, 1) is not None
                        for name, va in symbols.items()), "GPU upscale implementation missing")
            require(not any("audioprobe" in name for name in symbols), "raw audio probe linked into player")
        if ng5:
            require(all(marker in self_bytes for marker in (b"preload tracks: audio ", b"already late at render start",
                                                           b"first input: pts=")),
                    "NG5 provider, render or motion breadcrumbs missing")
            pacing = build / "CMakeFiles/ps4iptv.dir/src/player/hwdec/validated/pacing.cpp.obj"
            pacing_code = run(["objdump", "-dr", pacing], out / "pacing-object.txt")
            require("mpv_render_context_report_swap" not in pacing_code,
                    "audio-timed pacing unexpectedly uses libmpv swap blocking")
        if ng6:
            require(present((
                b"play-start-double\0", b"play-start-screen\0", b"gpu-draw\0", b"play-gpu-software\0",
                b"play-gpu-hardware\0", b"play-gpu-all\0", b"play-gpu-live\0", b"gpu_drawing.txt\0",
                b"first video processing since V7 started: ")), "NG6 console stages or GPU crash marker missing")
            kernel = (REPO / "src/player/gpu/paint_kernel.h").read_text()
            code = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})\b",
                                                         kernel[kernel.index("CODE[CODE_BYTES]"):kernel.index("};")]))
            require(len(code) == int(re.search(r"CODE_BYTES = (\d+);", kernel)[1]) and code in self_bytes,
                    "the GPU drawing program is not in the package as compiled")
            guard = run(["python3", "-I", REPO / "tests/v7-ng6/verify_guard.py", exe], out / "guard.txt")
            require("PASS" in guard, "thread numbers or crash records are wrong")
        if ng7:
            require(present((
                b"play-23976-screen\0", b"play-2997-double\0", b"play-av-hole\0", b"endure-10\0",
                b"ctest.state.unsupported\0", b"-Validation-Report.zip\0", b"MANIFEST.txt\0",
                b"film-1080p23976.mp4\0", b"av-hole-1080p24.mkv\0", b"ladder %s to step %d of %d")),
                "NG7 validation stages, report or ladder breadcrumbs missing")
            require(b"V7-PLAYER-NG6-" not in self_bytes and b"validation-media-ng4\0" not in self_bytes,
                    "the package still points at NG6 media or packages")
        if ng8:
            require(present((
                b"motion-quality\0", b"Motion pictures vs real ones\0", b"Ara kareler ve ger\xc3\xa7ekleri\0",
                b"(at most %+.3f), pixels %016llx %s")), "NG8 motion-quality step missing")
            cache = (build / "CMakeCache.txt").read_text()
            prefix = Path(re.search(r"^PS4IPTV_FFMPEG_PREFIX:\w+=(.*)$", cache, re.M)[1])
            require("+hls-fmp4-seek-" in (prefix / ".build-ok").read_text(),
                    "the player was linked with an FFmpeg without the fMP4 HLS seek fixes")
            require(b"V7-PLAYER-NG7-" not in self_bytes, "the package still points at the NG7 package")
        if ng9:
            require(present((
                b"gpu-motion\0", b"play-gpu-screen-cpu-me\0", b"play-gpu-screen\0",
                "GPU hareket araması: vektörler, hız\0".encode(), b"queue and notice %s",
                b"empty submission %.3f ms")), "NG9 GPU motion search steps or its measurement missing")
            for header in ("paint_kernel.h", "motion_kernel.h"):
                kernel = (REPO / "src/player/gpu" / header).read_text()
                code = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})\b",
                                                             kernel[kernel.index("CODE[CODE_BYTES]"):kernel.index("};")]))
                require(len(code) == int(re.search(r"CODE_BYTES = (\d+);", kernel)[1]) and code in self_bytes,
                        f"the GPU program of {header} is not in the package as compiled")
            require(b"V7-PLAYER-NG8-" not in self_bytes, "the package still points at the NG8 package")
        if ng10:
            motion = (REPO / "src/player/gpu/motion_kernel.h").read_text()
            require(all(name in motion for name in ("nearbyRows", "quarterRows", "halfRows", "reverseRows", "\"pad\""))
                    and "Step\"" not in motion, "motion_kernel.h is not NG10's (rows instead of diagonals)")
            require(b"a row of the search gave up" in self_bytes, "NG10 check of the rows' hand-off missing")
            require(b"V7-PLAYER-NG9-" not in self_bytes, "the package still points at the NG9 package")
        if ng11:
            require(all(marker in self_bytes for marker in (b"NG11 copies: sources %llu read in place",
                                                           b"NG11 in place (no copy in or out): ",
                                                           b"frame pool: %d slots of %.2f MB")),
                    "NG11 frame pool measurements missing")
            require(all(name in symbols and virtual_bytes(segments, symbols[name], 1) is not None
                        for name in ("v7hw_buffer", "ff_h264_ps4_decoder")), "the decoder's frame pool hook is missing")
            cache = (build / "CMakeCache.txt").read_text()
            prefix = Path(re.search(r"^PS4IPTV_FFMPEG_PREFIX:\w+=(.*)$", cache, re.M)[1])
            hook = (REPO / "scripts/ffmpeg-hwdec/ps4dec.c").read_bytes() + (REPO / "src/player/hwdec/v7hw_bridge.h").read_bytes()
            require(f"+hwdec-h264_ps4-{hashlib.sha256(hook).hexdigest()[:16]}+" in (prefix / ".build-ok").read_text(),
                    "the player was linked with an FFmpeg without NG11's decoder (ps4dec.c, v7hw_bridge.h)")
            require(b"V7-PLAYER-NG10-" not in self_bytes, "the package still points at the NG10 package")
        if ng12:
            require(all(marker in self_bytes for marker in (b"NG12 rhythm (app swap returns on the CPU clock, not HDMI scanout)",
                                                           b"screen rate known when the video began: %s")),
                    "NG12 presentation measurements missing")
            require(b"V7-PLAYER-NG11-" not in self_bytes, "the package still points at the NG11 package")
        if ng13:
            require(b"NG13 live after the first 5 s: %llu of %llu made pictures at full quality" in self_bytes,
                    "NG13 live measurements missing")
            require(b"V7-PLAYER-NG12-" not in self_bytes, "the package still points at the NG12 package")
        if fix1:
            # NG13-FIX1: the frame pool's budget, its order before the drawing and the decoder's memory diagnostics
            require(all(marker in self_bytes for marker in (
                b"frame pool: %d slots of %.2f MB the GPU reads and writes in place (%d decoded, %d made); ",
                b"too little direct memory for the decoder (%llu bytes of its own at the failure): %s",
                b"direct memory free in one piece %lld MB; the GPU side holds %.1f MB, of which the frame pool ",
                b"its memory is not what the frame pool left room for")),
                "NG13-FIX1 memory budget or its diagnostics missing")
            require(b"frame pool: %d slots of %.2f MB the GPU reads and writes in place\0" not in self_bytes,
                    "the player still has NG13's fixed frame pool")
            require(b"V7-PLAYER-NG14-" not in self_bytes, "the package points at the NG14 package")
        if fix2:
            # NG13-FIX2: the decoder log's history leaves the main thread, the start-up step is told apart from the
            # decoder's, and the main loop's long passes are recorded
            require(all(marker in self_bytes for marker in (
                b"V7 HW3 diagnostic log start, before any native call",
                b"hwdec.paused_after_stop" if ng16fix1 else b"hwdec.turned_off_after_start_crash",
                b"diagnostics.hwdec_test.previous_recovered",
                b"NG13-FIX2 main loop: %llu passes, %llu over %.1f ms (1.5 refreshes)")),
                "NG13-FIX2 start-up or main loop changes missing")
            require(b"HISTORY EXPORT BEGIN" not in self_bytes,
                    "the player still copies the decoder log's history on the main thread")
            # NG15 removed the background copy as well (no history export at all)
            require(ng15 or b"HISTORY EXPORT (background thread) %s: %u copied, %u already on the stick, %u failed or partial, "
                    in self_bytes, "NG13-FIX2's background history copy missing")
            require(b"V7-PLAYER-NG13FIX1-" not in self_bytes, "the package still points at the FIX1 package")
        if fix3:
            # NG13-FIX3: log lines leave the main thread (the writer thread and its measurement), no test hook
            require(b"NG13-FIX3 log writer (own thread%s): %llu lines in %llu writes, write+flush mean %.2f ms " in self_bytes,
                    "NG13-FIX3 log writer measurement missing")
            require(b"testWriteDelay" not in self_bytes, "the log's host test hook is in the player")
            require(b"V7-PLAYER-NG13FIX2-" not in self_bytes, "the package still points at the FIX2 package")
        if ng14fix3:
            # NG14 on FIX3: the paint program made from this paint.cl (checked above as compiled), with the six taps as a
            # switch; neither NG13's program nor NG14's fixed one; the A/B and fallback lines; FIX1-3 checked above
            import tarfile
            def program(snapshot):
                with tarfile.open(REPO / snapshot) as t:
                    text = t.extractfile("src/player/gpu/paint_kernel.h").read().decode()
                return bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})\b",
                                                            text[text.index("CODE[CODE_BYTES]"):text.index("};")]))
            source = (REPO / "src/player/gpu/paint.cl").read_text()
            for snapshot in ("build/checkpoint-v7-ng13/source-snapshot.tar.gz", "build/checkpoint-v7-ng14/source-snapshot.tar.gz"):
                old = program(snapshot)
                require(len(old) > 1000 and old not in self_bytes, "the player draws with an earlier paint program: " + snapshot)
            require("HAS_OTHER" in source and "between6" in source and "#define SIX_TAPS 8u" in source,
                    "paint.cl is not NG14's with the six taps as a switch")
            require(all(marker in self_bytes for marker in (
                b"A/B %s at %.0f s, quality %d, same pictures and settings: NG13 PSNR %.2f dB grid %+.3f (%d drawn, ",
                b"A/B GPU drawing in place, same pictures: NG13 p50 %.2f p95 %.2f worst %.2f ms (%d, %s), NG14 ",
                b"  %s reconstruction %s; GPU drawing %s%s%s; left to the processor %.1f %% (%llu of ",
                b"NG14 (6 taps, alternatives, still edges)")),
                "NG14-on-FIX3 A/B or reconstruction measurements missing")
            require(b"V7-PLAYER-NG13FIX3-" not in self_bytes and b"V7-PLAYER-NG14-" not in self_bytes,
                    "the package still points at the FIX3 or NG14 package")
        if ng15:
            # NG15: FIX3's engine (its paint program, not NG14's), one fixed configuration, nothing copied by itself,
            # build-scoped diagnostics, judged by what reached the screen, the 60 fps reference
            import tarfile
            def program(snapshot):
                with tarfile.open(REPO / snapshot) as t:
                    text = t.extractfile("src/player/gpu/paint_kernel.h").read().decode()
                return bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})\b",
                                                            text[text.index("CODE[CODE_BYTES]"):text.index("};")]))
            fix3_program = program("build/checkpoint-v7-ng13-fix3/source-snapshot.tar.gz")
            require(len(fix3_program) > 1000 and fix3_program in self_bytes, "the player does not draw with FIX3's paint program")
            for snapshot in ("build/checkpoint-v7-ng14/source-snapshot.tar.gz",
                             "build/checkpoint-v7-ng14-fix3/source-snapshot.tar.gz"):
                old = program(snapshot)
                require(len(old) > 1000 and old not in self_bytes, "the player draws with NG14's paint program: " + snapshot)
            require("SIX_TAPS" not in (REPO / "src/player/gpu/paint.cl").read_text(), "paint.cl still has NG14's six taps")
            require(all(marker in self_bytes for marker in (
                b"NG15 sustained (after 5 s): %llu new pictures in %.2f s, gaps of 1/2/3/4+ refreshes ",
                b"29.97 -> 59.94 at %.1f s against the native 59.94 pictures: %d drawn (%d refused), PSNR %.2f dB ",
                b"motion-1080p5994.mkv", b"motion-1080p2997-from60.mkv",
                b"V7PLAYER-" + args.checkpoint.encode() + b"\0",
                b"-lifecycle-run%06u.bin")),
                "NG15 measurements, reference media or build-scoped log names missing")
            require(present((b"ref60-native\0", b"ref60-interp\0", b"ref60-quality\0", b"play-2997-60\0",
                             b"Made pictures vs real ones: film\0", b"60 FPS\0", b"Export diagnostics\0")),
                    "NG15 validation steps or names missing")
            for gone in sorted(retired) + [b"HISTORY EXPORT", b"RECOVERY END source=", b"A/B %s at %.0f s, quality %d",
                         b"NG14 (6 taps, alternatives, still edges)", b"enhance.smooth.double",
                         b"settings.hwdec_extended", b"settings.stability", b"options.decoder"]:
                require(gone not in self_bytes, f"NG15 removed this, but it is in the player: {gone!r}")
            require(b"V7-PLAYER-NG14FIX3-" not in self_bytes and b"V7-PLAYER-NG13FIX3-" not in self_bytes,
                    "the package still points at an earlier package")
        if ng16:
            # NG16: the V7 interface on NG15's engine. The engine's sources are NG15's byte for byte, the design
            # references stay out of the package, the new interface is in it. NG16-FIX1 changes only the subtitle
            # appearance (tracks, the subtitle font install, the new subtitle_style): decoding, the GPU, motion
            # processing and the mpv glue stay NG15's byte for byte
            # NG17 changes the motion rules on the CPU (analyse/render trust), their Validation steps and the media
            # list, against NG16-FIX1's sources: the GPU programs, decoding and the mpv glue stay byte for byte
            import tarfile
            style_files = {"src/player/tracks.h", "src/player/tracks.cpp", "src/player/subtitle_font.cpp"} if ng16fix1 else set()
            added = {"src/player/subtitle_style.h", "src/player/subtitle_style.cpp"} if ng16fix1 else set()
            if ng17:
                style_files = {"src/player/enhance/" + n for n in ("motion.cpp", "motion.h", "pipeline.h", "session.cpp")} | \
                              {"src/player/bench/" + n for n in ("media_files.inc", "speed_bench.cpp", "speed_bench.h",
                                                                 "suite.cpp", "suite.h")}
                added = set()
            if ng17fix1:
                # NG17-FIX1 against NG17's sources: the GPU work's scheduling (painter), the cadence-aware rhythm
                # (pacing, runtime.h); the motion rules, the GPU programs, decoding and the mpv glue stay NG17's
                style_files = {"src/player/gpu/" + n for n in ("painter.h", "painter.cpp", "painter_motion.cpp")} | \
                              {"src/player/hwdec/validated/" + n for n in ("pacing.cpp", "runtime.h")}
            if ng17fix2:
                # NG17-FIX2 against NG17-FIX1's sources: no light kept as one scene (motion), the GPU's first checks
                # before the video (painter's checking(), the new warm_up); the GPU programs, decoding, the mpv glue,
                # the scheduling and the pacing stay NG17-FIX1's
                style_files = {"src/player/enhance/" + n for n in ("motion.cpp", "motion.h")} | \
                              {"src/player/gpu/" + n for n in ("painter.h", "painter.cpp")}
                added = {"src/player/gpu/warm_up.h", "src/player/gpu/warm_up.cpp"}
            if ng17fix3:
                # NG17-FIX3 against NG17-FIX2's sources: only the engineering capture's hook in the session's pull
                # (one atomic load unarmed) and the capture itself; everything else of the engine is FIX2's
                style_files = {"src/player/enhance/session.cpp"}
                added = {"src/player/enhance/capture.h", "src/player/enhance/capture.cpp"}
            if ng17fix4:
                # NG17-FIX4 against NG17-FIX3's sources: the thin-line rule of render()'s 16x16 choice (motion) and
                # the validation's PC hashes of the pictures it changes (bench/suite.cpp); the GPU programs, decoding,
                # the mpv glue, the scheduling, the pacing, the warm-up and the capture stay NG17-FIX3's
                style_files = {"src/player/enhance/motion.cpp", "src/player/enhance/motion.h",
                               "src/player/bench/suite.cpp"}
                added = set()
            removed = set()
            if ng18:
                # NG18 against NG17-FIX4's sources: Picture Restoration (restoration, its GPU programs and the
                # painter's restore(), the session's restoreOne(), the capture's column, the settings' preset), its
                # console steps (bench), the processor filters removed. The interpolation (motion, paint.cl/motion.cl
                # and their programs, painter_motion, motion_plan, pipeline.cpp), decoding, the mpv glue, the pacing,
                # the warm-up and the scheduling's other code stay NG17-FIX4's byte for byte
                style_files = {"src/player/bench/" + n for n in ("gpu_bench.cpp", "gpu_bench.h", "media_files.inc",
                                                                 "speed_bench.cpp", "speed_bench.h", "suite.cpp",
                                                                 "suite.h")} | \
                              {"src/player/enhance/" + n for n in ("capture.cpp", "capture.h", "pipeline.h",
                                                                   "presets.h", "session.cpp", "session.h")} | \
                              {"src/player/gpu/painter.cpp", "src/player/gpu/painter.h",
                               "src/player/playback.cpp"}   # its session log line (restoration instead of the filters)
                added = {"src/player/enhance/restoration.cpp", "src/player/enhance/restoration.h",
                         "src/player/gpu/painter_restore.cpp", "src/player/gpu/restore.cl",
                         "src/player/gpu/restore_kernel.h"}
                removed = {"src/player/enhance/filters.cpp", "src/player/enhance/filters.h"}
            if ng18fix1:
                # NG18-FIX1 against NG18's sources: restoration (one submission, its coarse colour stage, texture gates,
                # clean footage left alone: the twin, the GPU programs, the painter, the session's count, the capture's
                # columns), its console steps and media. The interpolation, decoding, the mpv glue, the pacing, the
                # warm-up and the scheduling stay NG18's byte for byte
                style_files = {"src/player/bench/" + n for n in ("gpu_bench.cpp", "media_files.inc", "suite.cpp",
                                                                 "suite.h")} | \
                              {"src/player/enhance/" + n for n in ("capture.cpp", "capture.h", "pipeline.h",
                                                                   "restoration.cpp", "restoration.h", "session.cpp")} | \
                              {"src/player/gpu/" + n for n in ("painter.cpp", "painter.h", "painter_restore.cpp",
                                                               "restore.cl", "restore_kernel.h")} | \
                              {"src/player/playback.cpp"}   # its session log line (the clean count)
                added = set()
                removed = set()
            if ng18fix2:
                # NG18-FIX2 against NG18-FIX1's sources: restoration's own turn on the GPU and its slices (the painter,
                # the programs: one apply dispatch for both colour planes), the capture (both features off, made
                # pictures' restoration), the subtitle charset repair. The interpolation, decoding, the mpv glue, the
                # pacing, the warm-up and the drawing's scheduling rule stay NG18-FIX1's byte for byte
                style_files = {"src/player/enhance/" + n for n in ("capture.cpp", "capture.h", "session.cpp")} | \
                              {"src/player/gpu/" + n for n in ("painter.cpp", "painter.h", "painter_restore.cpp",
                                                               "restore.cl", "restore_kernel.h")} | \
                              {"src/player/subtitle_text.cpp", "src/player/subtitle_text.h"}
                added = set()
                removed = set()
            if ng18fix3:
                # NG18-FIX3 against NG18-FIX2's sources: only the report export changed (app/, platform/, screens/,
                # core/hash): the whole engine stays NG18-FIX2's byte for byte
                style_files = set()
                added = set()
                removed = set()
            if ng18fix4:
                # NG18-FIX4 against NG18-FIX3's sources: the drawing's admission on the GPU's own clock and the place
                # kept for restoration (painter), the light pairs held to the camera's movement (motion: CPU-side
                # choices only, the GPU programs unchanged) and the validation's PC hashes of the pictures it changes
                style_files = {"src/player/enhance/motion.cpp", "src/player/enhance/motion.h",
                               "src/player/gpu/painter.cpp", "src/player/gpu/painter.h",
                               "src/player/gpu/painter_restore.cpp", "src/player/bench/suite.cpp"}
                added = set()
                removed = set()
            if ng18fix5:
                # NG18-FIX5 against NG18-FIX4's sources: small moving objects and live pitch lines (motion: CPU-side
                # choices only, the GPU programs unchanged), the made pictures' own sources in a capture (capture,
                # session) and the validation's PC hashes of the pictures it changes
                style_files = {"src/player/enhance/motion.cpp", "src/player/enhance/motion.h",
                               "src/player/enhance/capture.cpp", "src/player/enhance/capture.h",
                               "src/player/enhance/session.cpp", "src/player/bench/suite.cpp"}
                added = set()
                removed = set()
            if ng19:
                # NG19 against NG18-FIX5's sources: subtitles (text formats, picture sidecars, the layer planner mpv
                # calls, tracks without a decoder), the renderer's fallback, deinterlacing and AV1's refusal (playback,
                # the stats it polls) and the NG19 media sizes. enhance/, gpu/, hwdec/ and the rest of bench/ stay
                # NG18-FIX5's byte for byte
                style_files = {"src/player/" + n for n in (
                    "tracks.h", "tracks.cpp", "playback.h", "playback.cpp", "stat_poll.h", "stat_poll.cpp",
                    "subtitle_text.h", "subtitle_text.cpp", "subtitle_files.h", "subtitle_files.cpp",
                    "external_subtitles.h", "external_subtitles.cpp", "bench/media_files.inc")}
                added = {"src/player/subtitle_layers.h", "src/player/subtitle_layers.cpp"}
                removed = set()
            if ng19fix1:
                # NG19-FIX1 against NG19's sources: queued mpv calls during playback, AV1 from its codec, deinterlacing
                # per field with a step down (playback), the extended mode's depth floor and its proof's references
                # (hwdec: plan, depth record, broker, backend) and the validation's report, criteria and text check
                # (bench). enhance/, gpu/ and the rest of hwdec/ and bench/ stay NG19's (= NG18-FIX5's) byte for byte
                style_files = {"src/player/" + n for n in (
                    "playback.h", "playback.cpp", "bench/suite.h", "bench/suite.cpp", "hwdec/hwdec_core.h",
                    "hwdec/hwdec_core.cpp", "hwdec/depth.h", "hwdec/depth.cpp", "hwdec/broker.h", "hwdec/broker.cpp",
                    "hwdec/validated/backend.cpp")}
                added = {"src/player/bench/subtitle_text_check.h"}
                removed = set()
            if ng20:
                # NG20 against NG19-FIX1's sources: the colour plan and mpv's messages (playback, the planner and the
                # classifier, both header-only), the quicker first retry after a refused link (stability), the picture
                # held back until its colours are planned (video_texture) and the NG20 media sizes. enhance/, gpu/,
                # hwdec/ and the rest of bench/ stay NG19-FIX1's byte for byte
                style_files = {"src/player/" + n for n in (
                    "playback.h", "playback.cpp", "stability.cpp", "pplay/video_texture.h", "pplay/video_texture.cpp",
                    "bench/media_files.inc")}
                added = {"src/player/colour_plan.h", "src/player/mpv_messages.h"}
                removed = set()
            if ng20fix1:
                # NG20-FIX1 against NG20's sources: the colour plan maps on the graphics processor (colour/: its own
                # program, tables, converter and the v7colour filter's bridge; the plan and Playback's replan), mpv's
                # errors queued and its shader source lines counted (playback, the classifier). enhance/, gpu/, hwdec/
                # and bench/ stay NG20's byte for byte
                style_files = {"src/player/" + n for n in (
                    "playback.h", "playback.cpp", "colour_plan.h", "mpv_messages.h")}
                added = {"src/player/colour/" + n for n in (
                    "colour.cl", "colour_layout.h", "colour_tables.h", "colour_cpu.h", "colour_kernel.h",
                    "colour_gpu.h", "colour_gpu.cpp", "colour_bridge.h", "colour_bridge.cpp", "v7colour_bridge.h")}
                removed = set()
            if ng20fix2:
                # NG20-FIX2 against NG20-FIX1's sources: a renderer miss after the colour plan is judged on its shader's
                # source (playback, the classifier's MissSource). Everything else in src/player/, colour/ included,
                # stays NG20-FIX1's byte for byte
                style_files = {"src/player/" + n for n in ("playback.h", "playback.cpp", "mpv_messages.h")}
                added = set()
                removed = set()
            if ng21:
                # NG21 against NG20-FIX2's sources: V7's audio chain (audio_fx, set and measured by playback), audio
                # description tracks never chosen by themselves (tracks) and the NG21 media sizes. enhance/, gpu/,
                # hwdec/, colour/ and the rest of bench/ stay NG20-FIX2's byte for byte
                style_files = {"src/player/" + n for n in (
                    "playback.h", "playback.cpp", "tracks.h", "tracks.cpp", "bench/media_files.inc")}
                added = {"src/player/audio_fx.h", "src/player/audio_fx.cpp"}
                removed = set()
            if ng22:
                # NG22 against NG21's sources: subtitles kept ready and hidden, their code page and the colour plan
                # before the clock (playback, tracks), the meter's cheap regrouping (audio_fx), thin lines in light
                # pairs (enhance/motion.cpp) with the bench's renewed hashes (bench/suite.cpp) and the NG22 media sizes.
                # gpu/, hwdec/, colour/ and the rest of enhance/ and bench/ stay NG21's byte for byte
                style_files = {"src/player/" + n for n in (
                    "playback.h", "playback.cpp", "tracks.h", "tracks.cpp", "audio_fx.cpp", "enhance/motion.cpp",
                    "bench/suite.cpp", "bench/media_files.inc")}
                added = set()
                removed = set()
            if ng23:
                # NG23 against NG22's sources: the film's text subtitle tracks kept read (playback), the held picture
                # timed when shown (video_texture), the play-sub-nokey step's file size. Everything else in
                # src/player/ stays NG22's byte for byte
                style_files = {"src/player/" + n for n in (
                    "playback.cpp", "pplay/video_texture.h", "pplay/video_texture.cpp", "bench/media_files.inc")}
                added = set()
                removed = set()
            if ng24:
                # NG24 against NG23's sources: the exact seek after an audio track change while a network film plays
                # (playback), the subtitle drawing and heap probe (subtitle_probe, reset and logged by playback), font
                # choices no longer reported as missing glyphs (mpv_log_filter). Everything else in src/player/ stays
                # NG23's byte for byte
                style_files = {"src/player/" + n for n in ("playback.h", "playback.cpp", "mpv_log_filter.cpp")}
                added = {"src/player/subtitle_probe.h", "src/player/subtitle_probe.cpp"}
                removed = set()
            if ng25:
                # NG25 against NG24's sources: the subtitle check after playback (subtitle_check: records and rescued
                # files; playback: each text track's time shown and lines, the stream's identity; tracks.h: mpv's
                # src-id), rescued and USB subtitle files (external_subtitles, subtitle_files), the probe's wraps on the
                # console only (subtitle_probe), and the GPU's periodic re-checks counted when a picture or pair starts
                # (gpu/painter*: deterministic, the pictures themselves unchanged). enhance/, hwdec/, colour/, bench/
                # and the rest stay NG24's byte for byte
                style_files = {"src/player/" + n for n in (
                    "external_subtitles.h", "external_subtitles.cpp", "gpu/painter.h", "gpu/painter.cpp",
                    "gpu/painter_motion.cpp", "gpu/painter_restore.cpp", "playback.h", "playback.cpp",
                    "subtitle_files.h", "subtitle_files.cpp", "subtitle_probe.cpp", "tracks.h")}
                added = {"src/player/subtitle_check.h", "src/player/subtitle_check.cpp"}
                removed = set()
            if ng26:
                # NG26 against NG25's sources: only the Settings subtitle preview's renderer is new (subtitle_render:
                # libass drawing the sample lines the way mpv 0.34.1 draws text subtitles; not used by playback).
                # Everything else in src/player/ stays NG25's byte for byte
                style_files = set()
                added = {"src/player/subtitle_render.h", "src/player/subtitle_render.cpp"}
                removed = set()
            if ng26fix1:
                # NG26-FIX1 against NG26's sources: src/player/ byte for byte (the fix is in FFmpeg's tls_mbedtls.c)
                style_files, added, removed = set(), set(), set()
            if ng26fix2:
                # NG26-FIX2 against NG26-FIX1's sources: the subtitle font served from memory (subtitle_font_cache; the
                # probe's FT_New_Face wrap), the 50 FPS / 60 FPS targets (enhance/pipeline, presets; the judge's
                # target in bench/suite), the new Validation file's size (bench/media_files.inc). Everything else in
                # src/player/ stays NG26-FIX1's byte for byte
                style_files = {"src/player/" + n for n in (
                    "bench/media_files.inc", "bench/suite.cpp", "enhance/pipeline.cpp", "enhance/pipeline.h",
                    "enhance/presets.h", "subtitle_probe.cpp", "subtitle_probe.h")}
                added = {"src/player/subtitle_font_cache.h", "src/player/subtitle_font_cache.cpp"}
                removed = set()
            if ng27:
                # NG27 against NG26-FIX2's sources: the "v7t" protocol allowed (protocols), the torrent stream reader
                # installed in libmpv after mpv_initialize (pplay/mpv), the kept font's fallback to the file when
                # FreeType refuses it (subtitle_probe). Everything else in src/player/ stays NG26-FIX2's byte for byte
                style_files = {"src/player/" + n for n in ("protocols.cpp", "pplay/mpv.cpp", "subtitle_probe.cpp")}
                added, removed = set(), set()
            if ng27fix1:
                # NG27-FIX1 against NG27's sources: src/player/ byte for byte (the account, the Stremio screens and the
                # torrent engine's fixes are outside the engine)
                style_files, added, removed = set(), set(), set()
            if ng28:
                # NG28 against NG27-FIX1's sources: 4K pictures halved on the graphics processor (colour.cl's
                # colourFit, its converter, bridge and filter interface; the colour plan's fit; Playback asking for
                # it), and the smoothing's reason for a picture above 1080p (enhance). Everything else in src/player/
                # stays NG27-FIX1's byte for byte
                style_files = {"src/player/" + n for n in (
                    "colour/colour.cl", "colour/colour_bridge.cpp", "colour/colour_bridge.h", "colour/colour_cpu.h",
                    "colour/colour_gpu.cpp", "colour/colour_gpu.h", "colour/colour_kernel.h", "colour/colour_layout.h",
                    "colour/v7colour_bridge.h", "colour_plan.h", "enhance/pipeline.h", "enhance/session.cpp",
                    "playback.cpp", "playback.h")}
                added, removed = set(), set()
            if ng28fix1a:
                # NG28-FIX1A / B against NG28-FIX1's sources: the subtitle fonts folder (subtitle_font_cache, the probe's
                # wraps); B also the film deadline (pull_clock.h, pipeline, session, Playback's session log). Everything
                # else in src/player/ stays NG28-FIX1's byte for byte
                style_files = {"src/player/" + n for n in (
                    "subtitle_font_cache.h", "subtitle_font_cache.cpp", "subtitle_probe.h", "subtitle_probe.cpp")}
                if ng28fix1r:
                    style_files |= {"src/player/playback.cpp"}
                if ng28fix1k:
                    # the 4K candidate: decoder frame dropping for a halved 4K picture (Playback::applyFrameDrop) and
                    # Validation's 4K decoding step (bench::software4k)
                    style_files |= {"src/player/" + n for n in ("playback.h", "bench/suite.h", "bench/suite.cpp")}
                if ng28fix1k2:
                    style_files |= {"src/player/" + n for n in (
                        "colour/colour_gpu.h", "colour/colour_gpu.cpp", "colour/colour_bridge.cpp")}
                if ng28fix1b:
                    style_files |= {"src/player/" + n for n in (
                        "enhance/pull_clock.h", "enhance/pipeline.h", "enhance/pipeline.cpp", "enhance/session.cpp",
                        "playback.cpp")}
                added, removed = set(), set()
            elif ng28fix1:
                # NG28-FIX1 against NG28's sources: the film pull clock (enhance/pull_clock.h, session), drops told
                # apart after a wait (pipeline, Playback's call and session log). Everything else in src/player/ stays
                # NG28's byte for byte
                style_files = {"src/player/" + n for n in (
                    "enhance/pipeline.h", "enhance/pipeline.cpp", "enhance/session.h", "enhance/session.cpp",
                    "playback.cpp")}
                added, removed = {"src/player/enhance/pull_clock.h"}, set()
            base = ("build/checkpoint-v7-ng28fix1" if ng28fix1a else "build/checkpoint-v7-ng28" if ng28fix1 else "build/checkpoint-v7-ng27fix1" if ng28 else "build/checkpoint-v7-ng27" if ng27fix1 else "build/checkpoint-v7-ng26fix2" if ng27 else "build/checkpoint-v7-ng26fix1" if ng26fix2 else "build/checkpoint-v7-ng26" if ng26fix1 else "build/checkpoint-v7-ng25" if ng26 else "build/checkpoint-v7-ng24" if ng25 else "build/checkpoint-v7-ng23" if ng24 else "build/checkpoint-v7-ng22" if ng23 else "build/checkpoint-v7-ng21" if ng22 else "build/checkpoint-v7-ng20fix2" if ng21 else "build/checkpoint-v7-ng20fix1" if ng20fix2 else "build/checkpoint-v7-ng20" if ng20fix1 else "build/checkpoint-v7-ng19fix1" if ng20 else "build/checkpoint-v7-ng19" if ng19fix1 else "build/checkpoint-v7-ng18fix5" if ng19 else "build/checkpoint-v7-ng18fix4" if ng18fix5 else "build/checkpoint-v7-ng18fix3" if ng18fix4 else "build/checkpoint-v7-ng18fix2" if ng18fix3 else "build/checkpoint-v7-ng18fix1" if ng18fix2 else "build/checkpoint-v7-ng18" if ng18fix1 else "build/checkpoint-v7-ng17fix4" if ng18 else "build/checkpoint-v7-ng17fix3" if ng17fix4 else "build/checkpoint-v7-ng17fix2" if ng17fix3 else "build/checkpoint-v7-ng17fix1" if ng17fix2 else "build/checkpoint-v7-ng17" if ng17fix1 else "build/checkpoint-v7-ng16fix1" if ng17
                    else "build/checkpoint-v7-ng15")
            with tarfile.open(REPO / base / "source-snapshot.tar.gz") as t:
                engine = [m for m in t.getmembers() if m.isfile() and m.name.startswith("src/player/")]
                require(len(engine) > 50, "NG15's engine sources not found in its snapshot")
                for m in engine:
                    if m.name in style_files or m.name in removed:
                        continue
                    here = REPO / m.name
                    require(here.is_file() and here.read_bytes() == t.extractfile(m).read(),
                            f"the engine differs from {base}'s: {m.name}")
                now = {p.relative_to(REPO).as_posix() for p in (REPO / "src/player").rglob("*") if p.is_file()}
                require(now == ({m.name for m in engine} - removed) | added, "engine files added or removed since " + base)
            require(not any("design-references" in name or name.endswith(".webp") for name in actual),
                    "the design references are in the package")
            require(all(marker in self_bytes for marker in (
                b"appearance.accent.coral\0", b"player.close_subtitles\0", b"detail.container\0",
                b"episode.code_short\0")), "the V7 interface's strings are missing")
            require(b"V7-PLAYER-NG15-" not in self_bytes, "the package still points at the NG15 package")
            if ng16fix1:
                # NG16-FIX1: crash guards judged on evidence, the V7 White default, R3 details, the subtitle style
                require(all(marker in self_bytes for marker in (
                    b"hwdec.paused_after_stop\0", b"hwdec.off_for_version\0", b"appearance.accent.white\0",
                    b"subtitle.preset.cinema\0", b"InstrumentSerif-Regular.ttf\0", b"sub-back-color\0")),
                    "NG16-FIX1 guards, accent or subtitle style missing")
                require(b"hwdec.turned_off_after_crash\0" not in self_bytes,
                        "the player still turns hardware decoding off for the build after any marker")
                require("assets/fonts/InstrumentSerif-Regular.ttf" in actual, "the subtitle serif font is not packaged")
                require(b"V7-PLAYER-NG16-" not in self_bytes, "the package still points at the NG16 package")
            if ng17:
                # NG17: the motion rules with their before/after steps, the NG17 media and the scene keeper's measure
                require(all(marker in self_bytes for marker in (
                    b"ng17-quality\0", b"ng17-water-before\0", b"ng17-flashes\0", b"ng17-rain-720p50.mkv\0",
                    b"ng17-water-1080p2997.mkv\0", b"ng17-neon-1080p25.mkv\0", b"ng17-flashes-720p24.mkv\0",
                    b"%s at %.0f s, NG%d rules: %d made, %d repeated (cut or uncertain); shown %.2f dB, made %.2f ")),
                    "NG17 validation steps, media or measurements missing")
                require(b"V7-PLAYER-NG16FIX1-" not in self_bytes, "the package still points at the NG16-FIX1 package")
            if ng17fix1:
                # NG17-FIX1: native and before steps for the demanding files, the scheduling's and the cadence's lines
                require(all(marker in self_bytes for marker in (
                    b"fix1-water-native\0", b"fix1-water-before\0", b"fix1-neon-native\0", b"fix1-neon-before\0",
                    b"; GPU scheduling: NG17 (before NG17-FIX1)\0", b"NG17-FIX1 steps ms a pair: ",
                    b"; NG17-FIX1 ends seen late %s, %llu waited for a place %s",
                    b"NG17-FIX1: %llu more held exactly the refreshes their own rate needs")),
                    "NG17-FIX1 validation steps or measurements missing")
                require(b"V7-PLAYER-NG17-" not in self_bytes, "the package still points at the NG17 package")
            if ng17fix2:
                # NG17-FIX2: the before steps (start, lights) and the warm-up's report
                require(all(marker in self_bytes for marker in (
                    b"fix2-water-before\0", b"fix2-neon-before\0", b"fix2-live-before\0", b"fix2-flashes-before\0",
                    b"; lights: NG17-FIX1 (before NG17-FIX2)\0", b"; start: NG17-FIX2 warm-up\0",
                    b"NG17-FIX2 warm-up%s: %d made-up %dx%d pairs (%d drawn) in %.0f ms; drawing %s ")),
                    "NG17-FIX2 validation steps or the warm-up missing")
                require(b"V7-PLAYER-NG17FIX1-" not in self_bytes, "the package still points at the NG17-FIX1 package")
            if ng17fix3:
                # NG17-FIX3: unique durable report names, sessions, the menu-close label, capture steps, new stages
                require(all(marker in self_bytes for marker in (
                    b"capture-ref60\0", b"capture-rain\0", b"ctest.confirm_new\0", b"ctest.export_synced\0",
                    b"closed from the system menu", b"network_shutdown\0", b"stop_downloads\0",
                    b"Validation-Report\0", b".partial\0")),
                    "NG17-FIX3 export, sessions, guard label or capture missing")
                require(b"V7-PLAYER-NG17FIX2-" not in self_bytes, "the package still points at the NG17-FIX2 package")
                require(b"-Validation-Report.zip\0" not in self_bytes, "the fixed report name is still in the player")
            if ng17fix4:
                # NG17-FIX4: the validation's PC pixel hashes of the thin-line rule's pictures (ref60, film, neon,
                # water), none of NG17-FIX3's; the earlier phases' before steps still in Full
                new = (0x0d6e20025bd462cd, 0x4bf0f8dbb638a454, 0x939b07e70c227aec, 0xa0fe531041c172f0,
                       0x70553e4f0260cef4, 0x9fc98310f2540551, 0x74b1e6de51cb1d47)
                if ng18fix4:
                    # NG18-FIX4's light rule renewed the film and the two neon hashes (bench/suite.cpp); the NG17-FIX4
                    # ones it replaced must be gone
                    renewed = {0xa0fe531041c172f0: 0x18a5d427d997fa8a, 0x70553e4f0260cef4: 0x5f4c2b3cdd50041b,
                               0x9fc98310f2540551: 0xa6974ed2723c9869}
                    require(not any(struct.pack("<Q", h) in self_bytes for h in renewed),
                            "NG17-FIX4's film / neon pixel hashes still in")
                    new = tuple(renewed.get(h, h) for h in new)
                if ng18fix5:
                    # NG18-FIX5's small-object rule renewed the film, ref60, both neon and the water hashes; the ones
                    # it replaced must be gone
                    renewed = {0x18a5d427d997fa8a: 0x18d0be856c5e1dae, 0x0d6e20025bd462cd: 0x5508f1aa0ae5a8f6,
                               0x4bf0f8dbb638a454: 0xd9a3ca4934462892, 0x939b07e70c227aec: 0xe9a30dea114a85d3,
                               0x5f4c2b3cdd50041b: 0xef8903aefc565f4b, 0xa6974ed2723c9869: 0x58fac8b0b0f28051,
                               0x74b1e6de51cb1d47: 0x718df8d1b7148d3a}
                    require(not any(struct.pack("<Q", h) in self_bytes for h in renewed),
                            "NG18-FIX4's pixel hashes still in")
                    require(all(h in new for h in renewed), "NG18-FIX5 renews a hash this check does not know")
                    new = tuple(renewed.get(h, h) for h in new)
                if ng22:
                    # NG22's thin lines in light pairs (shape match) renewed the film and both neon hashes; the
                    # NG18-FIX5 ones it replaced must be gone
                    renewed = {0x18d0be856c5e1dae: 0xcde8b4d75f4b513c, 0xef8903aefc565f4b: 0xd7fa48bcb46b0cd3,
                               0x58fac8b0b0f28051: 0xe9b4aea00b24266a}
                    require(not any(struct.pack("<Q", h) in self_bytes for h in renewed),
                            "NG18-FIX5's film / neon pixel hashes still in")
                    require(all(h in new for h in renewed), "NG22 renews a hash this check does not know")
                    new = tuple(renewed.get(h, h) for h in new)
                old = (0xea546c00867c1e1b, 0xd4477e2de363f19c, 0xfb167843c26d871d, 0x029f010687272e4d,
                       0xa79b3de8fe9e248c, 0xde8accf78413c4f3, 0xd414f3c514d5b406)
                require(all(struct.pack("<Q", h) in self_bytes for h in new), "NG17-FIX4's PC pixel hashes missing")
                require(not any(struct.pack("<Q", h) in self_bytes for h in old), "NG17-FIX3's pixel hashes still in")
                require(b"fix2-water-before\0" in self_bytes and b"capture-ref60\0" in self_bytes,
                        "validation steps missing")
                require(b"V7-PLAYER-NG17FIX3-" not in self_bytes, "the package still points at the NG17-FIX3 package")
            if ng18:
                # NG18: Picture Restoration's GPU programs exactly as built from restore.cl, its setting, steps and
                # media; Cinema / TV clean-up / Crisp / Sports gone as choices; FFmpeg with the NG18 HLS resume fix
                text = (REPO / "src/player/gpu/restore_kernel.h").read_text()
                restore_program = bytes(int(x, 16) for x in re.findall(
                    r"0x([0-9a-f]{2})\b", text[text.index("CODE[CODE_BYTES]"):text.index("};", text.index("CODE[CODE_BYTES]"))]))
                require(len(restore_program) == (23664 if ng18fix2 else 21056 if ng18fix1 else 27176) and restore_program in self_bytes,
                        "the player lacks Picture Restoration's GPU programs")
                require(all(marker in self_bytes for marker in (
                    b"gpu-restore\0", b"play-restore-dark\0", b"play-restore-film\0", b"play-restore-live\0",
                    b"play-restore-60\0", b"play-dark-off\0", b"capture-restore\0", b"ng18-dark-1080p24.mkv\0",
                    b"enhance.picture.on\0", b"enhance.picture.off\0", b"pictureRestoration\0",
                    "Görüntü İyileştirme\0".encode())),
                    "NG18 restoration setting, steps or media missing")
                for gone in (b"enhance.picture.cinema\0", b"enhance.picture.cleanup\0", b"enhance.picture.crisp\0",
                             b"enhance.picture.sports\0", b"enhance.filter."):
                    require(gone not in self_bytes, f"NG18 removed this, but it is in the player: {gone!r}")
                cache = (build / "CMakeCache.txt").read_text()
                prefix = Path(re.search(r"^PS4IPTV_FFMPEG_PREFIX:\w+=(.*)$", cache, re.M)[1])
                patch = (REPO / "scripts/ffmpeg-patches/hls-fmp4-seek.sh").read_bytes()
                require(b"V7 NG18" in patch and
                        f"+hls-fmp4-seek-{hashlib.sha256(patch).hexdigest()[:16]}" in (prefix / ".build-ok").read_text(),
                        "the player was linked with an FFmpeg without NG18's HLS resume fix")
                require(b"V7-PLAYER-NG17FIX4-" not in self_bytes, "the package still points at the NG17-FIX4 package")
            if ng18fix1:
                # NG18-FIX1: the coarse colour stage's programs, clean footage's count and status, the new steps and
                # media, the capture's "clean" marker and the GPU clock of restoration
                require(all(marker in self_bytes for marker in (
                    b"restoreCells\0", b"restoreCoarse\0", b"restoreApply\0", b"play-restore-60-water\0",
                    b"play-restore-clean-60\0", b"capture-dark-off\0", b"ng18fix1-water-iptv-1080p2997.mkv\0",
                    b"enhance.restore.clean\0", b"ctest.play-restore-60-water\0", b"clean\0",
                    b" clean: nothing to restore)", b"the GPU's own clock %s")),
                    "NG18-FIX1 restoration stages, steps, media or counts missing")
                require(b"V7-PLAYER-NG18-" not in self_bytes, "the package still points at the NG18 package")
            if ng18fix2:
                # NG18-FIX2: the restoration stages' own GPU clocks, the light captures and their strings
                require(all(marker in self_bytes for marker in (
                    b"(NG18-FIX2: fine stage %s; colour blotch stage %s)", b"capture-flashes\0",
                    b"capture-flashes-restore\0", b"capture-neon\0", b"ctest.capture-flashes-restore\0",
                    b"the colour planes' rows differ")),
                    "NG18-FIX2 restoration clocks or light captures missing")
                require(b"V7-PLAYER-NG18FIX1-" not in self_bytes, "the package still points at the NG18-FIX1 package")
            if ng18fix3:
                # NG18-FIX3: the streamed USB copy's diagnostics, frame captures as their own ZIP, the logs-only export,
                # the USB export test and the FTP index
                require(all(marker in self_bytes for marker in (
                    b"-Captures-run\0", b"INDEX.txt\0", b"usb-synced\0", b"read source\0", b"console copy changed\0",
                    b"ctest.usb_test\0", b"ctest.export_logs\0", b"ctest.export_captures_failed\0",
                    b"result: PASSED: ", b"/user\0")),
                    "NG18-FIX3 export diagnostics, captures ZIP, logs-only export or USB test missing")
                require(b"V7-PLAYER-NG18FIX2-" not in self_bytes, "the package still points at the NG18-FIX2 package")
            if ng18fix4:
                # NG18-FIX4: the drawing's own GPU clock in the log and the Validation's GPU line
                require(all(marker in self_bytes for marker in (
                    b"; NG18-FIX4 the GPU's own clock %s", b"NG18-FIX4 the GPU's own clock p50 %.2f p95 %.2f (%llu)")),
                    "NG18-FIX4 drawing clocks missing")
                require(b"V7-PLAYER-NG18FIX3-" not in self_bytes, "the package still points at the NG18-FIX3 package")
            if ng18fix5:
                # NG18-FIX5: the made pictures' own sources in a capture, the gunfire and pitch captures and their strings
                require(all(marker in self_bytes for marker in (
                    b"pair-source\0", b"capture-gunfire\0", b"capture-pitch\0", b"ctest.capture-gunfire\0",
                    b"ctest.capture-pitch\0", b"%d sources of the made ones) from media %.2f to %.2f s%s")),
                    "NG18-FIX5 pair sources or captures missing")
                require(b"V7-PLAYER-NG18FIX4-" not in self_bytes, "the package still points at the NG18-FIX4 package")
            if ng19:
                # NG19: the patched libmpv (sd_lavc's layers) linked as its manifest says, FFmpeg with NG19's subtitle
                # fixes, and the player's subtitle, renderer, deinterlacing and AV1 code, steps and media
                cache = (build / "CMakeCache.txt").read_text()
                library = Path(re.search(r"^PS4IPTV_MPV_LIBRARY:\w+=(.*)$", cache, re.M)[1])
                manifest = (library.parent / "MANIFEST.txt").read_text()
                require(library.is_file() and f"{digest(library)}  " in manifest and
                        "scripts/mpv-ps4/sd_lavc-layers.patch" in manifest and
                        f"{digest(REPO / 'scripts/mpv-ps4/sd_lavc-layers.patch')}  scripts/mpv-ps4/sd_lavc-layers.patch"
                        in manifest, "the player was not linked with the NG19 libmpv of its manifest")
                prefix = Path(re.search(r"^PS4IPTV_FFMPEG_PREFIX:\w+=(.*)$", cache, re.M)[1])
                patch = (REPO / "scripts/ffmpeg-patches/subtitles-ng19.sh").read_bytes()
                require(f"+subtitles-ng19-{hashlib.sha256(patch).hexdigest()[:16]}" in (prefix / ".build-ok").read_text(),
                        "the player was linked with an FFmpeg without NG19's subtitle fixes")
                require(all(marker in self_bytes for marker in (
                    b"Unable to pack subtitle layers.", b"track.unsupported\0", b"player.codec_unsupported_named\0",
                    b"hardware accelerated AV1", b"@v7fmt:lavfi=[format=yuv420p]", b"@v7deint:lavfi=[bwdif=mode=",
                    b"video-frame-info/interlaced\0", b"info.deinterlaced_fields\0", b"info.converted_8bit\0",
                    b"# VobSub index file", b"play-sub-pgs\0", b"play-sub-vobsub\0", b"play-1080i\0", b"play-av1\0",
                    b"ctest.play-sub-sami\0", b"ng19-film-pgs-1080p24.mkv\0", b"ng19-dvb-576i25.idx\0",
                    b"picture subtitles: %llu parts as %llu layers, %llu refused%s")),
                    "NG19 subtitle, renderer, deinterlacing, AV1 code or steps missing")
                require(b"V7-PLAYER-NG18FIX5-" not in self_bytes, "the package still points at the NG18-FIX5 package")
            if ng19fix1:
                # NG19-FIX1: the report's groups, software where the hardware does not apply, the extended depth floor,
                # the Turkish text check, queued mpv calls, the field-rate deinterlacing and its step down
                require(all(marker in self_bytes for marker in (
                    b"picture-restoration\0", b"subtitles\0", b"hwdec.reason.extended_slow\0",
                    b" (hardware not applicable: ", b"subtitle text: %d of %zu lines exact, %d other",
                    b"external subtitle not accepted by mpv: %d (%s)", b"deinterlacing per field dropped %lld pictures",
                    b"session: %llu mpv log message(s) received", b"not tested at this depth (direct memory): ",
                    b"av1: no decoder for this console")),
                    "NG19-FIX1 report groups, criteria, floor, text check or queued calls missing")
                require(b"V7-PLAYER-NG19-" not in self_bytes, "the package still points at the NG19 package")
            if ng20:
                # NG20: the libmpv whose messages reach the app (mpv's own msg.c), the colour plan's filters, the
                # message classifier's lines, the colour steps and media, the technical information's colour line
                cache = (build / "CMakeCache.txt").read_text()
                library = Path(re.search(r"^PS4IPTV_MPV_LIBRARY:\w+=(.*)$", cache, re.M)[1])
                manifest = (library.parent / "MANIFEST.txt").read_text()
                patch = REPO / "scripts/mpv-ps4/msg-pacbrew.patch"
                require(library.is_file() and f"{digest(library)}  " in manifest and
                        manifest.startswith("libmpv for V7 Player (NG23)" if ng23 else "libmpv for V7 Player (NG22)" if ng22 else "libmpv for V7 Player (NG20)") and "msg.c.21.o from common/msg.c" in manifest
                        and f"{digest(patch)}  scripts/mpv-ps4/msg-pacbrew.patch" in manifest
                        and "sd_lavc.c.21.o from sub/sd_lavc.c" in manifest,
                        "the player was not linked with the NG20 libmpv of its manifest")
                require(all(marker in self_bytes for marker in (
                    b"@v7tag:format=", b"@v7cs:lavfi=[", b"49.261086",
                    b"scale=out_color_matrix=bt709:out_range=tv,format=yuv420p,",
                    b"precompiled shader not found", b"HTTP error ", b"Could not open/initialize audio device",
                    b"play-colour-hdr10\0", b"play-colour-hlg-50\0", b"play-colour-p3-screen\0", b"play-colour-rgb\0",
                    b"ctest.play-colour-hlg\0", b"ng20-hdr10-1000nit-1080p24.mkv\0", b"ng20-rgb-720p25.mkv\0",
                    b"info.colour\0", b"colour.approx\0", b"%lu renderer misses after the plan")),
                    "NG20 colour plan, message classifier, steps, media or colour line missing")
                require(b"V7-PLAYER-NG19FIX1-" not in self_bytes, "the package still points at the NG19-FIX1 package")
                if not ng20fix1:
                    require(b"colorspace=all=bt709:ispace=" in self_bytes, "NG20's colour conversion missing")
            if ng20fix1:
                # NG20-FIX1: the v7colour filter in FFmpeg and its bridge, the GPU program, the plan's filter, the
                # colour capture steps, the queued mpv errors' counter; FFmpeg's colorspace no longer planned
                require(all(marker in self_bytes for marker in (
                    b"v7colour\0", b"V7 Player's colour mapping to BT.709 SDR.\0",
                    b"graphics processor: %ld pictures equal the processor's (largest difference %d): used from now on",
                    b"v7colour=matrix=", b"primaries=bt.709:gamma=bt.1886:light=display:sig-peak=1",
                    b"capture-colour-hlg\0", b"capture-colour-hdr10\0", b"capture-colour-p3\0",
                    b"ctest.capture-colour-p3\0", b"mpv's shader source: %lu lines not written",
                    b"colour conversion: ", b"the graphics processor's colour conversion is %s: %s")),
                    "NG20-FIX1 colour filter, program, plan, steps or log lines missing")
                require(b"colorspace=all=bt709:ispace=" not in self_bytes, "NG20's processor colour conversion is still planned")
                require(b"V7-PLAYER-NG20-" not in self_bytes, "the package still points at the NG20 package")
            if ng20fix2:
                # NG20-FIX2: the miss of a picture from before the plan, its report line and the plain P3 step
                require(all(marker in self_bytes for marker in (
                    b"no renderer for a picture from before the colour plan (%s: it converts primaries, the plan's ",
                    b" (%lu more of a picture from before it)", b"play-colour-p3\0", b"ctest.play-colour-p3\0")),
                    "NG20-FIX2 miss judgement, report line or step missing")
                require(b"V7-PLAYER-NG20FIX1-" not in self_bytes, "the package still points at the NG20-FIX1 package")
            if ng21:
                # NG21: the audio chains (mixdown without clipping, dialogue, night, the meter), the audio settings and
                # their strings, the audio steps and media, the source choice's cache marks and status clips
                require(all(marker in self_bytes for marker in (
                    b"aresample=ocl=stereo:osf=fltp:rematrix_maxval=1000\0", b"alimiter=limit=0.977:attack=5:release=100:level=0",
                    b"clev=1.189207:slev=0.5:lfe_mix_level=0", b"stereotools=mlev=1:slev=0.6", b"acompressor=threshold=0.05",
                    b"af-metadata/", b"lavfi.astats.Overall.Peak_level\0", b"audio-delay\0", b"dialogueEnhancement\0",
                    b"nightMode\0", b"audioDelayMs\0", b"settings.dialogue\0", b"settings.night\0",
                    b"settings.audio_delay\0", b"info.output_downmix_safe\0", b"track.description\0",
                    b"audio-ac3\0", b"audio-truehd\0", b"audio-stereo-delay\0", b"ctest.audio-flac-71-both\0",
                    b"ng21-ac3-51.mkv\0", b"ng21-mp2-stereo.ts\0", b"source.not_cached\0", b"source.status_clip\0",
                    b"quality.dv_only\0", b"a status clip of the add-on")),
                    "NG21 audio chains, settings, steps, media or source choice missing")
                require(b"V7-PLAYER-NG20FIX2-" not in self_bytes, "the package still points at the NG20-FIX2 package")
            if ng22:
                # NG22: the libmpv with sd_ass.c rebuilt (reading time for lines with no duration, Windows code pages)
                # linked as its manifest says, the code page set from the player, the hidden standby track, the colour
                # hold, the meter's regrouping, the subtitle steps and media, the theme
                cache = (build / "CMakeCache.txt").read_text()
                library = Path(re.search(r"^PS4IPTV_MPV_LIBRARY:\w+=(.*)$", cache, re.M)[1])
                manifest = (library.parent / "MANIFEST.txt").read_text()
                patch = REPO / "scripts/mpv-ps4/sd_ass-v7.patch"
                # the player has a weak stand-in (a build with PacBrew's libmpv still links): here libmpv's strong
                # definition must have replaced it
                require(re.search(r"^v7_sub_set_codepage T ", raw_symbols, re.M) is not None,
                        "the code page setter of the NG22 libmpv is not linked (the player's weak stand-in is)")
                require(f"{digest(patch)}  scripts/mpv-ps4/sd_ass-v7.patch" in manifest
                        and "sd_ass.c.21.o from sub/sd_ass.c + scripts/mpv-ps4/sd_ass-v7.patch" in manifest,
                        "the player was not linked with the NG22 libmpv of its manifest")
                require(all(marker in self_bytes for marker in (
                    b"V7: lines with no time on screen: each is shown for its reading time",
                    b"V7: text not in UTF-8: read as Windows-%d", b" (hidden until turned on)\0",
                    b"colour: started %.2f s after loading", b"asetnsamples=n=2048:p=0",
                    b"play-sub-zerodur\0", b"play-sub-cp1254\0", b"play-sub-standby\0", b"ctest.play-sub-standby\0",
                    b"ng22-sub-zerodur.mkv\0", b"ng22-sub-cp1254.mkv\0", b"ng22-sub-normal.mkv\0")),
                    "NG22 subtitle fixes, standby, colour hold, meter, steps or media missing")
                require(b"V7-PLAYER-NG21-" not in self_bytes, "the package still points at the NG21 package")
            if ng23:
                # NG23: the libmpv with demux.c rebuilt (every subtitle packet a keyframe, a film's text subtitle tracks
                # kept read, a line per subtitle stream) linked as its manifest says, the player's switch for it, the
                # play-sub-nokey step and its file
                cache = (build / "CMakeCache.txt").read_text()
                library = Path(re.search(r"^PS4IPTV_MPV_LIBRARY:\w+=(.*)$", cache, re.M)[1])
                manifest = (library.parent / "MANIFEST.txt").read_text()
                patch = REPO / "scripts/mpv-ps4/demux-v7.patch"
                require(re.search(r"^v7_sub_keep_text_streams T ", raw_symbols, re.M) is not None,
                        "the subtitle switch of the NG23 libmpv is not linked (the player's weak stand-in is)")
                require(f"{digest(patch)}  scripts/mpv-ps4/demux-v7.patch" in manifest
                        and "demux.c.21.o from demux/demux.c + scripts/mpv-ps4/demux-v7.patch" in manifest,
                        "the player was not linked with the NG23 libmpv of its manifest")
                require(all(marker in self_bytes for marker in (
                    b"V7: subtitle stream %d: %llu packets from the file (%llu not marked keyframe there), %llu handed to the player",
                    b"V7: subtitle stream %d: chosen, read already (%llu packets, no refresh), from %.3f s",
                    b"subtitle tracks not kept read: this libmpv has no V7 demux.c", b"play-sub-nokey\0",
                    b"ctest.play-sub-nokey\0", b"ng23-sub-nokey.mkv\0",
                    b"seek back from %.1f to %.1f s: text on screen %.1f s before it, ")),
                    "NG23 libmpv lines, subtitle switch, step or media missing")
                require(b"V7-PLAYER-NG22-" not in self_bytes, "the package still points at the NG22 package")
            if ng24:
                # NG24: the five link wraps of the subtitle drawing and heap probe are linked (the player's own
                # functions, not the libraries' directly), the exact seek after an audio change, the report lines
                for wrapped in ("sub_get_bitmaps", "ass_render_frame", "FT_New_Face", "FT_New_Memory_Face",
                                "sceLibcMspaceCreate"):
                    require(re.search(r"^__wrap_%s T " % wrapped, raw_symbols, re.M) is not None,
                            "the NG24 probe's wrap of %s is not linked" % wrapped)
                require(all(marker in self_bytes for marker in (
                    b"audio track %d while playing over the network: exact seek to the playing position: %d (%s)",
                    b"relative+exact\0", b"subtitle drawing (NG24): mpv sub_get_bitmaps %llu calls",
                    b"heap: in use %.1f MB (most %.1f), from the system %.1f MB (most %.1f)",
                    b"font selection line(s) not written (no character was missing ")),
                    "NG24 audio change seek, probe lines or font summary missing")
                require(b"V7-PLAYER-NG23-" not in self_bytes, "the package still points at the NG23 package")
            if ng26:
                # NG26: the compact playback info, the Subtitles and Storage categories, the subtitle preview's
                # strings; the engineering detail and Validation stay in the checkpoint (engineering build)
                require(all(marker in self_bytes for marker in (
                    b"info.dynamic_range\0", b"info.engineering\0", b"settings.cat.subtitles\0",
                    b"settings.cat.storage\0", b"subtitle.preview_actual\0", b"ctest.title\0")),
                    "NG26 info panel, settings categories, subtitle preview or Validation missing")
                require(b"V7-PLAYER-NG24-" not in self_bytes, "the package still points at the NG24 package")
            if ng26fix2:
                # NG26-FIX2: the font kept for libass, the targets' names, the split verdict, the new steps and file
                require(all(marker in self_bytes for marker in (
                    b"NG26-FIX2: no font file read while a picture is drawn", b"NG26-FIX2 default font from memory",
                    b"motionTarget\0", b"enhance.smooth.fixed50\0", b"ctest.verdict_line\0", b"ctest.cold_used\0",
                    b"counts_toward_verdict", b"play-sub-cycle\0", b"play-sub-switch\0", b"play-50-native\0",
                    b"capture-rain-50\0", b"endure-11\0", b"ng26fix2-sub-tracks.mkv\0")),
                    "NG26-FIX2 font cache, targets, verdict split or steps missing")
                require(b"enhance.smooth.screen\0" not in self_bytes, "Match Screen is still in the package")
                require(b"V7-PLAYER-NG26FIX1-" not in self_bytes, "the package still points at the NG26-FIX1 package")
            if ng27:
                # NG27: the torrent engine (libtorrent linked), its settings, notice, errors and downloads
                require(all(marker in self_bytes for marker in (
                    b"torrent.notice.title\0", b"settings.torrents\0", b"settings.torrent_upload\0",
                    b"torrent.error.no_peers\0", b"download.no_torrent\0", b"v7t\0")),
                    "NG27 torrent settings, notice, errors or the v7t protocol missing")
                require(b"libtorrent" in self_bytes, "the BitTorrent engine is not linked")
                require(b"V7-PLAYER-NG26FIX2-" not in self_bytes, "the package still points at the NG26-FIX2 package")
            if ng27fix1:
                # NG27-FIX1: the Stremio account (official API and link service, sign-in screens, the QR code drawn on
                # the console), one Stremio source; catalog-only add-ons no longer refused for having no streams
                require(all(marker in self_bytes for marker in (
                    b"https://api.strem.io\0", b"https://link.stremio.com\0", b"stremio-link\0", b"stremio-manager\0",
                    b"stremio.sign_in_email\0", b"stremio.link_step_scan\0", b"stremio.no_media_addons\0",
                    b"addonCollectionGet", b"datastorePut", b"qrcodegen")),
                    "NG27-FIX1 Stremio account, sign-in screens or QR code missing")
                require(b"V7-PLAYER-NG27-" not in self_bytes, "the package still points at the NG27 package")
            if ng28:
                # NG28: WebP decoding linked, paged catalogs and their status, the 4K halving (filter modes, the fit
                # kernel) and the smoothing's reason above 1080p
                require(all(marker in self_bytes for marker in (
                    b"browse.loading_more\0", b"enhance.idle.large\0", b"halve a picture larger than 1920x1088", b"larger than 3840x2176\0",
                    b"fit=1", b"halved on the graphics processor", b"WebP")),
                    "NG28 WebP decoding, catalog pages, or the 4K halving missing")
                require(b"V7-PLAYER-NG27FIX1-" not in self_bytes, "the package still points at the NG27-FIX1 package")
            if ng28fix1:
                # NG28-FIX1: the film pull clock's diagnostics, the drops after a wait, Home's source selector
                require(all(marker in self_bytes for marker in (
                    b"session pacing (NG28-FIX1)", b"enhance.late_replaced\0", b"info.dropped_value_waits\0",
                    b"source-switcher\0", b"switch.title\0", b"home.switch_source\0", b"connect.back_to\0")),
                    "NG28-FIX1 pacing diagnostics or the source selector missing")
                require(b"V7-PLAYER-NG28-" not in self_bytes, "the package still points at the NG28 package")
            if ng28fix1a:
                require(all(marker in self_bytes for marker in (
                    b"NG28-FIX1A libass font set-up", b"fonts folder from memory", b"no font file read when a subtitle track starts")), "the fonts folder from memory missing")
                require(b"V7-PLAYER-NG28FIX1-" not in self_bytes, "the package still points at the NG28-FIX1 package")
                require((b"film deadline made strict" in self_bytes) == ng28fix1b,
                        "the adaptive film deadline is in candidate A or missing from candidate B")
            if ng28fix1k2:
                require(all(marker in self_bytes for marker in (
                    b"HW1_REALTIME", b"info.realtime_slow\0", b"sound thread: %s", b"set by V7",
                    b"the film played slower than real time", b"kept, the processor's ways are slower at this size",
                    b"the graphics processor's conversion is tried again")),
                    "NG28FIX1K2 real-time measures, the sound thread or the 4K colour handling missing")
                require(b"V7-PLAYER-NG28FIX1K-" not in self_bytes, "the package still points at the NG28FIX1K package")
            if ng28fix1k3:
                # 1.0.0: source lists keep every resolution and mark the recommended and the best 4K stream
                require(all(marker in self_bytes for marker in (
                    b"source.recommended\0", b"source.best_4k\0", b"source.high_bitrate\0", b"Recommended for PS4\0")),
                    "the 1.0.0 source recommendations missing")
                require(b"V7-PLAYER-NG28FIX1K2-" not in self_bytes, "the package still points at the NG28FIX1K2 package")
    else:
        require(virtual_bytes(segments, symbols["v7_gpu_data_cookie"], 4) == struct.pack("<I", 0x76374750),
                "the GPU executable's initialized-data cookie is missing")
        require(b"AFTER one workgroup running s_endpgm PASS\0" in self_bytes, "GPU bootstrap probes missing")
        if followup or measured:
            require(b"AFTER compare 1080p vectors, pixels, and guards PASS\0" in self_bytes
                    and b"Exporting earlier interrupted run\0" in self_bytes, "video probes or recovery detection missing")
        if measured:
            require(b"V7-NG4-AUDIO-FORMAT.txt\0" in self_bytes and b"Luma p95 upload " in self_bytes
                    and b"AUDIO TIMED OUT." in self_bytes, "NG4 native audio isolation or full transfer timing missing")
    imports = run(["readelf", "-W", "--dyn-syms", oelf], out / "imports.txt")
    require(not re.search(r"\bUND\s+sce(?:Gnm|VideoOut)", imports), "unexpected direct GnmDriver/VideoOut imports")
    run([TOOLS / "cmake/bin/cmake", f"-DSCAN_DIR={payload}",
         f"-DSCAN_FILES={actual['eboot.bin']}",
         f"-DSECRET_SOURCES={REPO}/config/test_streams.txt|{REPO}/config/forbidden_strings.txt",
         "-P", REPO / "cmake/scan_credentials.cmake"], out / "credential-scan.txt")
    report = {
        "package": pkg.name, "bytes": pkg.stat().st_size, "sha256": original_digest,
        "checkpoint": args.checkpoint, "elf_sha256": digest(exe), "oelf_sha256": digest(oelf),
        "gp4_sha256": digest(gp4), "sfo": meta_fields, "integrity_checks": checked.count("[OK]"),
        "initialized_data_mapped": True, "self_matches_oelf_segments": len(segments),
        "payload_sha256": hashes,
    }
    (out / "verification.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{pkg.name}: {checked.count('[OK]')} integrity checks, {len(hashes)} files, checkpoint {args.checkpoint}")


if __name__ == "__main__":
    main()
