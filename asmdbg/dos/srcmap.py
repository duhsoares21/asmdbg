"""Mapa endereco <-> linha do .asm de um programa DOS: .COM (nasm -f bin) e .EXE (nasm -f obj + linker).

O texto do ``nasm -E`` (cada linha ligada ao fonte original) e montado de novo com listagem
(-l) e um ``[map all]`` no fim: a listagem da o offset de cada linha dentro da secao e o map da
o endereco (vstart) de cada secao e dos labels. Enderecos aqui sao lineares
(segmento do PSP * 16 + offset), os mesmos dos breakpoints da maquina.
"""

from __future__ import annotations

import re
import subprocess
import tempfile
from pathlib import Path

from asmdbg.config import ProjectConfig
from asmdbg.dos.machine import PSP_SEG
from asmdbg.frontend.symbols import SymbolTable, load_unit
from asmdbg.frontend.units import load_units
from asmdbg.gdb.srcmap import SourceMap, UnitMap, code_lines, parse_listing

_SECTION = re.compile(r"^\s*([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)\s+(progbits|nobits)\s+(\S+)")
_SYMBOL = re.compile(r"^\s*([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)\s+(\S+)\s*$")


def parse_map(text: str) -> tuple[dict[str, int], dict[str, int]]:
    """(secao -> vstart, label -> endereco virtual) do map do NASM no formato bin."""
    sections: dict[str, int] = {}
    symbols: dict[str, int] = {}
    part = ""
    for line in text.splitlines():
        if line.startswith("-- "):
            part = line[3:].split(" ", 1)[0].lower()
            continue
        if part == "sections":
            m = _SECTION.match(line)
            if m:
                sections[m.group(6)] = int(m.group(1), 16)
        elif part == "symbols":
            m = _SYMBOL.match(line)
            if m:
                symbols[m.group(3)] = int(m.group(2), 16)
    return sections, symbols


class ComSourceMap(SourceMap):
    """SourceMap de uma unidade -f bin; ``symbols`` = label -> endereco linear."""

    def __init__(self, table: SymbolTable, workdir: Path | None = None, segment: int = PSP_SEG):
        pp = table.parsed.pp
        unit = pp.unit
        with tempfile.TemporaryDirectory(dir=workdir) as tmp:
            t = Path(tmp)
            src, lst, out, mp = t / "pp.asm", t / "pp.lst", t / "pp.bin", t / "pp.map"
            # o [map] vai no fim: nao muda a numeracao das linhas da listagem
            src.write_text("\n".join(ln.text for ln in pp.lines) + f"\n[map all {mp.as_posix()}]\n", encoding="utf-8")
            r = subprocess.run([unit.nasm, "-f", "bin", "-l", str(lst), "-o", str(out), str(src)],
                               cwd=unit.cwd, capture_output=True)
            if r.returncode != 0:
                raise RuntimeError("nasm (listagem) falhou: " + r.stderr.decode("utf-8", "replace"))
            listing = parse_listing(lst.read_text(encoding="utf-8", errors="replace"))
            sections, symbols = parse_map(mp.read_text(encoding="utf-8", errors="replace"))
        um = UnitMap(0)
        um.lines = code_lines(0, table, listing)
        base = segment << 4
        self.units = [um]
        self.bases = {(0, sec): base + vstart for sec, vstart in sections.items()}
        self.symbols = {name: base + v for name, v in symbols.items()}
        self._addrs = []
        self._lines = []
        self.reindex()

    def symbol_address(self, name: str) -> int | None:
        return self.symbols.get(name)

    def symbol_at(self, addr: int) -> str | None:
        """Label mais proximo em ou antes de addr (para nomear funcoes na pilha)."""
        best, name = -1, None
        for n, a in self.symbols.items():
            if best < a <= addr and not n.startswith(".."):
                best, name = a, n
        return name


_SEG_FIX = re.compile(r"\[ssss\]")


class ExeSourceMap(SourceMap):
    """SourceMap de um .EXE (X7): cada unidade e montada de novo (texto do nasm -E, -f obj, listagem) e os
    objetos sao ligados pelo mesmo linker do build, na mesma ordem: a base de cada (unidade, segmento) e
    a contribuicao dele na imagem, carregada em PSP+10h."""

    def __init__(self, tables: list[SymbolTable], workdir: Path | None = None, load_segment: int = PSP_SEG + 0x10):
        from asmdbg.dos.omf import link, read_obj

        modules = []
        self.units = []
        listings = []
        with tempfile.TemporaryDirectory(dir=workdir) as tmp:
            t = Path(tmp)
            for i, table in enumerate(tables):
                pp = table.parsed.pp
                unit = pp.unit
                src, lst, obj = t / f"u{i}.asm", t / f"u{i}.lst", t / f"u{i}.obj"
                src.write_text("\n".join(ln.text for ln in pp.lines) + "\n", encoding="utf-8")
                r = subprocess.run([unit.nasm, "-f", "obj", "-l", str(lst), "-o", str(obj), str(src)],
                                   cwd=unit.cwd, capture_output=True)
                if r.returncode != 0:
                    raise RuntimeError("nasm (listagem) falhou: " + r.stderr.decode("utf-8", "replace"))
                text = _SEG_FIX.sub("[0000]", lst.read_text(encoding="utf-8", errors="replace"))
                listing = parse_listing(text)
                listings.append(listing)
                modules.append(read_obj(obj.read_bytes(), str(unit.source)))
                um = UnitMap(i)
                um.lines = code_lines(i, table, listing)
                self.units.append(um)
        self.link = link(modules)
        base = load_segment << 4
        self.load_segment = load_segment
        self.bases = {(i, sec): base + lin for (i, sec), lin in self.link.contribs.items()}
        self.symbols = {n: base + (fr << 4) + off for n, (fr, off) in self.link.publics.items()}
        for i, table in enumerate(tables):
            self._labels(i, table, listings[i], base)
        self._addrs = []
        self._lines = []
        self.reindex()

    def _labels(self, i: int, table: SymbolTable, listing: dict[int, tuple[int, int]], base: int) -> None:
        """Endereco de cada label: offset calculado (dados) ou o da primeira linha emitida depois dele."""
        line_of: dict[int, int] = {}
        k = 0
        for n, ln in enumerate(table.parsed.pp.lines, 1):
            if ln.text.strip():
                line_of[k] = n
                k += 1
        for name, sym in table.symbols.items():
            if sym.kind != "label" or sym.section is None:
                continue
            b = self.bases.get((i, sym.section))
            if b is None:
                continue
            off = sym.value
            if off is None:
                for j in range(sym.index, len(table.statements)):
                    if table.placement[j][0] != sym.section:
                        continue
                    n = line_of.get(j)
                    if n is not None and n in listing:
                        off = listing[n][0]
                        break
            if off is not None:
                self.symbols.setdefault(name, b + off)

    def symbol_address(self, name: str) -> int | None:
        return self.symbols.get(name)

    def symbol_at(self, addr: int) -> str | None:
        best, name = -1, None
        for n, a in self.symbols.items():
            if best < a <= addr and not n.startswith(".."):
                best, name = a, n
        return name


def dos_source_map(cfg: ProjectConfig, workdir: Path | None = None):
    """(mapa, tabelas) do programa DOS do projeto: .COM (so sources[0]) ou .EXE (todas as unidades)."""
    if cfg.is_exe:
        tables = [load_unit(u) for u in load_units(cfg)]
        return ExeSourceMap(tables, workdir), tables
    smap, table = com_source_map(cfg, workdir)
    return smap, [table]


def com_source_map(cfg: ProjectConfig, workdir: Path | None = None) -> tuple[ComSourceMap, SymbolTable]:
    """Mapa do programa .COM do projeto (so sources[0] e montado no build)."""
    unit = load_units(cfg)[0]
    table = load_unit(unit)
    return ComSourceMap(table, workdir), table
