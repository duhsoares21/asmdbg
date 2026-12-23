"""TimeFlow, phase FX4b2: writes the journal of an x86-64 recording does not see, through `serve`.

examples/outside64 passes the address of its globals to code outside the project every frame
(GetSystemTimeAsFileTime from KERNEL32; QueryPerformanceCounter through a project function
that passes on the address it got, `perf`'s address going through rbx first; sprintf from the
C runtime every 8 frames) and copies into `copy`
with rep movsb (an instruction the instrumentation does not record). At each pause at the
frame marker the core compares the program's memory with the recording:

- the recording rebuilds the real memory exactly at the pause (oracle: ReadProcessMemory),
  outside the recorder's own variables;
- each difference is a write of origin "outside" at the pause, listed by flow_outside with
  the stretch it happened in (after the previous pause);
- flow_last_write names the possible writer: the call that got the variable's address (with
  its DLL when imported) or the instruction whose writes are not journaled;
- a tick inside that stretch says the value shown may be the old one;
- all of it comes back the same from a saved .tflow opened without the project.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import shutil
import subprocess
import time
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import ASMDBG, Serve, owner, read_process, rebuilt

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "outside64"
OWN = "runtime"             # the recorder's own variables (tf_runtime.c), never compared


def line_of(path: Path, text: str) -> int:
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if text in line:
            return number
    raise AssertionError(text)


@pytest.fixture(scope="module")
def built(tmp_path_factory, built_core) -> tuple[Path, Path, Path]:  # noqa: F811
    root = tmp_path_factory.mktemp("tfout") / "outside64"
    shutil.copytree(EXAMPLE, root)
    source = root / "src" / "main.asm"
    frame = line_of(source, ".frame:")
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame",
                             f"{source}:{frame}"], capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))
    return root, source, program


def writers_of(answer: dict) -> list[tuple]:
    outside = answer["outside"]
    return [(w["kind"], w["line"], w["callee"], (w["library"] or "").lower(), w["symbol"])
            for w in outside["writers"]]


def test_outside_writes_are_found_at_each_pause(built, tmp_path):
    root, source, program = built
    calls = {name: line_of(source, f"call {name}")
             for name in ("GetSystemTimeAsFileTime", "read_counter", "sprintf")}
    copy_line = line_of(source, "    rep movsb")
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=16)
        assert started["has_frame"] and started["unseen"] == 1
        previous = None
        for _ in range(3):
            time.sleep(0.3)
            paused = serve.ok("flow_x64_pause")
            state = paused["program"]
            assert state["paused"], state
            passed = {(f["symbol"], f["line"]) for f in serve.ok("flow_facts")["facts"]
                      if "passed" in f["flags"]}
            assert passed == {("filetime", calls["GetSystemTimeAsFileTime"]),
                              ("perf", calls["read_counter"]),   # rbx, then the function
                              ("text", calls["sprintf"]), ("fmt", calls["sprintf"])}
            start, size = state["memory_start"], state["memory_size"]
            real = read_process(started["pid"], start, size)
            recorded = rebuilt(serve, start, size)
            symbols = serve.ok("flow_symbols")["symbols"]
            differ = {owner(start + i, symbols) for i in range(size) if real[i] != recorded[i]}
            assert differ <= {OWN}, differ
            pause = paused["now_tick"]
            found = [o for o in serve.ok("flow_outside")["outside"] if o["tick"] == pause]
            names = {o["symbol"] for o in found}
            assert {"filetime", "perf", "text", "copy"} <= names, found
            assert "counter" not in names
            for change in found:
                if previous is not None:      # compared at the previous pause
                    assert change["since"] == previous + 1 and not change["since_start"]
                else:
                    assert change["since"] == 0

            expected = {
                "filetime": ("call", calls["GetSystemTimeAsFileTime"], "GetSystemTimeAsFileTime",
                             "kernel32.dll", "filetime"),
                "perf": ("call", calls["read_counter"],
                         "read_counter \u2192 QueryPerformanceCounter", "kernel32.dll", "perf"),
            }
            for name, first in expected.items():
                answer = serve.ok("flow_last_write", symbol=name)
                assert answer["origin"] == "outside" and answer["tick"] == pause - 1, answer
                assert answer["outside"]["written"] and answer["outside"]["tick"] == pause
                assert writers_of(answer)[0] == first, answer["outside"]
                assert answer["outside"]["writers"][0]["passes"] >= 1
            text = serve.ok("flow_last_write", symbol="text")
            assert writers_of(text)[0][:3] == ("call", calls["sprintf"], "sprintf")
            copy = serve.ok("flow_last_write", symbol="copy")
            assert writers_of(copy) == [("unseen", copy_line, None, "", None)]
            counter = serve.ok("flow_last_write", symbol="counter")
            assert counter["origin"] == "program" and "outside" not in counter

            # inside the stretch the value shown may still be the old one
            stretch = [o for o in found if o["symbol"] == "filetime"][0]
            inside = serve.ok("flow_last_write", symbol="filetime", tick=stretch["since"] + 1)
            assert not inside["outside"]["written"] and inside["outside"]["tick"] == pause
            previous = pause
            serve.ok("flow_x64_resume")
        serve.ok("flow_x64_pause")
        recorded_writes = serve.ok("flow_writes", limit=0)["writes"]
        assert any(w["origin"] == "outside" and w["file"] is None for w in recorded_writes)
        path = tmp_path / "outside.tflow"
        serve.ok("flow_save", path=str(path))
        live_outside = serve.ok("flow_outside")
        live_answer = serve.ok("flow_last_write", symbol="perf")
        serve.ok("flow_x64_stop")
    finally:
        serve.close()

    moved = tmp_path / "elsewhere"
    moved.mkdir()
    shutil.move(str(path), moved / "outside.tflow")
    shutil.rmtree(root / "build-timeflow")
    serve = Serve()
    try:
        serve.ok("flow_open", path=str(moved / "outside.tflow"))
        assert serve.ok("flow_outside") == live_outside
        assert serve.ok("flow_last_write", symbol="perf") == live_answer
    finally:
        serve.close()



BLOCK = 4 << 20             # memset per frame: slows the frames down, records nothing


@pytest.fixture(scope="module")
def endless(tmp_path_factory, built_core) -> tuple[Path, Path]:  # noqa: F811
    """outside64 without an end, its Sleep replaced by a memset of a malloc'd block (a few
    thousand frames a second): a 1 MB ring moves on within seconds."""
    root = tmp_path_factory.mktemp("tfoutring") / "outside64"
    shutil.copytree(EXAMPLE, root)
    source = root / "src" / "main.asm"
    text = source.read_text(encoding="utf-8")
    edits = [
        ("bits 64\n", f"bits 64\nBLOCK equ {BLOCK}\n"),
        ("extern Sleep\n", "extern Sleep\nextern malloc\nextern memset\n"),
        ("limit       dd 100000\n", "limit       dd 2000000000\n"),
        ("    push rbx\n", "    push rbx\n    push r12\n"),
        ("    sub rsp, 32\n", "    sub rsp, 40\n    mov ecx, BLOCK\n    call malloc\n"
                             "    mov r12, rax\n"),
        ("    mov ecx, 1\n    call Sleep\n", "    mov rcx, r12\n    mov edx, [counter]\n"
                                           "    mov r8d, BLOCK\n    call memset\n"),
        ("    add rsp, 32\n", "    add rsp, 40\n"),
        ("    pop rbx\n", "    pop r12\n    pop rbx\n"),
    ]
    for old, new in edits:
        assert text.count(old) == 1, old
        text = text.replace(old, new)
    source.write_text(text, encoding="utf-8")
    frame = line_of(source, ".frame:")
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame",
                             f"{source}:{frame}"], capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    return root, Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))


def test_changes_survive_the_ring_moving_on(endless):
    """What the CRT wrote before main is found at the first pause only: when the ring's base
    moves past that pause, the change goes into the base instead of being lost (and found
    again later as an outside write of unknown age)."""
    _, program = endless
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=1)
        # pause often enough that the ring never goes all the way round between two pauses
        before = serve.ok("flow_x64_status")["chunks_started"]
        time.sleep(0.5)
        rate = (serve.ok("flow_x64_status")["chunks_started"] - before) / 0.5
        interval = min(0.5, started["chunks"] / max(rate, 1) / 4)
        first_tick = None
        first = set()
        later = []
        for _ in range(40):
            time.sleep(interval)
            paused = serve.ok("flow_x64_pause")
            state = paused["program"]
            assert state["paused"], state
            start, size = state["memory_start"], state["memory_size"]
            real = read_process(started["pid"], start, size)
            recorded = rebuilt(serve, start, size)
            symbols = serve.ok("flow_symbols")["symbols"]
            differ = {owner(start + i, symbols) for i in range(size) if real[i] != recorded[i]}
            assert differ <= {OWN}, differ
            found = [o for o in serve.ok("flow_outside")["outside"]
                     if o["tick"] == paused["now_tick"]]
            if first_tick is None:
                first_tick = paused["now_tick"]
                first = {o["symbol"] for o in found} - {"filetime", "perf", "text", "copy"}
            else:
                assert not any(o["since_start"] for o in found), found
                later.append(({o["symbol"] for o in found}, paused["base_tick"] > first_tick))
            serve.ok("flow_x64_resume")
            if sum(moved for _, moved in later) >= 2:
                break
        assert first, "the CRT writes before main"
        assert sum(moved for _, moved in later) >= 2, "the ring did not move past the first pause"
        assert all(not (first & names) for names, _ in later), (first, later)
        serve.ok("flow_x64_stop")
    finally:
        serve.close()
