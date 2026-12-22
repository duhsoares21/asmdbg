"""TimeFlow, phase FX2: comparing two stretches of a DOS recording (A x B) through `serve`.

The program is examples/restartdemo: two rounds of a small "game" where a counter is only
reset once, at the start of the program, so the second round starts with the value the first
one left and skips the loop that gives the ball its speed. Criterion of the phase: TimeFlow
points to the variable, its two values and the last write.

The oracle for the values is the real execution: the same program stopped by a breakpoint at
the line that reads the counter, with the counter read from the live machine at each stop.
The lines only one stretch executed are checked against flow_hits of each stretch. Everything
after the recording is asked from the saved file with the project deleted (TimeFlow alone).

Skipped without the asmdbg toolchain (NASM).
"""
from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import NASM, exchange, pytestmark  # noqa: F401 - same skip
from tests.test_core_timeflow import ok

REPO = Path(__file__).resolve().parents[1]
EXAMPLE = REPO / "examples" / "restartdemo"


def line_of(source: Path, text: str) -> int:
    lines = source.read_text(encoding="utf-8").splitlines()
    found = [n for n, line in enumerate(lines, 1) if line.strip().startswith(text)]
    assert found, text
    return found[0]                     # the first one: setup_balls comes before play_round


def build_example(tmp_path: Path) -> tuple[Path, Path]:
    root = tmp_path / "restartdemo"
    shutil.copytree(EXAMPLE, root, ignore=shutil.ignore_patterns("build"))
    (root / "build").mkdir()
    source = root / "src" / "main.asm"
    subprocess.run([str(NASM), "-f", "bin", "-o", str(root / "build" / "restartdemo.com"),
                    str(source)], check=True)
    return root, source


def live_counter_at_reads(root: Path, source: Path) -> list[str]:
    """ball_counter each time the real program reaches `cmp [ball_counter], ax`."""
    line = line_of(source, "cmp [ball_counter], ax")
    requests = [{"id": 1, "cmd": "open", "args": {"folder": str(root)}},
                {"id": 2, "cmd": "start"},
                {"id": 3, "cmd": "break_set", "args": {"file": str(source), "line": line}}]
    for n in range(4):
        requests += [{"id": 10 + 2 * n, "cmd": "cont"},
                     {"id": 11 + 2 * n, "cmd": "symbol", "args": {"name": "ball_counter"}}]
    answers, _ = exchange("c", requests)
    values = []
    for n in range(4):
        stop = ok(answers[10 + 2 * n])
        if stop.get("exited"):
            break
        values.append(ok(answers[11 + 2 * n])["hex"][:4])
    return values


def record(root: Path, tflow: Path) -> dict:
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 8}},
        {"id": 4, "cmd": "cont"},
        {"id": 5, "cmd": "flow_compare_at", "args": {"side": "a", "tick": 0}},
        {"id": 6, "cmd": "flow_save", "args": {"path": str(tflow)}},
    ])
    assert ok(answers[4])["exited"]
    assert answers[5]["error"] == "nenhuma comparacao desta gravacao: use flow_compare"
    ok(answers[6])
    return answers


def ask(tflow: Path, requests: list[dict]) -> dict:
    answers, _ = exchange("c", [{"id": 1, "cmd": "flow_open", "args": {"path": str(tflow)}}]
                          + requests)
    ok(answers[1])
    return answers


def hits_by_line(answer: dict) -> dict[int, int]:
    return {h["line"]: h["count"] for h in ok(answer)["lines"]}


def test_compare_points_to_the_variable_its_values_and_last_write(tmp_path):
    root, source = build_example(tmp_path)
    live = live_counter_at_reads(root, source)
    # A reads it twice (0, then 1 after the loop body), B once (1): the defect
    assert live == ["0000", "0100", "0100"]
    lines = {text: line_of(source, text) for text in (
        "cmp [ball_counter], ax", "mov word [ball_counter], 0  ; zerado",
        "play_round:", "mov bx, [ball_counter]", "jmp .count_ball")}
    tflow = tmp_path / "rec.tflow"
    record(root, tflow)
    shutil.rmtree(root)                 # from here on, only the file

    answers = ask(tflow, [{"id": 2, "cmd": "flow_segments"}])
    segments = ok(answers[2])
    assert segments["candidates"][0]["function"] == "setup_round"
    assert segments["candidates"][0]["entries"] == 2
    suggested = segments["suggested"]

    answers = ask(tflow, [{"id": 2, "cmd": "flow_segments", "args": {"addr": suggested}}])
    stretches = ok(answers[2])
    assert stretches["function"] == "setup_round" and len(stretches["segments"]) == 2
    a, b = stretches["segments"]
    assert a["to"] == b["from"]

    answers = ask(tflow, [
        {"id": 2, "cmd": "flow_compare", "args": {"a": a, "b": b}},
        {"id": 3, "cmd": "flow_hits", "args": a},
        {"id": 4, "cmd": "flow_hits", "args": b},
    ])
    compare = ok(answers[2])
    assert not compare["truncated"]
    assert [d["symbol"] for d in compare["divergences"]] == ["ball_counter"]
    divergence = compare["divergences"][0]
    assert divergence["line"] == lines["cmp [ball_counter], ax"]
    assert divergence["function"] == "setup_balls"
    assert {"index", "condition"} <= set(divergence["uses"])
    # the two values are those of the real execution, A at its first read, B at its first
    assert divergence["a"]["hex"] == live[0] and divergence["b"]["hex"] == live[2]
    assert not divergence["a"]["written"] and not divergence["b"]["written"]
    last_a = divergence["a"]["last_write"]
    last_b = divergence["b"]["last_write"]
    assert (last_a["line"], last_a["origin"]) == (lines["mov word [ball_counter], 0  ; zerado"],
                                                  "program")
    assert last_b["text"] == "inc word [ball_counter]" and last_b["origin"] == "program"
    assert last_b["line"] > lines["play_round:"]    # the frame loop of the round before B
    assert last_b["tick"] < b["from"]
    # what only A executed after it: the loop body, which gives the ball its speed
    only = compare["only"][divergence["only"]]
    assert only["side"] == "a" and only["function"] == "setup_balls"
    assert only["line"] == lines["mov bx, [ball_counter]"]
    assert {"symbol": "ball_speed", "addr": only["writes"][0]["addr"], "hex": "0300"} \
        in only["writes"]
    # differences without risk are kept, not reported
    hidden = {h["symbol"] for h in compare["hidden"]}
    assert {"ball_speed", "ball_x", "round"} <= hidden and "ball_counter" not in hidden
    # one-sided stretches agree with the lines each stretch executed
    hits_a, hits_b = hits_by_line(answers[3]), hits_by_line(answers[4])
    only_a = {n for n, c in hits_a.items() if c and not hits_b.get(n)}
    only_b = {n for n, c in hits_b.items() if c and not hits_a.get(n)}
    body = set(range(lines["mov bx, [ball_counter]"], lines["jmp .count_ball"] + 1))
    assert body <= only_a
    assert all(o["line"] in (only_a if o["side"] == "a" else only_b) for o in compare["only"])
    assert compare["only_count"] == len(compare["only"])

    answers = ask(tflow, [
        {"id": 2, "cmd": "flow_compare", "args": {"a": a, "b": b}},
        {"id": 3, "cmd": "flow_compare_at", "args": {"side": "a", "tick": divergence["a"]["tick"],
                                                     "around": 3}},
        {"id": 4, "cmd": "flow_compare_at", "args": {"side": "a", "tick": only["from"]}},
        {"id": 5, "cmd": "flow_compare_at", "args": {"side": "b", "tick": divergence["b"]["tick"]}},
        {"id": 6, "cmd": "flow_value", "args": {"symbol": "ball_counter",
                                                "tick": divergence["a"]["tick"]}},
        {"id": 7, "cmd": "flow_value", "args": {"symbol": "ball_counter",
                                                "tick": divergence["b"]["tick"]}},
        {"id": 8, "cmd": "flow_last_write", "args": {"symbol": "ball_counter",
                                                     "tick": divergence["b"]["tick"]}},
    ])
    at = ok(answers[3])
    assert at["other_tick"] == divergence["b"]["tick"]
    current = at["columns"][at["current"]]
    assert current["a"]["start"] == current["b"]["start"]
    assert at["current"] == at["column"] == 1 and len(at["columns"]) == 1 + 1 + 3
    in_body = ok(answers[4])
    body_column = in_body["columns"][in_body["current"]]
    assert body_column["b"] is None and body_column["a"]["line"] == only["line"]
    assert in_body["other_tick"] < b["to"] and in_body["other_tick"] >= b["from"]
    assert ok(answers[5])["other_tick"] == divergence["a"]["tick"]
    assert ok(answers[6])["hex"] == divergence["a"]["hex"]
    assert ok(answers[7])["hex"] == divergence["b"]["hex"]
    assert ok(answers[8])["tick"] == last_b["tick"]


def test_marks_are_saved_with_the_recording(tmp_path):
    root, _ = build_example(tmp_path)
    tflow = tmp_path / "rec.tflow"
    record(root, tflow)
    marked = tmp_path / "marked.tflow"
    answers = ask(tflow, [
        {"id": 2, "cmd": "flow_marks"},
        {"id": 3, "cmd": "flow_mark", "args": {"tick": 500, "label": "perdeu"}},
        {"id": 4, "cmd": "flow_mark", "args": {"tick": 20}},
        {"id": 5, "cmd": "flow_mark", "args": {"tick": 500, "label": "reiniciou"}},
        {"id": 6, "cmd": "flow_save", "args": {"path": str(marked)}},
        {"id": 7, "cmd": "flow_mark", "args": {"tick": 999999}},
    ])
    assert ok(answers[2])["marks"] == []
    expected = [{"tick": 20, "label": ""}, {"tick": 500, "label": "reiniciou"}]
    assert ok(answers[5])["marks"] == expected
    assert answers[7]["error"].startswith("tick 999999 fora da gravacao")
    answers = ask(marked, [
        {"id": 2, "cmd": "flow_marks"},
        {"id": 3, "cmd": "flow_unmark", "args": {"tick": 20}},
        {"id": 4, "cmd": "flow_unmark", "args": {"tick": 21}},
    ])
    assert ok(answers[2])["marks"] == expected
    assert ok(answers[3]) == {"marks": expected[1:], "removed": True}
    assert ok(answers[4])["removed"] is False


def test_compare_errors(tmp_path):
    root, _ = build_example(tmp_path)
    tflow = tmp_path / "rec.tflow"
    record(root, tflow)
    answers = ask(tflow, [
        {"id": 2, "cmd": "flow_compare", "args": {"a": {"from": 10, "to": 5},
                                                  "b": {"from": 0, "to": 9}}},
        {"id": 3, "cmd": "flow_compare", "args": {"a": {"from": 0, "to": 9}}},
        {"id": 4, "cmd": "flow_compare", "args": {"a": {"from": 0, "to": 9},
                                                  "b": {"from": 9, "to": 20}}},
        {"id": 5, "cmd": "flow_compare_at", "args": {"side": "c", "tick": 3}},
        {"id": 6, "cmd": "flow_segments", "args": {"symbol": "nada"}},
    ])
    assert answers[2]["error"].startswith("trecho a invalido: de 10 a 5")
    assert answers[3]["error"] == "'b' deve ser {from, to}"
    ok(answers[4])
    assert answers[5]["error"] == "'side' deve ser \"a\" ou \"b\""
    assert answers[6]["error"] == "simbolo nada nao encontrado"
