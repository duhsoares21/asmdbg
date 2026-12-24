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
import time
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
    assert "15 ok, 0 falharam" in out, out[-4000:]      # every test named TimeFlow (FX1c-FX4e)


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


def record_compare_x64(tmp_path: Path) -> tuple[Path, dict]:
    """examples/restartdemo64 recorded through `serve`, saved, and what the core answers for A x B
    (FX3c1); the project is deleted before the window opens the file."""
    from tests.test_core_timeflow_x64 import ASMDBG, Serve
    root = tmp_path / "restartdemo64"
    shutil.copytree(REPO / "examples" / "restartdemo64", root)
    built = subprocess.run([str(ASMDBG), "timeflow", "build", str(root)], capture_output=True,
                           text=True, timeout=280)
    assert built.returncode == 0, built.stdout + built.stderr
    program = built.stdout.strip().splitlines()[-1].removeprefix("programa: ")
    tflow = tmp_path / "restart64.tflow"
    serve = Serve()
    try:
        serve.ok("flow_x64_start", program=program, ring_mb=8)
        serve.ok("flow_x64_pause", timeout_ms=10000)
        serve.ok("flow_save", path=str(tflow))
        suggested = serve.ok("flow_segments")["suggested"]
        a, b = serve.ok("flow_segments", addr=suggested)["segments"][:2]
        compare = serve.ok("flow_compare", a=a, b=b)
    finally:
        serve.close()
    shutil.rmtree(root)                 # the window must not need the project
    div = compare["divergences"][0]
    only = compare["only"][div["only"]]
    return tflow, {
        "x64": True, "symbol": div["symbol"], "last_b_text": div["b"]["last_write"]["text"],
        "only_write": "ball_speed = 03 00 00 00",
        "a_from": a["from"], "a_to": a["to"], "b_from": b["from"], "b_to": b["to"],
        "a_hex": div["a"]["hex"], "b_hex": div["b"]["hex"], "a_tick": div["a"]["tick"],
        "b_tick": div["b"]["tick"], "last_b_src": div["b"]["last_write"]["src"],
        "last_b_tick": div["b"]["last_write"]["tick"], "only_from": only["from"],
        "only_line": only["line"],
    }


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_timeflow_compares_a_and_b_x64(tmp_path):
    """FX3c1: A x B of an x86-64 console recording in the window alone (data panel instead of
    the screen; the variable named by its unit)."""
    tflow, expect = record_compare_x64(tmp_path)
    assert expect["symbol"] == "ball_counter@main" and expect["a_hex"] != expect["b_hex"]
    expect_file = tmp_path / "expect.json"
    expect_file.write_text(json.dumps(expect), encoding="utf-8")
    env = dict(os.environ, ASMDBG_TFLOW64_COMPARE=str(tflow),
               ASMDBG_TFLOW64_COMPARE_EXPECT=str(expect_file))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--", "TimeFlowAbX64"],
                       cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert "1 ok, 0 falharam" in out, out[-4000:]


def record_x64(tmp_path: Path) -> tuple[dict[str, str], Path]:
    """examples/timeflowgui and examples/timeflow64 recorded through `serve` and saved (FX3b), with
    what the core answers for a few frames of the window recording."""
    from tests.test_core_timeflow_screen import Serve, shown_frame, timeflow_build
    gui_root = tmp_path / "timeflowgui"
    shutil.copytree(REPO / "examples" / "timeflowgui", gui_root)
    gui = timeflow_build(gui_root, gui_root / "src" / "frames.asm", ".frame:")
    con_root = tmp_path / "timeflow64"
    shutil.copytree(REPO / "examples" / "timeflow64", con_root)
    console = timeflow_build(con_root, con_root / "src" / "main.asm", ".frame:")
    serve = Serve()
    try:
        serve.ok("flow_x64_start", program=str(gui), args=["144", "0"], ring_mb=64, screen=30)
        time.sleep(1.5)
        serve.ok("flow_x64_stop")
        status = serve.ok("flow_status")
        passes = serve.ok("flow_frames", addr=status["frame_addr"])["ticks"]
        probes = []
        for k in range(len(passes) // 3, len(passes), max(1, len(passes) // 8)):
            screen = serve.ok("flow_screen", tick=passes[k], pixels=True, max_width=64)
            if screen["kind"] != "capture":
                continue
            probes.append({"tick": passes[k], "frame": screen["frame"], "lag": screen["lag"],
                           "capture_frame": screen["capture_frame"],
                           "painted": shown_frame(screen) if shown_frame(screen) is not None else -1})
        gui_file = tmp_path / "janela.tflow"
        serve.ok("flow_save", path=str(gui_file))
        serve.ok("flow_x64_start", program=str(console), ring_mb=64, screen=30)
        time.sleep(0.5)
        serve.ok("flow_x64_stop")
        console_status = serve.ok("flow_status")
        console_file = tmp_path / "console.tflow"
        serve.ok("flow_save", path=str(console_file))
    finally:
        serve.close()
    assert len(probes) >= 5 and any(p["lag"] > 0 for p in probes)
    expect = {"captures": status["captures"], "probes": probes,
              "console_tick": console_status["now_tick"] - 500}
    expect_file = tmp_path / "expect64.json"
    expect_file.write_text(json.dumps(expect), encoding="utf-8")
    return {"ASMDBG_TFLOW64_TEST": str(gui_file), "ASMDBG_TFLOW64_CONSOLE": str(console_file),
            "ASMDBG_TFLOW64_EXPECT": str(expect_file), "ASMDBG_TFLOW64_PROGRAM": str(gui)}, gui_root


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_timeflow_x64_screen_data_and_live(tmp_path):
    """FX3b in the window: captures by frame with the lag, the data panel of a console program,
    the live recording (mark, pause and review, go on, stop, save) and the Gravar options; FX4e:
    the frame marker selector and the screen overlay on the window recording."""
    extra, gui_root = record_x64(tmp_path)
    shutil.rmtree(gui_root / "src")              # the recording opens without the sources
    env = dict(os.environ, **extra)
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--", "TimeFlowX64"],
                       cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert "4 ok, 0 falharam" in out, out[-4000:]


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_timeflow_shows_outside_writes(tmp_path):
    """FX4b2: an x86-64 recording whose globals are written by DLLs (examples/outside64), in
    the window alone: the variable marked in the State, the last write naming the call that
    got its address, and the value inside the stretch marked as possibly stale."""
    from tests.test_core_timeflow_outside import EXAMPLE, line_of
    from tests.test_core_timeflow_x64 import ASMDBG, Serve
    root = tmp_path / "outside64"
    shutil.copytree(EXAMPLE, root)
    source = root / "src" / "main.asm"
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame",
                             f"{source}:{line_of(source, '.frame:')}"], capture_output=True,
                            text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = result.stdout.strip().splitlines()[-1].removeprefix("programa: ")
    tflow = tmp_path / "outside.tflow"
    serve = Serve()
    try:
        serve.ok("flow_x64_start", program=program, ring_mb=16)
        for _ in range(2):
            time.sleep(0.3)
            paused = serve.ok("flow_x64_pause")
            serve.ok("flow_x64_resume")
        time.sleep(0.3)
        paused = serve.ok("flow_x64_pause")
        serve.ok("flow_save", path=str(tflow))
        answer = serve.ok("flow_last_write", symbol="filetime")
        serve.ok("flow_x64_stop")
    finally:
        serve.close()
    shutil.rmtree(root)                 # the window must not need the project
    writer = answer["outside"]["writers"][0]
    assert writer["callee"] == "GetSystemTimeAsFileTime"
    expect = {
        "symbol": "filetime", "pause": paused["now_tick"],
        "inside": answer["outside"]["since"] + 1,
        "writer": f"possível escritor: {writer['src']} · {writer['text']} ({writer['library']})",
    }
    expect_file = tmp_path / "expect.json"
    expect_file.write_text(json.dumps(expect), encoding="utf-8")
    env = dict(os.environ, ASMDBG_TFLOW_OUTSIDE=str(tflow), ASMDBG_TFLOW_OUTSIDE_EXPECT=str(expect_file))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--",
                        "TimeFlowOutside"], cwd=REPO, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert "1 ok, 0 falharam" in out, out[-4000:]


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_timeflow_whole_recording_after_live(tmp_path):
    """FX4d: the user's path on an x86-64 program recorded live (examples/restartlive64): pause
    and review, go on until the program ends (the review opens by itself), click a FLUXO node,
    A x B over the whole recording (passes marked, aligned inside A and B, plain flow outside and
    past a cut), leave by Esc / card menu / C, save and reopen whole."""
    from tests.test_core_timeflow_passes import build_restartlive
    program = build_restartlive(tmp_path / "restartlive64")
    env = dict(os.environ, ASMDBG_TFLOW_LIVE_PROGRAM=str(program))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--",
                        "TimeFlowWhole"], cwd=REPO, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=600, env=env)
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert "1 ok, 0 falharam" in out, out[-4000:]
