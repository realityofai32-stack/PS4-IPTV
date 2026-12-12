#!/usr/bin/env python3
"""Builds the canonical NG7 validation media folder (validation-media-ng7) and its manifest.

    make_media.py <ng4 media folder> <folder with the NG7 replacements> <output folder>

- every NG4 file is copied unchanged, except film-1080p24.mkv: the NG4 one has no sound from 51.925 to 52.188 s
  (263 ms without audio packets). mpv then catches up by dropping pictures, which every 60 s film test counted as the
  player's drops. The NG7 one has the same video bitstream, and sound re-encoded with the hole filled with silence.
- av-hole-1080p24.mkv: 24 s of the NG4 film with the hole kept (at 15.84 s), for the A/V recovery check.
- MANIFEST.json: id, file, SHA-256, bytes, codec, size, fps, duration, purpose, expected result, license, provenance.
- SHA256SUMS.txt, README.txt, and src/player/bench/media_files.inc (names and sizes the console checks).
Facts (codec, size, rate, duration) are read from the files with ffprobe, not typed in.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys

VERSION = "ng7-1"
SINTEL = ("Sintel trailer, (c) Blender Foundation, CC BY 3.0, https://durian.blender.org "
          "(https://creativecommons.org/licenses/by/3.0/); shortened, repeated, scaled and encoded again")
OWN = "V7's own synthetic scene, generated for these tests (no third-party content)"
PATTERN = "generated test pattern (no third-party content)"

# file -> (id, purpose, expected, license/provenance)
PURPOSE = {
    "film-1080p24.mkv": ("film-24", "24 fps film: playback, motion smoothing (Double, Match screen), filters, GPU drawing; "
                         "continuous sound (NG7)", "no drops after the start; Match screen keeps its step", SINTEL),
    "av-hole-1080p24.mkv": ("av-hole", "a 263 ms hole in the sound at 15.84 s: A/V recovery",
                            "A/V difference back under 40 ms within 2 s of the hole; drops only around it", SINTEL),
    "film-1080p23976.mp4": ("film-23976", "23.976 fps film (the rate of most films and series): 23.976 -> 47.952 and "
                            "-> 59.94 (exactly 2.5 pictures per source picture); x264 High@4.1 from film-1080p24.mkv",
                            "Match screen keeps its step; even 2-3 cadence of new pictures", SINTEL),
    "motion-720p2997.mp4": ("motion-720-2997", "29.97 fps motion (TV): 29.97 -> 59.94, the same bitstream as "
                            "motion-720p30.mp4 with exact 1001/30000 s steps", "Double at full quality, no drops", OWN),
    "pitch-720p25.mkv": ("pitch-720-25", "25 fps football scene, 720p: smoothing, live mode",
                         "Match screen at full quality", OWN),
    "pitch-1080p25.mkv": ("pitch-1080-25", "25 fps football scene, 1080p: smoothing, live mode, GPU drawing",
                          "Match screen keeps its step", OWN),
    "pitch-1080p30.mkv": ("pitch-1080-30", "30 fps football scene (50 fps source slowed): 30 -> 60",
                          "Double at full quality", OWN),
    "pitch-1080p50.mkv": ("pitch-1080-50", "the same scene in real 50 fps: standard hardware decoding",
                          "no drops", OWN),
    "motion-720p30.mp4": ("motion-720-30", "720p30 motion: 30 -> 60, GPU upscaler", "no drops", OWN),
    "motion-1080p-h264-high10.mkv": ("high10", "H.264 High 10: can it be shown", "software decoding or a clear "
                                     "unsupported result", OWN),
    "film-818p-5refs.mkv": ("refs-5", "5 reference frames: extended hardware decoding", "decodes; Match screen "
                            "after its start", SINTEL),
    "film-720p-6refs.mkv": ("refs-6", "6 reference frames: extended decoding depth", "identical pictures", SINTEL),
    "film-1080p-8refs.mkv": ("refs-8", "8 reference frames: extended decoding depth", "identical pictures", SINTEL),
    "detail-1080p-40mbps-L50.mkv": ("mbps-40", "40 Mbit/s, level 5.0: decoder throughput", "no drops", PATTERN),
    "film-1080p-hevc-8bit.mkv": ("hevc-8", "HEVC Main: software speed, can it be shown", "shown or unsupported",
                                 SINTEL),
    "film-1080p-hevc-10bit.mkv": ("hevc-10", "HEVC Main 10 (SDR)", "shown or unsupported", SINTEL),
    "film-1080p-vp9.webm": ("vp9", "VP9 profile 0", "shown or unsupported", SINTEL),
    "audio-5.1-pcm.mkv": ("pcm-51", "5.1 PCM (silence): input channels, stereo output", "6 in, 2 out, clock runs",
                          OWN),
    "ng3f-hls/master.m3u8": ("hls-fmp4", "local fMP4 HLS, English and Turkish audio: resume and track choice",
                             "resumes at 8 s with the Turkish track", OWN),
}


def probe(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries",
                          "format=duration:stream=codec_type,codec_name,profile,width,height,avg_frame_rate,channels,pix_fmt",
                          "-of", "json", path], capture_output=True, text=True, check=True).stdout
    info = json.loads(out)
    v = next((s for s in info.get("streams", []) if s.get("codec_type") == "video"), None)
    a = next((s for s in info.get("streams", []) if s.get("codec_type") == "audio"), None)
    fps = None
    if v and v.get("avg_frame_rate", "0/0") != "0/0":
        n, d = v["avg_frame_rate"].split("/")
        fps = round(int(n) / int(d), 3)
    return {
        "video": f'{v["codec_name"]} {v.get("profile", "")}'.strip() if v else None,
        "size": f'{v["width"]}x{v["height"]}' if v else None,
        "pixel_format": v.get("pix_fmt") if v else None,
        "fps": fps,
        "audio": f'{a["codec_name"]} {a.get("channels")} ch' if a else None,
        "seconds": round(float(info["format"]["duration"]), 2) if "duration" in info.get("format", {}) else None,
    }


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def main():
    ng4, new, out = sys.argv[1:4]
    if os.path.exists(out):
        sys.exit(f"{out} exists: not replacing it")
    os.makedirs(out)
    files = []
    for root, _, names in os.walk(ng4):
        for name in names:
            rel = os.path.relpath(os.path.join(root, name), ng4)
            if rel in ("README.txt", "SHA256SUMS.txt"):
                continue
            files.append(rel)
    for name in sorted(os.listdir(new)):
        if name not in files:
            files.append(name)
    files.sort()
    for rel in files:
        src = os.path.join(new, rel) if os.path.exists(os.path.join(new, rel)) else os.path.join(ng4, rel)
        os.makedirs(os.path.dirname(os.path.join(out, rel)), exist_ok=True)
        shutil.copyfile(src, os.path.join(out, rel))
    entries = []
    for rel in files:
        path = os.path.join(out, rel)
        e = {"file": rel, "bytes": os.path.getsize(path), "sha256": sha256(path)}
        if rel in PURPOSE:
            pid, purpose, expected, origin = PURPOSE[rel]
            e.update({"id": pid, "purpose": purpose, "expected": expected, "license_provenance": origin})
            e.update(probe(path))
        else:
            e.update({"id": None, "purpose": "part of " + os.path.dirname(rel) + "/master.m3u8"})
        entries.append(e)
    manifest = {"corpus": "V7 validation media", "version": VERSION, "folder": os.path.basename(out),
                "note": "The console checks names and sizes before a run (media_files.inc); SHA-256 on a PC.",
                "files": entries}
    with open(os.path.join(out, "MANIFEST.json"), "w") as f:
        json.dump(manifest, f, indent=1)
        f.write("\n")
    with open(os.path.join(out, "SHA256SUMS.txt"), "w") as f:
        for e in entries:
            f.write(f'{e["sha256"]}  {e["file"]}\n')
    with open(os.path.join(out, "README.txt"), "w") as f:
        f.write(f"V7 validation media, version {VERSION}. Copy this whole folder ({os.path.basename(out)}) to the top of\n"
                "the USB stick. V7's Validation (Settings > Advanced > Validation) finds the files by name: do not\n"
                "rename them. MANIFEST.json lists each file's purpose, expected result, license and checksum.\n\n")
        for e in entries:
            if e.get("id"):
                f.write(f'{e["file"]}\n    {e["video"]}, {e["size"]}, {e["fps"]} fps, {e["seconds"]} s, sound: {e["audio"]}\n'
                        f'    {e["purpose"]}\n    license: {e["license_provenance"]}\n')
        f.write("\nChanged from NG4: film-1080p24.mkv has continuous sound (NG4's had a 263 ms hole at 51.9 s, which\n"
                "made every 60 s film test count about 15 drops at Match screen); av-hole-1080p24.mkv keeps that hole\n"
                "as its own A/V recovery check.\n")
    inc = os.path.join(os.path.dirname(__file__), "..", "..", "src", "player", "bench", "media_files.inc")
    with open(inc, "w") as f:
        f.write("// Generated by tests/v7-ng7/make_media.py.\n")
        for e in entries:
            f.write(f'{{"{e["file"]}", {e["bytes"]}}},\n')
    print(f"{len(entries)} files, {sum(e['bytes'] for e in entries)} bytes -> {out}")


main()
