"""F3: prototipos C, modelos de ABI e regras ABI/PRT."""

from __future__ import annotations

from pathlib import Path

from asmdbg.abi.models import SYSV, WIN64
from asmdbg.cprotos.cparse import CProtos, load_protos, parse_c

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


def test_load_protos_from_headers(tmp_path):
    inc = tmp_path / "inc"
    inc.mkdir()
    (inc / "lib.h").write_text("extern SDL_DECLSPEC int SDLCALL Lib_Do(const char *s, int n);\n", encoding="utf-8")
    p = load_protos([], [inc], {"Lib_Do", "Nada"}, llp64=False)
    assert [str(x.type) for x in p.funcs["Lib_Do"].params] == ["char*", "int"]
    assert "Nada" not in p.funcs
