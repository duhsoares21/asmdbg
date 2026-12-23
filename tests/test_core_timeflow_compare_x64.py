"""TimeFlow, phase FX3c1: A x B and the divergence report on an x86-64 recording, through `serve`.

examples/restartdemo64 is the x86-64 twin of examples/restartdemo: a console program that plays
two rounds by itself; ball_counter is only zeroed at the start, the frame loop leaves it at
total_balls, and in the second round setup_balls gives no speed to the ball. hud.asm has a
ball_counter of its own (not global): two variables with one name, which the recording must
keep apart (ball_counter@main, ball_counter@hud).

The oracle is the program itself: each round prints the value of ball_counter that
setup_balls is about to read and where the ball ended. The recording is made by flow_x64_start
(the program ends at once: the runtime waits for asmdbg to open its memory first), compared,
saved, and opened again with the project and the executable deleted.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import re
import shutil
import struct
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import ASMDBG, Serve, line_of

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "restartdemo64"
REPORT = re.compile(r"rodada (\d+): ball_counter = (\d+) na entrada de setup_balls; "
                    r"a bola terminou em x = (\d+)")


@pytest.fixture(scope="module")
def built(tmp_path_factory, built_core) -> tuple[Path, Path]:  # noqa: F811
    root = tmp_path_factory.mktemp("rd64") / "restartdemo64"
    shutil.copytree(EXAMPLE, root)
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root)], capture_output=True,
                            text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    program = Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))
    return root, program


def hex32(value: int) -> str:
    return struct.pack("<I", value).hex()


def record(serve: Serve, program: Path) -> dict:
    started = serve.ok("flow_x64_start", program=str(program), ring_mb=8)
    serve.ok("flow_x64_pause", timeout_ms=10000)     # waits for the end and reads the recording
    return started


def compare(serve: Serve) -> tuple[dict, dict]:
    candidates = serve.ok("flow_segments")
    stretches = serve.ok("flow_segments", addr=candidates["suggested"])
    a, b = stretches["segments"]
    return stretches, serve.ok("flow_compare", a=a, b=b)


def test_facts_name_the_unit_variable(built):
    """Each unit's facts go to its own ball_counter, at the right lines."""
    root, program = built
    serve = Serve()
    try:
        record(serve, program)
        facts = serve.ok("flow_facts")["facts"]
    finally:
        serve.close()
    by_symbol: dict[str, set[str]] = {}
    for fact in facts:
        by_symbol.setdefault(fact["symbol"], set()).add(Path(fact["file"]).name)
    assert by_symbol["ball_counter@main"] == {"main.asm"}
    assert by_symbol["ball_counter@hud"] == {"hud.asm"}
    hud = root / "src" / "hud.asm"
    condition = [f for f in facts if f["symbol"] == "ball_counter@hud" and "condition" in f["flags"]]
    assert [f["line"] for f in condition] == [line_of(hud, "cmp eax, HUD_BALLS")]


def test_restart_bug_is_found_in_an_x64_recording(built, tmp_path):
    root, program = built
    source = root / "src" / "main.asm"
    run = subprocess.run([str(program)], capture_output=True, text=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    rounds = [tuple(map(int, m.groups())) for m in REPORT.finditer(run.stdout)]
    assert rounds == [(1, 0, 56), (2, 1, 20)], run.stdout    # the ball only moves in round 1

    serve = Serve()
    try:
        started = record(serve, program)
        assert started["facts"] > 0 and not started["has_frame"]
        names = {s["name"] for s in serve.ok("flow_symbols")["symbols"]}
        assert {"ball_counter@main", "ball_counter@hud"} <= names and "ball_counter" not in names
        # two variables, two values: main's ends at total_balls, the HUD's at its 3 balls
        end = serve.ok("flow_status")["now_tick"]
        assert serve.ok("flow_value", symbol="ball_counter@main", tick=end)["hex"] == hex32(1)
        assert serve.ok("flow_value", symbol="ball_counter@hud", tick=end)["hex"] == hex32(3)

        stretches, result = compare(serve)
        assert stretches["function"] == "setup_round" and len(stretches["segments"]) == 2
        assert [d["symbol"] for d in result["divergences"]] == ["ball_counter@main"]
        div = result["divergences"][0]
        assert div["function"] == "setup_balls"
        assert div["text"] == "cmp [ball_counter], eax"
        assert {"index", "condition"} <= set(div["uses"])
        # the values setup_balls read are the ones the program printed
        assert (div["a"]["hex"], div["b"]["hex"]) == (hex32(rounds[0][1]), hex32(rounds[1][1]))
        for side in ("a", "b"):
            assert not div[side]["written"]
            value = serve.ok("flow_value", symbol="ball_counter@main", tick=div[side]["tick"])
            assert value["hex"] == div[side]["hex"]
            last = serve.ok("flow_last_write", symbol="ball_counter@main", tick=div[side]["tick"])
            assert last["found"] and last["tick"] == div[side]["last_write"]["tick"]
        assert div["a"]["last_write"]["line"] == line_of(source, "mov dword [ball_counter], 0 ;")
        b_write = div["b"]["last_write"]
        assert b_write["text"] == "inc dword [ball_counter]"
        assert b_write["tick"] < stretches["segments"][1]["from"]     # before B: inherited
        only = result["only"][div["only"]]
        assert only["side"] == "a" and only["function"] == "setup_balls"
        speed = next(w for w in only["writes"] if w["symbol"] == "ball_speed")
        assert speed["hex"].startswith(hex32(3))
        assert "ball_counter@hud" not in {h["symbol"] for h in result["hidden"]}
        tflow = tmp_path / "restart64.tflow"
        serve.ok("flow_save", path=str(tflow))
    finally:
        serve.close()

    moved = tmp_path / "elsewhere" / "gravacao.tflow"
    moved.parent.mkdir()
    shutil.move(tflow, moved)
    shutil.rmtree(root)                 # project, sources and the executable are gone
    serve = Serve()
    try:
        serve.ok("flow_open", path=str(moved))
        stretches_again, again = compare(serve)
        assert stretches_again == stretches
        assert again == result
    finally:
        serve.close()


def test_facts_without_asmdbg_toml(tmp_path, built_core):  # noqa: F811
    """Phase FX3c2: a project with no asmdbg.toml is read by autodetect, which used to take the
    instrumented copies in build-timeflow/ (*.tf.asm) as more units: every place then had two
    owners and almost no instruction got its facts (no divergence in a real game)."""
    root = tmp_path / "restartdemo64"
    shutil.copytree(EXAMPLE, root)
    (root / "asmdbg.toml").unlink()
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root)], capture_output=True,
                            text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    assert list((root / "build-timeflow").rglob("*.tf.asm"))
    program = Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))
    serve = Serve()
    try:
        record(serve, program)
        facts = serve.ok("flow_facts")["facts"]
        assert all("build-timeflow" not in fact["file"] for fact in facts)
        source = root / "src" / "main.asm"
        cmp_line = line_of(source, "cmp [ball_counter], eax")
        assert any(f["symbol"] == "ball_counter@main" and f["line"] == cmp_line for f in facts)
        _, compared = compare(serve)
        assert [d["symbol"] for d in compared["divergences"]] == ["ball_counter@main"]
    finally:
        serve.close()
