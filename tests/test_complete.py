"""E5: autocompletar por contexto e dica de assinatura (servidor)."""

from __future__ import annotations

import io
import time

import pytest

from asmdbg.complete import LibCatalog, _params, arg_locations
from asmdbg.ui.server import Server
from test_navigate import DEFS, GAME, HELPER_C, HELPER_H, MAIN
from test_parser import needs_nasm


@pytest.fixture(scope="module")
def srv(tmp_path_factory):
    root = tmp_path_factory.mktemp("comp")
    for name, text in (("main.asm", MAIN), ("game.asm", GAME), ("defs.inc", DEFS), ("helper.c", HELPER_C),
                       ("helper.h", HELPER_H)):
        (root / name).write_text(text)
    (root / "asmdbg.toml").write_text('sources = ["*.asm"]\nc_sources = ["helper.c"]\ndefault_abi = "win64"\n'
                                      'internal_abi = "win64"\nknown_externs = ["puts", "helper_c"]\n')
    s = Server(out=io.StringIO())
    s.cmd_open(config=str(root / "asmdbg.toml"))
    s._catalog = LibCatalog(None)            # sem depender da documentacao instalada
    return s, root


def _labels(s, root, file, text, line=8):
    r = s.cmd_completions(str(root / file), line, text, len(text))
    return r["context"], [i["label"] for i in r["items"]]


@needs_nasm
def test_contexts(srv):
    s, root = srv
    ctx, items = _labels(s, root, "main.asm", "    mo")
    assert ctx == "start" and items[0] == "mov" and "movzx" in items and "SALVA" not in items
    ctx, items = _labels(s, root, "main.asm", "    SA")
    assert ctx == "start" and items[0] == "SALVA" and "sal" in items
    ctx, items = _labels(s, root, "main.asm", "    call Up")
    assert ctx == "target" and items == ["Update"]
    ctx, items = _labels(s, root, "main.asm", "    jnz .l", line=12)
    assert ctx == "target" and items == [".loop"]                  # local da funcao main
    ctx, items = _labels(s, root, "main.asm", "    call ")
    assert {"Update", "main", "Other", "puts", "helper_c"} <= set(items)
    ctx, items = _labels(s, root, "main.asm", "    mov eax, [rel cou")
    assert ctx == "memory" and items == ["counter"]
    ctx, items = _labels(s, root, "main.asm", "    mov eax, [rbx + Point.")
    assert ctx == "field" and items == ["Point.x", "Point.y"]
    ctx, items = _labels(s, root, "main.asm", "    mov ecx, LIM")
    assert ctx == "operand" and items[0] == "LIMITE"
    ctx, items = _labels(s, root, "main.asm", "    mov r1")
    assert items[:4] == ["r10", "r11", "r12", "r13"]
    ctx, items = _labels(s, root, "main.asm", "label: mo")
    assert ctx == "start" and "mov" in items
    ctx, items = _labels(s, root, "helper.c", "    return HEL", line=5)
    assert ctx == "c" and items == ["HELPER_ONE", "helper_c"] and "LIMITE" not in _labels(s, root, "helper.c", "LIM", 5)[1]
    assert "while" in _labels(s, root, "helper.c", "wh", 5)[1]


@needs_nasm
def test_speed(srv):
    """Depois do indice pronto, cada pedido responde bem abaixo de 50 ms."""
    s, root = srv
    s.cmd_completions(str(root / "main.asm"), 8, "    call ", 9)
    worst = 0.0
    for text in ("    mo", "    call ", "    mov eax, [rel c", "    mov r", "    SA"):
        t0 = time.perf_counter()
        s.cmd_completions(str(root / "main.asm"), 8, text, len(text))
        worst = max(worst, time.perf_counter() - t0)
    assert worst < 0.05, worst


def test_arg_locations_and_params():
    head, params, variadic = _params("bool SDL_RenderLine(SDL_Renderer *renderer, float x1, float y1, float x2, float y2);")
    assert params[1] == "float x1" and not variadic
    assert arg_locations(params, "win64") == ["rcx", "xmm1", "xmm2", "xmm3", "[rsp+32]"]
    assert arg_locations(params, "sysv") == ["rdi", "xmm0", "xmm1", "xmm2", "xmm3"]
    _, params, variadic = _params("int printf( const char* format, ... );")
    assert params == ["const char* format"] and variadic
    _, params, _ = _params("void SDL_Quit(void);")
    assert params == []
    many = [f"int a{i}" for i in range(8)]
    assert arg_locations(many, "sysv")[6:] == ["[rsp+0]", "[rsp+8]"]
    assert arg_locations(many, "win64")[4:6] == ["[rsp+32]", "[rsp+40]"]
    _, params, _ = _params("int qsort(void *p, size_t n, size_t s, int (*cmp)(const void*, const void*));")
    assert len(params) == 4


@needs_nasm
def test_signature_from_project_and_docs(srv, monkeypatch):
    s, root = srv
    sig = s.cmd_signature(str(root / "main.asm"), "helper_c")
    assert sig["signature"] == "int helper_c(int x)" and sig["registers"] == ["rcx"] and sig["abi"] == "win64"
    assert "shadow" in sig["notes"][0]
    c = s.cmd_signature(str(root / "helper.c"), "helper_c")
    assert "registers" not in c
    cat = LibCatalog(None)
    cat.sig["SDL_Delay"] = ("void SDL_Delay(Uint32 ms);", "sdl3")
    monkeypatch.setattr(s, "_catalog", cat)
    sig = s.cmd_signature(str(root / "main.asm"), "SDL_Delay_sysv")
    assert sig["abi"] == "sysv" and sig["registers"] == ["rdi"]
    assert s.cmd_signature(str(root / "main.asm"), "nao_existe") == {}


def test_catalog_from_real_docs():
    from asmdbg.docs.build import index_path
    from asmdbg.docs.index import DocsIndex

    p = index_path()
    if not p.exists():
        pytest.skip("documentacao nao instalada")
    cat = LibCatalog(DocsIndex(p))
    names = {n for n, k, _ in cat.by_lib.get("c", [])}
    assert {"printf", "fprintf", "malloc"} <= names
    assert cat.sig["printf"][0].startswith("int printf(")
    if "sdl3" in cat.by_lib:
        assert "SDL_CreateWindow" in cat.sig and cat.libraries_for("extern SDL_Init") == ["c", "sdl3"]
    if "win32" in cat.by_lib:
        assert "win32" in cat.libraries_for("call [rel __imp_MessageBoxW]")
