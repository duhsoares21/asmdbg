"""TimeFlow, phase FX3b: the screen of an x86-64 recording, through `serve`.

examples/timeflowgui paints its whole window, every frame, with a colour that encodes the
frame number (red = frame & 255, green = frame >> 8), at the frame rate given on its command
line. While it records, the server captures the window from outside the process
(Windows Graphics Capture, or PrintWindow where it is not available) up to 30 or 60 times a second
and tags each capture with a frame; the oracle is the image itself: the colour read back from a
capture must be the frame it is tagged with, give or take one (docs/timeflow/MEDICAO6.md).

Criterion of the phase: a program faster than the capture rate (144 fps) and one slower
(10 fps) are recorded without error — every capture has its own frame (no duplicates), in
order, showing that frame; the screen of any tick is the last capture at or before its frame,
with the lag — and a console program (examples/timeflow64) has no capture and shows data
(the write journal around a tick). The captures, the frame marker and the jumps go into the
.tflow, which opens in another folder without the project and shows the same screens.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import base64
import ctypes
import shutil
import subprocess
import time
from pathlib import Path

import pytest

from tests.test_core_base import BUILD, built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import Serve, line_of
from tests.display_state import display_is_on

REPO = Path(__file__).resolve().parents[1]
GUI = REPO / "examples" / "timeflowgui"
CONSOLE = REPO / "examples" / "timeflow64"
ASMDBG = BUILD / "asmdbg.exe"


@pytest.fixture
def display_on() -> None:
    if not display_is_on():
        pytest.skip("tela desligada ou escurecida: as imagens da janela chegam atrasadas")


@pytest.fixture(params=["stream", "printwindow"])
def method(request, monkeypatch) -> str:
    monkeypatch.setenv("ASMDBG_TF_CAPTURE", request.param)
    return request.param


def timeflow_build(root: Path, source: Path, label: str) -> Path:
    frame = line_of(source, label)
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame",
                             f"{source}:{frame}"], capture_output=True, text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    return Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))


@pytest.fixture(scope="module")
def gui(tmp_path_factory, built_core) -> tuple[Path, Path]:  # noqa: F811
    root = tmp_path_factory.mktemp("tfgui") / "timeflowgui"
    shutil.copytree(GUI, root)
    return root, timeflow_build(root, root / "src" / "frames.asm", ".frame:")


@pytest.fixture(scope="module")
def console(tmp_path_factory, built_core) -> Path:  # noqa: F811
    root = tmp_path_factory.mktemp("tfcon") / "timeflow64"
    shutil.copytree(CONSOLE, root)
    return timeflow_build(root, root / "src" / "main.asm", ".frame:")


def shown_frame(screen: dict) -> int | None:
    """The frame number painted in the middle of a capture (None: nothing painted yet)."""
    pixels = base64.b64decode(screen["bgra"])
    width, height = screen["shown_width"], screen["shown_height"]
    at = ((height // 2) * width + width // 2) * 4
    blue, green, red = pixels[at], pixels[at + 1], pixels[at + 2]
    if blue != 128:
        return None
    return red + 256 * green


def record(program: Path, fps: int, rate: int, seconds: float, serve: Serve) -> dict:
    started = serve.ok("flow_x64_start", program=str(program), args=[str(fps), "0"], ring_mb=64,
                       screen=rate)
    assert started["screen"] == rate and started["has_frame"]
    assert 0 < started["screen_budget"] < 64 << 20            # part of the 64 MB, not more
    time.sleep(seconds)
    live = serve.ok("flow_x64_live", max_width=160)
    paused = serve.ok("flow_x64_pause")
    return {"started": started, "live": live, "paused": paused}


def screens_by_pass(serve: Serve, paused: dict) -> list[tuple[int, dict]]:
    passes = serve.ok("flow_frames", addr=paused["frame_addr"])["ticks"]
    first = paused["first_frame"]
    out = []
    for k, tick in enumerate(passes):
        screen = serve.ok("flow_screen", tick=tick, pixels=True, max_width=64)
        assert screen["frame"] == first + k               # the frame of each pass
        out.append((first + k, screen))
    return out


def check_captures(screens: list[tuple[int, dict]], max_lag: int, fps: int) -> set[int]:
    tags: list[int] = []
    wrong: dict[int, int] = {}
    for frame, screen in screens:
        if screen["kind"] != "capture":
            assert screen["reason"]
            continue
        assert screen["capture_frame"] <= frame and screen["lag"] == frame - screen["capture_frame"]
        assert screen["lag"] <= max_lag
        if not tags or tags[-1] != screen["capture_frame"]:
            tags.append(screen["capture_frame"])
            shown = shown_frame(screen)
            if shown is None and screen["capture_frame"] <= 2:
                continue                                  # the new window, not painted yet
            if shown != screen["capture_frame"]:
                wrong[screen["capture_frame"]] = shown
    assert tags == sorted(set(tags))                      # in order, each frame once
    # The capture shows its frame or a neighbour. An image can take some 20 ms to arrive, which
    # is up to three frames at 144 fps (docs/timeflow/MEDICAO6.md, "Na FX6b").
    close = max(1, 20 * fps // 1000 + 1)
    far = [tag for tag, shown in wrong.items() if shown is None or abs(shown - tag) > close]
    assert len(far) <= max(1, len(tags) // 20), (wrong, len(tags))
    assert len(wrong) <= len(tags) // 2, (wrong, len(tags))
    return set(tags)


def test_program_faster_than_the_rate(gui, display_on, method):
    _, program = gui
    serve = Serve()
    try:
        got = record(program, 144, 30, 2.5, serve)
        live, paused = got["live"], got["paused"]
        assert live["capture"]["shown_width"] == 160 and live["capture"]["width"] == 320
        assert live["capture_method"] == method
        assert live["capture_failures"] == 0 and live["captures"] == live["captures_taken"]
        assert 30 <= live["captures_taken"] <= 30 * live["seconds"] + 2
        assert live["frames"] > 2 * live["captures_taken"]   # faster: frames between captures
        screens = screens_by_pass(serve, paused)
        tags = check_captures(screens, max_lag=3 * 144 // 30, fps=144)
        assert len(tags) >= live["captures_taken"] - 2
        assert any(s["kind"] == "capture" and s["lag"] > 0 for _, s in screens)
        serve.ok("flow_x64_stop")
    finally:
        serve.close()


def test_program_slower_than_the_rate(gui, display_on, method):
    _, program = gui
    serve = Serve()
    try:
        got = record(program, 10, 60, 3.0, serve)
        live, paused = got["live"], got["paused"]
        assert live["capture_failures"] == 0
        assert live["captures_taken"] <= live["frames"]     # at most one capture per frame
        if method == "stream":                              # Windows gives every frame painted
            assert live["captures_taken"] >= live["frames"] * 3 // 4
        else:                                               # asking takes about a frame each time
            assert live["captures_skipped"] > 0             # the rest had no new frame
            assert live["captures_taken"] >= live["frames"] // 3
        screens = screens_by_pass(serve, paused)
        tags = check_captures(screens, max_lag=3, fps=10)
        assert len(tags) == serve.ok("flow_status")["captures"]
        serve.ok("flow_x64_stop")
    finally:
        serve.close()


def test_captures_follow_the_size_of_the_window(gui, monkeypatch):
    """FX6b: the stream's images have a fixed size; a window that changes it gets new ones."""
    _, program = gui
    monkeypatch.setenv("ASMDBG_TF_CAPTURE", "stream")
    user = ctypes.WinDLL("user32")
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(program), args=["60", "0"], ring_mb=64,
                           screen=60)
        time.sleep(1.0)
        first = serve.ok("flow_x64_live")
        assert (first["capture"]["width"], first["capture"]["height"]) == (320, 240)
        found: list[int] = []

        @ctypes.WINFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
        def look(window, _):
            owner = ctypes.c_ulong()
            user.GetWindowThreadProcessId(ctypes.c_void_p(window), ctypes.byref(owner))
            if owner.value == started["pid"] and user.IsWindowVisible(ctypes.c_void_p(window)):
                found.append(window)
            return 1

        user.EnumWindows(look, None)
        assert len(found) == 1
        no_move_no_order_no_focus = 0x0002 | 0x0004 | 0x0010
        assert user.SetWindowPos(ctypes.c_void_p(found[0]), None, 0, 0, 700, 500,
                                 no_move_no_order_no_focus)
        time.sleep(0.6)
        live = serve.ok("flow_x64_live")
        assert live["capture_method"] == "stream" and live["capture_failures"] == 0
        assert live["captures_taken"] > first["captures_taken"] + 10
        width, height = live["capture"]["width"], live["capture"]["height"]
        assert 600 < width < 700 and 400 < height < 500
        pixels = base64.b64decode(live["capture"]["bgra"])
        corners = [0, width - 1, (height // 2) * width, (height // 2) * width + width - 1]
        assert all(pixels[4 * at] == 128 for at in corners)     # only the client area, all of it
        serve.ok("flow_x64_stop")
    finally:
        serve.close()


def test_changing_the_frame_marker_keeps_the_captures(gui, tmp_path):
    """FX4d: the frame marker of a recording can change after it (flow_set_frame); the
    captures stay numbered by the marker they were taken with, so the screen of any tick
    stays the same; going back to the recorded marker gets its numbering back; with save the
    open .tflow is written again and opens with the marker chosen."""
    root, program = gui
    source = root / "src" / "frames.asm"
    serve = Serve()
    try:
        record(program, 30, 30, 1.5, serve)
        running = serve.call("flow_set_frame", file=str(source), line=line_of(source, "call pump_messages"))
        assert not running["ok"] and "ainda roda" in running["error"]
        serve.ok("flow_x64_stop")
        status = serve.ok("flow_status")
        old = serve.ok("flow_frames", addr=status["frame_addr"])["ticks"]
        before = [serve.ok("flow_screen", tick=t).get("ms") for t in old]
        assert status["captures"] > 5 and any(ms is not None for ms in before)
        changed = serve.ok("flow_set_frame", file=str(source), line=line_of(source, "call pump_messages"))
        assert changed["frame_addr"] != status["frame_addr"] and changed["first_frame"] == 1
        assert changed["frames"] == len(old) and changed["saved"] is None   # one per frame too
        assert [serve.ok("flow_screen", tick=t).get("ms") for t in old] == before
        saved = tmp_path / "gui.tflow"
        serve.ok("flow_save", path=str(saved))
    finally:
        serve.close()
    serve = Serve()
    try:
        serve.ok("flow_open", path=str(saved))
        # a label's line: the instruction under it (as `asmdbg timeflow build --frame` does)
        back = serve.ok("flow_set_frame", file=str(source), line=line_of(source, ".frame:"), save=True)
        assert back["frame_addr"] == status["frame_addr"] and Path(back["saved"]) == saved
        assert back["first_frame"] == status["first_frame"]
        assert not saved.with_name(saved.name + ".part").exists()
    finally:
        serve.close()
    serve = Serve()
    try:
        reopened = serve.ok("flow_open", path=str(saved))
        assert reopened["frame_addr"] == status["frame_addr"]
        assert reopened["first_frame"] == status["first_frame"]
        assert [serve.ok("flow_screen", tick=t).get("ms") for t in old] == before
        # the other marker, saved: the file keeps the captures' marker beside it
        other = serve.ok("flow_set_frame", file=str(source), line=line_of(source, "call pump_messages"),
                         save=True)
        assert other["first_frame"] == 1
    finally:
        serve.close()
    serve = Serve()
    try:
        reopened = serve.ok("flow_open", path=str(saved))
        assert reopened["frame_addr"] == other["frame_addr"] and reopened["first_frame"] == 1
        screens = [serve.ok("flow_screen", tick=t) for t in old]
        assert [s.get("ms") for s in screens] == before
        new = serve.ok("flow_frames", addr=other["frame_addr"])["ticks"]
        assert [s["frame"] for s in screens] == [sum(1 for n in new if n <= t) for t in old]
    finally:
        serve.close()


def test_saved_screens_open_elsewhere(gui, tmp_path):
    root, program = gui
    serve = Serve()
    try:
        record(program, 60, 30, 1.5, serve)
        mark = serve.ok("flow_x64_mark", label="aqui")
        assert mark["pending"] == 1
        serve.ok("flow_x64_resume")
        time.sleep(0.5)
        stopped = serve.ok("flow_x64_stop")
        assert "read" in stopped
        status = serve.ok("flow_status")
        marks = serve.ok("flow_marks")["marks"]
        assert [m["label"] for m in marks] == ["aqui"]
        passes = serve.ok("flow_frames", addr=status["frame_addr"])["ticks"]
        assert marks[0]["tick"] == passes[mark["frame"] - status["first_frame"]]
        ticks = passes[::7]
        before = [serve.ok("flow_screen", tick=t, pixels=True) for t in ticks]
        at = serve.ok("flow_at", tick=passes[len(passes) // 2], around=2)
        assert at["function"] == "run_frames" and at["label"] == "run_frames.frame"
        loops = serve.ok("flow_loops")
        assert loops["suggested"] == status["frame_addr"]
        saved = serve.ok("flow_save", path=str(tmp_path / "gui.tflow"))["path"]
    finally:
        serve.close()
    elsewhere = tmp_path / "outra" / "copia.tflow"
    elsewhere.parent.mkdir()
    shutil.move(saved, elsewhere)
    shutil.rmtree(root / "build-timeflow")
    other = Serve()
    try:
        opened = other.ok("flow_open", path=str(elsewhere))
        assert opened["machine"] == "x64"
        for key in ("frame_addr", "first_frame", "captures", "now_tick", "base_tick"):
            assert opened[key] == status[key], key
        assert [m["label"] for m in other.ok("flow_marks")["marks"]] == ["aqui"]
        assert [other.ok("flow_screen", tick=t, pixels=True) for t in ticks] == before
        assert other.ok("flow_at", tick=passes[len(passes) // 2], around=2) == at
    finally:
        other.close()


def test_console_program_shows_data(console):
    serve = Serve()
    try:
        started = serve.ok("flow_x64_start", program=str(console), ring_mb=64, screen=30)
        time.sleep(0.6)
        live = serve.ok("flow_x64_live")
        assert live["captures"] == 0 and "capture" not in live      # no window of its own
        paused = serve.ok("flow_x64_pause")
        assert started["screen"] == 30 and paused["captures"] == 0
        tick = paused["now_tick"] - 50
        screen = serve.ok("flow_screen", tick=tick, pixels=True)
        assert screen["kind"] == "none" and screen["reason"] == "sem capturas da janela"
        # The data panel: the writes around the tick, each with its instruction's place.
        writes = serve.ok("flow_writes", **{"from": tick - 200, "to": tick + 200, "limit": 100})
        assert writes["writes"] and all(w["src"].startswith("main.asm:") for w in writes["writes"]
                                        if w["origin"] == "program")
        # what the pause found changed outside the recording (the other thread): no place
        assert all(w["origin"] in ("program", "outside") for w in writes["writes"])
        assert all(not w["src"] for w in writes["writes"] if w["origin"] == "outside")
        names = {s["name"] for s in serve.ok("flow_symbols")["symbols"]}
        assert {"counter", "total", "main", "main.frame"} <= names
        serve.ok("flow_x64_stop")
    finally:
        serve.close()


def test_suggested_frame_marker(gui):
    root, _ = gui
    serve = Serve()
    try:
        serve.ok("open", folder=str(root))
        suggestion = serve.ok("flow_x64_suggest")
        source = root / "src" / "frames.asm"
        assert Path(suggestion["file"]) == source
        assert suggestion["line"] == line_of(source, ".frame:")
        assert suggestion["label"] == "run_frames.frame" and suggestion["shows"] is None
    finally:
        serve.close()
