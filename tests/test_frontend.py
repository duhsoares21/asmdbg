"""Front-end: unidades NASM, varredura de diretivas e mapeamento nasm -E -> fonte."""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path

import pytest

from asmdbg.frontend.directives import scan_directives, strip_comment
from asmdbg.frontend.preprocess import parse_line_markers, preprocess
from asmdbg.frontend.units import NasmUnit, load_units, parse_nasm_args, read_compile_commands, split_command
from corpus_lib import all_variants

NASM = shutil.which("nasm")
needs_nasm = pytest.mark.skipif(NASM is None, reason="nasm nao encontrado no PATH")
# Copia congelada do Brick Smash (commit c524549, antes das correcoes do usuario): base de
# regressao estavel. O projeto vivo muda e hoje nao tem achados; so os testes que precisam do
# executavel compilado (autodetect) usam BRICK_SMASH_LIVE.
BRICK_SMASH = Path(os.environ.get("ASMDBG_BRICKSMASH", Path(__file__).parent / "fixtures" / "bricksmash_c524549"))
needs_bricksmash = pytest.mark.skipif(not (BRICK_SMASH / "src").is_dir(), reason="Brick Smash ausente")
BRICK_SMASH_LIVE = Path(os.environ.get("ASMDBG_BRICKSMASH_LIVE", "C:/Users/edusc/Documents/ASM/Brick Smash"))
needs_bricksmash_live = pytest.mark.skipif(not (BRICK_SMASH_LIVE / "src").is_dir(), reason="Brick Smash ausente")

# Macros embutidas do NASM cuja expansao e marcada com a linha da chamada.
BUILTIN_MACROS = {"struc", "endstruc", "istruc", "at", "iend", "align", "alignb", "sectalign"}


# ------------------------------------------------------------------ unidades
def test_split_command_windows_quoting():
    cmd = (
        r'C:\PROGRA~1\NASM\nasm.exe -I"C:/a b/inc" "-IC:/x y/includes/" -DWIN32 -f win64 '
        r'-o CMakeFiles\o.obj "C:\Users\e\a b\src\main.asm"'
    )
    argv = split_command(cmd, windows=True)
    assert argv == [
        r"C:\PROGRA~1\NASM\nasm.exe",
        "-IC:/a b/inc",
        "-IC:/x y/includes/",
        "-DWIN32",
        "-f",
        "win64",
        "-o",
        r"CMakeFiles\o.obj",
        r"C:\Users\e\a b\src\main.asm",
    ]
    flags = parse_nasm_args(argv)
    assert flags["format"] == "win64"
    assert flags["defines"] == ["WIN32"]
    assert flags["include_dirs"] == ["C:/a b/inc", "C:/x y/includes/"]


def test_split_command_backslash_before_quote():
    assert split_command(r'a "b\"c" d\\"e f"', windows=True) == ["a", 'b"c', "d\\e f"]


def test_parse_nasm_args_separate_values():
    flags = parse_nasm_args(["nasm", "-I", "inc/", "-D", "X=1", "-felf64", "a.asm"])
    assert flags == {"nasm": "nasm", "format": "elf64", "defines": ["X=1"], "include_dirs": ["inc/"], "build_flags": []}


def test_parse_nasm_args_build_flags():
    # Flags de debug/otimizacao do build: o BLD001 monta com elas (-F junto ou separado).
    flags = parse_nasm_args(["nasm", "-g", "-F", "cv8", "-Ox", "-fwin64", "-Iinc/", "a.asm"])
    assert flags["build_flags"] == ["-g", "-Fcv8", "-Ox"]
    assert flags["format"] == "win64" and flags["include_dirs"] == ["inc/"]
    assert parse_nasm_args(["nasm", "-Fdwarf", "-felf64"])["build_flags"] == ["-Fdwarf"]


def test_read_compile_commands(tmp_path):
    src = tmp_path / "src" / "a.asm"
    src.parent.mkdir()
    src.write_text("ret\n")
    entries = [
        {"directory": str(tmp_path), "file": str(src), "arguments": ["nasm", "-DWIN32", "-Iinc/", "-f", "win64", str(src)]},
        {"directory": str(tmp_path), "file": str(tmp_path / "w.c"), "command": "gcc -c w.c"},
    ]
    (tmp_path / "compile_commands.json").write_text(json.dumps(entries))
    units = read_compile_commands(tmp_path)
    assert len(units) == 1
    u = units[0]
    assert u.source == src.resolve() and u.cwd == tmp_path
    assert (u.format, u.defines, u.include_dirs, u.origin) == ("win64", ["WIN32"], ["inc/"], "compile_commands")
    assert u.nasm_args() == ["-f", "win64", "-DWIN32", "-Iinc/"]


# ------------------------------------------------------------------ %line
def test_parse_line_markers(tmp_path):
    src = tmp_path / "a b.asm"
    inc = tmp_path / "m.inc"
    text = "\n".join(
        [
            f"%line 2+1 {src}",
            "bits 64",
            "x:",
            f"%line 3+1 {inc}",  # corpo de macro (definida em m.inc:2-3)
            " dd 1",
            " dd 2",
            f"%line 6+1 {src}",
            "y:",
            "%line 7+0",  # expansao embutida (passo 0)
            "[absolute 0]",
            "foo:",
        ]
    )
    body = {(inc.resolve(), 2), (inc.resolve(), 3), (inc.resolve(), 4)}
    calls = {(src.resolve(), 4)}  # 'x:' na linha 3, chamada da macro na linha 4
    lines = parse_line_markers(text, src, tmp_path, body, calls)
    got = [(ln.text, ln.pos.file.name, ln.pos.line, ln.site.line, ln.expansion) for ln in lines]
    assert got == [
        ("bits 64", "a b.asm", 2, 2, False),
        ("x:", "a b.asm", 3, 3, False),
        (" dd 1", "m.inc", 3, 4, True),
        (" dd 2", "m.inc", 4, 4, True),
        ("y:", "a b.asm", 6, 6, False),
        ("[absolute 0]", "a b.asm", 7, 7, True),
        ("foo:", "a b.asm", 7, 7, True),
    ]


# ------------------------------------------------------------------ diretivas
def _scan(tmp_path, body: str, defines=(), fmt="win64", files: dict[str, str] | None = None):
    for name, content in (files or {}).items():
        (tmp_path / name).write_text(content)
    src = tmp_path / "t.asm"
    src.write_text(body)
    return scan_directives(NasmUnit(src, tmp_path, fmt, list(defines), [str(tmp_path / "inc") + "/"]))


def _active_lines(scan) -> dict[int, bool | None]:
    return {d.pos.line: d.active for d in scan.directives if d.name == "define"}


def test_scan_ifdef_else(tmp_path):
    body = "%ifdef WIN32\n%define A 1\n%else\n%define A 2\n%endif\n"
    assert _active_lines(_scan(tmp_path, body, ["WIN32"])) == {2: True, 4: False}
    assert _active_lines(_scan(tmp_path, body)) == {2: False, 4: True}


def test_scan_if_elif_expressions(tmp_path):
    body = (
        "%define LEVEL 2\n"  # 1
        "%if LEVEL == 1\n"
        "%define X 1\n"  # 3
        "%elif LEVEL >= 2 && (LEVEL << 1) == 4\n"
        "%define X 2\n"  # 5
        "%elif 1\n"
        "%define X 3\n"  # 7
        "%endif\n"
    )
    scan = _scan(tmp_path, body)
    assert _active_lines(scan) == {1: True, 3: False, 5: True, 7: False}
    assert scan.defines["X"] == "2"


def test_scan_nested_and_ifidn_format(tmp_path):
    body = (
        "%ifidn __OUTPUT_FORMAT__, win64\n"
        "  %ifndef NOAUDIO\n"
        "    %define AUDIO 1\n"  # 3
        "  %endif\n"
        "%else\n"
        "  %define AUDIO 0\n"  # 6
        "%endif\n"
    )
    assert _active_lines(_scan(tmp_path, body, fmt="win64")) == {3: True, 6: False}
    assert _active_lines(_scan(tmp_path, body, ["NOAUDIO"], fmt="win64")) == {3: False, 6: False}
    assert _active_lines(_scan(tmp_path, body, fmt="elf64")) == {3: False, 6: True}


def test_scan_unknown_condition_is_none(tmp_path):
    body = "%ifenv HOME\n%define A 1\n%endif\n"
    assert _active_lines(_scan(tmp_path, body)) == {2: None}


def test_scan_include_macro_and_invocation(tmp_path):
    (tmp_path / "inc").mkdir()
    files = {"inc/m.inc": "%macro PAIR 2\n  dd %1, %2\n%endmacro\n%imacro Lower 0\n  nop\n%endmacro\n"}
    body = '%include "m.inc"\n%ifmacro PAIR\n%define HAS 1\n%endif\nx: PAIR 1, 2\n  lower\n  mov eax, 1\n'
    scan = _scan(tmp_path, body, files=files)
    inc = (tmp_path / "inc" / "m.inc").resolve()
    assert scan.files == [(tmp_path / "t.asm").resolve(), inc]
    assert [m.name for m in scan.macros] == ["PAIR", "Lower"]
    assert scan.macro_body_lines() == {(inc, 2), (inc, 5)}
    assert _active_lines(scan) == {3: True}
    src = (tmp_path / "t.asm").resolve()
    assert scan.invocations == {(src, 5), (src, 6)}


def test_strip_comment_respects_strings():
    assert strip_comment('db "a;b", 0 ; c') == 'db "a;b", 0 '
    assert strip_comment("db 'x;' ; y") == "db 'x;' "


# ------------------------------------------------------------------ corpus e Brick Smash
def _first_token(s: str) -> str:
    s = strip_comment(s).strip().lstrip("[").strip()
    m = re.match(r"[^\s,\[\]:]+:?", s)
    return m.group(0).lower() if m else ""


def check_mapping(pp) -> list[str]:
    """Invariantes do mapeamento; devolve a lista de problemas."""
    problems = []
    if pp.conflicts:
        problems.append(f"conflitos %if: {pp.conflicts}")
    if pp.scan.unresolved_includes:
        problems.append(f"includes nao resolvidos: {pp.scan.unresolved_includes}")
    unknown = [b for b in pp.scan.branches if b.active is None]
    if unknown:
        problems.append(f"ramos sem avaliacao: {[(b.file.name, b.start) for b in unknown]}")
    texts: dict[Path, list[str]] = {}

    def src(pos):
        if pos.file not in texts:
            texts[pos.file] = pos.file.read_text(encoding="utf-8", errors="replace").splitlines()
        return texts[pos.file][pos.line - 1]

    invocations = pp.scan.invocations
    for ln in pp.code_lines():
        if ln.site != ln.pos:
            if (ln.site.file, ln.site.line) not in invocations:
                problems.append(f"site {ln.site.file.name}:{ln.site.line} nao e chamada de macro")
            continue
        s = src(ln.pos)
        a, b = _first_token(ln.text), _first_token(s)
        if a != b and b.rstrip(":") not in BUILTIN_MACROS and not ln.expansion:
            problems.append(f"{ln.pos.file.name}:{ln.pos.line}: {ln.text.strip()!r} vs {s.strip()!r}")
    return problems


@needs_nasm
@pytest.mark.parametrize("variant", all_variants(), ids=str)
def test_corpus_mapping(variant):
    for unit in load_units(variant.config()):
        pp = preprocess(unit)
        assert check_mapping(pp) == []
        # toda linha com EXPECT sai do nasm -E ou e uma diretiva ativa
        emitted = pp.emitted_sites()
        directives = {(d.pos.file, d.pos.line) for d in pp.scan.directives if d.active}
        for e in variant.expected:
            path = (variant.case.dir / e.file).resolve()
            if path == unit.source:
                assert (path, e.line) in emitted | directives, f"{e.file}:{e.line} sem mapeamento"


@needs_nasm
def test_hyg002_directives():
    variant = next(v for v in all_variants() if str(v) == "HYG002-bad")
    (unit,) = load_units(variant.config())
    pp = preprocess(unit)
    defines = {d.args.split()[0]: d for d in pp.scan.directives if d.name == "define"}
    marker = next(e.line for e in variant.expected if e.id == "HYG002")
    assert defines["TTF_CloseFont"].active is True
    assert defines["TTF_CloseFont"].pos.line == marker
    emitted = {ln.text.strip() for ln in pp.code_lines()}
    assert "[extern TTF_CloseFont_syv]" in emitted
    assert "[extern TTF_CloseFont]" not in emitted  # ramo %else inativo com WIN32


def _bricksmash_units(fmt: str, defines: list[str]) -> list[NasmUnit]:
    # Espelha o CMakeLists.txt (-I includes/, -DWIN32 no Windows). O compile_commands.json
    # do Brick Smash esta desatualizado (ver CONTINUIDADE.md), por isso nao e usado aqui.
    return [
        NasmUnit(src, BRICK_SMASH / "cmake-build-debug", fmt, defines, [str(BRICK_SMASH / "includes") + "/"])
        for src in sorted((BRICK_SMASH / "src").glob("*.asm"))
    ]


@needs_nasm
@needs_bricksmash
@pytest.mark.parametrize("fmt,defines", [("win64", ["WIN32"]), ("elf64", [])], ids=["win64", "elf64"])
def test_bricksmash_mapping(fmt, defines):
    units = _bricksmash_units(fmt, defines)
    assert len(units) == 16
    for unit in units:
        assert check_mapping(preprocess(unit)) == [], unit.source.name


@needs_nasm
@needs_bricksmash
def test_bricksmash_macro_sites():
    unit = next(u for u in _bricksmash_units("win64", ["WIN32"]) if u.source.name == "score.asm")
    pp = preprocess(unit)
    src = unit.source.read_text(encoding="utf-8").splitlines()
    expected = sorted(n for n, s in enumerate(src, 1) if re.search(r"\bSDL_(FRECT|COLOR)\b", s) and not s.lstrip().startswith("%"))
    sites = sorted({ln.site.line for ln in pp.code_lines() if ln.site != ln.pos and ln.site.file == unit.source})
    assert sites == expected


@needs_nasm
@needs_bricksmash
def test_bricksmash_every_invocation_has_its_expansion():
    """Cada chamada de %macro (ex.: LEVEL_BRICK em linhas seguidas) recebe a propria expansao."""
    for unit in _bricksmash_units("win64", ["WIN32"]):
        pp = preprocess(unit)
        sites: dict[tuple[Path, int], int] = {}
        for ln in pp.code_lines():
            if ln.site != ln.pos:
                key = (ln.site.file, ln.site.line)
                sites[key] = sites.get(key, 0) + 1
        assert set(sites) == pp.scan.invocations, unit.source.name
        if unit.source.name == "game.asm":
            level1 = sorted(n for f, n in sites if f.name == "level_1.inc")
            assert level1[:6] == [15, 16, 17, 18, 19, 20]
            assert all(sites[k] == 5 for k in sites if k[0].name.startswith("level_"))  # 5 x dd por tijolo


def test_parse_line_markers_consecutive_expansions(tmp_path):
    src = tmp_path / "a.asm"
    inc = tmp_path / "m.inc"
    text = "\n".join(
        [f"%line 1+1 {src}", "t:", f"%line 2+1 {inc}", " dd 1", " dd 2", f"%line 2+1 {inc}", " dd 3", " dd 4", f"%line 5+1 {src}", "ret"]
    )
    body = {(inc.resolve(), 2): 0, (inc.resolve(), 3): 0}
    calls = {(src.resolve(), 2), (src.resolve(), 3)}
    lines = parse_line_markers(text, src, tmp_path, body, calls)
    assert [(ln.text.strip(), ln.site.line) for ln in lines] == [("t:", 1), ("dd 1", 2), ("dd 2", 2), ("dd 3", 3), ("dd 4", 3), ("ret", 5)]
