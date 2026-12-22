"""TimeFlow, phase FX1a: the DOS recording through the `serve` protocol.

Criterion of the phase: on a DOS example, the values the recording rebuilds and the last
write it names match the real execution. The real execution is the same run seen live by
the debugger: a write watchpoint stops after every write to `total`, and at each stop the
test reads the live memory and the writer the watchpoint names. After the program ends, the
recording must give the same bytes and the same writer at each of those ticks.

Skipped without the asmdbg toolchain (NASM).
"""
from __future__ import annotations

import subprocess
from pathlib import Path

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import NASM, exchange, pytestmark  # noqa: F401 - same skip

PROGRAM = """org 100h
start:
    mov cx, 4
again:
    call bump
    loop again
    mov ax, 4C00h
    int 21h
bump:
    mov ax, [total]
    add ax, cx
    mov [total], ax
    inc byte [calls]
    ret
total dw 0
calls db 0
"""


def make_project(tmp_path: Path) -> tuple[Path, Path]:
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "build").mkdir()
    source = root / "src" / "main.asm"
    source.write_text(PROGRAM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    subprocess.run([str(NASM), "-f", "bin", "-o", str(root / "build" / "prog.com"), str(source)],
                   check=True)
    return root, source


def ok(answer: dict) -> dict:
    assert answer is not None and answer["ok"], answer
    return answer["result"]


def test_values_and_last_write_match_the_live_run(tmp_path):
    root, _ = make_project(tmp_path)
    requests = [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 4}},
        {"id": 4, "cmd": "watch", "args": {"symbol": "total", "kind": "write"}},
    ]
    stops = []
    for n in range(5):      # four writes to total, then the end of the program
        base = 10 + n * 10
        requests += [
            {"id": base, "cmd": "cont"},
            {"id": base + 1, "cmd": "flow_status"},
            {"id": base + 2, "cmd": "symbol", "args": {"name": "total"}},
            {"id": base + 3, "cmd": "symbol", "args": {"name": "calls"}},
        ]
        stops.append(base)
    answers, _ = exchange("c", requests)
    live = []
    for base in stops[:4]:
        stop = ok(answers[base])
        assert stop["reason"] == "watchpoint-trigger"
        total = ok(answers[base + 2])
        calls = ok(answers[base + 3])
        live.append({"tick": ok(answers[base + 1])["now_tick"], "total_addr": total["addr"],
                     "total": total["hex"][:4], "calls_addr": calls["addr"],
                     "calls": calls["hex"][:2], "by": stop["watch"]["by"]})
    assert ok(answers[stops[4]])["exited"]
    end = ok(answers[stops[4] + 1])
    assert end["recording"] is False            # the recording ends with the program
    assert [s["total"] for s in live] == ["0400", "0700", "0900", "0a00"]

    questions = [{"id": 1, "cmd": "open", "args": {"folder": str(root)}},
                 {"id": 2, "cmd": "start"},
                 {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 4}},
                 {"id": 4, "cmd": "cont"}]
    for i, seen in enumerate(live):
        base = 100 + i * 10
        questions += [
            {"id": base, "cmd": "flow_value", "args": {"addr": seen["total_addr"], "size": 2,
                                                       "tick": seen["tick"]}},
            {"id": base + 1, "cmd": "flow_value", "args": {"symbol": "calls", "tick": seen["tick"]}},
            {"id": base + 2, "cmd": "flow_last_write", "args": {"symbol": "total",
                                                                "tick": seen["tick"]}},
        ]
    questions.append({"id": 900, "cmd": "flow_value", "args": {"symbol": "total", "tick": 0}})
    questions.append({"id": 901, "cmd": "flow_status"})
    answers, _ = exchange("c", questions)
    assert ok(answers[4])["exited"]
    assert ok(answers[901])["now_tick"] == end["now_tick"]
    for i, seen in enumerate(live):
        base = 100 + i * 10
        assert ok(answers[base])["hex"] == seen["total"]
        assert ok(answers[base + 1])["hex"] == seen["calls"]
        last = ok(answers[base + 2])
        assert last["found"] and last["src"] == seen["by"] and last["origin"] == "program"
        assert last["new_hex"] == seen["total"] and last["tick"] == seen["tick"] - 1
        assert last["text"] == "mov [total], ax"
    assert ok(answers[900])["hex"] == "0000"


def test_runs_hits_frames_and_writes(tmp_path):
    root, source = make_project(tmp_path)
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start"},
        {"id": 4, "cmd": "cont"},
        {"id": 5, "cmd": "flow_status"},
        {"id": 6, "cmd": "flow_runs", "args": {"limit": 0}},
        {"id": 7, "cmd": "flow_hits"},
        {"id": 8, "cmd": "flow_frames", "args": {"file": str(source), "line": 10}},
        {"id": 9, "cmd": "flow_frames", "args": {"symbol": "bump"}},
        {"id": 10, "cmd": "flow_writes", "args": {"limit": 2}},
        {"id": 11, "cmd": "flow_writes", "args": {"limit": 0}},
        {"id": 12, "cmd": "flow_hits", "args": {"from": 0, "to": 9}},
    ])
    status = ok(answers[5])
    now = status["now_tick"]
    assert status["base_tick"] == 0 and status["dropped_runs"] == 0 and status["ring"] == 64 << 20
    runs = ok(answers[6])
    assert not runs["truncated"]
    assert sum(r["count"] for r in runs["runs"]) == now == 31     # 1 + 4 * 7 + 2
    assert [r["tick"] for r in runs["runs"]] == sorted(r["tick"] for r in runs["runs"])
    hits = {h["line"]: h["count"] for h in ok(answers[7])["lines"]}
    assert hits == {3: 1, 5: 4, 6: 4, 7: 1, 8: 1, 10: 4, 11: 4, 12: 4, 13: 4, 14: 4}
    frames = ok(answers[8])["ticks"]
    assert frames == [2, 9, 16, 23] and ok(answers[9])["ticks"] == frames
    some = ok(answers[10])
    assert some["truncated"] and len(some["writes"]) == 2
    first = some["writes"][0]
    assert first["src"] == "main.asm:5" and first["origin"] == "program"    # call pushes
    writes = ok(answers[11])["writes"]
    assert {w["src"] for w in writes} == {"main.asm:5", "main.asm:12", "main.asm:13"}
    assert {h["line"]: h["count"] for h in ok(answers[12])["lines"]} == {
        3: 1, 5: 2, 6: 1, 10: 1, 11: 1, 12: 1, 13: 1, 14: 1}


def test_errors(tmp_path):
    root, _ = make_project(tmp_path)
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "flow_status"},
        {"id": 3, "cmd": "start"},
        {"id": 4, "cmd": "flow_value", "args": {"symbol": "total"}},
        {"id": 5, "cmd": "flow_start", "args": {"ring_mb": 0}},
        {"id": 6, "cmd": "flow_start"},
        {"id": 7, "cmd": "flow_value", "args": {"symbol": "total", "tick": 5}},
        {"id": 8, "cmd": "flow_value", "args": {"symbol": "nada"}},
        {"id": 9, "cmd": "flow_last_write", "args": {"symbol": "total"}},
        {"id": 10, "cmd": "flow_value", "args": {"addr": 1048575, "size": 2}},
    ])
    assert answers[2]["error"] == "nenhum programa DOS iniciado: use start antes de gravar"
    assert answers[4]["error"] == "nenhuma gravacao: use flow_start"
    assert answers[5]["error"] == "tamanho do anel invalido: de 1 a 1024 MB"
    assert ok(answers[6])["recording"] is True
    assert answers[7]["error"] == "tick 5 fora da gravacao (de 0 a 0)"
    assert answers[8]["error"] == "simbolo nada nao encontrado"
    assert ok(answers[9]) == {"found": False, "since": 0}
    assert answers[10]["error"] == "endereco fora da memoria gravada"
