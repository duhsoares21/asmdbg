"""C core, phase C2 (core/dos/srcmap): the C address <-> line map against the Python one.

The listing and the [map all] file that NASM writes are read on both sides. Then a real map is
built on the Python side (asmdbg/dos/srcmap.py, for a .COM and for a two-object .EXE), its lines
are handed to core/tests/dos_srcmap_tool (the C side cannot pick them yet: that needs the parser
of phase C3), the C side lays the sections out by itself (from the NASM map, or by linking the
build's objects), and both answer the same questions: the line at each address, the addresses of
each source line, the nearest symbol, the symbol addresses.

Skipped without the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.dos.machine import PSP_SEG
from asmdbg.dos.srcmap import com_source_map, dos_source_map, parse_map
from asmdbg.gdb.srcmap import parse_listing
from asmdbg.toolchain import resolve
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 (fixture)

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


def line_commands(smap) -> list[str]:
    return [f"line {cl.unit} {cl.stmt} {h(cl.section)} {cl.offset} {cl.size} {h(str(cl.site.file))} "
            f"{cl.site.line} {h(cl.text)}" for um in smap.units for cl in um.lines]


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
    for start, end in ((0, 0xFFFFF), (addrs[3], addrs[3]), (addrs[-1] + 1, 0xFFFFF)):
        commands.append(f"first {start} {end}")
        found = [x for x in addrs if start <= x <= end]
        answers.append(f"first {found[0] if found else '-'}")
    return commands, answers


def test_com_map_answers_like_python(tmp_path):
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    source = root / "src" / "main.asm"
    source.write_text(COM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    smap, _table = com_source_map(ProjectConfig.load(root / "asmdbg.toml"))
    commands = line_commands(smap)
    commands += [f"base {unit} {h(sec)} {a}" for (unit, sec), a in smap.bases.items()]
    commands += [f"symbol {h(n)} {a}" for n, a in smap.symbols.items()]
    commands.append("reindex")
    asked, answers = queries(smap, [source.resolve()])
    script = tmp_path / "script.txt"
    script.write_text("\n".join(commands + asked) + "\n", encoding="utf-8")
    assert run_tool("script", str(script)) == "\n".join(answers) + "\n"


def test_exe_map_lays_out_like_python(tmp_path):
    from asmdbg.toolchain.combuild import build_dos, obj_path

    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    for name, text in (("main", MAIN), ("lib", LIB)):
        (root / "src" / f"{name}.asm").write_text(text, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "exe"\nsources = ["src/main.asm", "src/lib.asm"]\n'
                                      'output = "build/prog.exe"\nentry_points = ["..start"]\n',
                                      encoding="utf-8")
    cfg = ProjectConfig.load(root / "asmdbg.toml")
    code, _exe = build_dos(cfg, NASM, out=lambda _line: None)
    assert code == 0
    smap, _tables = dos_source_map(cfg)
    objects = [obj_path(cfg, src) for src in cfg.sources]
    commands = line_commands(smap)
    commands.append(f"exe {smap.load_segment} " + " ".join(h(str(o)) for o in objects))
    publics = smap.link.publics
    commands += [f"default {h(n)} {a}" for n, a in smap.symbols.items() if n not in publics]
    commands += ["reindex", "dump"]
    dump = [f"base {unit} {sec} {a}" for (unit, sec), a in smap.bases.items()]
    dump += [f"symbol {n} {a}" for n, a in smap.symbols.items()]
    asked, answers = queries(smap, [Path(s).resolve() for s in cfg.sources])
    script = tmp_path / "script.txt"
    script.write_text("\n".join(commands + asked) + "\n", encoding="utf-8")
    assert run_tool("script", str(script)) == "\n".join(dump + answers) + "\n"
    assert any(n == "interno" for n in smap.symbols)        # a label that only the listing places
