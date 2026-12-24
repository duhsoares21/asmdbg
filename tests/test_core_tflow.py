"""TimeFlow, phase FX1b: the .tflow file through the `serve` protocol.

Criterion of the phase: save a recording, close it, open it in another folder without the
project and get the same values. One server records a DOS program to its end and answers a
battery of questions (every value and last write at every tick, runs, hits, frames, writes,
screens, symbols, facts, sources); it saves the recording. The project folder is then
deleted, the file moved to another folder, and a fresh server that never saw the project
opens it and must give the same answers. The screen rebuilt from the recording must also
match the live screen seen at two breakpoints.

Skipped without the asmdbg toolchain (NASM).
"""
from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

from tests.test_core_base import built_core  # noqa: F401 - builds core/
from tests.test_core_server import NASM, exchange, pytestmark  # noqa: F401 - same skip

# A counter reset only on the first entry (setup leaves it at `total`), a text message,
# then mode 13h with one palette colour and two pixels changed by the program.
PROGRAM = """org 100h
start:
    call setup
    call frame
    call setup
    mov ah, 09h
    mov dx, msg
    int 21h
    mov ax, 0013h
    int 10h
    mov dx, 3C8h
    mov al, 1
    out dx, al
    inc dx
    mov al, 63
    out dx, al
    out dx, al
    xor al, al
    out dx, al
    mov ax, 0A000h
    mov es, ax
    mov byte [es:0], 1
    mov byte [es:321], 1
    mov ax, 4C00h
    int 21h
setup:
.next:
    mov bx, [count]
    cmp bx, [total]
    jae .done
    shl bx, 1
    mov word [speed+bx], 5
    inc word [count]
    jmp .next
.done:
    ret
frame:
    mov word [count], 0
.loop:
    inc word [count]
    mov ax, [count]
    cmp ax, [total]
    jb .loop
    ret
msg db 'TimeFlow$'
count dw 0
total dw 2
speed dw 0, 0
"""
AFTER_TEXT = 9          # mov ax, 0013h: the message is on the screen
AFTER_PIXELS = 24       # mov ax, 4C00h: mode 13h, palette and pixels done
SCREEN_KEYS = ("mode", "cursor", "cols", "rows", "text", "cells", "width", "height", "pixels",
               "palette")


def line_of(text: str) -> int:
    return PROGRAM.split("\n").index(text) + 1


def make_project(root: Path) -> Path:
    (root / "src").mkdir(parents=True)
    (root / "build").mkdir()
    source = root / "src" / "main.asm"
    source.write_text(PROGRAM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    subprocess.run([str(NASM), "-f", "bin", "-o", str(root / "build" / "prog.com"), str(source)],
                   check=True)
    return source


def ok(answer: dict) -> dict:
    assert answer is not None and answer["ok"], answer
    return answer["result"]


def battery(source: Path, now: int) -> list[dict]:
    """The same questions for the live recording and the opened file, ids from 1000."""
    questions = [
        {"cmd": "flow_status"},
        {"cmd": "flow_runs", "args": {"limit": 0}},
        {"cmd": "flow_hits"},
        {"cmd": "flow_hits", "args": {"from": 5, "to": 40}},
        {"cmd": "flow_frames", "args": {"file": str(source), "line": line_of(".loop:") + 1}},
        {"cmd": "flow_frames", "args": {"symbol": "setup"}},
        {"cmd": "flow_writes", "args": {"limit": 0}},
        {"cmd": "flow_symbols"},
        {"cmd": "flow_facts"},
        {"cmd": "flow_sources"},
        {"cmd": "flow_source", "args": {"file": str(source)}},
    ]
    for tick in (0, AFTER_TEXT, now // 2, now):
        questions.append({"cmd": "flow_screen", "args": {"tick": tick, "pixels": True}})
    for tick in range(now + 1):
        questions += [
            {"cmd": "flow_value", "args": {"symbol": "count", "tick": tick}},
            {"cmd": "flow_value", "args": {"symbol": "speed", "size": 4, "tick": tick}},
            {"cmd": "flow_value", "args": {"addr": 0xB8000, "size": 16, "tick": tick}},
            {"cmd": "flow_last_write", "args": {"symbol": "count", "tick": tick}},
            {"cmd": "flow_last_write", "args": {"symbol": "speed", "size": 4, "tick": tick}},
        ]
    return [dict(q, id=1000 + i) for i, q in enumerate(questions)]


def record_and_save(tmp_path: Path) -> tuple[Path, list[dict], dict, dict, dict]:
    root = tmp_path / "prog"
    source = make_project(root)
    saved = tmp_path / "rec" / "gravacao.tflow"
    saved.parent.mkdir()
    head = [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start", "args": {"ring_mb": 4}},
        {"id": 4, "cmd": "break_set", "args": {"file": str(source), "line": AFTER_TEXT}},
        {"id": 5, "cmd": "break_set", "args": {"file": str(source), "line": AFTER_PIXELS}},
        {"id": 10, "cmd": "cont"},
        {"id": 11, "cmd": "flow_status"},
        {"id": 12, "cmd": "dos_screen", "args": {"pixels": True}},
        {"id": 20, "cmd": "cont"},
        {"id": 21, "cmd": "flow_status"},
        {"id": 22, "cmd": "dos_screen", "args": {"pixels": True}},
        {"id": 30, "cmd": "cont"},
        {"id": 31, "cmd": "flow_status"},
    ]
    answers, _ = exchange("c", head)
    assert ok(answers[30])["exited"]
    now = ok(answers[31])["now_tick"]
    live_screens = {ok(answers[11])["now_tick"]: ok(answers[12]),
                    ok(answers[21])["now_tick"]: ok(answers[22])}

    questions = battery(source, now)
    requests = head[:3] + [{"id": 6, "cmd": "cont"}] + questions
    requests.append({"id": 900, "cmd": "flow_save", "args": {"path": str(saved)}})
    requests += [{"id": 950 + i, "cmd": "flow_screen", "args": {"tick": tick, "pixels": True}}
                 for i, tick in enumerate(live_screens)]
    answers, _ = exchange("c", requests)
    assert ok(answers[6])["exited"]
    live = {q["id"]: answers[q["id"]] for q in questions}
    rebuilt = [ok(answers[950 + i]) for i in range(len(live_screens))]
    for (tick, seen), screen in zip(live_screens.items(), rebuilt):
        assert screen["tick"] == tick
        assert {k: screen.get(k) for k in SCREEN_KEYS} == {k: seen.get(k) for k in SCREEN_KEYS}
    saved_answer = ok(answers[900])
    assert saved_answer["path"] == str(saved) and saved_answer["bytes"] == saved.stat().st_size
    return saved, questions, live, live_screens, rebuilt[0]


def test_saved_recording_opens_elsewhere_with_the_same_answers(tmp_path):
    saved, questions, live, live_screens, text_screen = record_and_save(tmp_path)
    shutil.rmtree(tmp_path / "prog")                    # the project is gone
    moved = tmp_path / "outra pasta" / "copia.tflow"
    moved.parent.mkdir()
    shutil.move(str(saved), str(moved))

    requests = [{"id": 1, "cmd": "flow_open", "args": {"path": str(moved)}}] + questions
    answers, _ = exchange("c", requests)
    opened = ok(answers[1])
    assert opened["machine"] == "dos" and opened["program"].endswith("prog.com")
    assert opened["file"] == str(moved) and opened["recording"] is False
    differences = []
    for q in questions:
        mine, theirs = answers[q["id"]], live[q["id"]]
        assert mine is not None and mine["ok"], (q, mine)
        assert theirs["ok"], (q, theirs)
        if q["cmd"] == "flow_status":
            assert mine["result"].pop("file") == str(moved)
        if mine["result"] != theirs["result"]:
            differences.append((q, mine["result"], theirs["result"]))
    assert differences == []

    def answer(cmd: str, **args) -> dict:
        found = [q for q in questions if q["cmd"] == cmd and q.get("args", {}) == args]
        return live[found[0]["id"]]["result"]

    status = answer("flow_status")
    assert status["base_tick"] == 0 and status["dropped_writes"] == 0
    assert status["ring"] == 4 << 20
    # the values the program left: setup wrote both speeds once, the counter ends at 2
    end = status["now_tick"]
    assert answer("flow_value", symbol="count", tick=end)["hex"] == "0200"
    assert answer("flow_value", symbol="speed", size=4, tick=end)["hex"] == "05000500"
    assert answer("flow_value", symbol="speed", size=4, tick=0)["hex"] == "00000000"
    last = answer("flow_last_write", symbol="count", tick=end)
    assert last["found"] and last["text"] == "inc word [count]" and last["new_hex"] == "0200"
    assert any(row.startswith("TimeFlow") for row in text_screen["text"])
    assert len(live_screens) == 2                       # two distinct stops


def test_window_state_travels_with_the_file(tmp_path):
    """FX4e: the TimeFlow window's state (fixed variables, overlay points) goes into the file
    with flow_save {view} (chunk VIEW), comes back on flow_open and flow_view, and is kept as is."""
    saved, *_ = record_and_save(tmp_path)
    view = '{"pinned": ["count"], "groups": [{"name": "count", "x": 0.25, "y": 0.5}], "nota": "ç"}'
    again = tmp_path / "rec" / "com estado.tflow"
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(saved)}},
        {"id": 2, "cmd": "flow_view"},
        {"id": 3, "cmd": "flow_save", "args": {"path": str(again), "view": view}},
        {"id": 4, "cmd": "flow_view"},
    ])
    assert ok(answers[1])["view"] is None and ok(answers[2])["view"] is None
    assert ok(answers[4])["view"] == view
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(again)}},
        {"id": 2, "cmd": "flow_view"},
        {"id": 3, "cmd": "flow_value", "args": {"symbol": "count", "tick": 0}},
    ])
    assert ok(answers[1])["view"] == view and ok(answers[2])["view"] == view
    assert ok(answers[3])["hex"] == "0000"
    assert again.stat().st_size > saved.stat().st_size


def test_static_facts(tmp_path):
    root = tmp_path / "prog"
    source = make_project(root)
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 2, "cmd": "start"},
        {"id": 3, "cmd": "flow_start"},
        {"id": 4, "cmd": "flow_facts", "args": {"symbol": "count"}},
        {"id": 5, "cmd": "flow_facts"},
        {"id": 6, "cmd": "flow_symbols"},
        {"id": 7, "cmd": "flow_sources"},
    ])
    facts = {(f["text"], f["symbol"]): f["flags"] for f in ok(answers[5])["facts"]}
    assert facts[("mov bx, [count]", "count")] == ["read"]
    assert facts[("cmp bx, [total]", "count")] == ["condition", "loop"]
    assert facts[("cmp bx, [total]", "total")] == ["read", "condition", "loop"]
    assert facts[("mov word [speed+bx], 5", "speed")] == ["write"]
    assert facts[("mov word [speed+bx], 5", "count")] == ["index"]
    assert facts[("inc word [count]", "count")] == ["read", "write"]
    assert facts[("mov word [count], 0", "count")] == ["write"]
    assert facts[("cmp ax, [total]", "count")] == ["condition", "loop"]
    assert all(f["symbol"] == "count" for f in ok(answers[4])["facts"])
    assert all(f["src"].startswith("main.asm:") for f in ok(answers[5])["facts"])
    symbols = {s["name"]: s for s in ok(answers[6])["symbols"]}
    # the size a value question takes by default, as flow_value had it (FX1a): one item
    assert symbols["count"]["size"] == 2 and symbols["speed"]["size"] == 2
    assert symbols["msg"]["size"] == 1
    assert [Path(p) for p in ok(answers[7])["sources"]] == [source]


def test_errors(tmp_path):
    not_a_recording = tmp_path / "x.tflow"
    not_a_recording.write_text("org 100h\n", encoding="utf-8")
    root = tmp_path / "prog"
    make_project(root)
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "flow_open", "args": {"path": str(tmp_path / "nada.tflow")}},
        {"id": 2, "cmd": "flow_open", "args": {"path": str(not_a_recording)}},
        {"id": 3, "cmd": "flow_close"},
        {"id": 4, "cmd": "flow_save", "args": {"path": str(tmp_path / "a.tflow")}},
        {"id": 5, "cmd": "open", "args": {"folder": str(root)}},
        {"id": 6, "cmd": "start"},
        {"id": 7, "cmd": "flow_save", "args": {"path": str(tmp_path / "a.tflow")}},
        {"id": 8, "cmd": "flow_start"},
        {"id": 9, "cmd": "cont"},
        {"id": 10, "cmd": "flow_save", "args": {"path": str(tmp_path / "a.tflow")}},
        {"id": 11, "cmd": "flow_open", "args": {"path": str(tmp_path / "a.tflow")}},
        {"id": 12, "cmd": "flow_source", "args": {"file": "C:/nada/outro.asm"}},
        {"id": 13, "cmd": "flow_close"},
        {"id": 14, "cmd": "flow_status"},
        {"id": 15, "cmd": "flow_open", "args": {"path": str(tmp_path / "a.tflow")}},
        {"id": 16, "cmd": "start"},
        {"id": 17, "cmd": "flow_start"},          # a new recording closes the file
        {"id": 18, "cmd": "flow_status"},
        {"id": 19, "cmd": "flow_value", "args": {"symbol": "count", "tick": 3}},
    ])
    assert answers[1]["error"].startswith("nao foi possivel abrir ")
    assert answers[2]["error"] == "x.tflow: nao e uma gravacao do TimeFlow"
    assert ok(answers[3]) == {"closed": False}
    assert answers[4]["error"] == "nenhum programa DOS iniciado: use start antes de gravar"
    assert answers[7]["error"] == "nenhuma gravacao: use flow_start"
    assert ok(answers[10])["bytes"] > 1 << 20       # the base alone is the 1 MiB + palette
    assert ok(answers[11])["file"] == str(tmp_path / "a.tflow")
    assert answers[12]["error"] == "outro.asm nao esta na gravacao"
    assert ok(answers[13]) == {"closed": True}
    assert ok(answers[14])["recording"] is False and "file" not in ok(answers[14])
    assert "file" in ok(answers[15])
    status = ok(answers[18])
    assert status["recording"] is True and "file" not in status and status["now_tick"] == 0
    assert answers[19]["error"] == "tick 3 fora da gravacao (de 0 a 0)"
