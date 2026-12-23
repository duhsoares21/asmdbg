"""TimeFlow, phase FX4d (core side): how far flow_compare lined up each stretch.

A x B in the window covers the whole recording: inside the part of A and B that the core lined up
the flow shows the two side by side; past it (a stretch cut at the run limit) and outside the
stretches it shows the plain flow. `aligned` says where that part ends; `max_runs` lowers the
limit so the cut can be tested on a short recording (examples/restartlive64, three rounds).
"""
from __future__ import annotations

import shutil
import subprocess
import time
from pathlib import Path

import pytest

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow_x64 import ASMDBG, Serve, line_of

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "restartlive64"


def build_restartlive(root: Path) -> Path:
    """examples/restartlive64 copied to `root` and built for the TimeFlow (marker .frame)."""
    shutil.copytree(EXAMPLE, root)
    source = root / "src" / "main.asm"
    result = subprocess.run([str(ASMDBG), "timeflow", "build", str(root), "--frame",
                             f"{source}:{line_of(source, '.frame:')}"], capture_output=True,
                            text=True, timeout=280)
    assert result.returncode == 0, result.stdout + result.stderr
    return Path(result.stdout.strip().splitlines()[-1].removeprefix("programa: "))


@pytest.fixture(scope="module")
def recorded(tmp_path_factory, built_core):  # noqa: F811
    program = build_restartlive(tmp_path_factory.mktemp("live") / "restartlive64")
    serve = Serve()
    serve.ok("flow_x64_start", program=str(program), args=["3", "5"], ring_mb=8)
    time.sleep(1.5)                     # 36 frames of 5 ms: the program is over
    stopped = serve.ok("flow_x64_stop")
    assert stopped["exited"], stopped
    yield serve
    serve.close()


def test_compare_says_the_whole_stretches_were_aligned(recorded):
    serve = recorded
    suggested = serve.ok("flow_segments")["suggested"]
    segments = serve.ok("flow_segments", addr=suggested)["segments"]
    assert len(segments) == 3           # one pass through setup_round per round
    a, b = segments[:2]
    compare = serve.ok("flow_compare", a=a, b=b)
    assert not compare["truncated"]
    assert compare["aligned"] == {"a": a, "b": b}
    assert [d["symbol"] for d in compare["divergences"]] == ["ball_counter@main"]


def test_a_cut_stretch_is_aligned_up_to_its_last_run(recorded):
    serve = recorded
    suggested = serve.ok("flow_segments")["suggested"]
    a, b, _ = serve.ok("flow_segments", addr=suggested)["segments"]
    compare = serve.ok("flow_compare", a=a, b=b, max_runs=20)
    assert compare["truncated"]
    for name, span in (("a", a), ("b", b)):
        runs = serve.ok("flow_runs", **{"from": span["from"], "to": span["to"], "limit": 20})
        assert runs["truncated"]
        last = runs["runs"][-1]
        aligned = compare["aligned"][name]
        assert aligned["from"] == span["from"]
        assert aligned["to"] == last["tick"] + last["count"] < span["to"]
    inside = serve.ok("flow_compare_at", side="a", tick=compare["aligned"]["a"]["to"] - 1)
    assert inside["current"] is not None
    bad = serve.call("flow_compare", a=a, b=b, max_runs=0)
    assert not bad["ok"] and "max_runs" in bad["error"]
