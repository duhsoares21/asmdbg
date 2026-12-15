"""C core, phase C3 (core/nasm): the C NASM front end against the Python one (asmdbg/frontend).

core/tests/nasm_tool prints a dump of what the C front end produced; the same dump is built here
from the Python objects, and the two must be identical:
- words: mnemonics, prefixes and registers, for every word of the Python tables and many that are
  not keywords;
- expressions: the tree written back, its symbols, registers and value;
- lines: statements of hand-written lines that stress the parser;
- units: the whole front end (directive scan, `nasm -E` lines with position and site, statements,
  symbol table) for every unit of the rule corpus, the examples and the Brick Smash copy.

Paths are compared in lower case and numbers as unsigned 64-bit (the C side is 64-bit, Python
integers are unbounded). Skipped without the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import json
import random
import subprocess
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.frontend.directives import scan_directives  # noqa: F401 (keeps the import order of the front end)
from asmdbg.frontend.expr import Addr, ExprError, Unresolved, evaluate, parse_expr, to_text
from asmdbg.frontend.parser import (
    MNEMONICS,
    PREFIXES,
    REGISTERS,
    Data,
    Directive,
    Equ,
    Imm,
    Incbin,
    Instruction,
    Mem,
    Reg,
    Reserve,
    Unknown,
    parse_lines,
)
from asmdbg.frontend.preprocess import PPLine, PreprocessError
from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.symbols import load_unit
from asmdbg.frontend.units import NasmUnit, load_units
from asmdbg.toolchain import resolve
from corpus_lib import all_variants
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 (fixture)

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

NASM_TOOL = BUILD / "tests" / "nasm_tool.exe"
MASK = (1 << 64) - 1
BRICK_SMASH = REPO / "tests" / "fixtures" / "bricksmash_c524549"


def run_tool(mode: str, path: Path) -> str:
    result = subprocess.run([str(NASM_TOOL), mode, str(path)], capture_output=True)
    assert result.returncode == 0, result.stdout.decode("utf-8", "replace")
    return result.stdout.decode("utf-8").replace("\r\n", "\n")


def compare(expected: list[str], actual: str) -> None:
    """Equality, with the first differing line in the message when it fails."""
    lines = actual.split("\n")[:-1] if actual else []
    for n, (a, b) in enumerate(zip(expected, lines)):
        assert b == a, f"line {n}:\n  python: {a}\n  c:      {b}"
    assert len(lines) == len(expected), f"{len(expected)} python lines, {len(lines)} c lines"


# ------------------------------------------------------------------ words

def test_words_match(tmp_path):
    words = sorted(MNEMONICS | PREFIXES | set(REGISTERS))
    rng = random.Random(1215)
    others = [w + s for w in rng.sample(words, 400) for s in ("x", "1", "s", "d")]
    others += [w[1:] for w in words if len(w) > 1] + ["vmovsd", "vcmpsd", "R15D", "XMM31", "Ah", "st"]
    words = words + [w.upper() for w in rng.sample(words, 300)] + others
    path = tmp_path / "words.txt"
    path.write_text("\n".join(words) + "\n", encoding="utf-8")
    expected = []
    for w in words:
        low = w.lower()
        r = REGISTERS.get(low)
        reg = f"{r.bank} {r.width} {r.family} {int(r.high)}" if r else "-"
        expected.append(f"{int(low in MNEMONICS)} {int(low in PREFIXES)} {reg}")
    compare(expected, run_tool("words", path))


# ------------------------------------------------------------------ expressions

LOOKUP = {"msg": Addr(".data", 4), "msg_end": Addr(".data", 20), "main.loop": Addr(".text", 8), "size": 10}

EXPRESSIONS = [
    "1", "0x1F", "1Fh", "0B800h", "$1F", "0b101", "101b", "17q", "17o", "0d10", "10d", "0t9", "1_000",
    "0x_1", "12z", "0x", "1.5", "1e10", "1.5e-3", "0x1.8p3", "1e5h", "__infinity__", "__QNAN__",
    "-1", "+1", "~0", "!0", "!5", "- -1", "1 + 2 * 3", "(1 + 2) * 3", "7 / 2", "-7 / 2", "-7 // 2",
    "7 % 3", "-7 %% 3", "1 << 63", "1 << 64", "-1 >> 1", "-16 >>> 2", "5 & 3", "5 | 3", "5 ^ 3",
    "1 == 1", "1 = 2", "1 != 2", "1 <> 1", "-1 < 0", "-1 > 0", "2 <= 2", "3 >= 4", "1 && 0", "1 || 0",
    "1 ^^ 1", "a == 1 | 2", "1 ? 2 : 3", "0 ? 2 : 3", "1 ? 0 ? 5 : 6 : 7", "msg", "msg + 2", "2 + msg",
    "msg - 1", "msg_end - msg", "msg * 2", "msg - main.loop", "-msg", "+msg", "$", "$$", "$ - $$",
    "$ - msg", ".loop", ".loop + 1", "..@x", "..start", "$rax", "rax", "rbx + rcx*8 + 16",
    "8*rcx", "[rbx]", "seg msg", "SEG x", "__float32__(1.5)", "__?float64?__(2.0)", "__utf16__('a')",
    "__ilog2e__(8)", "'a'", "'ab'", "\"ab\"", "`a\\n`", "'123456789'", "'12345678'", "`\\x41\\101`",
    "'it''s'", "'unterminated", "size", "size * 3 + 1", "missing", "missing + 1", "1 / 0", "1 % 0",
    "1 // 0", "1 %% 0", "  ", "a +", "(a", "a b", "a # b", "x ? 1", "x ? 1 :", "()", "a)", "1 2",
    "?", "?x", "a.b.c", "a@b", "x~y", "a#b", "$$x", "$1", "$ 1", "<<", "1 <<< 2", "1 >>> 2",
    "-(1 + 2)", "~(msg)", "!msg", "msg ? 1 : 2", "size ? msg : 0", "ação + 1", "1 + 'á'",
    "0FFFFFFFFFFFFFFFFh", "-0x8000000000000000", "0x7FFFFFFFFFFFFFFF + 1",
]
# Left out on purpose: numbers wider than 64 bits ("99999999999999999999"). C keeps the low 64
# bits, as NASM does; Python keeps the whole number in the tree text.


def random_expressions(count: int) -> list[str]:
    rng = random.Random(3)
    atoms = ["1", "2", "0", "7", "0x10", "10h", "size", "msg", "msg_end", ".loop", "$", "$$", "'a'",
             "missing", "rax", "1.5"]
    ops = ["+", "-", "*", "/", "%", "//", "%%", "&", "|", "^", "<<", ">>", "==", "!=", "<", ">",
           "<=", ">=", "&&", "||", "^^"]

    def build(depth: int) -> str:
        if depth == 0 or rng.random() < 0.3:
            return rng.choice(atoms)
        kind = rng.random()
        if kind < 0.15:
            return rng.choice(["-", "~", "!", "+"]) + build(depth - 1)
        if kind < 0.25:
            return "(" + build(depth - 1) + ")"
        if kind < 0.3:
            return f"{build(depth - 1)} ? {build(depth - 1)} : {build(depth - 1)}"
        op = rng.choice(ops)
        right = build(depth - 1)
        if op in ("<<", ">>"):
            # In parentheses with a small count: Python raises ValueError on a negative one.
            return f"({build(depth - 1)} {op} {rng.choice(['0', '1', '2', '7', '63', '64'])})"
        return f"{build(depth - 1)} {op} {right}"

    return [build(4) for _ in range(count)]


def python_expr_line(text: str) -> str:
    def canonical(name: str) -> str:
        return "main" + name if name.startswith(".") and not name.startswith("..") else name

    try:
        expr = parse_expr(text, canonical, lambda s: s in REGISTERS)
    except ExprError as e:
        return f"err {e}"
    head = f"ok {to_text(expr.node)} |" + "".join(" " + s for s in expr.symbols())
    head += f" | {int(bool(expr.registers()))} | "

    def lookup(name):
        if name not in LOOKUP:
            raise Unresolved(name)
        return LOOKUP[name]

    try:
        v = evaluate(expr.node, lookup, Addr(".text", 100), Addr(".text", 0))
    except Unresolved as e:
        return head + f"? {e}"
    except ExprError as e:
        return head + f"! {e}"
    if isinstance(v, Addr):
        return head + f"a {v.section} {v.offset & MASK}"
    return head + f"n {v & MASK}"


def test_expressions_match(tmp_path):
    texts = EXPRESSIONS + random_expressions(3000)
    path = tmp_path / "exprs.txt"
    path.write_text("\n".join(texts) + "\n", encoding="utf-8")
    compare([python_expr_line(t) for t in texts], run_tool("exprs", path))


# ------------------------------------------------------------------ statements

def expr_s(e) -> str:
    return "-" if e is None else f"{e.text}={to_text(e.node)}"


def reg_s(r) -> str:
    return "-" if r is None else r.name


def operand_s(o) -> str:
    if isinstance(o, Reg):
        return f"R:{o.reg.name}:{o.text}"
    if isinstance(o, Imm):
        return f"I:{expr_s(o.expr)}:{o.size or 0}:{int(o.strict)}:{o.jump or '-'}"
    assert isinstance(o, Mem)
    return (f"M:{o.size or 0}:{reg_s(o.base)}:{reg_s(o.index)}:{o.scale}:{expr_s(o.disp)}:"
            f"{reg_s(o.seg)}:{int(o.rel)}:{o.text}")


def directive_names(args: str) -> list[str]:
    out = []
    for part in args.split(","):
        part = part.strip()
        if part:
            words = part.split(":", 1)[0].strip().split()
            if words:
                out.append(words[0])
    return out


def op_s(op) -> str:
    if op is None:
        return "none"
    if isinstance(op, Instruction):
        return (f"ins {op.mnemonic} prefixes={','.join(op.prefixes)} times={expr_s(op.times)}"
                + "".join(f" [{operand_s(o)}]" for o in op.operands))
    if isinstance(op, Data):
        items = ""
        for it in op.items:
            body = expr_s(it.expr) if it.kind == "expr" else (it.data or b"").hex() if it.kind == "str" else ""
            items += f" [{it.kind}:{it.text}:{body}]"
        return f"data {op.keyword} {op.unit} times={expr_s(op.times)}{items} once={op.size_once()}"
    if isinstance(op, Reserve):
        return f"res {op.keyword} {op.unit} count={expr_s(op.count)} times={expr_s(op.times)}"
    if isinstance(op, Incbin):
        return f"incbin {op.args} times={expr_s(op.times)}"
    if isinstance(op, Equ):
        return f"equ {expr_s(op.expr)}"
    if isinstance(op, Directive):
        return f"dir {op.name} {int(op.bracketed)} {op.args} names={','.join(directive_names(op.args))}"
    assert isinstance(op, Unknown)
    return f"unknown {op.text} | {op.reason}"


def statement_s(i: int, st) -> str:
    lab = st.label
    head = f"{lab.name}:{int(lab.local)}{int(lab.colon)}{int(lab.special)} " if lab else "- "
    return f"statement {i} {head}{op_s(st.op)}"


LINES = [
    "main:", "    mov rax, [rel msg]", ".loop: dec rcx", "    jnz .loop", "other", ".x equ 5",
    "..@1.y: nop", "  jmp .loop", "lbl db 1, 2, 'abc', ?", "dw 'ab', 'abc'", "dd 1.5, -2.0, __float32__(1)",
    "times 4 db 0", "times (2*3) dw 1, 2", "times n resb 1", "buf resq 4", "incbin 'x.bin'",
    "times 2 incbin 'y'", "x equ 1 + y", "section .data", "[section .bss]", "[map all a.map]",
    "global main, f:function, :bad", "extern printf", "default rel", "mov eax, [msg]", "default abs",
    "mov eax, [msg]", "lock add [rax], 1", "rep movsb", "wait", "wait fninit", "o16 rep stosw",
    "push qword 1", "jmp short .loop", "call far [es:bx+si+4]", "mov ax, es:[bx]", "mov ax, [ds: si]",
    "mov eax, dword [rbx + rcx*4 + 16]", "lea rax, [rip + msg]", "mov rax, [rbx*1 + rcx]",
    "mov rax, [rax - rbx]", "mov rax, [rax + rbx + rcx]", "mov rax, [rax*rbx]", "mov [rel abs x], al",
    "mov byte [nosplit eax*2], 1", "mov eax, strict dword 5", "movzx eax, byte [rsi]", "mov rax, bytes",
    "mov rax, word1", "add eax, ", "add eax,, 1", "mov", "mov eax, [msg", "foo bar baz", "123 abc",
    "%line 5", "db", "db 1,", "db 5 dup (0)", "dw 'unterminated", "x: y:", "foo::", "$mov: ret",
    "label\tmov eax, 1", "mov\teax, 1", "vmovsd xmm0, [rax]", "cmpsd", "cmovnz eax, ebx",
    "  ; comment only", "lbl: ; comment", "a.b: c.d equ 3", "[bits 16]", "bits 32", "use16",
    "segment code", "absolute 0", "struc_x: resb 4", "..start:", "x: times 3 nop", "db `\\n`, 0",
    "mov eax, 'ab' + 1", "mov rax, __?float64?__(1.0)", "fld tword [x]", "fstp st1", "fxch st0",
    "ret 8", "retf", "int 21h", "in al, dx", "out 0x60, al", "dd msg_end - msg", "dq main.loop",
]


def test_lines_match(tmp_path):
    path = tmp_path / "lines.txt"
    path.write_text("\n".join(LINES) + "\n", encoding="utf-8")
    pplines = [PPLine(t, SrcPos(Path("x"), n), SrcPos(Path("x"), n), False) for n, t in enumerate(LINES, 1)]
    statements = parse_lines(pplines)
    compare([statement_s(i, st) for i, st in enumerate(statements)], run_tool("lines", path))


# ------------------------------------------------------------------ whole units

def u(v) -> str:
    return "-" if v is None else str(v & MASK)


def path_s(p) -> str:
    return str(p).lower()


def pos_s(sp) -> str:
    return f"{path_s(sp.file)}:{sp.line}"


def maybe_s(v) -> str:
    return "?" if v is None else ("1" if v else "0")


def python_unit_dump(unit: NasmUnit) -> list[str]:
    try:
        table = load_unit(unit)
    except PreprocessError:
        return ["erro"]
    pp = table.parsed.pp
    scan = pp.scan
    out = [f"file {path_s(f)}" for f in scan.files]
    for d in scan.directives:
        target = path_s(d.target) if d.target else "-"
        out.append(f"directive {d.name} {maybe_s(d.active)} {d.branch} {pos_s(d.pos)} {target} {d.args}")
    for b in scan.branches:
        content = (" " + ",".join(str(n) for n in b.content)) if b.content else ""
        out.append(f"branch {path_s(b.file)} {b.start} {b.end} {b.parent} {maybe_s(b.active)}{content}")
    for m in scan.macros:
        out.append(f"macro {m.name} {pos_s(m.pos)} {m.end} {maybe_s(m.active)} {m.params}")
    for p, args in scan.unresolved_includes:
        out.append(f"missing {pos_s(p)} {args}")
    for f, n in sorted({(path_s(f), n) for f, n in scan.invocations}):
        out.append(f"invocation {f}:{n}")
    for c in pp.conflicts:
        out.append(f"conflict {path_s(c.file)} {c.line} {int(bool(c.predicted))} {int(c.observed)}")
    for i, ln in enumerate(pp.lines):
        out.append(f"line {i} {pos_s(ln.pos)} {pos_s(ln.site)} {int(ln.expansion)} {ln.text}")
    out += [statement_s(i, st) for i, st in enumerate(table.statements)]
    for name, s in table.sections.items():
        out.append(f"section {name} {int(s.nobits)} {int(s.has_code)} {u(s.size)}")
    for name, s in table.symbols.items():
        out.append(f"symbol {name} {s.kind} {s.scope} {s.section or '-'} {u(s.value)} {pos_s(s.site)} "
                   f"{s.index} {int(s.local)} {int(s.special)} {u(s.size)} {s.unit or 0} {int(s.is_data)}")
    for name, st in table.strucs.items():
        out.append(f"struc {name} {st.size} {pos_s(st.site)}")
        out += [f"  field {f.name} {f.offset} {f.size} {f.unit or 0} {pos_s(f.site)}" for f in st.fields.values()]
    out += [f"global {n} {pos_s(p)}" for n, p in table.globals.items()]
    out += [f"extern {n} {pos_s(p)}" for n, p in table.externs.items()]
    out += [f"placement {i} {sec} {u(off)}" for i, (sec, off) in enumerate(table.placement)]
    out += [f"unresolved {i} {why}" for i, why in table.unresolved]
    out += [f"redefined {n} {pos_s(p)}" for n, p in table.redefined]
    return out


def check_unit(unit: NasmUnit, tmp_path: Path) -> None:
    config = tmp_path / "unit.json"
    config.write_text(json.dumps({"source": str(unit.source), "cwd": str(unit.cwd), "format": unit.format,
                                  "defines": unit.defines, "include_dirs": unit.include_dirs,
                                  "nasm": unit.nasm}), encoding="utf-8")
    expected = python_unit_dump(unit)
    actual = run_tool("unit", config)
    if expected == ["erro"]:
        assert actual.startswith("erro: nasm -E falhou"), actual
        return
    compare(expected, actual)


@pytest.mark.parametrize("variant", all_variants(), ids=str)
def test_corpus_units_match(variant, tmp_path):
    for unit in load_units(variant.config()):
        check_unit(unit, tmp_path)


def example_configs() -> list[ProjectConfig]:
    return [ProjectConfig.load(toml) for toml in sorted((REPO / "examples").glob("*/asmdbg.toml"))]


def example_units() -> list[NasmUnit]:
    return [unit for config in example_configs() for unit in load_units(config)]


# ------------------------------------------------------------------ units of a project

def win_s(p) -> str:
    return str(p).replace("/", "\\").lower()


def python_project_dump(config: ProjectConfig) -> list[str]:
    try:
        units = load_units(config)
    except (ValueError, FileNotFoundError) as e:
        return [f"erro: {e}"]
    return [f"unit {win_s(u.source)} cwd={win_s(u.cwd)} format={u.format} defines={'|'.join(u.defines)} "
            f"include={'|'.join(u.include_dirs)} flags={'|'.join(u.build_flags)} nasm={win_s(u.nasm)} "
            f"origin={u.origin}" for u in units]


def check_project(config: ProjectConfig, tmp_path: Path) -> None:
    fields = {"root": str(config.root), "cwd": str(config.cwd) if config.cwd else "",
              "build_dir": str(config.build_dir) if config.build_dir is not None else "",
              "sources": [str(s) for s in config.sources], "defines": list(config.defines),
              "include_dirs": [str(p) for p in config.include_dirs], "nasm_flags": list(config.nasm_flags),
              "format": config.nasm_format, "nasm": config.nasm or "", "toolchain_nasm": NASM}
    path = tmp_path / "project.json"
    path.write_text(json.dumps(fields), encoding="utf-8")
    compare(python_project_dump(config), run_tool("project", path))


@pytest.mark.parametrize("variant", all_variants(), ids=str)
def test_corpus_projects_match(variant, tmp_path):
    check_project(variant.config(), tmp_path)


def test_example_projects_match(tmp_path):
    for config in example_configs():
        check_project(config, tmp_path)


def test_compile_commands_project_matches(tmp_path):
    """A build folder with compile_commands.json, settings on top, a source listed twice."""
    src = tmp_path / "src"
    src.mkdir()
    for name in ("a.asm", "b.nasm", "c.asm"):
        (src / name).write_text("ret\n")
    entries = [
        {"directory": str(tmp_path), "file": "src/a.asm",
         "command": f'"{NASM}" -DWIN32 -I "inc dir/" -g -F cv8 -fwin64 -o a.obj src/a.asm'},
        {"directory": str(tmp_path), "file": str(src / "b.nasm"),
         "arguments": ["C:/no/such/nasm.exe", "-dX=1", "-iinc/", "-Ox", "-f", "elf64"]},
        {"directory": str(tmp_path), "file": "w.c", "command": "gcc -c w.c"},
    ]
    (tmp_path / "compile_commands.json").write_text(json.dumps(entries))
    toml = tmp_path / "asmdbg.toml"
    toml.write_text('build_dir = "."\nsources = ["src/a.asm", "src/c.asm"]\ndefines = ["WIN32", "EXTRA"]\n'
                    'include_dirs = ["more"]\n', encoding="utf-8")
    check_project(ProjectConfig.load(toml), tmp_path)


@pytest.mark.parametrize("unit", example_units(), ids=lambda u: u.source.name)
def test_example_units_match(unit, tmp_path):
    check_unit(unit, tmp_path)


@pytest.mark.skipif(not (BRICK_SMASH / "src").is_dir(), reason="Brick Smash ausente")
@pytest.mark.parametrize("fmt,defines", [("win64", ["WIN32"]), ("elf64", [])], ids=["win64", "elf64"])
def test_bricksmash_units_match(fmt, defines, tmp_path):
    for src in sorted((BRICK_SMASH / "src").glob("*.asm")):
        unit = NasmUnit(src, BRICK_SMASH / "cmake-build-debug", fmt, list(defines),
                        [str(BRICK_SMASH / "includes") + "/"], nasm=NASM)
        check_unit(unit, tmp_path)
