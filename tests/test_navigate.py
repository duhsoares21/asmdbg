"""E4: ir para a definicao e achar os usos (servidor), num projeto de duas unidades + C."""

from __future__ import annotations

import io
from pathlib import Path

import pytest

from asmdbg.ui.server import Server
from test_parser import needs_nasm

MAIN = """%include "defs.inc"
extern puts
extern helper_c
global main
section .text
main:
    sub rsp, 40
    call Update
    call Update
.loop:
    dec ecx
    jnz .loop
    mov eax, [rel counter]
    mov eax, [rbx + Point.y]
    SALVA rax
    mov ecx, LIMITE
    mov edx, limite_ci
    call helper_c
    call puts
    add rsp, 40
    ret
Other:
.loop:
    jmp .loop
"""

GAME = """%include "defs.inc"
global Update
global counter
section .data
counter: dd 0
section .text
Update:
.loop:
    inc dword [rel counter]
    cmp dword [rel counter], LIMITE
    jb .loop
    ret
"""

DEFS = """%define LIMITE 10
%idefine Limite_CI 3
%macro SALVA 1
    push %1
%endmacro
struc Point
    .x: resd 1
    .y: resd 1
endstruc
"""

HELPER_C = """#include "helper.h"

int helper_c(int x)
{
    return x + HELPER_ONE;
}

static int unused(void) { return helper_c(1); }
"""

HELPER_H = """#define HELPER_ONE 1
typedef struct Pair {
    int a;
} Pair;
int helper_c(int x);
"""


def _line(text: str, needle: str, nth: int = 1) -> int:
    hits = [i + 1 for i, l in enumerate(text.splitlines()) if needle in l]
    return hits[nth - 1]


@pytest.fixture(scope="module")
def nav(tmp_path_factory):
    root = tmp_path_factory.mktemp("nav")
    for name, text in (("main.asm", MAIN), ("game.asm", GAME), ("defs.inc", DEFS), ("helper.c", HELPER_C),
                       ("helper.h", HELPER_H)):
        (root / name).write_text(text)
    (root / "asmdbg.toml").write_text('sources = ["*.asm"]\nc_sources = ["helper.c"]\ndefault_abi = "win64"\n'
                                      'internal_abi = "win64"\nknown_externs = ["puts", "helper_c"]\n')
    srv = Server(out=io.StringIO())
    srv.cmd_open(config=str(root / "asmdbg.toml"))
    return srv, root


def _def(srv, root, file, needle, word, nth=1):
    text = (root / file).read_text()
    r = srv.cmd_definition(str(root / file), _line(text, needle, nth), word)
    return [(Path(d["file"]).name, d["line"], d["kind"]) for d in r["defs"]], r


@needs_nasm
def test_definition_kinds(nav):
    srv, root = nav
    assert _def(srv, root, "main.asm", "call Update", "Update")[0][0] == ("game.asm", _line(GAME, "Update:"), "label")
    assert _def(srv, root, "main.asm", "[rel counter]", "counter")[0][0] == ("game.asm", _line(GAME, "counter: dd"), "data")
    assert _def(srv, root, "main.asm", "Point.y", "Point.y")[0] == [("defs.inc", _line(DEFS, ".y:"), "field")]
    assert _def(srv, root, "main.asm", "SALVA rax", "SALVA")[0] == [("defs.inc", _line(DEFS, "%macro"), "macro")]
    assert _def(srv, root, "main.asm", "LIMITE", "LIMITE")[0] == [("defs.inc", 1, "define")]
    assert _def(srv, root, "main.asm", "limite_ci", "limite_ci")[0] == [("defs.inc", 2, "define")]   # %idefine
    assert _def(srv, root, "main.asm", "call helper_c", "helper_c")[0][0] == ("helper.c", _line(HELPER_C, "int helper_c"), "function")
    defs, r = _def(srv, root, "main.asm", "call puts", "puts")
    assert defs == [] and r["external"] and r["externs"][0]["line"] == _line(MAIN, "extern puts")
    # coluna aponta para o nome na linha da definicao
    assert r["externs"] and _def(srv, root, "main.asm", "call Update", "Update")[1]["defs"][0]["col"] == 0


@needs_nasm
def test_local_labels_are_scoped(nav):
    srv, root = nav
    main_loop = _line(MAIN, ".loop:")
    other_loop = _line(MAIN, ".loop:", 2)
    assert _def(srv, root, "main.asm", "jnz .loop", ".loop")[0] == [("main.asm", main_loop, "local")]
    assert _def(srv, root, "main.asm", "jmp .loop", ".loop")[0] == [("main.asm", other_loop, "local")]
    assert _def(srv, root, "game.asm", "jb .loop", ".loop")[0] == [("game.asm", _line(GAME, ".loop:"), "local")]
    refs = srv.cmd_references(str(root / "main.asm"), _line(MAIN, "jnz .loop"), ".loop")
    assert [(Path(h["file"]).name, h["line"], h["definition"]) for h in refs["hits"]] == [
        ("main.asm", main_loop, True), ("main.asm", _line(MAIN, "jnz .loop"), False)]


@needs_nasm
def test_references_across_units_and_c(nav):
    srv, root = nav
    refs = srv.cmd_references(str(root / "main.asm"), _line(MAIN, "call Update"), "Update")
    assert sorted((Path(h["file"]).name, h["line"]) for h in refs["hits"]) == sorted([
        ("game.asm", 2), ("game.asm", _line(GAME, "Update:")),
        ("main.asm", _line(MAIN, "call Update")), ("main.asm", _line(MAIN, "call Update", 2))])
    hit = next(h for h in refs["hits"] if h["line"] == _line(MAIN, "call Update"))
    assert hit["col"] == MAIN.splitlines()[hit["line"] - 1].index("Update") and hit["length"] == 6
    refs = srv.cmd_references(str(root / "main.asm"), _line(MAIN, "call helper_c"), "helper_c")
    names = sorted((Path(h["file"]).name, h["line"]) for h in refs["hits"])
    assert ("helper.c", _line(HELPER_C, "int helper_c")) in names and ("helper.h", 5) in names
    assert ("main.asm", _line(MAIN, "extern helper_c")) in names and ("helper.c", _line(HELPER_C, "static int")) in names
    # comentario nao conta
    (root / "game.asm").write_text(GAME + "; Update no comentario\n")
    refs = srv.cmd_references(str(root / "main.asm"), _line(MAIN, "call Update"), "Update")
    assert len(refs["hits"]) == 4


@needs_nasm
def test_c_side(nav):
    srv, root = nav
    assert _def(srv, root, "helper.c", "HELPER_ONE;", "HELPER_ONE")[0] == [("helper.h", 1, "define")]
    assert _def(srv, root, "helper.c", "return helper_c(1)", "helper_c")[0][0] == ("helper.c", _line(HELPER_C, "int helper_c"), "function")
    assert _def(srv, root, "helper.h", "} Pair;", "Pair")[0][0][2] == "type"
    # no C, macro do NASM com o mesmo nome nao vale
    defs, r = _def(srv, root, "helper.c", "return x", "LIMITE")
    assert defs == [] and not r["external"]


@needs_nasm
def test_index_refreshes_after_edit(nav):
    srv, root = nav
    (root / "game.asm").write_text(GAME.replace("Update:", "\n\nUpdate:"))
    assert _def(srv, root, "main.asm", "call Update", "Update")[0][0][1] == _line(GAME, "Update:") + 2
