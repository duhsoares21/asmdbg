"""TimeFlow, phase FX3a: x86-64 recording by build instrumentation, through `serve`.

examples/timeflow64 is built by `asmdbg timeflow build` (every NASM unit instrumented in
build-timeflow/, the recorder runtime linked in) and run by flow_x64_start with no debugger.
The program writes globals in many ways (inc, add, indirect, byte, word, float, 16 bytes,
rep stosb, stosq, the stack) in a loop of "frames" and starts a second thread that also runs
project code.

The oracle is the real process: at each cooperative pause (the program waits at the frame
marker) the image's writable memory is read with ReadProcessMemory and compared byte by byte
with what the recording rebuilds (flow_value). Every byte of the project's variables must
match; the only bytes allowed to differ belong to names outside the project (CRT, the
runtime) and to the variable only the second thread writes (other threads are not recorded).
A small ring makes the recording wrap many times, so the base kept by the runtime is tested
too.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import ctypes
import json
import queue
import shutil
import struct
import subprocess
import threading
import time
from ctypes import wintypes
from pathlib import Path

import pytest

from tests.test_core_base import BUILD, built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "timeflow64"
ASMDBG = BUILD / "asmdbg.exe"

PROJECT = {"counter", "total", "arr", "flags", "words", "fvals", "limit", "buf", "last_index",
           "thread"}
OTHER_THREAD = {"worker_count"}
LIMIT = 3000000

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                       ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]


def read_process(pid: int, address: int, size: int) -> bytes:
    handle = kernel32.OpenProcess(0x0010 | 0x0400, False, pid)
    assert handle, ctypes.get_last_error()
    buffer = ctypes.create_string_buffer(size)
    done = ctypes.c_size_t()
    assert kernel32.ReadProcessMemory(handle, address, buffer, size, ctypes.byref(done))
    kernel32.CloseHandle(handle)
    return buffer.raw[:done.value]


class Serve:
    """`asmdbg serve`, one request at a time (the tests read the process between them)."""

    def __init__(self) -> None:
        self.process = subprocess.Popen([str(ASMDBG), "serve"], stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, text=True, encoding="utf-8")
        self.messages: queue.Queue = queue.Queue()
        self.next_id = 0
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        for line in self.process.stdout:
            self.messages.put(json.loads(line))

    def call(self, cmd: str, **args) -> dict:
        self.next_id += 1
        self.process.stdin.write(json.dumps({"id": self.next_id, "cmd": cmd, "args": args}) + "\n")
        self.process.stdin.flush()
        while True:
            message = self.messages.get(timeout=60)
            if message.get("id") == self.next_id:
                return message

    def ok(self, cmd: str, **args) -> dict:
        answer = self.call(cmd, **args)
        assert answer["ok"], answer
        return answer["result"]

    def close(self) -> None:
        self.process.stdin.close()
        self.process.wait(timeout=10)


def line_of(source: Path, text: str) -> int:
    lines = source.read_text(encoding="utf-8").splitlines()
    return next(n for n, line in enumerate(lines, 1) if line.strip().startswith(text))


@pytest.fixture(scope="module")
def built(tmp_path_factory, built_core) -> tuple[Path, Path, str]:  # noqa: F811
    root = tmp_path_factory.mktemp("tf64") / "timeflow64"
    shutil.copytree(EXAMPLE, root)
    source = root / "src" / "main.asm"
    frame = line_of(source, ".frame:")
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame",
                             f"{source}:{frame}"], capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = result.stdout.strip().splitlines()[-1].removeprefix("programa: ")
    return root, Path(program), result.stdout


def test_build_is_separate_and_instrumented(built):
    root, program, output = built
    assert program.parent == root / "build-timeflow"
    assert not any(root.glob("cmake-build-*"))         # the normal build folders are not used
    instrumented = next((root / "build-timeflow").rglob("main.asm.obj.tf.asm")).read_text()
    assert instrumented.count("call __tf_frame") == 1
    assert "[section .tfmap rdata align=4]" in instrumented
    assert "r13" not in instrumented and "pushf" not in instrumented


def symbols_by_name(serve: Serve) -> dict[str, dict]:
    return {s["name"]: s for s in serve.ok("flow_symbols")["symbols"]}


def owner(address: int, symbols: list[dict]) -> str:
    best = None
    for symbol in symbols:
        if symbol["addr"] <= address:
            best = symbol
    return best["name"] if best else hex(address)


def rebuilt(serve: Serve, start: int, size: int) -> bytes:
    out = b""
    for offset in range(0, size, 4096):
        n = min(4096, size - offset)
        out += bytes.fromhex(serve.ok("flow_value", addr=start + offset, size=n)["hex"])
    return out


def test_pauses_rebuild_the_memory(built):
    _, program, _ = built
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=1)
        assert started["has_frame"] and started["chunks"] == 16
        pid = started["pid"]
        pauses = []
        outside = set()
        for _ in range(5):
            time.sleep(0.15)
            paused = serve.ok("flow_x64_pause")
            state = paused["program"]
            if not state["paused"]:
                break
            assert paused["read"]["unknown_blocks"] == 0 and paused["read"]["gaps"] == 0
            start, size = state["memory_start"], state["memory_size"]
            real = read_process(pid, start, size)
            recorded = rebuilt(serve, start, size)
            symbols = serve.ok("flow_symbols")["symbols"]
            differ = {owner(start + i, symbols) for i in range(size) if real[i] != recorded[i]}
            assert not differ & PROJECT, differ
            names = symbols_by_name(serve)
            counter = struct.unpack("<I", real[names["counter"]["addr"] - start:][:4])[0]
            assert counter == state["frames"] - 1          # waits before the frame's inc
            pauses.append((state["frames"], state["chunks_started"], differ))
            outside |= {o["symbol"] for o in serve.ok("flow_outside")["outside"]}
            serve.ok("flow_x64_resume")
        assert len(pauses) >= 3
        assert max(p[1] for p in pauses) > 16                # the ring wrapped
        # the other thread is not recorded: its writes are found at the pauses (phase FX4b2)
        assert OTHER_THREAD & outside, outside
        serve.ok("flow_x64_stop")
    finally:
        serve.close()


def test_values_and_last_writes_after_the_end(built):
    root, program, _ = built
    source = root / "src" / "main.asm"
    serve = Serve()
    try:
        serve.ok("flow_x64_start", program=str(program), ring_mb=64)
        deadline = time.time() + 60
        while not serve.ok("flow_x64_status")["exited"]:
            assert time.time() < deadline
            time.sleep(0.1)
        final = serve.ok("flow_x64_pause")                  # reads what the ended program left
        assert final["program"]["exited"] and final["program"]["lost"] > 0

        def value(symbol: str, size: int | None = None) -> bytes:
            args = {"symbol": symbol} | ({"size": size} if size else {})
            return bytes.fromhex(serve.ok("flow_value", **args)["hex"])

        assert struct.unpack("<I", value("counter"))[0] == LIMIT
        assert struct.unpack("<Q", value("total", 8))[0] == LIMIT * (LIMIT + 1) // 2
        assert value("flags")[2] == (LIMIT // 2) % 256
        assert value("buf", 40)[16:24] == bytes([(LIMIT - 1) & 0xFF]) * 8      # rep stosb
        assert struct.unpack("<Q", value("buf", 40)[32:40])[0] == LIMIT - 1    # stosq
        assert struct.unpack("<f", value("fvals", 16)[4:8])[0] == float(LIMIT - 1)

        last = serve.ok("flow_last_write", symbol="counter")
        assert last["found"] and last["line"] == line_of(source, "inc dword [counter]")
        assert last["text"] == "inc dword [counter]"
        fill = serve.ok("flow_last_write", symbol="buf", size=1)
        assert fill["line"] == line_of(source, "movups [buf], xmm1")
        stos = serve.ok("flow_last_write", addr=symbols_by_name(serve)["buf"]["addr"] + 16)
        assert stos["text"] == "rep stosb"
        assert not serve.ok("flow_last_write", symbol="worker_count")["found"]

        stack_line = line_of(source, "mov [rsp + 48], eax")
        status = serve.ok("flow_status")
        recent = serve.ok("flow_writes", **{"from": status["now_tick"] - 200})["writes"]
        assert recent and all(w["line"] != stack_line for w in recent)
        # Phase FX3b: the lines run come from the recorded lines (the first line of the frame
        # loop ran once per pass kept in the ring). Phase FX3c: A x B answers too (its own
        # test: test_core_timeflow_compare_x64.py).
        hits = {(Path(h["file"]).name, h["line"]): h["count"]
                for h in serve.ok("flow_hits")["lines"]}
        inc = line_of(source, "inc dword [counter]")
        passes = serve.ok("flow_frames", file=str(source), line=inc)["ticks"]
        assert hits[("main.asm", inc)] == len(passes) > 1000
        assert hits[("main.asm", line_of(source, "rep stosb"))] == len(passes)
        assert serve.ok("flow_segments")["candidates"] is not None
    finally:
        serve.close()


def test_a_program_not_built_for_timeflow_is_refused(built):
    serve = Serve()
    try:
        answer = serve.call("flow_x64_start", program=str(ASMDBG))
        assert not answer["ok"] and ".tfmap" in answer["error"]
    finally:
        serve.close()


# Phase FX3c2: `--frame src/window.asm:278` given from another folder used to resolve against
# the current folder, find no such file and build a program with no frame marker, silently
# (no screen, no pause). A relative marker is relative to the project; a marker that does not
# exist or lands on no instruction is an error.
@pytest.fixture(scope="module")
def marker_root(tmp_path_factory, built_core) -> Path:  # noqa: F811
    root = tmp_path_factory.mktemp("tf64marker") / "timeflow64"
    shutil.copytree(EXAMPLE, root)
    return root


def timeflow_build(root: Path, frame: str, cwd: Path) -> subprocess.CompletedProcess:
    return subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame", frame],
                          capture_output=True, text=True, timeout=280, cwd=cwd)


def test_relative_frame_marker_is_relative_to_the_project(marker_root, tmp_path):
    source = marker_root / "src" / "main.asm"
    result = timeflow_build(marker_root, f"src/main.asm:{line_of(source, '.frame:')}", tmp_path)
    assert result.returncode == 0, result.stdout + result.stderr
    instrumented = next((marker_root / "build-timeflow").rglob("main.asm.obj.tf.asm")).read_text()
    assert instrumented.count("call __tf_frame") == 1


def test_frame_marker_in_a_missing_file_is_an_error(marker_root, tmp_path):
    result = timeflow_build(marker_root, "src/nao_existe.asm:12", tmp_path)
    assert result.returncode != 0
    assert "nao_existe.asm" in result.stdout + result.stderr


def test_frame_marker_on_a_line_without_code_is_an_error(marker_root, tmp_path):
    result = timeflow_build(marker_root, "src/main.asm:1", tmp_path)     # a comment
    assert result.returncode != 0
    output = result.stdout + result.stderr
    assert "main.asm:1" in output and "nenhuma instrucao" in output
