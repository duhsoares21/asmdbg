"""TimeFlow, phases FX1c and FX2: the TimeFlow window walks a DOS recording by block, frame and
playback, and compares two stretches of one (A x B).

The recording is made here through `serve` (a mode 13h program with a main loop that runs 12
frames and goes back to text mode), saved to a .tflow, and what the core answers (runs, the
suggested frame marker and its passes, a value and its changes) goes to the C# harness
(ui/AsmdbgUI.Tests, tests whose name has "TimeFlow"), which opens the file alone - without the
project, through TimeFlow's own core connection - and checks every step against it.

Skipped without the .NET SDK or the asmdbg toolchain (NASM).
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import NASM, exchange, pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow import ok

REPO = Path(__file__).resolve().parents[1]
HARNESS = REPO / "ui" / "AsmdbgUI.Tests"

PROGRAM = """org 100h
start:
    mov ax, 13h
    int 10h
    mov ax, 0A000h
    mov es, ax
main_loop:
    call move_box
    call draw_box
    inc word [frames]
    cmp word [frames], 12
    jb main_loop
    mov ax, 3
    int 10h
    mov ax, 4C00h
    int 21h
move_box:
    mov ax, [box_x]
    add ax, [speed_x]
    cmp ax, 60
    jb .ok
    neg word [speed_x]
    mov ax, [box_x]
.ok:
    mov [box_x], ax
    ret
draw_box:
    mov di, [box_x]
    add di, 320 * 50
    mov cx, 6
    mov al, 40
    rep stosb
    ret
box_x dw 10
speed_x dw 9
frames dw 0
"""


def record(tmp_path: Path) -> tuple[Path, dict]:
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "build").mkdir()
    source = root / "src" / "main.asm"
    source.write_text(PROGRAM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    subprocess.run([str(NASM), "-f", "bin", "-o", str(root / "build" / "prog.com"), str(source)],
                   check=True)
    tflow = tmp_path / "gravacao.tflow"
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 4}},
        {"id": 4, "cmd": "cont"},
        {"id": 5, "cmd": "flow_save", "args": {"path": str(tflow)}},
        {"id": 6, "cmd": "flow_status"},
        {"id": 7, "cmd": "flow_runs", "args": {"limit": 0}},
        {"id": 8, "cmd": "flow_loops"},
        {"id": 9, "cmd": "flow_changes", "args": {"symbol": "box_x", "limit": 0}},
    ])
    assert ok(answers[4])["exited"]
    suggested = ok(answers[8])["suggested"]
    status = ok(answers[6])
    answers2, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(tflow)}},
        {"id": 2, "cmd": "flow_frames", "args": {"addr": suggested}},
        {"id": 3, "cmd": "flow_screen", "args": {"tick": status["now_tick"]}},
    ])
    frames = ok(answers2[2])["ticks"]
    assert len(frames) == 12
    value_tick = frames[4]
    answers3, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(tflow)}},
        {"id": 2, "cmd": "flow_value", "args": {"symbol": "box_x", "tick": value_tick}},
    ])
    shutil.rmtree(root)                 # the window must not need the project
    return tflow, {
        "now": status["now_tick"], "runs": [r["tick"] for r in ok(answers[7])["runs"]],
        "suggested": suggested, "frames": frames, "variable": "box_x",
        "value_tick": value_tick, "value_hex": ok(answers3[2])["hex"],
        "changes": len(ok(answers[9])["changes"]), "end_mode": ok(answers2[3])["mode"],
    }


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_timeflow_walks_a_dos_recording(tmp_path):
    tflow, expect = record(tmp_path)
    assert expect["end_mode"] == 3 and expect["changes"] > 3
    expect_file = tmp_path / "expect.json"
    expect_file.write_text(json.dumps(expect), encoding="utf-8")
    env = dict(os.environ, ASMDBG_TFLOW_TEST=str(tflow), ASMDBG_TFLOW_EXPECT=str(expect_file))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--", "TimeFlow"],
                       cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert "6 ok, 0 falharam" in out, out[-4000:]


def record_compare(tmp_path: Path) -> tuple[Path, dict]:
    """examples/restartdemo recorded, saved, and what the core answers for A x B (FX2)."""
    root = tmp_path / "restartdemo"
    shutil.copytree(REPO / "examples" / "restartdemo", root, ignore=shutil.ignore_patterns("build"))
    (root / "build").mkdir()
    source = root / "src" / "main.asm"
    subprocess.run([str(NASM), "-f", "bin", "-o", str(root / "build" / "restartdemo.com"), str(source)],
                   check=True)
    tflow = tmp_path / "restart.tflow"
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 8}},
        {"id": 4, "cmd": "cont"},
        {"id": 5, "cmd": "flow_save", "args": {"path": str(tflow)}},
        {"id": 6, "cmd": "flow_segments"},
    ])
    assert ok(answers[4])["exited"]
    suggested = ok(answers[6])["suggested"]
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(tflow)}},
        {"id": 2, "cmd": "flow_segments", "args": {"addr": suggested}},
    ])
    a, b = ok(answers[2])["segments"][:2]
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(tflow)}},
        {"id": 2, "cmd": "flow_compare", "args": {"a": a, "b": b}},
    ])
    shutil.rmtree(root)                 # the window must not need the project
    compare = ok(answers[2])
    div = compare["divergences"][0]
    only = compare["only"][div["only"]]
    return tflow, {
        "a_from": a["from"], "a_to": a["to"], "b_from": b["from"], "b_to": b["to"],
        "a_hex": div["a"]["hex"], "b_hex": div["b"]["hex"], "a_tick": div["a"]["tick"],
        "b_tick": div["b"]["tick"], "last_b_src": div["b"]["last_write"]["src"],
        "last_b_tick": div["b"]["last_write"]["tick"], "only_from": only["from"],
        "only_line": only["line"],
    }


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_timeflow_compares_a_and_b(tmp_path):
    tflow, expect = record_compare(tmp_path)
    assert expect["a_hex"] != expect["b_hex"]
    expect_file = tmp_path / "expect.json"
    expect_file.write_text(json.dumps(expect), encoding="utf-8")
    env = dict(os.environ, ASMDBG_TFLOW_COMPARE=str(tflow), ASMDBG_TFLOW_COMPARE_EXPECT=str(expect_file))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--", "TimeFlowCompare"],
                       cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert "1 ok, 0 falharam" in out, out[-4000:]
