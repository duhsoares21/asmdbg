"""Mapa endereco <-> linha do fonte asm, sem depender de informacao de depuracao.

No Windows o NASM so gera CodeView (-F cv8), que o gdb nao le: o gdb sozinho nao mostra
linhas de .asm. Aqui o texto do 'nasm -E' (ja com cada linha ligada ao fonte original) e
montado de novo com listagem (-l): a linha k da listagem e a linha k do texto
pre-processado, com offset na secao. O endereco de carga de cada secao vem de um label do
objeto cujo endereco o gdb conhece (base = endereco(label) - offset(label)).
"""

from __future__ import annotations

import bisect
import re
import subprocess
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.objfile import ABS, UND, read_coff, read_elf64
from asmdbg.frontend.parser import Instruction
from asmdbg.frontend.symbols import SymbolTable

_LST = re.compile(r"^\s*(\d+)\s+([0-9A-Fa-f]{8})\s+([0-9A-Fa-f?()\[\]<>]+)(-?)\s")


@dataclass(frozen=True)
class CodeLine:
    unit: int
    stmt: int
    section: str
    offset: int
    size: int
    site: SrcPos
    text: str
    code: tuple[int | None, ...] = ()  # bytes da listagem; None = campo relocado (o linker preenche)


@dataclass
class UnitMap:
    unit: int
    lines: list[CodeLine] = field(default_factory=list)
    labels: dict[str, tuple[str, int]] = field(default_factory=dict)  # nome -> (secao, offset)
    globals: set[str] = field(default_factory=set)


def parse_listing(text: str) -> dict[int, tuple[int, int]]:
    """linha do fonte da listagem -> (offset, bytes) das linhas que emitem codigo/dados."""
    out: dict[int, tuple[int, int]] = {}
    for raw in text.splitlines():
        m = _LST.match(raw)
        if not m:
            continue
        n, off, data = int(m.group(1)), int(m.group(2), 16), m.group(3)
        size = len(re.sub(r"[^0-9A-Fa-f]", "", data)) // 2 if "?" not in data else 0
        if n in out:
            o, s = out[n]
            if o + s == off or off == o:
                out[n] = (o, s + size) if off != o else (o, s)
            continue
        out[n] = (off, size)
    return out


def listing_bytes(text: str) -> dict[int, list[int | None]]:
    """linha da listagem -> bytes que ela emite; os de campos relocados ([..], (..)) ficam None.

    Serve para conferir o mapa contra o executavel: so os bytes fora de relocacao sao fixos."""
    out: dict[int, list[int | None]] = {}
    for raw in text.splitlines():
        m = _LST.match(raw)
        if not m or "?" in m.group(3):
            continue
        n, data = int(m.group(1)), m.group(3)
        found: list[int | None] = []
        depth = 0
        digits = ""
        for ch in data:
            if ch in "[(<":
                depth += 1
            elif ch in "])>":
                depth -= 1
            else:
                digits += ch
                if len(digits) == 2:
                    found.append(None if depth else int(digits, 16))
                    digits = ""
        out.setdefault(n, []).extend(found)
    return out


def code_lines(index: int, table: SymbolTable, listing: dict[int, tuple[int, int]],
               code: dict[int, list[int | None]] | None = None) -> list[CodeLine]:
    """Linhas de instrucao da unidade: linha k da listagem = linha k do texto pre-processado."""
    pp = table.parsed.pp
    # linha do texto pre-processado -> statement (parse_lines pula linhas vazias)
    stmt_of: dict[int, int] = {}
    k = 0
    for n, ln in enumerate(pp.lines, 1):
        if ln.text.strip():
            stmt_of[n] = k
            k += 1
    out = []
    for n, (off, size) in sorted(listing.items()):
        si = stmt_of.get(n)
        if si is None or si >= len(table.statements):
            continue
        st = table.statements[si]
        sec = table.placement[si][0]
        if not isinstance(st.op, Instruction) or size == 0:
            continue
        found = (code or {}).get(n, [])
        out.append(CodeLine(index, si, sec, off, size, st.site, st.line.text.strip(),
                            tuple(found) if len(found) == size else ()))
    return out


def build_unit_map(index: int, table: SymbolTable, workdir: Path | None = None) -> UnitMap:
    pp = table.parsed.pp
    unit = pp.unit
    um = UnitMap(index)
    with tempfile.TemporaryDirectory(dir=workdir) as tmp:
        t = Path(tmp)
        src = t / "pp.asm"
        src.write_text("\n".join(ln.text for ln in pp.lines) + "\n", encoding="utf-8")
        lst, obj = t / "pp.lst", t / "pp.o"
        r = subprocess.run([unit.nasm, "-f", unit.format, "-l", str(lst), "-o", str(obj), str(src)],
                           cwd=unit.cwd, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError("nasm (listagem) falhou: " + r.stderr.decode("utf-8", "replace"))
        lst_text = lst.read_text(encoding="utf-8", errors="replace")
        listing = parse_listing(lst_text)
        code = listing_bytes(lst_text)
        data = obj.read_bytes()
        syms = read_elf64(data) if data[:4] == b"\x7fELF" else read_coff(data)
    um.lines = code_lines(index, table, listing, code)
    for name, (sec, val) in syms.symbols.items():
        if sec not in (ABS, UND):
            um.labels[name] = (sec, val)
    um.globals = set(syms.globals)
    return um


class SourceMap:
    """Enderecos de execucao <-> linhas asm de todas as unidades."""

    def __init__(self, tables: list[SymbolTable], workdir: Path | None = None):
        self.units = [build_unit_map(i, t, workdir) for i, t in enumerate(tables)]
        self.bases: dict[tuple[int, str], int] = {}
        self._addrs: list[int] = []
        self._lines: list[CodeLine] = []
        # (unidade, secao) cujos bytes no executavel nao conferem com a listagem: fonte alterado
        # depois do build (ou outras flags). Ficam sem endereco: um breakpoint ali cairia no meio
        # de uma instrucao (int3 que corrompe o codigo e derruba o programa).
        self.mismatched: list[tuple[int, str]] = []

    def candidate_labels(self) -> list[tuple[int, str, str, int]]:
        """(unidade, label, secao, offset) preferindo globais, para resolver as bases."""
        out = []
        for um in self.units:
            seen = set()
            for name in sorted(um.labels, key=lambda n: (n not in um.globals, n.startswith(".."), n)):
                sec, off = um.labels[name]
                if sec in seen:
                    continue
                if not any(cl.section == sec for cl in um.lines):
                    continue
                out.append((um.unit, name, sec, off))
                seen.add(sec)
        return out

    def resolve(self, address_of) -> None:
        """address_of(nome) -> endereco ou None. Fixa a base de cada (unidade, secao)."""
        for um in self.units:
            secs = {cl.section for cl in um.lines}
            for sec in secs:
                names = sorted((n for n, (s, _o) in um.labels.items() if s == sec),
                               key=lambda n: (n not in um.globals, n.startswith(".."), n))
                for name in names:
                    a = address_of(name)
                    if a is not None:
                        self.bases[(um.unit, sec)] = a - um.labels[name][1]
                        break
        self.reindex()

    def verify(self, read_memory) -> None:
        """Confere os bytes fixos de cada linha com a memoria do programa (read_memory(addr, n) ->
        bytes | None) e tira a base das secoes que nao conferem. Chamar depois de resolve()."""
        for um in self.units:
            by_sec: dict[str, list[CodeLine]] = {}
            for cl in um.lines:
                if cl.code and (um.unit, cl.section) in self.bases:
                    by_sec.setdefault(cl.section, []).append(cl)
            for sec, lines in by_sec.items():
                base = self.bases[(um.unit, sec)]
                start = min(cl.offset for cl in lines)
                end = max(cl.offset + cl.size for cl in lines)
                mem = read_memory(base + start, end - start)
                if not mem or len(mem) < end - start:
                    continue
                for cl in lines:
                    at = cl.offset - start
                    if any(b is not None and b != mem[at + k] for k, b in enumerate(cl.code)):
                        del self.bases[(um.unit, sec)]
                        self.mismatched.append((um.unit, sec))
                        break
        self.reindex()

    def mismatched_line(self, file: Path, line: int) -> bool:
        """A linha tem codigo numa secao que o verify() tirou do mapa."""
        f = Path(file).resolve()
        bad = set(self.mismatched)
        return any((um.unit, cl.section) in bad and cl.site.line == line and cl.site.file == f
                   for um in self.units for cl in um.lines)

    def reindex(self) -> None:
        """Refaz a busca por endereco a partir de ``bases``."""
        pairs = []
        for um in self.units:
            for cl in um.lines:
                b = self.bases.get((um.unit, cl.section))
                if b is not None:
                    pairs.append((b + cl.offset, cl))
        pairs.sort(key=lambda p: p[0])
        self._addrs = [a for a, _ in pairs]
        self._lines = [c for _, c in pairs]

    def address(self, cl: CodeLine) -> int | None:
        b = self.bases.get((cl.unit, cl.section))
        return None if b is None else b + cl.offset

    def lookup(self, addr: int) -> CodeLine | None:
        k = bisect.bisect_right(self._addrs, addr) - 1
        if k < 0:
            return None
        cl = self._lines[k]
        return cl if addr < self._addrs[k] + cl.size else None

    def addresses_for(self, file: Path, line: int) -> list[int]:
        f = Path(file).resolve()
        out = []
        for um in self.units:
            for cl in um.lines:
                if cl.site.line == line and cl.site.file == f:
                    a = self.address(cl)
                    if a is not None:
                        out.append(a)
        return sorted(set(out))

    def lines_of(self, file: Path) -> dict[int, list[int]]:
        f = Path(file).resolve()
        out: dict[int, list[int]] = {}
        for um in self.units:
            for cl in um.lines:
                if cl.site.file == f:
                    a = self.address(cl)
                    if a is not None:
                        out.setdefault(cl.site.line, []).append(a)
        return out
