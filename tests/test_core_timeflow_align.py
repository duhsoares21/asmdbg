"""TimeFlow, phase FX4b1: the function A x B is lined up by (flow_suggest_align).

flow_segments proposes the function entered the fewest times (2 or more) and, on a tie, the
one entered first. In a real game that is the main menu: both passes differ only in timers,
and its stretches are too long to reach the problem. flow_suggest_align compares the
beginning of the first two entries of each candidate and takes the first whose comparison
shows a write sent elsewhere by a divergent value.

The program (written here, x86-64, console) passes a menu and the start of a game twice; the
menu reads a timer that differs between the passes and waits longer than the stretch
compared; the start of the game inherits ball_counter from the first round, so its speed
write goes to another ball.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import ASMDBG, Serve

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "restartdemo64"
PROGRAM = """; Two rounds, each one passing a menu and then the start of a game. The menu waits a long
; time and reads a timer that differs on each pass (a difference without consequence); the
; start of the game gives each ball its speed from ball_counter, which the first round left
; at the last ball, so in the second round the speed goes to another ball (a write sent
; elsewhere: the mark of the real problem).
default rel

global main

ROUNDS      equ 2
MENU_WAIT   equ 200000              ; laps of the menu: longer than the stretch compared

section .data
total_balls dd 2

section .bss
ball_counter    resd 1
menu_ticks      resd 1
menu_shown      resd 1
round           resd 1
wait_count      resd 1
ball_speed      resd 4

section .text

main:
    sub rsp, 40
    mov dword [ball_counter], 0
    mov dword [round], 0
.next_round:
    call show_menu
    call game_start
    call play
    inc dword [round]
    cmp dword [round], ROUNDS
    jb .next_round
    xor eax, eax
    add rsp, 40
    ret

show_menu:
    cmp dword [menu_ticks], 100
    jae .long_ago
    inc dword [menu_shown]
.long_ago:
    mov dword [wait_count], 0
.wait:
    inc dword [wait_count]
    cmp dword [wait_count], MENU_WAIT
    jb .wait
    ret

game_start:
    call setup_balls
    ret

setup_balls:
.count_ball:
    mov eax, [total_balls]
    cmp [ball_counter], eax
    jge .end
    mov eax, [ball_counter]
    lea rdx, [ball_speed]
    mov dword [rdx + rax*4], 3
    inc dword [ball_counter]
    jmp .count_ball
.end:
    ret

play:
    add dword [menu_ticks], 250
    mov eax, [total_balls]
    dec eax
    mov [ball_counter], eax         ; left at the last ball
    ret
"""


@pytest.fixture(scope="module")
def recorded(tmp_path_factory, built_core) -> Path:  # noqa: F811
    root = tmp_path_factory.mktemp("tfalign") / "menu"
    root.mkdir()
    cmake = (EXAMPLE / "CMakeLists.txt").read_text(encoding="utf-8")
    (root / "CMakeLists.txt").write_text(cmake.replace("restartdemo64", "menu"), encoding="utf-8")
    shutil.copy(EXAMPLE / "asmdbg.toml", root / "asmdbg.toml")
    (root / "src").mkdir()
    (root / "src" / "main.asm").write_text(PROGRAM, encoding="utf-8")
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root)], capture_output=True,
                            text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = result.stdout.strip().splitlines()[-1].removeprefix("programa: ")
    serve = Serve()
    try:
        serve.ok("flow_x64_start", program=program, ring_mb=64)
        serve.ok("flow_x64_pause", timeout_ms=20000)    # waits for the end and reads it
        path = root / "menu.tflow"
        serve.ok("flow_save", path=str(path))
    finally:
        serve.close()
    return path


def test_alignment_skips_a_menu_that_only_differs_in_timers(recorded):
    serve = Serve()
    try:
        serve.ok("flow_open", path=str(recorded))
        segments = serve.ok("flow_segments")
        names = {c["addr"]: c["function"] for c in segments["candidates"]}
        assert names[segments["suggested"]] == "show_menu"          # fewest entries, first
        suggested = serve.ok("flow_suggest_align")
        assert suggested["function"] == "game_start" and suggested["reason"] == "moved"
        checked = [(c["function"], c["moved"]) for c in suggested["checked"]]
        assert checked == [("show_menu", False), ("game_start", True)]   # setup_balls: same moment
        # the menu does differ (the timer as a condition), without a write sent elsewhere
        menu = serve.ok("flow_segments", addr=segments["suggested"])["segments"]
        compared = serve.ok("flow_compare", a=menu[0], b=menu[1])
        assert "menu_ticks" in [d["symbol"] for d in compared["divergences"]]
        stretches = serve.ok("flow_segments", addr=suggested["addr"])["segments"]
        compared = serve.ok("flow_compare", a=stretches[0], b=stretches[1])
        first = compared["divergences"][0]
        assert first["symbol"] == "ball_counter" and first["moved"]
    finally:
        serve.close()
