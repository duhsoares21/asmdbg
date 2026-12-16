"""C core, phase C10b (core/gdb/variables, server/variables): the C variables of the stopped program.

`variables` lists the arguments and locals of a frame; `variable` opens one expression (fields,
elements, the object a pointer points to) with addresses, sizes, offsets and the bytes of the block,
which is also the typed memory view. The frozen Python version has neither command, so these tests
check behaviour against a small C program built with debugging information, and the asm side
(crashdemo): asm labels have no C type and frames found by the asm stack walk have no variables.

Skipped without the asmdbg toolchain (gcc and gdb come from it).
"""
from __future__ import annotations

import importlib.util
import os
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import REPO, TOOLCHAIN, built_core  # noqa: F401
from tests.test_core_server import exchange

GCC = TOOLCHAIN / "mingw-16.2.0-r3" / "bin" / "gcc.exe"
DEMO = REPO / "examples" / "crashdemo"

pytestmark = pytest.mark.skipif(not GCC.exists(), reason="asmdbg toolchain not installed")

PROGRAM = """\
#include <stdio.h>
#include <string.h>
typedef struct { int x, y; } Point;
typedef struct Ball {
    Point pos;
    float speed;
    const char *name;
    int hits[4];
    struct Ball *next;
    union { int i; float f; };
} Ball;
Ball global_ball = { {1, 2}, 2.5f, "g", {1, 2, 3, 4}, 0 };
int big[300];
int step(Ball *ball, int dx, const char *why)
{
    int moved = ball->pos.x + dx;
    ball->pos.x = moved;
    return moved + (int)strlen(why);
}
int main(int argc, char **argv)
{
    Ball local = { {10, 20}, 1.5f, "bola", {5, 6, 7, 8}, &global_ball };
    int values[3] = {7, 8, 9};
    int r = step(&local, 3, "teste");
    printf("%d %d %d\\n", r, values[1], big[0]);
    return 0;
}
"""

BREAK_LINE = 16             # int moved = ball->pos.x + dx;


@pytest.fixture(scope="module")
def program(tmp_path_factory) -> Path:
    folder = tmp_path_factory.mktemp("vars")
    (folder / "v.c").write_text(PROGRAM)
    env = dict(os.environ, PATH=str(GCC.parent) + os.pathsep + os.environ.get("PATH", ""))
    subprocess.run([str(GCC), "-g", "-O0", "-o", str(folder / "v.exe"), str(folder / "v.c")],
                   check=True, env=env)
    return folder


def stopped_in_step(program: Path, *requests: dict) -> dict:
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"program": str(program / "v.exe")}},
        {"id": 2, "cmd": "break_set", "args": {"file": str(program / "v.c"), "line": BREAK_LINE}},
        {"id": 3, "cmd": "run"},
        *requests,
    ])
    assert answers[3]["ok"] and answers[3]["result"]["reason"] == "breakpoint-hit", answers[3]
    return answers


def result(answer: dict) -> dict:
    assert answer["ok"], answer
    return answer["result"]


def by_name(items: list[dict]) -> dict:
    return {item["name"]: item for item in items}


def test_frame_variables(program):
    answers = stopped_in_step(program,
                              {"id": 4, "cmd": "variables"},
                              {"id": 5, "cmd": "variables", "args": {"frame": 1}},
                              {"id": 6, "cmd": "variables", "args": {"frame": 9}},
                              {"id": 7, "cmd": "state"})
    step = result(answers[4])
    assert (step["frame"], step["func"], step["where"], step["note"]) == (0, "step", "v.c:16", None)
    assert [(v["name"], v["arg"]) for v in step["variables"]] == [
        ("ball", True), ("dx", True), ("why", True), ("moved", False)]
    names = by_name(step["variables"])
    assert names["dx"]["value"] == "3" and names["dx"]["type"] == "int"
    assert names["ball"]["type"] == "Ball *" and names["ball"]["expand"]
    assert names["why"]["value"].endswith('"teste"') and not names["why"]["expand"]
    assert not names["dx"]["expand"]

    main = result(answers[5])
    assert main["func"] == "main"
    names = by_name(main["variables"])
    assert names["local"]["type"] == "Ball" and names["local"]["expand"]
    assert names["local"]["value"].startswith("{pos = {x = 10, y = 20}, speed = 1.5")
    assert names["values"]["value"] == "{7, 8, 9}" and names["values"]["expand"]
    assert names["argv"]["type"] == "char **" and names["argv"]["expand"]
    assert names["local"]["expr"] == "local"

    assert answers[6] == {"id": 6, "ok": False, "error": "frame 9 nao existe"}
    # the selected frame goes back to 0: the state after the questions is still step's
    assert result(answers[7])["location"]["line"] == BREAK_LINE


def test_typed_view_of_struct_pointer_and_array(program):
    answers = stopped_in_step(
        program,
        {"id": 4, "cmd": "variable", "args": {"expr": "local", "frame": 1}},
        {"id": 5, "cmd": "variable", "args": {"expr": "ball"}},
        {"id": 6, "cmd": "variable", "args": {"expr": "(local).hits", "frame": 1, "first": 1,
                                              "count": 2}},
        {"id": 7, "cmd": "variable", "args": {"expr": "argv", "frame": 1}},
        {"id": 8, "cmd": "variable", "args": {"expr": "big", "count": 128}},
        {"id": 9, "cmd": "variable", "args": {"expr": "(ball)->next"}},
        {"id": 10, "cmd": "variable", "args": {"expr": "global_ball.next"}},
    )
    local = result(answers[4])
    assert (local["type"], local["size"], local["total"], local["more"]) == ("Ball", 56, 6, False)
    assert local["block"]["addr"] == local["addr"] and len(local["block"]["hex"]) == 2 * 56
    fields = by_name(local["children"])
    # the anonymous union's members are listed in its place, as C names them
    assert list(fields) == ["pos", "speed", "name", "hits", "next", "i", "f"]
    layout = {name: (f["offset"], f["size"], f["type"]) for name, f in fields.items()}
    assert layout == {"pos": (0, 8, "Point"), "speed": (8, 4, "float"),
                      "name": (16, 8, "const char *"), "hits": (24, 16, "int [4]"),
                      "next": (40, 8, "struct Ball *"), "i": (48, 4, "int"), "f": (48, 4, "float")}
    assert fields["pos"]["expr"] == "(local).pos" and fields["pos"]["expand"]
    assert fields["i"]["expr"] == "(local).i"
    assert fields["speed"]["value"] == "1.5" and not fields["speed"]["expand"]
    assert not fields["name"]["expand"]     # a string: its value already shows the text
    assert fields["next"]["expand"]
    # the bytes of the block: speed = 1.5f at offset 8
    assert local["block"]["hex"][16:24] == "0000c03f"

    ball = result(answers[5])
    assert ball["type"] == "Ball *"
    # a pointer to an object shows the object pointed to: the same bytes as main's local
    assert ball["block"]["addr"] == local["addr"] != ball["addr"]
    pointed = by_name(ball["children"])
    assert pointed["speed"]["expr"] == "(ball)->speed" and pointed["speed"]["offset"] == 8
    assert pointed["i"]["expr"] == "(ball)->i" and pointed["i"]["offset"] == 48

    hits = result(answers[6])
    assert [(c["name"], c["expr"], c["value"], c["offset"]) for c in hits["children"]] == [
        ("1", "((local).hits)[1]", "6", 4), ("2", "((local).hits)[2]", "7", 8)]
    assert (hits["total"], hits["more"]) == (4, True)

    argv = result(answers[7])
    assert [c["expr"] for c in argv["children"]] == ["*(argv)"]
    assert argv["children"][0]["value"].endswith('v.exe"')

    big = result(answers[8])
    assert (big["total"], big["more"], len(big["children"]), big["size"]) == (300, True, 128, 1200)
    assert len(big["block"]["hex"]) == 2 * 1200

    nxt = result(answers[9])
    assert nxt["value"].endswith("<global_ball>") and by_name(nxt["children"])["speed"]["value"] == "2.5"
    null = result(answers[10])
    assert null["value"] == "0x0" and not null["expand"] and null["children"] == []
    # nothing to point to: the block is the pointer itself
    assert null["block"] == {"addr": null["addr"], "hex": "00" * 8}


def test_errors_and_states(program):
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"program": str(program / "v.exe")}},
        {"id": 2, "cmd": "variables"},
        {"id": 3, "cmd": "break_set", "args": {"file": str(program / "v.c"), "line": BREAK_LINE}},
        {"id": 4, "cmd": "run"},
        {"id": 5, "cmd": "variable", "args": {"expr": "nada"}},
        {"id": 6, "cmd": "variable", "args": {"expr": "local", "count": 5000}},
        {"id": 7, "cmd": "variable"},
        {"id": 8, "cmd": "kill"},
        {"id": 9, "cmd": "variable", "args": {"expr": "local"}},
    ])
    assert answers[2] == {"id": 2, "ok": False, "error": "o programa nao esta parado"}
    assert not answers[5]["ok"] and answers[5]["error"].startswith(
        "o gdb nao sabe o tipo de nada neste frame")
    assert answers[6] == {"id": 6, "ok": False, "error": "faixa de filhos invalida"}
    assert not answers[7]["ok"]
    assert answers[9] == {"id": 9, "ok": False, "error": "o programa nao esta parado"}


_spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
crashdemo = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(crashdemo)  # type: ignore[union-attr]


@pytest.mark.skipif(crashdemo.find_gcc() is None, reason="needs the MinGW gcc")
def test_asm_frames_and_labels(tmp_path):
    exe = crashdemo.build(tmp_path / "bad")
    game = str(DEMO / "game.asm")
    answers, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"config": str(DEMO / "asmdbg.toml"), "program": str(exe)}},
        {"id": 2, "cmd": "break_set", "args": {"file": game, "line": 22}},
        {"id": 3, "cmd": "run"},
        {"id": 4, "cmd": "state"},
        {"id": 5, "cmd": "variables"},
        {"id": 6, "cmd": "variable", "args": {"expr": "current"}},
    ])
    frames = result(answers[4])["frames"]
    asm = result(answers[5])
    assert asm["variables"] == [] and asm["note"] == "sem informacao de depuracao do C neste frame"
    # an asm label has no C type: the UI falls back to the asm symbol view
    assert not answers[6]["ok"] and "nao tem tipo do C" in answers[6]["error"]
    # frames past the asm stack walk are not gdb's: no variables there, and C main is gdb's again
    levels = {f["level"]: f for f in frames}
    walked, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"config": str(DEMO / "asmdbg.toml"), "program": str(exe)}},
        {"id": 2, "cmd": "break_set", "args": {"file": game, "line": 22}},
        {"id": 3, "cmd": "run"},
        *({"id": 10 + level, "cmd": "variables", "args": {"frame": level}} for level in levels),
    ])
    notes = {level: result(walked[10 + level])["note"] for level in levels}
    assert set(notes.values()) <= {None, "sem informacao de depuracao do C neste frame",
                                   "frame achado pela pilha do asm (sem informacao de depuracao "
                                   "do gdb): sem variaveis"}
    main_levels = [level for level, frame in levels.items() if frame["func"] == "main"]
    assert main_levels, frames
