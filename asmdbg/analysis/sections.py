"""Secoes e montagem real: SEC001, SEC002 e BLD001.

SEC001: no COFF (win32/win64) o NASM so conhece .text/.data/.rdata/.bss/.pdata/.xdata; qualquer
outro nome sem atributo (.rodata, .const, foo...) vira secao de CODIGO executavel.
SEC002: dados que caem na .text porque nenhuma diretiva section os precede (inicio da unidade)
ou porque vem de um include que nao declara secao.
BLD001: monta cada unidade como o build (flags -g/-F inclusas) e reporta erro ou queda do NASM.
O nasm -E usado pelo resto da analise so pre-processa: erros de montagem e falhas da geracao de
debug (NASM 3 com -F cv8 cai com 0xC0000005 em certas combinacoes de secoes) passavam sem aviso.
"""

from __future__ import annotations

import os
import re
import subprocess
import tempfile
from pathlib import Path

from asmdbg.analysis.program import Program
from asmdbg.findings import Finding
from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.parser import Data, Directive, Instruction, Reserve

COFF_FORMATS = ("win32", "win64", "coff")
COFF_KNOWN = (".text", ".data", ".rdata", ".bss", ".pdata", ".xdata")
COFF_ATTRS = ("code", "text", "data", "rdata", "bss", "info")
_ERROR = re.compile(r"^(?P<file>.+?):(?P<line>\d+): (?:error|fatal): (?P<msg>.*)$")


def _section_args(d: Directive) -> tuple[str, list[str]]:
    parts = d.args.split()
    return (parts[0] if parts else ".text"), [p.lower() for p in parts[1:]]


def _coff_exec(name: str, attrs: list[str]) -> bool:
    """Secao vira codigo no COFF: nome desconhecido sem atributo de tipo (code/data/rdata/bss/info)."""
    if any(a.split("=")[0] in COFF_ATTRS for a in attrs):
        return any(a in ("code", "text") for a in attrs)
    return name == ".text" or name not in COFF_KNOWN


class SectionRules:
    def __init__(self, prog: Program):
        self.p = prog

    def run(self) -> list[Finding]:
        return self.unknown_coff() + self.data_in_text() + self.build()

    def _unit(self, u):
        return u.table.parsed.pp.unit

    # ------------------------------------------------------------ SEC001
    def exec_sections(self, u) -> dict[str, SrcPos | None]:
        """Secoes executaveis da unidade com conteudo -> diretiva que a abriu (None = .text implicita)."""
        fmt = self._unit(u).format
        opened: dict[str, SrcPos | None] = {}
        execs: dict[str, bool] = {}
        content: set[str] = set()
        for i, st in enumerate(u.table.statements):
            sec = u.table.placement[i][0] if i < len(u.table.placement) else None
            if isinstance(st.op, Directive) and st.op.name in ("section", "segment"):
                name, attrs = _section_args(st.op)
                if fmt in COFF_FORMATS:
                    execs.setdefault(name, _coff_exec(name, attrs))
                else:
                    execs.setdefault(name, name.startswith(".text"))
                if not st.line.expansion:
                    opened.setdefault(name, st.site)
            elif isinstance(st.op, (Data, Reserve, Instruction)) and sec not in (None, "*abs*"):
                content.add(sec)
        execs.setdefault(".text", True)
        return {n: opened.get(n) for n in content if execs.get(n, n == ".text")}

    def unknown_coff(self) -> list[Finding]:
        out: list[Finding] = []
        seen: set[tuple[str, int]] = set()
        for u in self.p.units:
            fmt = self._unit(u).format
            if fmt not in COFF_FORMATS:
                continue
            has_code: set[str] = set()
            has_data: set[str] = set()
            for i, st in enumerate(u.table.statements):
                sec = u.table.placement[i][0] if i < len(u.table.placement) else None
                if isinstance(st.op, Instruction):
                    has_code.add(sec)
                elif isinstance(st.op, (Data, Reserve)):
                    has_data.add(sec)
            for i, st in enumerate(u.table.statements):
                if not (isinstance(st.op, Directive) and st.op.name in ("section", "segment")) or st.line.expansion:
                    continue
                name, attrs = _section_args(st.op)
                if name == ".text" or not _coff_exec(name, attrs) or name in has_code or name not in has_data:
                    continue
                loc = self.p.location(st.site)
                if (loc.file, loc.line) in seen:
                    continue
                seen.add((loc.file, loc.line))
                suggestion = ".data" if name.lower().startswith((".data", "data", "_data")) else ".rdata"
                out.append(Finding("SEC001", loc,
                                   f"section {name} nao e um nome que o NASM conheca no {fmt} (so .text, .data, .rdata, "
                                   f".bss, .pdata, .xdata): ela vira secao de CODIGO executavel com os dados dentro. "
                                   f"Troque por section {suggestion} (o nome tambem monta no elf64) ou, para manter "
                                   f"{name} fora do Windows, use %ifdef WIN32 / section {suggestion} / %else / "
                                   f"section {name} / %endif",
                                   subject=name))
        return out

    # ------------------------------------------------------------ SEC002
    def data_in_text(self) -> list[Finding]:
        out: list[Finding] = []
        by_site: dict[tuple[str, int], Finding] = {}
        for u in self.p.units:
            unit = self._unit(u)
            src = Path(unit.source).resolve()
            explicit = False  # alguma diretiva section escrita pelo usuario ja apareceu
            last_run: tuple[Path, str] | None = None
            for i, st in enumerate(u.table.statements):
                sec = u.table.placement[i][0] if i < len(u.table.placement) else None
                op = st.op
                if isinstance(op, Directive) and op.name in ("section", "segment") and not st.line.expansion:
                    explicit = True
                    last_run = None
                    continue
                if isinstance(op, Instruction):
                    last_run = None
                    continue
                if not isinstance(op, (Data, Reserve)) or sec != ".text":
                    continue
                f = Path(st.site.file).resolve()
                if explicit and f == src:
                    continue  # dado escrito de proposito depois de section .text no proprio .asm
                if last_run == (f, sec):
                    continue  # mesmo bloco: um achado por trecho
                last_run = (f, sec)
                loc = self.p.location(st.site)
                key = (loc.file, loc.line)
                if key in by_site:
                    if src.name not in by_site[key].message:
                        by_site[key].message = by_site[key].message.replace(" (unidades: ", f" (unidades: {src.name}, ")
                    continue
                if f != src:
                    why = (f"{f.name} nao declara secao e o %include dele esta antes de qualquer section"
                           if not explicit else f"{f.name} nao declara secao e o %include dele esta numa secao .text")
                    where = f"no comeco de {f.name}, antes dos dados"
                else:
                    why = "nenhuma diretiva section antes deste ponto (o NASM comeca em .text)"
                    where = "antes desta linha"
                label = f" ({st.label.name})" if st.label is not None else ""
                fnd = Finding("SEC002", loc,
                              f"dados{label} caem na secao .text: {why}; ficam executaveis e misturados ao codigo "
                              f"(unidades: {src.name}). Escreva section .data (ou .rdata para constantes, .bss para "
                              f"res*) {where}",
                              subject=f.name)
                by_site[key] = fnd
                out.append(fnd)
        return out

    # ------------------------------------------------------------ BLD001
    def build(self) -> list[Finding]:
        out: list[Finding] = []
        for u in self.p.units:
            unit = self._unit(u)
            args = unit.build_args()
            with tempfile.TemporaryDirectory(prefix="asmdbg-bld-") as tmp:
                rc, err = _assemble(unit, args, Path(tmp))
                if rc == 0:
                    continue
                plain = [a for a in args if a != "-g" and not a.startswith("-F")]
                rc_plain = _assemble(unit, plain, Path(tmp))[0] if plain != args else rc
            src = Path(unit.source).resolve()
            shown = " ".join(a for a in args if a == "-g" or a.startswith(("-F", "-O"))) or "-f " + unit.format
            m = next((m for m in map(_ERROR.match, err.splitlines()) if m), None)
            if m is not None and not _crashed(rc):
                f = Path(m["file"])
                f = (f if f.is_absolute() else Path(unit.cwd) / f).resolve()
                loc = self.p.location(SrcPos(f, int(m["line"])))
                out.append(Finding("BLD001", loc,
                                   f"o NASM nao monta {src.name} (com {shown}): {m['msg'].strip()}; o nasm -E da analise "
                                   "so pre-processa, entao este erro so aparece na compilacao",
                                   subject=src.name))
                continue
            code = _exit_text(rc)
            msg = f"o NASM terminou com falha interna ({code}) sem mensagem ao montar {src.name} com {shown}, como o build faz"
            related = []
            if rc_plain == 0 and plain != args:
                msg += "; sem as flags de debug a unidade monta, entao a falha esta na geracao de debug"
                execs = self.exec_sections(u)
                if len(execs) >= 2:
                    files: dict[str, set[str]] = {}
                    for i, st in enumerate(u.table.statements):
                        sec = u.table.placement[i][0] if i < len(u.table.placement) else None
                        if sec in execs and isinstance(st.op, (Data, Reserve, Instruction)):
                            files.setdefault(sec, set()).add(Path(st.line.pos.file).name)
                    desc = "; ".join(f"{n}: {', '.join(sorted(files.get(n, ())))}" for n in sorted(execs))
                    msg += (f". A unidade tem {len(execs)} secoes executaveis com linhas de arquivos diferentes ({desc}), "
                            "combinacao que derruba o NASM 3 com -F cv8: deixe so a .text executavel (SEC001) ou tire "
                            "dela os dados vindos de include (SEC002); qualquer um dos dois costuma bastar")
                    related = [self.p.location(execs[n]) for n in sorted(execs) if execs[n] is not None]
                    for i, st in enumerate(u.table.statements):
                        sec = u.table.placement[i][0] if i < len(u.table.placement) else None
                        if (sec in execs and isinstance(st.op, (Data, Reserve))
                                and Path(st.site.file).resolve() != src):
                            loc = self.p.location(st.site)
                            if loc not in related:
                                related.append(loc)
                            break
            elif err.strip():
                msg += f": {err.strip().splitlines()[-1]}"
            out.append(Finding("BLD001", self.p.location(SrcPos(src, 1)), msg, related=related, subject=src.name))
        return out


def _assemble(unit, args: list[str], out_dir: Path) -> tuple[int, str]:
    from asmdbg.frontend import overlay

    obj = out_dir / (Path(unit.source).stem + ".o")
    with overlay.materialized(unit.source) as (src, extra, fix):
        cmd = [unit.nasm, *args, *extra, "-o", str(obj), src]
        try:
            r = subprocess.run(cmd, cwd=unit.cwd, capture_output=True, timeout=120)
        except subprocess.TimeoutExpired:
            return -9, "tempo esgotado (120 s)"
        return r.returncode, fix(r.stderr.decode("utf-8", errors="replace"))


def _crashed(rc: int) -> bool:
    """Saida anormal: sinal (POSIX) ou codigo de excecao NTSTATUS (Windows), nao o 1 de erro do NASM."""
    return rc < 0 or rc >= 0xC0000000


def _exit_text(rc: int) -> str:
    if rc < 0:
        return f"sinal {-rc}"
    if os.name == "nt" and rc >= 0xC0000000:
        names = {0xC0000005: "acesso invalido a memoria", 0xC00000FD: "estouro de pilha"}
        return f"codigo 0x{rc:08X}" + (f", {names[rc]}" if rc in names else "")
    return f"codigo {rc}"


def check_sections(prog: Program) -> list[Finding]:
    return SectionRules(prog).run()
