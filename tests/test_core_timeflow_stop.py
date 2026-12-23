"""TimeFlow, phase FX4b1: the pending items of FX3c2 on x86-64 recordings, through `serve`.

- flow_x64_stop of a program that does not pass a frame marker (built without one) reads the
  recording up to where the main thread was, instead of losing it: the test suspends the
  main thread itself, reads the real memory with ReadProcessMemory and compares it with what
  the recording rebuilds after the stop (only the write of the instruction the thread was in
  may be missing).
- Each recording measures its MB/s and keeps them in ROOT/build-timeflow/timeflow-rates.json;
  flow_x64_rates and the next flow_x64_start give them.
- A new runtime gets into an existing build-timeflow: the program is linked again when the
  runtime object changes, and only then.

examples/timeflow64 (a loop of "frames" writing globals in many ways and a second thread) is
built without a frame marker, with its loop made long enough to be stopped from outside.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import ctypes
import json
import mmap
import shutil
import struct
import subprocess
import time
from ctypes import wintypes
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import ASMDBG, PROJECT, Serve, owner, read_process, rebuilt

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "timeflow64"

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.OpenThread.restype = wintypes.HANDLE
kernel32.OpenThread.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.SuspendThread.argtypes = [wintypes.HANDLE]
kernel32.ResumeThread.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
THREAD_SUSPEND_RESUME = 0x0002
SWITCHING = 148         # offset of TfxHeader.switching (timeflow/x64_layout.h)


@pytest.fixture(scope="module")
def endless(tmp_path_factory, built_core) -> tuple[Path, Path]:  # noqa: F811
    """timeflow64 with a loop that does not end by itself, built without a frame marker."""
    root = tmp_path_factory.mktemp("tfstop") / "timeflow64"
    shutil.copytree(EXAMPLE, root)
    source = root / "src" / "main.asm"
    text = source.read_text(encoding="utf-8")
    assert "limit       dd 3000000" in text
    source.write_text(text.replace("limit       dd 3000000", "limit       dd 2000000000"),
                      encoding="utf-8")
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root)], capture_output=True,
                            text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))
    return root, program


def test_stop_without_a_frame_marker_keeps_the_recording(endless):
    root, program = endless
    (root / "build-timeflow" / "timeflow-rates.json").unlink(missing_ok=True)
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=64)
        assert not started["has_frame"]
        assert not started["rates"]["ring"]["measured"]       # no recording of it yet
        time.sleep(1.5)
        status = serve.ok("flow_x64_status")
        assert status["running"]
        start, size = status["memory_start"], status["memory_size"]
        thread = kernel32.OpenThread(THREAD_SUSPEND_RESUME, False, started["thread"])
        assert thread, ctypes.get_last_error()
        header = mmap.mmap(-1, 65536, tagname=f"Local\\asmdbg-timeflow-{started['pid']}",
                           access=mmap.ACCESS_READ)
        answer = None
        for _ in range(100):
            assert kernel32.SuspendThread(thread) != 0xFFFFFFFF
            # This program writes ~400 MB/s: most of its time goes into moving to the next
            # chunk (the oldest goes into the base). Stopped there by the test, the core
            # cannot let the move finish (the test's suspension holds the thread), so the
            # test stops it somewhere else.
            if struct.unpack_from("<I", header, SWITCHING)[0] != 0:
                kernel32.ResumeThread(thread)
                time.sleep(0.001)
                continue
            real = read_process(started["pid"], start, size)
            answer = serve.call("flow_x64_stop")
            kernel32.ResumeThread(thread)
            # just after a move the record pointer still points into the old chunk until
            # the instrumentation stores it: the core says so, and the test tries again
            if answer["ok"] or "nao ficou estavel" not in answer["error"]:
                break
        header.close()
        kernel32.CloseHandle(thread)
        assert answer["ok"], answer
        stopped = answer["result"]
        assert not stopped["running"] and "read" in stopped, stopped
        assert stopped["read"]["blocks"] > 100000 and stopped["read"]["gaps"] == 0
        recorded = rebuilt(serve, start, size)
        symbols = serve.ok("flow_symbols")["symbols"]
        differ = [start + i for i in range(size) if real[i] != recorded[i]
                  and owner(start + i, symbols) in PROJECT]
        # the thread may stop between an instruction and its record: one write at most
        assert not differ or (max(differ) - min(differ) < 16
                              and len({owner(a, symbols) for a in differ}) == 1), differ
        names = {s["name"]: s for s in symbols}
        counter = int.from_bytes(recorded[names["counter"]["addr"] - start:][:4], "little")
        assert counter > 1000
    finally:
        serve.close()


def test_recording_rates_are_kept_for_the_project(endless):
    root, program = endless
    rates_file = root / "build-timeflow" / "timeflow-rates.json"
    rates_file.unlink(missing_ok=True)
    serve = Serve()
    try:
        assert not serve.ok("flow_x64_rates", root=str(root))["ring"]["measured"]
        serve.ok("flow_x64_start", program=str(program), ring_mb=64)
        time.sleep(2.5)
        serve.ok("flow_x64_stop")
        kept = json.loads(rates_file.read_text(encoding="utf-8"))
        assert kept["ring"]["seconds"] >= 2 and kept["ring"]["mb_s"] > 0
        assert "screen_30" not in kept and "screen_60" not in kept    # no screen recorded
        rates = serve.ok("flow_x64_rates", root=str(root))
        assert rates["ring"]["measured"] and not rates["screen_30"]["measured"]
        assert abs(rates["ring"]["mb_s"] - kept["ring"]["mb_s"]) < 1e-6
        again = serve.ok("flow_x64_start", program=str(program), ring_mb=8)
        assert again["rates"]["ring"]["measured"]
        serve.ok("flow_x64_stop")
    finally:
        serve.close()


def test_a_new_runtime_relinks_the_program(endless):
    root, program = endless
    runtime = root / "build-timeflow" / "timeflow-runtime"
    first = program.stat().st_mtime_ns
    obj = (runtime / "tf_runtime.o").stat().st_mtime_ns
    build = [str(ASMDBG), "timeflow", "build", str(root)]
    result = subprocess.run(build, capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    assert program.stat().st_mtime_ns == first                  # same runtime: left alone
    assert (runtime / "tf_runtime.o").stat().st_mtime_ns == obj
    source = runtime / "tf_runtime.c"
    embedded = source.read_bytes()
    source.write_bytes(embedded + b"/* runtime of an older asmdbg */\n")
    result = subprocess.run(build, capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    assert source.read_bytes() == embedded
    assert (runtime / "tf_runtime.o").stat().st_mtime_ns != obj
    assert program.exists() and program.stat().st_mtime_ns != first   # linked again
