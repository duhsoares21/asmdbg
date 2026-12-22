"""TimeFlow, phase FX1c: the questions the TimeFlow window moves with, through `serve`.

flow_at (the instruction of a tick, its function and the runs around it), flow_loops (the
loops the program ran: the frame marker is chosen from them) and flow_changes (every change
of a value). The oracle is the real execution: the same program stepped one instruction at a
time by the debugger, and flow_value at every tick. The answers are the same after the
recording is saved and opened again (they go through the index of the recording).

Skipped without the asmdbg toolchain (NASM).
"""
from __future__ import annotations

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import NASM, exchange, pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow import make_project, ok

TICKS = 31          # 1 + 4 * 7 + 2 instructions (see PROGRAM in test_core_timeflow)


def recorded(root, extra: list[dict], save: str | None = None) -> dict:
    requests = [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 4}},
        {"id": 4, "cmd": "cont"},
    ]
    if save:
        requests += [{"id": 5, "cmd": "flow_save", "args": {"path": save}},
                     {"id": 6, "cmd": "flow_open", "args": {"path": save}}]
    answers, _ = exchange("c", requests + extra)
    assert ok(answers[4])["exited"]
    return answers


def stepped_lines(root) -> list[int]:
    """The source line of the instruction at each tick, seen by stepping the real program."""
    requests = [{"id": 1, "cmd": "open", "args": {"folder": str(root)}},
                {"id": 2, "cmd": "start"}]
    requests += [{"id": 10 + n, "cmd": "stepi"} for n in range(TICKS - 1)]
    answers, _ = exchange("c", requests)
    states = [ok(answers[2])] + [ok(answers[10 + n]) for n in range(TICKS - 1)]
    return [s["state"]["location"]["line"] for s in states]


def test_at_follows_the_real_execution(tmp_path):
    root, _ = make_project(tmp_path)
    lines = stepped_lines(root)
    assert lines[:4] == [3, 5, 10, 11]
    questions = [{"id": 100 + t, "cmd": "flow_at", "args": {"tick": t, "around": 2}}
                 for t in range(TICKS + 1)]
    questions.append({"id": 900, "cmd": "flow_runs", "args": {"limit": 0}})
    for save in (None, str(tmp_path / "rec.tflow")):
        answers = recorded(root, questions, save)
        runs = ok(answers[900])["runs"]
        for t in range(TICKS):
            at = ok(answers[100 + t])
            assert at["line"] == lines[t] and not at["end"], t
            near = at["runs"]
            current = near[at["current"]]
            assert current["tick"] <= t < current["tick"] + current["count"]
            k = runs.index({key: current[key] for key in runs[0]})
            assert at["run_index"] == k
            assert [{key: r[key] for key in runs[0]} for r in near] == runs[max(0, k - 2):k + 3]
        assert ok(answers[100])["function"] == "start"
        assert ok(answers[102])["function"] == "bump"      # tick 2 = first instruction of bump
        assert ok(answers[101])["label"] == "again"
        end = ok(answers[100 + TICKS])
        assert end["end"] and end["current"] is None and end["addr"] is None
        assert [r["tick"] for r in end["runs"]] == [r["tick"] for r in runs[-3:]]


def test_loops_suggest_the_loop_that_ran(tmp_path):
    root, _ = make_project(tmp_path)
    answers = recorded(root, [
        {"id": 10, "cmd": "flow_loops"},
        {"id": 11, "cmd": "flow_frames", "args": {"symbol": "again"}},
        {"id": 12, "cmd": "flow_symbols"},
    ])
    loops = ok(answers[10])
    again = next(s["addr"] for s in ok(answers[12])["symbols"] if s["name"] == "again")
    # `call bump` and `ret` jump back too, but they are not loops: only `loop again` is
    assert [(lp["addr"], lp["back_jumps"], lp["line"]) for lp in loops["loops"]] == [(again, 3, 5)]
    assert loops["suggested"] == again
    assert ok(answers[11])["ticks"] == [1, 8, 15, 22]


def test_changes_are_the_ticks_where_the_value_changed(tmp_path):
    root, _ = make_project(tmp_path)
    values = [{"id": 100 + t, "cmd": "flow_value", "args": {"symbol": "total", "tick": t}}
              for t in range(TICKS + 1)]
    for save in (None, str(tmp_path / "rec.tflow")):
        answers = recorded(root, values + [
            {"id": 10, "cmd": "flow_changes", "args": {"symbol": "total"}},
            {"id": 11, "cmd": "flow_changes", "args": {"symbol": "total", "limit": 2}},
            {"id": 12, "cmd": "flow_changes", "args": {"symbol": "total", "from": 12, "to": 20}},
            {"id": 13, "cmd": "flow_changes", "args": {"symbol": "calls"}},
        ], save)
        hexes = [ok(answers[100 + t])["hex"] for t in range(TICKS + 1)]
        expected = [(t, hexes[t + 1]) for t in range(TICKS) if hexes[t] != hexes[t + 1]]
        changes = ok(answers[10])
        assert [(c["tick"], c["hex"]) for c in changes["changes"]] == expected
        assert [c["hex"] for c in changes["changes"]] == ["0400", "0700", "0900", "0a00"]
        assert all(c["text"] == "mov [total], ax" and c["origin"] == "program"
                   for c in changes["changes"])
        assert not changes["truncated"]
        few = ok(answers[11])
        assert few["truncated"] and len(few["changes"]) == 2
        assert [c["tick"] for c in ok(answers[12])["changes"]] == [t for t, _ in expected
                                                                    if 12 <= t < 20]
        assert [c["hex"] for c in ok(answers[13])["changes"]] == ["01", "02", "03", "04"]


def test_errors(tmp_path):
    root, _ = make_project(tmp_path)
    answers = recorded(root, [
        {"id": 10, "cmd": "flow_at", "args": {"tick": 999}},
        {"id": 11, "cmd": "flow_at", "args": {"around": 501}},
        {"id": 12, "cmd": "flow_changes", "args": {"symbol": "nada"}},
        {"id": 13, "cmd": "flow_at"},
    ])
    assert answers[10]["error"] == "tick 999 fora da gravacao (de 0 a 31)"
    assert answers[11]["error"] == "'around' invalido: de 0 a 500"
    assert answers[12]["error"] == "simbolo nada nao encontrado"
    assert ok(answers[13])["end"] is True
