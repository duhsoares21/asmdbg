"""F3: prototipos C, modelos de ABI e regras ABI/PRT no Brick Smash atual."""

from __future__ import annotations

import tomllib
from pathlib import Path

import pytest

from asmdbg.abi.models import SYSV, WIN64
from asmdbg.analysis.program import Program
from asmdbg.analysis.values import ValueAnalysis
from asmdbg.config import ProjectConfig
from asmdbg.cprotos.cparse import CProtos, load_protos, parse_c
from asmdbg.frontend.symbols import load_unit
from test_frontend import BRICK_SMASH, _bricksmash_units, needs_bricksmash
from test_parser import needs_nasm

ROOT = Path(__file__).resolve().parents[1]

C_SRC = """
#define SYSV __attribute__((sysv_abi))
typedef struct TTF_Text TTF_Text;
typedef unsigned char Byte;
typedef void (*Callback)(void *userdata);
extern void SDL_Log(const char *fmt, ...);
/* comentario com (parenteses) */
SYSV bool Set(TTF_Text *text, const char *s, size_t n) { if (n) { return true; } return false; }
SYSV TTF_Text **Many(Byte b, float f, double d, long l, Callback cb);
int counter = 0;
"""


def test_parse_c_prototypes():
    p = CProtos(llp64=True)
    parse_c(C_SRC, Path("x.c"), p)
    log = p.funcs["SDL_Log"]
    assert log.variadic and not log.defined and str(log.params[0].type) == "char*"
    s = p.funcs["Set"]
    assert s.defined and s.sysv_attr and s.ret.kind == "bool"
    assert [(str(x.type), x.type.kind) for x in s.params] == [("TTF_Text*", "ptr"), ("char*", "ptr"), ("size_t", "int")]
    many = p.funcs["Many"]
    assert many.ret.level == 2 and many.ret.base == "TTF_Text"
    kinds = [(x.type.kind, x.type.bits) for x in many.params]
    assert kinds == [("int", 8), ("float", 32), ("float", 64), ("int", 32), ("ptr", 64)]  # long = 32 em LLP64
    assert "counter" in p.variables


def test_abi_argument_registers():
    kinds = ["int", "float", "int", "float"]
    assert SYSV.arg_registers(kinds) == ["rdi", "xmm0", "rsi", "xmm1"]
    assert WIN64.arg_registers(kinds) == ["rcx", "xmm1", "r8", "xmm3"]
    assert "rdi" in WIN64.callee_saved and "rdi" in SYSV.caller_saved


@pytest.fixture(scope="module")
def bs_values():
    cfg = ProjectConfig.from_dict(tomllib.loads((ROOT / "asmdbg.toml").read_text(encoding="utf-8")), BRICK_SMASH)
    prog = Program(cfg, [load_unit(u) for u in _bricksmash_units("win64", ["WIN32"])])
    va = ValueAnalysis(prog)
    return va, va.run()


EXPECTED_VALUES = {
    ("ABI001", "src/ball_animation.asm", 32),  # ebx
    ("ABI001", "src/brick.asm", 78),  # r12
    ("ABI001", "src/main.asm", 18),  # main (Win64): rsi/rdi destruidos pelo codigo SysV de create_window
    ("ABI004", "src/main.asm", 18),  # idem xmm6-15
    ("ABI002", "src/ball.asm", 808),  # rdx (destruido por PlayAudio) passado a UpdateHiScore
    ("ABI002", "src/HUD.asm", 94),  # 'xor rsi, rax' le rsi depois de SDL_GetError
    ("PRT004", "src/HUD.asm", 76),  # ponteiro de TTF_OpenFont testado so em AL
    ("ABI002", "src/audio.asm", 134),  # rdi/rsi (argumentos de SDL_Log) destruidos por SDL_GetError
    ("RET001", "src/audio.asm", 139),  # LoadAudio: caminho de erro devolve o lixo de SDL_Log em rax
}

@needs_nasm
@needs_bricksmash
def test_bricksmash_value_findings(bs_values):
    va, findings = bs_values
    assert {f.key() for f in findings} == EXPECTED_VALUES
    assert "TTF_OpenFont_sysv" in va.protos.funcs  # wrapper real lido


@needs_nasm
@needs_bricksmash
def test_bricksmash_inferred_types(bs_values):
    va, _ = bs_values
    renderer = next(t for (u, n), t in va.content.items() if n == "renderer" and u is not None)
    assert (renderer.base, renderer.level) == ("SDL_Renderer", 1)  # lea r9, [renderer] -> SDL_Renderer**


def test_load_protos_from_headers(tmp_path):
    inc = tmp_path / "inc"
    inc.mkdir()
    (inc / "lib.h").write_text("extern SDL_DECLSPEC int SDLCALL Lib_Do(const char *s, int n);\n", encoding="utf-8")
    p = load_protos([], [inc], {"Lib_Do", "Nada"}, llp64=False)
    assert [str(x.type) for x in p.funcs["Lib_Do"].params] == ["char*", "int"]
    assert "Nada" not in p.funcs
