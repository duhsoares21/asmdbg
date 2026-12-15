"""C core, phase C2 (core/dos/srcmap): the C address <-> line map against the Python one.

The listing and the [map all] file that NASM writes are read on both sides. Then a real map is
built on both sides from the same NASM units (asmdbg/dos/srcmap.py and core/dos/program: the
front end picks the instruction lines, the sections are laid out from the NASM map or by linking
the objects), and both answer the same questions: the line at each address, the addresses of
each source line, the nearest symbol, the symbol addresses, the size of each symbol. The DOS
programs of the rule corpus and of the examples are compared the same way.

Skipped without the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import json
import subprocess
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.dos.machine import PSP_SEG
from asmdbg.dos.srcmap import dos_source_map, parse_map
from asmdbg.frontend.units import load_units
from asmdbg.gdb.srcmap import parse_listing
from asmdbg.toolchain import resolve
from corpus_lib import all_variants
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 (fixture)

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

DOS_SRCMAP_TOOL = BUILD / "tests" / "dos_srcmap_tool.exe"

COM = """org 100h
section .text
inicio:
    mov ah, 09h
    mov dx, msg
    int 21h
    call rotina
    mov ax, 4C00h
    int 21h

rotina:
    mov cx, 3
.volta:
    loop .volta
    ret

section .data
msg: db "uma mensagem bem longa para ocupar mais de uma linha da listagem$"
tabela: times 20 dw 1234h
section .bss
buffer: resb 64
"""

MAIN = """bits 16
extern imprime
global msg

segment code
..start:
    mov ax, data
    mov ds, ax
    mov dx, msg
    call imprime
    call far longe
    mov ax, 4C00h
    int 21h

segment code2
longe:
    retf

segment data
msg: db "oi do exe$"
interno: dw 0

segment stack stack
    resb 256
"""

LIB = """bits 16
global imprime
segment code
imprime:
    mov ah, 09h
    int 21h
    ret
"""


def run_tool(*args: str) -> str:
    result = subprocess.run([str(DOS_SRCMAP_TOOL), *args], capture_output=True)
    assert result.returncode == 0, result.stdout.decode("utf-8", "replace")
    return result.stdout.decode("utf-8").replace("\r\n", "\n")


def h(text: str) -> str:
    return text.encode("utf-8").hex() or "-"


def test_listing_and_nasm_map(tmp_path):
    asm, lst, mp = tmp_path / "p.asm", tmp_path / "p.lst", tmp_path / "p.map"
    asm.write_text(COM + f"[map all {mp.as_posix()}]\n", encoding="utf-8", newline="\n")
    subprocess.run([NASM, "-f", "bin", "-l", str(lst), "-o", str(tmp_path / "p.com"), str(asm)],
                   check=True)
    listing = parse_listing(lst.read_text(encoding="utf-8", errors="replace"))
    assert run_tool("listing", str(lst)) == "".join(f"{n} {o} {s}\n" for n, (o, s) in listing.items())
    sections, symbols = parse_map(mp.read_text(encoding="utf-8", errors="replace"))
    expected = [f"section {n} {v}" for n, v in sections.items()] + [f"symbol {n} {v}" for n, v in symbols.items()]
    assert run_tool("map", str(mp)) == "\n".join(expected) + "\n"
    assert len(listing) >= 10 and len(symbols) > 4

    script = tmp_path / "layout.txt"
    script.write_text(f"com {h(str(mp))} {PSP_SEG}\ndump\n", encoding="utf-8")
    base = PSP_SEG << 4
    expected = [f"base 0 {n} {base + v}" for n, v in sections.items()]
    expected += [f"symbol {n} {base + v}" for n, v in symbols.items()]
    assert run_tool("script", str(script)) == "\n".join(expected) + "\n"


def program_commands(cfg: ProjectConfig, tmp_path: Path) -> list[str]:
    """Build the map on the C side from the project's units."""
    units = [{"source": str(u.source), "cwd": str(u.cwd), "format": u.format, "defines": u.defines,
              "include_dirs": u.include_dirs, "nasm": u.nasm} for u in load_units(cfg)]
    path = tmp_path / "units.json"
    path.write_text(json.dumps(units), encoding="utf-8")
    return [f"program {'exe' if cfg.is_exe else 'com'} {h(str(path))}", "maplines", "dump"]


def map_dump(smap, tables) -> list[str]:
    """What maplines, dump and size print for the Python map."""
    out = [f"line {cl.unit} {cl.stmt} {cl.section} {cl.offset} {cl.size} {str(cl.site.file).lower()} "
           f"{cl.site.line} {cl.text}" for um in smap.units for cl in um.lines]
    out += [f"base {unit} {sec} {a}" for (unit, sec), a in smap.bases.items()]
    out += [f"symbol {n} {a}" for n, a in smap.symbols.items()]
    return out


def size_queries(tables) -> tuple[list[str], list[str]]:
    names = sorted({n for t in tables for n in t.symbols} | {" msg ", "nao_existe"})
    answers = []
    for n in names:
        size = next((int(t.symbols[n.strip()].size) for t in tables
                     if n.strip() in t.symbols and t.symbols[n.strip()].size), 0)
        answers.append(f"size {size & ((1 << 64) - 1)}")
    return [f"size {h(n)}" for n in names], answers


def queries(smap, files: list[Path]) -> tuple[list[str], list[str]]:
    """The query commands, and the Python map's answers."""
    commands, answers = [], []
    addrs = smap._addrs
    for a in range(min(addrs) - 2, max(addrs) + 6):
        commands.append(f"lookup {a}")
        cl = smap.lookup(a)
        answers.append(f"lookup {cl.unit} {cl.stmt} {cl.site.line} {cl.text}" if cl else "lookup -")
        commands.append(f"symbol_at {a}")
        answers.append(f"symbol_at {smap.symbol_at(a) or '-'}")
    for f in files:
        count = len(f.read_text(encoding="utf-8").splitlines())
        for n in range(0, count + 2):
            for spelling in (str(f), str(f).upper().replace("\\", "/")):
                commands.append(f"addresses {h(spelling)} {n}")
                answers.append("addresses" + "".join(f" {a}" for a in smap.addresses_for(Path(spelling), n)))
        commands.append(f"lines {h(str(f))}")
        lines = smap.lines_of(f)
        answers.append(f"lines {len(lines)}")
        answers += [f"  {n}:" + "".join(f" {a}" for a in addresses) for n, addresses in lines.items()]
    for name in [*smap.symbols, "nao_existe"]:
        commands.append(f"address {h(name)}")
        a = smap.symbol_address(name)
        answers.append(f"address {a if a is not None else '-'}")
    for start, end in ((0, 0xFFFFF), (addrs[len(addrs) // 2],) * 2, (addrs[-1] + 1, 0xFFFFF)):
        commands.append(f"first {start} {end}")
        found = [x for x in addrs if start <= x <= end]
        answers.append(f"first {found[0] if found else '-'}")
    return commands, answers


def compare_program(cfg: ProjectConfig, tmp_path: Path, files: list[Path]) -> None:
    smap, tables = dos_source_map(cfg)
    asked, answers = queries(smap, files) if smap._addrs else ([], [])
    sizes, size_answers = size_queries(tables)
    script = tmp_path / "script.txt"
    script.write_text("\n".join(program_commands(cfg, tmp_path) + asked + sizes) + "\n", encoding="utf-8")
    expected = map_dump(smap, tables) + answers + size_answers
    actual = run_tool("script", str(script)).split("\n")[:-1]
    for n, (a, b) in enumerate(zip(expected, actual)):
        assert b == a, f"line {n}:\n  python: {a}\n  c:      {b}"
    assert len(actual) == len(expected)


def test_com_map_answers_like_python(tmp_path):
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    source = root / "src" / "main.asm"
    source.write_text(COM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    compare_program(ProjectConfig.load(root / "asmdbg.toml"), tmp_path, [source.resolve()])


def test_exe_map_lays_out_like_python(tmp_path):
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    for name, text in (("main", MAIN), ("lib", LIB)):
        (root / "src" / f"{name}.asm").write_text(text, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "exe"\nsources = ["src/main.asm", "src/lib.asm"]\n'
                                      'output = "build/prog.exe"\nentry_points = ["..start"]\n',
                                      encoding="utf-8")
    cfg = ProjectConfig.load(root / "asmdbg.toml")
    smap, _tables = dos_source_map(cfg)
    assert any(n == "interno" for n in smap.symbols)        # a label that only the listing places
    compare_program(cfg, tmp_path, [Path(s).resolve() for s in cfg.sources])


def dos_configs() -> list[tuple[str, ProjectConfig]]:
    out = [(str(v), v.config()) for v in all_variants() if v.config().is_dos]
    out += [(t.parent.name, ProjectConfig.load(t)) for t in sorted((REPO / "examples").glob("*/asmdbg.toml"))
            if ProjectConfig.load(t).is_dos]
    return out


@pytest.mark.parametrize("name,cfg", dos_configs(), ids=[n for n, _ in dos_configs()])
def test_dos_programs_map_like_python(name, cfg, tmp_path):
    try:
        dos_source_map(cfg)
    except RuntimeError as e:          # nasm refuses the program (a corpus case about it)
        script = tmp_path / "script.txt"
        script.write_text("\n".join(program_commands(cfg, tmp_path)[:1]) + "\n", encoding="utf-8")
        assert run_tool("script", str(script)).startswith("erro: nasm (listagem) falhou"), e
        return
    compare_program(cfg, tmp_path, [Path(s).resolve() for s in cfg.sources])
