#!/usr/bin/env python3
"""Assemble and verify the NG4 USB suite from sealed fixtures and synthetic additions."""
import hashlib
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def run(*args):
    return subprocess.check_output(args, text=True)


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def copy_sealed(checkpoint, names, bundle):
    directory = REPO / "build" / checkpoint
    sums = {name.removeprefix("./"): sha for line in (directory / "SHA256SUMS.txt").read_text().splitlines()
            for sha, name in [line.split("  ", 1)]}
    for name in names:
        entry = "validation-media-ng3/" + name
        source = directory / entry
        if digest(source) != sums[entry]:
            raise ValueError(f"Sealed fixture failed its digest: {source}")
        dest = bundle / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, dest)
        if digest(dest) != sums[entry]:
            raise ValueError(f"Copy failed its digest: {dest}")


def verify_playlists(folder):
    lists = sorted(folder.glob("*.m3u8"))
    if len(lists) != 4:
        raise ValueError("Expected the master, video, English and Turkish playlists")
    for playlist in lists:
        for line in playlist.read_text().splitlines():
            names = (re.findall(r'URI="([^"]+)"', line) if line.startswith("#") else [line]) if line else []
            for name in names:
                if "/" in name or not (folder / name).is_file():
                    raise ValueError(f"Missing or non-local HLS dependency in {playlist.name}: {name}")


def main():
    out = Path(sys.argv[1]).resolve()
    out.mkdir()
    bundle = out / "validation-media-ng4"
    original = REPO / "build/checkpoint-v7-ng3/validation-media-ng3"
    copy_sealed("checkpoint-v7-ng3", [p.name for p in sorted(original.glob("*"))], bundle)
    supplement = REPO / "build/checkpoint-v7-ng3r-followup/validation-media-ng3"
    copy_sealed("checkpoint-v7-ng3r-followup",
                [p.relative_to(supplement).as_posix() for p in sorted(supplement.rglob("*")) if p.is_file()], bundle)
    verify_playlists(bundle / "ng3f-hls")

    # Use the existing football fixture for a 1080p30 cadence test. The 50 fps
    # source is sped down uniformly to preserve every source motion step.
    run("ffmpeg", "-nostdin", "-v", "error", "-i", str(bundle / "pitch-1080p50.mkv"),
        "-f", "lavfi", "-i", "sine=f=440:r=48000:d=28", "-map", "0:v", "-map", "1:a",
        "-vf", "setpts=N/(30*TB)", "-r", "30", "-t", "28", "-c:v", "libx264", "-preset", "fast",
        "-threads", "4", "-profile:v", "high", "-level", "4.1", "-crf", "21", "-pix_fmt", "yuv420p",
        "-c:a", "aac", "-b:a", "64k",
        str(bundle / "pitch-1080p30.mkv"))
    # Six silent PCM channels in a normal playback file. This exercises mpv's
    # conversion, stereo output and audio clock without opening any raw ports.
    run("ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=0x406070:s=640x360:r=24:d=15",
        "-f", "lavfi", "-i", "anullsrc=r=48000:cl=5.1:d=15", "-c:v", "libx264", "-threads", "2",
        "-pix_fmt", "yuv420p", "-c:a", "pcm_s16le", "-shortest", str(bundle / "audio-5.1-pcm.mkv"))
    entries = {}
    probes = {}
    for path in sorted(bundle.rglob("*")):
        if path.suffix.lower() in {".txt"} or not path.is_file():
            continue
        name = path.relative_to(bundle).as_posix()
        entries[name] = {"bytes": path.stat().st_size, "sha256": digest(path)}
        if path.parent == bundle or name.endswith("/master.m3u8"):
            info = run("ffprobe", "-v", "error", "-show_format", "-show_streams", "-of", "json", str(path))
            data = json.loads(info)
            data["format"]["filename"] = name
            probes[name] = data
    if {a.get("tags", {}).get("language") for a in probes["ng3f-hls/master.m3u8"]["streams"]
            if a["codec_type"] == "audio"} != {"eng", "tur"}:
        raise ValueError("HLS audio renditions differ")
    if probes["audio-5.1-pcm.mkv"]["streams"][1].get("channels") != 6:
        raise ValueError("Missing multichannel PCM")
    if probes["pitch-1080p30.mkv"]["streams"][0]["avg_frame_rate"] != "30/1":
        raise ValueError("Wrong 1080p30 source cadence")
    if len(entries) < 55:
        raise ValueError("Incomplete fixture set")
    (bundle / "README.txt").write_text((bundle / "README.txt").read_text().replace("NG3 test media", "NG4 test media")
                                        .replace("validation-media-ng3", "validation-media-ng4")
                                        .replace("No other video is in this folder.", "")
                                        + "\nNG4 additions: 720p30, H.264 High 10, local fMP4 HLS with English and Turkish,\n"
                                        + "1080p30 synthetic football (50 fps source slowed), and 5.1 PCM silence.\n")
    (bundle / "SHA256SUMS.txt").write_text("".join(f"{v['sha256']}  {k}\n" for k, v in entries.items()))
    (out / "media-manifest.json").write_text(json.dumps(entries, indent=2) + "\n")
    (out / "media-probes.json").write_text(json.dumps(probes, indent=2) + "\n")
    (out / "media_files.inc").write_text("// Generated by tests/v7-ng4/make_media.py.\n"
                                         + "".join(f'{{"{k}", {v["bytes"]}}},\n' for k, v in entries.items()))
    print(f"{len(entries)} media files, {sum(v['bytes'] for v in entries.values())} bytes, all hashed")


if __name__ == "__main__":
    main()
