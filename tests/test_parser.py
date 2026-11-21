"""F1: expressoes, parser de linhas, tabela de simbolos e conferencia com o objeto do NASM."""

from __future__ import annotations

import copy
import shutil
from pathlib import Path

import pytest

from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.expr import Addr, decode_string, evaluate, parse_expr, parse_number
from asmdbg.frontend.parser import (
    Data,
    Directive,
    Equ,
    Imm,
    Instruction,
    Mem,
    Reg,
    Reserve,
    Unknown,
    parse_lines,
    register,
)
from asmdbg.frontend.preprocess import PPLine
from asmdbg.frontend.symbols import ParsedUnit, build_symbols, load_unit
from asmdbg.frontend.units import NasmUnit, load_units
from corpus_lib import all_variants
from objsyms import assemble_symbols
from symcheck import compare_with_object
from test_frontend import _bricksmash_units, needs_bricksmash

NASM = shutil.which("nasm")
needs_nasm = pytest.mark.skipif(NASM is None, reason="nasm nao encontrado no PATH")


def _lines(text: str) -> list[PPLine]:
    f = Path("t.asm")
    return [PPLine(t, SrcPos(f, n), SrcPos(f, n), False) for n, t in enumerate(text.splitlines(), 1)]


def _parse(text: str):
    return parse_lines(_lines(text))


def _one(text: str):
    (st,) = _parse(text)
    return st


def _table(text: str):
    return build_symbols(ParsedUnit(None, _parse(text)))  # type: ignore[arg-type]


# ------------------------------------------------------------------ expressoes
@pytest.mark.parametrize(
    "tok,value",
    [("10", 10), ("0x1F", 31), ("1Fh", 31), ("0FFh", 255), ("$1F", 31), ("17q", 15), ("17o", 15),
     ("101b", 5), ("101y", 5), ("0b101", 5), ("0o17", 15), ("12d", 12), ("1_000", 1000)],
)
def test_parse_number(tok, value):
    assert parse_number(tok) == value


def test_decode_string():
    assert decode_string("'a\\n'") == b"a\\n"  # aspas simples: literal
    assert decode_string("`a\\n\\x41\\0`") == b"a\nA\0"


def test_evaluate_here_and_addresses():
    e = parse_expr("(S.b - S) - ($ - start)")
    env = {"S.b": 4, "S": 0, "start": Addr(".data", 8)}
    assert evaluate(e.node, env.__getitem__, Addr(".data", 10)) == 2
    assert evaluate(parse_expr("end - beg").node, {"end": Addr(".d", 30), "beg": Addr(".d", 10)}.__getitem__) == 20
    assert evaluate(parse_expr("'ab'").node, lambda s: 0) == 0x6261
    assert evaluate(parse_expr("-7 // 2").node, lambda s: 0) == -3
    assert evaluate(parse_expr("1 ? 2 : 3").node, lambda s: 0) == 2


# ------------------------------------------------------------------ parser
def test_labels_and_local_names():
    sts = _parse("Func:\n.loop:\n..@3.x:\nK equ 5\n.end: ret\nscore dd 0\n.hi dd 1\n.orphan")
    names = [(s.label.name, s.label.colon) for s in sts]
    assert names == [("Func", True), ("Func.loop", True), ("..@3.x", True), ("K", False),
                     ("Func.end", True), ("score", False), ("score.hi", False), ("score.orphan", False)]
    assert isinstance(sts[3].op, Equ)
    assert isinstance(sts[4].op, Instruction) and sts[4].op.mnemonic == "ret"
    assert sts[7].op is None  # label sozinho sem ':' (label-orphan)


def test_directives():
    sts = _parse("[section .data]\n[global a]\n[extern b, c]\nsection .bss nobits\nglobal f:function\n[bits 64]\n[warning push]")
    assert all(isinstance(s.op, Directive) for s in sts)
    assert [s.op.name for s in sts] == ["section", "global", "extern", "section", "global", "bits", "warning"]
    assert sts[2].op.names == ["b", "c"]
    assert sts[4].op.names == ["f"]
    assert sts[0].op.bracketed and not sts[3].op.bracketed


def test_data_and_reserve():
    st = _one(' msg db "Hi", 10, `\\t`, 0')
    assert isinstance(st.op, Data) and st.op.size_once() == 5
    assert _one(" w dw 'abc'").op.size_once() == 4  # string completada ate multiplo de 2
    f = _one(" zero dd 0.0, -1.5, 3")
    assert [i.kind for i in f.op.items] == ["float", "float", "expr"]
    t = _one("times (S.b-S)-($-..@1.strucstart) db 0")
    assert t.label is None and isinstance(t.op, Data) and t.op.times.symbols() == ["S.b", "S", "..@1.strucstart"]
    r = _one(" .x_initial resd 1")
    assert r.label.name == ".x_initial" and isinstance(r.op, Reserve) and r.op.unit == 4
    assert _one(" balls resb BallDefinition_size * 4").op.count.symbols() == ["BallDefinition_size"]


def test_registers():
    assert register("ah").family == "rax" and register("ah").high and register("ah").width == 8
    assert register("r9d").family == "r9" and register("r9d").width == 32
    assert register("sil").family == "rsi"
    assert register("xmm3").bank == "xmm" and register("ymm3").family == "xmm3"


def test_memory_operands():
    sts = _parse("[default rel]\nF:\n inc [cnt]\n mov dword [r8 + rcx*4 + S.x], 1\n cmp [r9 + rax], 0\n"
                 " mov rax, [abs tbl]\n mov rax, [fs:0x28]\n lea rdi, [rel .buf]\n movss xmm0, [rsp + 32]")
    inc, mov, cmp_, absm, fsm, lea, movss = (s.op for s in sts[2:])
    m = inc.operands[0]
    assert isinstance(m, Mem) and m.size is None and m.rel and m.symbols == ["cnt"]
    m = mov.operands[0]
    assert m.size == 4 and m.base.name == "r8" and m.index.name == "rcx" and m.scale == 4 and m.symbols == ["S.x"] and not m.rel
    assert isinstance(mov.operands[1], Imm)
    m = cmp_.operands[0]
    assert m.size is None and m.base.name == "r9" and m.index.name == "rax" and m.disp is None
    assert absm.operands[1].rel is False
    assert fsm.operands[1].seg.name == "fs"
    assert lea.operands[1].symbols == ["F.buf"] and lea.operands[1].rel
    assert movss.operands[1].base.name == "rsp" and movss.operands[1].disp.text == "32"
    assert isinstance(movss.operands[0], Reg) and movss.operands[0].reg.bank == "xmm"


def test_instructions_prefixes_and_immediates():
    sts = _parse("F:\n rep movsb\n lock add [x], eax\n push qword 5\n jmp short .done\n call SDL_Log\n cqo")
    rep, lock, push, jmp, call, cqo = (s.op for s in sts[1:])
    assert rep.prefixes == ("rep",) and rep.mnemonic == "movsb"
    assert lock.prefixes == ("lock",) and lock.operands[0].size is None
    assert push.operands[0].size == 8
    assert jmp.operands[0].jump == "short" and jmp.operands[0].expr.symbols() == ["F.done"]
    assert call.operands[0].expr.symbols() == ["SDL_Log"]
    assert cqo.mnemonic == "cqo" and cqo.operands == ()


def test_unknown_lines():
    sts = _parse("frobnicate rax, 1\nmov rax, [rbx - rcx]")
    assert all(isinstance(s.op, Unknown) for s in sts)


# ------------------------------------------------------------------ simbolos
STRUC_SRC = """\
[absolute 0]
S:
 .a: resd 1
 .b: resb 1
 .c: resb 3
S_size equ ($-S)
[section .text]
[section .data]
inst:
..@1.strucstart:
times (S.a-S)-($-..@1.strucstart) db 0
dd 7
times (S.b-S)-($-..@1.strucstart) db 0
db 1
times S_size-($-..@1.strucstart) db 0
flag db 0
msg db "abc", 0
.tail dw 1
count equ (end - msg)
end:
[section .bss]
buf resq 4
[section .text]
F:
 mov eax, [inst]
.x:
 nop
[section .data]
after dd 1
"""


def test_symbols_struc_and_istruc():
    t = _table(STRUC_SRC)
    s = t.strucs["S"]
    assert s.size == 8
    assert {k: (f.offset, f.size, f.unit) for k, f in s.fields.items()} == {"a": (0, 4, 4), "b": (4, 1, 1), "c": (5, 3, 1)}
    assert t.constant("S.b") == 4 and t.constant("S_size") == 8
    inst = t.symbols["inst"]
    assert (inst.section, inst.value, inst.size, inst.unit) == (".data", 0, 8, 4)
    assert t.symbols["flag"].value == 8 and t.symbols["flag"].unit == 1 and t.symbols["flag"].size == 1
    msg = t.symbols["msg"]
    assert (msg.value, msg.size) == (9, 6)  # .tail (local) nao encerra msg
    assert t.symbols["msg.tail"].size == 2
    assert t.constant("count") == 6  # equ com referencia adiante
    assert t.symbols["end"].size == 4  # apelido de 'after' (mesmo offset, reaberto depois)
    assert t.symbols["after"].value == 15
    assert t.sections[".data"].size == 19 and t.sections[".bss"].size == 32 and t.sections[".bss"].nobits
    assert t.symbols["buf"].unit == 8 and t.symbols["buf"].size == 32
    f, fx = t.symbols["F"], t.symbols["F.x"]
    assert f.section == ".text" and f.value == 0 and fx.value is None and t.sections[".text"].size is None
    assert t.unresolved == [] and t.redefined == []


def test_symbols_scope_and_externs():
    t = _table("[global F]\n[extern ext]\n[section .text]\nF:\n call ext\nhelper:\n ret")
    assert t.symbols["F"].scope == "global" and t.symbols["helper"].scope == "local"
    assert t.symbols["ext"].kind == "extern" and "ext" in t.externs


def test_align_nop_in_data():
    t = _table("[section .data]\na db 1\ntimes (((4) - (($-$$) % (4))) % (4)) nop\nb dd 2")
    assert t.symbols["b"].value == 4 and t.symbols["a"].size == 4


# ------------------------------------------------------------------ corpus e Brick Smash
def _check_unit(unit: NasmUnit, out_dir: Path) -> list[str]:
    table = load_unit(unit)
    problems = [f"{s.site.file.name}:{s.site.line}: {s.op.text!r} ({s.op.reason})" for s in table.parsed.unknown()]
    problems += [f"nao resolvido: {table.statements[i].line.text.strip()!r}: {why}" for i, why in table.unresolved]
    problems += [f"redefinido: {n}" for n, _ in table.redefined]
    obj, _ = assemble_symbols(unit, out_dir)
    diff, stats = compare_with_object(table, obj)
    assert stats["valores"] > 0
    return problems + diff


@needs_nasm
@pytest.mark.parametrize("fmt", ["win64", "elf64"])
@pytest.mark.parametrize("variant", all_variants(), ids=str)
def test_corpus_symbols_match_object(variant, fmt, tmp_path):
    for unit in load_units(variant.config()):
        u = copy.copy(unit)
        u.format = fmt
        assert _check_unit(u, tmp_path) == [], unit.source.name


@needs_nasm
@needs_bricksmash
@pytest.mark.parametrize("fmt,defines", [("win64", ["WIN32"]), ("elf64", [])], ids=["win64", "elf64"])
def test_bricksmash_symbols_match_object(fmt, defines, tmp_path):
    units = _bricksmash_units(fmt, defines)
    assert len(units) == 16
    problems = {}
    for unit in units:
        p = _check_unit(unit, tmp_path)  # objeto so em tmp_path, nunca na arvore do Brick Smash
        if p:
            problems[unit.source.name] = p
    assert problems == {}


@needs_nasm
@needs_bricksmash
def test_bricksmash_known_symbols():
    unit = next(u for u in _bricksmash_units("win64", ["WIN32"]) if u.source.name == "game.asm")
    t = load_unit(unit)
    cl = t.symbols["current_level"]
    assert (cl.section, cl.unit, cl.size) == (".data", 4, 4)  # dd: MEM004 em 'inc [current_level]'
    assert t.symbols["total_balls"].kind == "extern"
    bm = t.strucs["BrickMaterial"]
    assert bm.size == 20 and (bm.fields["color"].offset, bm.fields["color"].size, bm.fields["color"].unit) == (16, 4, 1)
    assert t.constant("BRICK_HIT_POINTS") == 5
    assert t.symbols["level_1_bricks"].site.file.name == "level_1.inc"


@needs_nasm
def test_mem004_corpus_has_sizeless_memory():
    """Cada EXPECT MEM004 cai numa instrucao com operando de memoria sem tamanho."""
    variant = next(v for v in all_variants() if str(v) == "MEM004-bad")
    (unit,) = load_units(variant.config())
    t = load_unit(unit)
    by_line = {s.site.line: s for s in t.statements if s.site.file == unit.source and isinstance(s.op, Instruction)}
    lines = [e.line for e in variant.expected if e.id == "MEM004"]
    assert len(lines) == 4
    for n in lines:
        mems = [o for o in by_line[n].op.operands if isinstance(o, Mem)]
        assert mems and mems[0].size is None, n
    ok = [s for s in t.statements if isinstance(s.op, Instruction) and "is_extra" in s.line.text]
    assert ok and t.strucs["BallDefinition"].fields["is_extra"].unit == 1
    assert t.symbols["sticky_flag"].unit == 1
