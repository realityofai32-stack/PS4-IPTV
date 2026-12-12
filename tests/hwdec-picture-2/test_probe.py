#!/usr/bin/env python3
"""Exercise actual diagnostic control flow with host native mocks.

No hardware-decoding claim. Real persistent IO, padded NV12->I420 conversion,
byte comparison, pointer checks, metadata errors, teardown ownership and crashes.
"""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import tempfile

here = Path(__file__).resolve().parent
report = []
with tempfile.TemporaryDirectory(prefix="hw-picture-") as temp:
    root = Path(temp)
    data = root / "data"
    data.mkdir()
    binary = root / "probe"
    sanitizer = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if os.environ.get("HWDIAG_SANITIZE") else []
    subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-DHWDIAG_HOST_TEST", "-DHWDIAG_PIGLET",
                    '-DHWDIAG_TITLE_ID="HWDG00004"', f'-DHWDIAG_DATA_DIR="{data}"',
                    f'-DHWDIAG_ASSETS="{here / "assets"}"', "-fno-pie", "-no-pie", "-pthread",
                    str(here / "main.c"), str(here / "host_native.c"), "-o", str(binary)] + sanitizer, check=True)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-c",
                    str(here / "abi_check.cpp"), "-o", str(root / "abi.o")], check=True)

    def run(fault="", usb=None):
        before = {p: p.read_bytes() for p in data.glob("*") if p.is_file()}
        env = dict(os.environ, HWDIAG_FAULT=fault)
        if usb:
            env["HWDIAG_USB"] = str(usb)
        proc = subprocess.run([str(binary)], env=env, timeout=20)
        logs = list(set(data.glob("*.log")) - set(before))
        assert len(logs) == 1, fault
        assert all(p.read_bytes() == value for p, value in before.items()), "history overwritten"
        log = logs[0].read_text()
        report.append({"case": fault or "success", "exit": proc.returncode,
                       "log_lines": len(log.splitlines())})
        return proc.returncode, log, logs[0]

    # Legacy decoder=0 must not silently skip the new native picture test.
    (data / "V7-HWDIAG-case.txt").write_text("thread=main display=none gnm=1 modules=fix2 decoder=0\n")
    for fault in ("", "flush-picture", "unaccepted-picture", "zero-default-alignment", "padded-pitch", "pixel-span"):
        code, log, p = run(fault)
        assert code == 0 and "RESULT PASS" in log and "PICTURE PASS" in log, (fault, code, log[-1500:])
        assert "GetPictureInfo" in log and "CLEANUP PASS" in log
        assert log.index("AFTER DeleteDecoder") < log.index("BEFORE ReleaseComputeQueue") < log.index("BEFORE sceKernelMunmap")
        picture = Path(str(p) + ".picture-640x368.yuv")
        assert picture.read_bytes() == (here / "assets/small.yuv").read_bytes()
        assert hashlib.sha256(picture.read_bytes()).hexdigest() == "283a8698778a9b1f64d156d35ca5626101f8ef45b7dadf17c127777b43c3ff9d"
        assert log.index("PICTURE SAVED") < log.index("BEFORE GetPictureInfo")
        if fault == "flush-picture":
            assert "BEFORE Flush" in log

    for fault, last in (("queue-crash", "AllocateComputeQueue"), ("create-crash", "CreateDecoder"),
                        ("decode-crash", "Decode"), ("picture-info-crash", "GetPictureInfo")):
        code, log, crash = run(fault)
        assert code == 77 and log.rstrip().endswith("BEFORE " + last), (fault, code)
        assert not re.search(r"^\d+ RESULT ", log, re.M) and "BEFORE sceKernelMunmap" not in log
        if fault == "picture-info-crash":
            assert "PIXELS PASS" in log and Path(str(crash) + ".picture-640x368.yuv").read_bytes() == (here / "assets/small.yuv").read_bytes()

    for fault in ("query-decoder-error", "oversized-frame", "map-error", "decode-error", "no-picture",
                  "foreign-picture", "oversized-pitch", "oversized-output", "no-metadata-space", "reported-past-offer",
                  "error-picture", "unoffered-picture", "picture-info-error", "wrong-timestamp",
                  "wrong-crop", "metadata-overrun", "wrong-pixels"):
        code, log, _ = run(fault)
        assert code == 0 and "RESULT FAIL" in log and "CLEANUP PASS" in log, (fault, code, log[-1500:])
        assert "BEFORE sceKernelMunmap" in log
        if fault in ("foreign-picture", "oversized-pitch", "oversized-output", "no-metadata-space", "reported-past-offer", "unoffered-picture"):
            assert "BEFORE GetPictureInfo" not in log, fault
        if fault in ("wrong-timestamp", "wrong-crop", "metadata-overrun", "picture-info-error"):
            assert "PIXELS PASS" in log and "PICTURE SAVED" in log and "PICTURE PASS" not in log
        if fault == "wrong-pixels":
            assert "mismatches=1 first=0" in log and "PICTURE SAVED" in log

    for fault in ("create-error", "delete-error", "release-error", "unmap-error", "memory-release-error"):
        code, log, _ = run(fault)
        assert code == 0 and "RESULT FAIL" in log and "CLEANUP PASS" not in log, (fault, code)
        if fault in ("create-error", "delete-error", "release-error"):
            assert "BEFORE sceKernelMunmap" not in log, fault
        if fault in ("create-error", "delete-error"):
            assert "BEFORE ReleaseComputeQueue" not in log, fault
    code, log, _ = run("log-fsync")
    assert code == 98 and "BEFORE" not in log

    usb = root / "usb"
    usb.mkdir()
    code, log, current = run(usb=usb)
    assert code == 0 and "RESULT PASS" in log
    assert (usb / current.name).read_bytes() == current.read_bytes()
    assert (usb / crash.name).read_bytes() == crash.read_bytes()
    assert (usb / (current.name + ".picture-640x368.yuv")).read_bytes() == (here / "assets/small.yuv").read_bytes()
    saved = {p: p.read_bytes() for p in usb.glob("*")}
    code, log, _ = run(usb=usb)
    assert code == 0 and all(p.read_bytes() == value for p, value in saved.items())
print(json.dumps({"result": "PASS", "scenarios": len(report), "hardware": False, "cases": report}, indent=2))
