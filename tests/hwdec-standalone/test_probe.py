#!/usr/bin/env python3
"""Fault-inject the real probe and real synced log transport on the host.

Native calls are simulated. This verifies diagnostic evidence preservation,
not console ABI, native queue operation, or hardware decoding.
"""
from pathlib import Path
import hashlib
import os
import subprocess
import tempfile

here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="v7hwdiag-test-") as temp:
    root = Path(temp)
    data = root / "data"
    binary = root / "probe"
    subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-DHWDIAG_HOST_TEST", '-DHWDIAG_TITLE_ID="HOSTTEST"',
                    f'-DHWDIAG_DATA_DIR="{data}"', "-fno-pie", "-no-pie", "-pthread",
                    str(here / "main.c"), str(here / "host_native.c"), "-o", str(binary)], check=True)

    def run(fault="", case="", usb=None):
        data.mkdir(exist_ok=True)
        (data / "V7-HWDIAG-case.txt").write_text(case)
        before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in data.glob("*.log")}
        env = dict(os.environ, HWDIAG_FAULT=fault)
        if usb:
            env["HWDIAG_USB"] = str(usb)
        proc = subprocess.run([str(binary)], env=env, timeout=10)
        logs = sorted(set(data.glob("*.log")) - set(before))
        assert len(logs) == 1
        for p, digest in before.items():
            assert hashlib.sha256(p.read_bytes()).hexdigest() == digest, f"older log changed: {p}"
        return proc.returncode, logs[0].read_text(), logs[0]

    checks = 0
    for case in ("", "thread=pthread", "thread=native", "modules=xcloud"):
        code, log, _ = run(case=case)
        assert code == 0 and "RESULT PASS" in log
        assert log.index("BEFORE AllocateComputeQueue") < log.index("AFTER AllocateComputeQueue")
        assert "QUEUE PASS" in log and "AFTER sceKernelReleaseDirectMemory" in log
        assert "QueryDecoderMemoryInfo" not in log
        checks += 1

    code, log, crash = run("queue-crash")
    assert code == 77 and log.rstrip().endswith("BEFORE AllocateComputeQueue")
    assert "AFTER AllocateComputeQueue" not in log and "RESULT" not in log
    checks += 1

    for fault, expected in (("queue-error", "AFTER AllocateComputeQueue"),
                            ("allocate-error", "AFTER sceKernelAllocateDirectMemory"),
                            ("core-load-error", "AFTER sceSysmoduleLoadModuleInternal"),
                            ("release-error", "AFTER ReleaseComputeQueue")):
        code, log, _ = run(fault)
        assert code == 0 and "RESULT FAIL" in log and expected in log
        assert "BEFORE sceKernelMunmap" not in log
        checks += 1

    for fault in ("oversized-query", "non-executable-symbol"):
        code, log, _ = run(fault)
        assert code == 0 and "RESULT FAIL" in log and "BEFORE AllocateComputeQueue" not in log
        checks += 1

    code, log, _ = run("sprx-name")
    assert code == 0 and "RESULT PASS" in log
    code, log, _ = run(case="invalid-token")
    assert code == 0 and "CONFIG ERROR" in log and "BEFORE AllocateComputeQueue" not in log
    code, log, _ = run("log-fsync")
    assert code == 98 and "BEFORE" not in log
    checks += 3

    usb = root / "usb"
    usb.mkdir()
    code, log, current = run(usb=usb)
    assert code == 0 and "RESULT PASS" in log
    assert (usb / crash.name).read_bytes() == crash.read_bytes(), "crashed run was not recovered to USB"
    assert (usb / current.name).read_bytes() == current.read_bytes(), "USB mirror differs"
    saved = {p: p.read_bytes() for p in usb.glob("*.log")}
    code, _, _ = run(usb=usb)
    assert code == 0
    assert all(p.read_bytes() == value for p, value in saved.items()), "USB history was overwritten"
    checks += 2
    print(f"PASS: {checks} diagnostic scenarios (host mocks; no hardware claim)")
