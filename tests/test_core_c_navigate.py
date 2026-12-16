"""C core, phase C10c (core/analysis/c_lexer, c_declarations, core/server/c_navigate): go to
definition and usages inside the project's C.

From a C file the server resolves a name as C does: a member after '.' or '->', else the innermost
local or parameter visible there, else the file-level names (a static one only in its own file).
Definitions come first (a function's body, then its prototypes); a function the C only declares
but the asm defines answers with the asm label first, and the usages of a C global include the asm
lines. The frozen Python version reads C with regular expressions, so these tests check behaviour.

Skipped without the asmdbg toolchain (the project's asm is assembled with its NASM).
"""
from __future__ import annotations

import re
from pathlib import Path

import pytest

from tests.test_core_base import REPO, TOOLCHAIN, built_core  # noqa: F401
from tests.test_core_server import exchange

pytestmark = pytest.mark.skipif(not (TOOLCHAIN / "nasm-3.02").exists(),
                                reason="asmdbg toolchain not installed")

GAME_H = """\
#pragma once
typedef struct Ball {
    int x, y;
    struct Ball *next;
} Ball;
#define MAX_BALLS 8
enum Mode { MODE_IDLE, MODE_PLAY = 2 };
int move_ball(Ball *ball, int dx);
extern int score;
void asm_draw(int x);   /* written in asm */
typedef int (*Callback)(int value, void *data);
"""

MAIN_C = """\
#include "game.h"
int score = 0;
static int helper(int x) { return x * 2; }
int move_ball(Ball *ball, int dx)
{
    int x = ball->x + dx;   // x local
    for (int i = 0; i < MAX_BALLS; i++) {
        x += i;
    }
    ball->x = x;
    score += helper(x);
    return x;
}
/* move_ball in a comment,
   move_ball on the next line */
int main(void)
{
    Ball b = { .x = 1, .y = 2, .next = 0 };
    int x = move_ball(&b, 3);
    asm_draw(x + score);
    const char *s = "move_ball";
    {
        int x = 5;
        b.y = x;
    }
    enum Mode mode = MODE_PLAY;
    Callback cb = 0;
    return b.x + (int)mode + (cb != 0) + s[0];
}
"""

OTHER_C = """\
#include "game.h"
static int helper(int y) { return y + 1; }
int other(void) { return helper(score); }
"""

DRAW_ASM = """\
global asm_draw
extern score
section .text
asm_draw:
    mov eax, [rel score]
    ret
"""


@pytest.fixture(scope="module")
def project(tmp_path_factory) -> Path:
    root = tmp_path_factory.mktemp("cnav")
    (root / "game.h").write_text(GAME_H, newline="\n")
    (root / "main.c").write_text(MAIN_C, newline="\n")
    (root / "other.c").write_text(OTHER_C, newline="\n")
    (root / "draw.asm").write_text(DRAW_ASM, newline="\n")
    (root / "asmdbg.toml").write_text(
        'name = "cnav"\nsources = ["draw.asm"]\nc_sources = ["main.c", "other.c"]\n'
        'format = "win64"\n')
    return root


def ask(project: Path, *queries: tuple) -> list[dict]:
    """Each query is (cmd, file, line, word[, col]); the answers' results, in order."""
    requests = [{"id": 1, "cmd": "open", "args": {"config": str(project / "asmdbg.toml")}}]
    for n, (cmd, name, line, word, *col) in enumerate(queries):
        args = {"file": str(project / name), "line": line, "word": word}
        if col:
            args["col"] = col[0]
        requests.append({"id": n + 2, "cmd": cmd, "args": args})
    answers, _ = exchange("c", requests)
    assert answers[1]["ok"], answers[1]
    out = []
    for n in range(len(queries)):
        assert answers[n + 2]["ok"], answers[n + 2]
        out.append(answers[n + 2]["result"])
    return out


def defs(result: dict) -> list[tuple]:
    return [(Path(d["file"]).name, d["line"], d["col"], d["kind"], d["scope"]) for d in result["defs"]]


def hits(result: dict) -> list[tuple]:
    return [(Path(h["file"]).name, h["line"], h["col"], h["definition"]) for h in result["hits"]]


def test_locals_parameters_and_scopes(project):
    local_x, uses_x, loop_i, uses_i, param, inner_x, uses_inner = ask(
        project,
        ("definition", "main.c", 8, "x"),               # x += i;
        ("references", "main.c", 6, "x", 8),
        ("definition", "main.c", 8, "i"),
        ("references", "main.c", 7, "i", 13),
        ("definition", "main.c", 6, "ball", 12),
        ("definition", "main.c", 24, "x", 15),          # b.y = x; inside the inner block
        ("references", "main.c", 23, "x", 12))
    assert defs(local_x) == [("main.c", 6, 8, "variable", "local")]
    # only move_ball's x: not helper's parameter, not main's two x
    assert hits(uses_x) == [("main.c", 6, 8, True), ("main.c", 8, 8, False),
                            ("main.c", 10, 14, False), ("main.c", 11, 20, False),
                            ("main.c", 12, 11, False)]
    assert defs(loop_i) == [("main.c", 7, 13, "variable", "local")]
    assert [h[1] for h in hits(uses_i)] == [7, 7, 7, 8]
    assert defs(param) == [("main.c", 4, 20, "parameter", "local")]
    assert defs(inner_x) == [("main.c", 23, 12, "variable", "local")]
    assert hits(uses_inner) == [("main.c", 23, 12, True), ("main.c", 24, 14, False)]


def test_functions_prototypes_and_comments(project):
    move, uses, static_here, static_there, uses_static = ask(
        project,
        ("definition", "main.c", 19, "move_ball"),
        ("references", "game.h", 8, "move_ball"),
        ("definition", "main.c", 11, "helper"),
        ("definition", "other.c", 3, "helper"),
        ("references", "main.c", 3, "helper"))
    # the body first, then the prototype
    assert defs(move) == [("main.c", 4, 4, "function", "global"),
                          ("game.h", 8, 4, "prototype", "global")]
    # no hit in the comment (two lines) nor in the string
    assert hits(uses) == [("main.c", 4, 4, True), ("main.c", 19, 12, False),
                          ("game.h", 8, 4, True)]
    # a static function belongs to its own file
    assert defs(static_here) == [("main.c", 3, 11, "function", "file")]
    assert defs(static_there) == [("other.c", 2, 11, "function", "file")]
    assert [h[0] for h in hits(uses_static)] == ["main.c", "main.c"]


def test_members_types_macros_and_enums(project):
    member, uses_next, struct, macro, enumerator, callback, cb_param = ask(
        project,
        ("definition", "main.c", 10, "x", 10),          # ball->x
        ("references", "game.h", 4, "next"),
        ("definition", "main.c", 4, "Ball"),
        ("definition", "main.c", 7, "MAX_BALLS"),
        ("definition", "main.c", 26, "MODE_PLAY"),
        ("definition", "main.c", 27, "Callback"),
        ("definition", "game.h", 11, "value"))
    assert defs(member) == [("game.h", 3, 8, "member", "member")]
    # the designated initializer .next and the declaration
    assert hits(uses_next) == [("main.c", 18, 32, False), ("game.h", 4, 17, True)]
    assert defs(struct) == [("game.h", 2, 15, "type", "global"), ("game.h", 5, 2, "type", "global")]
    assert defs(macro) == [("game.h", 6, 8, "define", "global")]
    assert defs(enumerator) == [("game.h", 7, 23, "enumerator", "global")]
    assert defs(callback) == [("game.h", 11, 14, "type", "global")]
    assert defs(cb_param) == [("game.h", 11, 28, "parameter", "local")]


def test_the_border_with_the_asm(project):
    draw, uses_draw, score, uses_score = ask(
        project,
        ("definition", "main.c", 20, "asm_draw"),
        ("references", "main.c", 20, "asm_draw"),
        ("definition", "main.c", 11, "score"),
        ("references", "main.c", 2, "score"))
    # declared by the C, defined by the asm: the label first
    assert defs(draw) == [("draw.asm", 4, 0, "label", "global"),
                          ("game.h", 10, 5, "prototype", "global")]
    assert hits(uses_draw) == [("main.c", 20, 4, False), ("game.h", 10, 5, True),
                               ("draw.asm", 1, 7, False), ("draw.asm", 4, 0, True)]
    assert defs(score) == [("main.c", 2, 4, "variable", "global"),
                           ("game.h", 9, 11, "extern", "global")]
    assert hits(uses_score) == [("main.c", 2, 4, True), ("main.c", 11, 4, False),
                                ("main.c", 20, 17, False), ("other.c", 3, 32, False),
                                ("game.h", 9, 11, True), ("draw.asm", 2, 7, False),
                                ("draw.asm", 5, 18, False)]


def test_unknown_names_fall_back_and_asm_is_unchanged(project):
    printf, keyword, label = ask(
        project,
        ("definition", "main.c", 28, "nothing_here"),
        ("definition", "main.c", 28, "return"),
        ("definition", "draw.asm", 5, "score"))
    assert printf["defs"] == [] and keyword["defs"] == []
    # from the asm, an extern the C defines: the variable, then its extern declaration
    assert [(Path(d["file"]).name, d["line"]) for d in label["defs"]] == [("main.c", 2), ("game.h", 9)]


def test_every_name_of_a_real_c_file_resolves(tmp_path):
    """The SysV wrapper of a real project: every call to a function of the file goes to its body,
    and no name makes the server fail."""
    source = REPO / "tests" / "fixtures" / "bricksmash_c524549" / "wrapper" / "wrapper_sysv.c"
    root = tmp_path / "w"
    root.mkdir()
    (root / "wrapper_sysv.c").write_bytes(source.read_bytes())
    (root / "asmdbg.toml").write_text('sources = []\nc_sources = ["wrapper_sysv.c"]\n')
    lines = source.read_text(encoding="utf-8").splitlines()
    bodies = {m.group(1): n + 1 for n, line in enumerate(lines)
              if (m := re.match(r"^\w[\w\s\*]*?\b(\w+)\s*\(", line)) and not line.rstrip().endswith(";")}
    queries = []
    for n, line in enumerate(lines):
        for m in re.finditer(r"[A-Za-z_]\w*", line):
            queries.append(("definition", "wrapper_sysv.c", n + 1, m.group(0), m.start()))
    results = ask(root, *queries)
    checked = 0
    for (_, _, line, word, _), result in zip(queries, results):
        if word in bodies and result["defs"]:
            assert result["defs"][0]["line"] == bodies[word], (line, word, result["defs"])
            checked += 1
    assert checked > 0
