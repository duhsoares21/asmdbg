"""TimeFlow, phase FX3c2: case 1 on a real game (Brick Smash), x86-64, end to end.

The bug (fixed by the author in his project, put back here in a COPY only): SetupBalls used to
loop from whatever ball_counter held. The frame loop leaves ball_counter = total_balls, so after
losing and starting again the loop begins at 1 and gives the speed to the wrong ball: the ball
on the paddle keeps speed 0 and does not move when launched.

The copy (never the original folder, which stays untouched) loses the line
`mov dword [ball_counter], 0` right after `SetupBalls:`, is built by `asmdbg timeflow build`
(frame marker given relative to the project) and recorded through `serve` while the game is
driven by window messages: Enter, Space, the paddle held aside until the game is lost, Enter,
Enter, Space. The oracle is the game's own memory (ReadProcessMemory): the first game gives the
ball speed, the second does not, and the speed went to the other ball.

The criterion: aligned by GameStart, A x B reports ball_counter@game 0 x 1 at the loop condition
of SetupBalls, B's value inherited from the frame loop's `inc`, and the speed write that went to
the other ball (moved write); the TimeFlow window shows the same, opened without the project.

Opt-in (several minutes, a window on the desktop, the live Brick Smash folder): set
ASMDBG_TEST_BRICKSMASH=1.
"""
from __future__ import annotations

import ctypes
import json
import os
import shutil
import struct
import subprocess
import time
from ctypes import wintypes
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import ASMDBG, Serve, line_of

REPO = Path(__file__).resolve().parents[1]
HARNESS = REPO / "ui" / "AsmdbgUI.Tests"
LIVE = Path(os.environ.get("ASMDBG_BRICKSMASH_LIVE", "C:/Users/edusc/Documents/ASM/Brick Smash"))
NM = Path(os.environ.get("LOCALAPPDATA", "")) / "asmdbg" / "toolchain" / "mingw-16.2.0-r3" / "bin" / "nm.exe"

opt_in = pytest.mark.skipif(os.environ.get("ASMDBG_TEST_BRICKSMASH") != "1" or not (LIVE / "src").is_dir(),
                            reason="caso real do Brick Smash: ASMDBG_TEST_BRICKSMASH=1")

STATE_IN_GAME, STATE_GAME_LOSE = 2, 4
BALL_X, BALL_Y, BALL_SPEED, BALL_STATE = 4, 8, 32, 40     # BallDefinition (includes/ball.inc)
KEYS = {"enter": (0x0D, 0x1C), "space": (0x20, 0x39), "left": (0x25, 0x14B), "right": (0x27, 0x14D)}

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
user32 = ctypes.WinDLL("user32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                       ctypes.POINTER(ctypes.c_size_t)]
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
psapi.EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                                       ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]


class Game:
    """The recorded game, read with ReadProcessMemory and driven with posted key messages."""

    def __init__(self, program: Path, pid: int) -> None:
        self.symbols: dict[str, int] = {}
        listing = subprocess.run([str(NM), str(program)], capture_output=True, text=True).stdout
        for line in listing.splitlines():
            parts = line.split()
            if len(parts) == 3:
                self.symbols.setdefault(parts[2], int(parts[0], 16))
        self.handle = kernel32.OpenProcess(0x0010 | 0x0400, False, pid)
        modules = (ctypes.c_void_p * 1024)()
        needed = wintypes.DWORD()
        psapi.EnumProcessModulesEx(self.handle, modules, ctypes.sizeof(modules), ctypes.byref(needed), 3)
        self.delta = modules[0] - 0x140000000
        self.pid = pid
        self.window = None
        for _ in range(200):
            self.window = self._find_window()
            if self.window:
                break
            time.sleep(0.05)
        assert self.window, "a janela do jogo nao apareceu"

    def _find_window(self):
        found = []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def each(hwnd, _):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == self.pid and user32.IsWindowVisible(hwnd):
                found.append(hwnd)
            return True
        user32.EnumWindows(each, 0)
        return found[0] if found else None

    def read(self, name: str, size: int, offset: int = 0) -> bytes:
        buffer = ctypes.create_string_buffer(size)
        done = ctypes.c_size_t()
        kernel32.ReadProcessMemory(self.handle, self.symbols[name] + self.delta + offset, buffer, size,
                                   ctypes.byref(done))
        return buffer.raw

    def u32(self, name: str, offset: int = 0) -> int:
        return struct.unpack("<I", self.read(name, 4, offset))[0]

    def f32(self, name: str, offset: int = 0) -> float:
        return struct.unpack("<f", self.read(name, 4, offset))[0]

    def ball(self, index: int, size: int) -> dict:
        base = index * size
        return {"x": self.f32("balls", base + BALL_X), "y": self.f32("balls", base + BALL_Y),
                "speed": self.f32("balls", base + BALL_SPEED), "state": self.u32("balls", base + BALL_STATE)}

    def key_down(self, key: str) -> None:
        vk, scan = KEYS[key]
        user32.PostMessageW(self.window, 0x0006, 1, 0)          # WM_ACTIVATE: SDL keeps the keys
        user32.PostMessageW(self.window, 0x0007, 0, 0)          # WM_SETFOCUS
        time.sleep(0.05)
        user32.PostMessageW(self.window, 0x0100, vk, 1 | (scan << 16))

    def key_up(self, key: str) -> None:
        vk, scan = KEYS[key]
        user32.PostMessageW(self.window, 0x0101, vk, 1 | (scan << 16) | (1 << 30) | (1 << 31))

    def press(self, key: str) -> None:
        self.key_down(key)
        time.sleep(0.08)
        self.key_up(key)
        time.sleep(0.1)

    def close(self) -> None:
        kernel32.CloseHandle(self.handle)


def ball_size(root: Path) -> int:
    """BallDefinition_size from includes/ball.inc (resd = 4, resb N = N, SDL_Color_size = 4)."""
    size = 0
    inside = False
    for line in (root / "includes" / "ball.inc").read_text(encoding="utf-8").splitlines():
        words = line.split(";")[0].split()
        if words[:2] == ["struc", "BallDefinition"]:
            inside = True
        elif inside and words[:1] == ["endstruc"]:
            return size
        elif inside and len(words) >= 3 and words[1] in ("resd", "resb"):
            count = 4 if words[2] == "SDL_Color_size" else int(words[2])
            size += count * (4 if words[1] == "resd" else 1)
    raise AssertionError("BallDefinition nao encontrada")


@pytest.fixture(scope="module")
def copy(tmp_path_factory, built_core) -> Path:  # noqa: F811
    root = tmp_path_factory.mktemp("bs") / "bricksmash"
    shutil.copytree(LIVE, root, ignore=shutil.ignore_patterns(".git", "cmake-build-*", "build-timeflow"))
    game = root / "src" / "game.asm"
    lines = game.read_bytes().split(b"\n")
    at = next(i for i, line in enumerate(lines) if line.strip() == b"SetupBalls:")
    assert lines[at + 1].strip() == b"mov dword [ball_counter], 0", "o Brick Smash mudou: rever o caso 1"
    del lines[at + 1]
    game.write_bytes(b"\n".join(lines))
    return root


@opt_in
def test_case1_restart_without_speed(copy, tmp_path):
    window = copy / "src" / "window.asm"
    frame = f"src/window.asm:{line_of(window, '.main_loop:')}"
    built = subprocess.run([str(ASMDBG), "timeflow", "build", str(copy), "--frame", frame],
                           capture_output=True, text=True, timeout=900, cwd=tmp_path)
    assert built.returncode == 0, built.stdout[-3000:] + built.stderr[-3000:]
    program = Path(built.stdout.strip().splitlines()[-1].removeprefix("programa: "))
    size = ball_size(copy)
    tflow = tmp_path / "caso1.tflow"
    serve = Serve()
    game = None
    try:
        started = serve.ok("flow_x64_start", program=str(program), ring_mb=512, screen=30)
        assert started["has_frame"] and started["facts"] > 500
        game = Game(program, started["pid"])
        time.sleep(1.5)
        game.press("enter")                             # menu -> game
        time.sleep(1.5)
        first = game.ball(0, size)
        assert game.u32("current_state") == STATE_IN_GAME and first["speed"] > 0
        # Phase FX4b2: SDL writes `event` (outside the journal); the pause finds it and names
        # the call that passed its address (through the project's SysV wrapper)
        serve.ok("flow_x64_pause")
        polled = serve.ok("flow_last_write", symbol="event")
        print("event:", polled.get("origin"), polled.get("outside"))
        assert polled["origin"] == "outside" and polled["outside"]["written"], polled
        writer = polled["outside"]["writers"][0]
        assert writer["line"] == line_of(window, "call SDL_PollEvent"), writer
        assert writer["callee"].endswith("SDL_PollEvent") and "sdl3" in (writer["library"] or "").lower(), writer
        serve.ok("flow_x64_resume")
        game.press("space")
        deadline = time.time() + 240                    # lose: the paddle goes from side to side
        side, flipped = "left", time.time()
        game.key_down(side)
        while game.u32("current_state") != STATE_GAME_LOSE and time.time() < deadline:
            if time.time() - flipped > 4:
                game.key_up(side)
                side = "right" if side == "left" else "left"
                game.key_down(side)
                flipped = time.time()
            if game.ball(0, size)["state"] == 1:        # a life lost: launch again
                game.press("space")
            time.sleep(0.2)
        game.key_up(side)
        assert game.u32("current_state") == STATE_GAME_LOSE, "o jogo nao terminou em derrota"
        time.sleep(1.0)
        game.press("enter")                             # lose -> menu
        time.sleep(1.5)
        game.press("enter")                             # menu -> game again
        time.sleep(1.5)
        game.press("space")
        time.sleep(0.3)
        before = game.ball(0, size)
        time.sleep(2.0)
        after = game.ball(0, size)
        other = game.ball(1, size)
        # the oracle: the launched ball has no speed and stays put; the speed went to ball 1
        assert before["speed"] == 0 and (after["x"], after["y"]) == (before["x"], before["y"])
        assert other["speed"] == first["speed"]
        serve.ok("flow_x64_stop")
        serve.ok("flow_save", path=str(tflow))
        # Phase FX4b1: the recording measured its own MB/s, kept for the next estimate
        rates = json.loads((copy / "build-timeflow" / "timeflow-rates.json").read_text())
        print("taxas medidas:", rates)
        assert rates["ring"]["mb_s"] > 0 and rates["ring"]["seconds"] >= 2
    finally:
        if game is not None:
            game.close()
        serve.close()

    shutil.rmtree(copy)                                 # the answers come from the file alone
    serve = Serve()
    try:
        serve.ok("flow_open", path=str(tflow))
        candidates = {c["function"]: c for c in serve.ok("flow_segments")["candidates"]}
        assert candidates["GameStart"]["entries"] == 2
        # Phase FX4b1: the alignment proposed is GameStart (MainMenu, entered first as often,
        # only differs in timers between its passes)
        suggested = serve.ok("flow_suggest_align")
        assert suggested["function"] == "GameStart" and suggested["reason"] == "moved", suggested
        stretches = serve.ok("flow_segments", addr=candidates["GameStart"]["addr"])
        a, b = stretches["segments"][:2]
        result = serve.ok("flow_compare", a=a, b=b)
    finally:
        serve.close()
    div = result["divergences"][0]                             # the first one in the flow
    assert div["symbol"] == "ball_counter@game", [d["symbol"] for d in result["divergences"]]
    assert div["function"] == "SetupBalls" and div["text"] == "cmp [ball_counter], eax"
    assert {"index", "condition"} <= set(div["uses"])
    assert (div["a"]["hex"], div["b"]["hex"]) == ("00000000", "01000000")
    assert div["a"]["last_write"] is None                       # A: the value from the start
    b_write = div["b"]["last_write"]
    assert b_write["text"] == "inc dword [ball_counter]" and b_write["tick"] < b["from"]
    moved = div["moved"]
    assert "BallDefinition.speed" in moved["text"] and moved["function"] == "SetupBalls"
    assert (moved["a"]["symbol"], moved["a"]["offset"]) == ("balls", BALL_SPEED)
    assert (moved["b"]["symbol"], moved["b"]["offset"]) == ("balls", size + BALL_SPEED)
    assert moved["a"]["hex"] == moved["b"]["hex"] == struct.pack("<f", first["speed"]).hex()
    assert a["from"] <= moved["a"]["tick"] < a["to"] and b["from"] <= moved["b"]["tick"] < b["to"]

    if shutil.which("dotnet") is None:
        return
    expect = {"align": candidates["GameStart"]["addr"], "align_name": "GameStart",
              "symbol": div["symbol"], "a_hex": div["a"]["hex"], "b_hex": div["b"]["hex"],
              "moved_src": moved["src"], "moved_text": moved["text"],
              "moved_a": f"balls+{BALL_SPEED}", "moved_b": f"balls+{size + BALL_SPEED}",
              "moved_b_tick": moved["b"]["tick"]}
    expect_file = tmp_path / "expect.json"
    expect_file.write_text(json.dumps(expect), encoding="utf-8")
    env = dict(os.environ, ASMDBG_TFLOW_REAL=str(tflow), ASMDBG_TFLOW_REAL_EXPECT=str(expect_file))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--", "TimeFlowRealCase"],
                       cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0 and "1 ok, 0 falharam" in out, out[-4000:]


@opt_in
def test_original_is_untouched():
    status = subprocess.run(["git", "-C", str(LIVE), "status", "--short"], capture_output=True, text=True)
    assert status.returncode == 0 and status.stdout == ""
