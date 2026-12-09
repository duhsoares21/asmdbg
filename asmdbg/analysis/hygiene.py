"""Regras de higiene HYG001-HYG003 (F4): externs e %define."""

from __future__ import annotations

import fnmatch
import os
import re
from pathlib import Path

from asmdbg.analysis.memory import writes_memory
from asmdbg.analysis.program import Program
from asmdbg.cprotos.cparse import CProtos
from asmdbg.findings import Finding, Location
from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.parser import (
    DATA_SIZES,
    DIRECTIVES,
    MNEMONICS,
    REGISTERS,
    RES_SIZES,
    SIZE_KEYWORDS,
    Data,
    Equ,
    Imm,
    Instruction,
    Mem,
    Reserve,
)

_IDENT = re.compile(r"^[A-Za-z_.?@$][\w.?$@#~]*$")
_KEYWORDS = {"rel", "abs", "strict", "short", "near", "far", "nosplit", "seg", "wrt", "times", "equ"}


def _expr_symbols(op) -> list[str]:
    out: list[str] = []
    if isinstance(op, Instruction):
        for o in op.operands:
            if isinstance(o, Imm):
                out += o.expr.symbols()
            elif isinstance(o, Mem):
                out += o.symbols
        if op.times is not None:
            out += op.times.symbols()
    elif isinstance(op, Data):
        for it in op.items:
            if it.expr is not None:
                out += it.expr.symbols()
        if op.times is not None:
            out += op.times.symbols()
    elif isinstance(op, Reserve):
        out += op.count.symbols()
    elif isinstance(op, Equ):
        out += op.expr.symbols()
    return out


class HygieneRules:
    def __init__(self, prog: Program, protos: CProtos):
        self.p = prog
        self.protos = protos
        self.known = list(prog.cfg.known_externs)  # aceita curinga fnmatch (ex.: "SDL_*")

    def resolved(self, name: str) -> bool:
        return (
            name in self.p.global_defs
            or name in self.protos.funcs
            or name in self.protos.variables
            or any(fnmatch.fnmatchcase(name, k) for k in self.known)
        )

    def run(self) -> list[Finding]:
        out: dict = {}
        used_at: dict[SrcPos, bool] = {}
        extern_names: dict[SrcPos, str] = {}
        for u in self.p.units:
            for st in u.table.statements:
                if st.label is not None and not st.label.colon and st.op is None:
                    f = Finding("HYG005", self.p.location(st.site),
                                f"label {st.label.name} sem ':'; o NASM aceita a forma, mas use dois-pontos para deixar a definicao explicita",
                                subject=st.label.name)
                    out.setdefault(f.dedup_key(), f)
            for name, site in u.table.globals.items():
                sym = u.table.symbols.get(name)
                if sym is None or sym.kind == "extern":
                    f = Finding("HYG004", self.p.location(site), f"global {name} declarado sem label ou definicao correspondente",
                                subject=name)
                    out.setdefault(f.dedup_key(), f)
            refs = set()
            for st in u.table.statements:
                refs.update(_expr_symbols(st.op))
            for name, site in u.table.externs.items():
                extern_names[site] = name
                used_at[site] = used_at.get(site, False) or name in refs
        for site, name in extern_names.items():
            loc = self.p.location(site)
            if not self.resolved(name):
                local = self._local_defs(name)
                hint = (f"; existe {name} sem global em {', '.join(sorted({p for p, _ in local}))}: falta global {name} la"
                        if local else "")
                f = Finding("HYG001", loc, f"extern {name} nao e definido em nenhum .asm (global), nos fontes/headers C "
                            f"nem em known_externs{hint}", subject=name, related=[l for _, l in local])
                out.setdefault(f.dedup_key(), f)
            if not used_at[site]:
                f = Finding("HYG003", loc, f"extern {name} declarado e nunca usado", subject=name)
                out.setdefault(f.dedup_key(), f)
        for f in self.defines() + self.unused_data() + self.unused_wrappers() + self.includes() + self.shadowed_globals():
            out.setdefault(f.dedup_key(), f)
        return list(out.values())

    # ------------------------------------------------------------ HYG006 / HYG007
    def unused_data(self) -> list[Finding]:
        """Dados nunca referenciados (HYG006) ou so escritos (HYG007), agregados por linha de definicao
        (um dado de include conta como usado se alguma unidade que o inclui o le)."""
        c_text = "\n".join(p.read_text(encoding="utf-8", errors="replace") for p in self.p.cfg.c_sources if p.exists())
        reads: dict[str, set[str]] = {}  # chave de escopo -> nomes lidos
        writes: dict[str, set[str]] = {}
        extern_names: set[str] = set()
        for u in self.p.units:
            extern_names |= set(u.table.externs)
        for u in self.p.units:
            rd, wr = reads.setdefault(str(u.index), set()), writes.setdefault(str(u.index), set())
            for st in u.table.statements:
                op = st.op
                if isinstance(op, Instruction):
                    for k, o in enumerate(op.operands):
                        if isinstance(o, Mem):
                            names = set(o.symbols)
                            if writes_memory(op, k) and op.mnemonic not in ("xchg", "xadd", "cmpxchg"):
                                wr |= names  # inc/add [x] tambem: le so para escrever de volta
                            else:
                                rd |= names
                        elif isinstance(o, Imm):
                            rd |= set(o.expr.symbols())  # endereco tomado: conta como uso
                    if op.times is not None:
                        rd |= set(op.times.symbols())
                elif op is not None and not isinstance(op, Instruction):
                    rd |= set(_expr_symbols(op))
        by_site: dict = {}
        for u in self.p.units:
            for name, sym in u.table.symbols.items():
                if sym.kind != "label" or sym.special or sym.section is None or sym.section in u.code_sections \
                        or sym.section == "*abs*":
                    continue
                if name in u.table.strucs or "." in name and name.rsplit(".", 1)[0] in u.table.strucs:
                    continue
                is_global = name in u.table.globals
                used_r = name in reads[str(u.index)]
                used_w = name in writes[str(u.index)]
                if is_global:
                    if name in extern_names or re.search(rf"\b{re.escape(name)}\b", c_text):
                        used_r = True  # usado por outra unidade ou pelo C (a outra unidade responde por si)
                rec = by_site.setdefault(sym.site, [name, False, False])
                rec[1] |= used_r
                rec[2] |= used_w
        out = []
        for site, (name, used_r, used_w) in by_site.items():
            if used_r:
                continue
            if used_w:
                out.append(Finding("HYG007", self.p.location(site), f"{name} e escrito mas nunca lido: o valor guardado "
                                   "nao tem efeito", subject=name))
            else:
                out.append(Finding("HYG006", self.p.location(site), f"{name} e definido e nunca referenciado",
                                   subject=name))
        return out

    # ------------------------------------------------------------ HYG009
    def _local_defs(self, name: str) -> list[tuple[str, Location]]:
        """Definicoes de 'name' como label nao-global (arquivo, local), uma por linha de definicao."""
        out: dict[Location, str] = {}
        for u in self.p.units:
            sym = u.table.symbols.get(name)
            if sym is None or sym.kind != "label" or sym.local or sym.special or sym.section in (None, "*abs*"):
                continue
            if name in u.table.globals or name in u.table.externs:
                continue
            loc = self.p.location(sym.site)
            out.setdefault(loc, Path(sym.site.file).name)
        return [(f, loc) for loc, f in out.items()]

    def shadowed_globals(self) -> list[Finding]:
        """Label sem global com o mesmo nome de um global de outra unidade: as referencias do arquivo vao
        para a copia local, enquanto quem declara extern usa a outra (a escrita de um nao chega no outro)."""
        extern_sites: dict[str, list[tuple[int, SrcPos]]] = {}
        for u in self.p.units:
            for name, site in u.table.externs.items():
                extern_sites.setdefault(name, []).append((u.index, site))
        out: dict[SrcPos, Finding] = {}
        for u in self.p.units:
            for name, sym in u.table.symbols.items():
                owner = self.p.global_defs.get(name)
                if owner is None or owner == u.index or sym.kind != "label" or sym.local or sym.special:
                    continue
                if sym.section in (None, "*abs*") or name in u.table.globals or name in u.table.externs:
                    continue
                if name in u.table.strucs or "." in name and name.rsplit(".", 1)[0] in u.table.strucs:
                    continue
                if sym.site in out:
                    continue
                gsym = self.p.units[owner].table.symbols[name]
                gfile = Path(self.p.units[owner].table.parsed.pp.unit.source).name
                here = Path(sym.site.file).name
                users = sorted({Path(self.p.units[i].table.parsed.pp.unit.source).name
                                for i, _ in extern_sites.get(name, []) if i != u.index})
                what = "codigo" if sym.section in u.code_sections else "dado"
                via = (f"; {', '.join(users)} (extern {name}) {'usam' if len(users) > 1 else 'usa'} o de {gfile}, "
                       f"entao o que {here} grava ou chama aqui nao chega {'neles' if len(users) > 1 else 'nele'}"
                       ) if users else ""
                out[sym.site] = Finding(
                    "HYG009", self.p.location(sym.site),
                    f"{name} ({what}) e definido em {here} sem global, mas {gfile} exporta outro {name} (global): as "
                    f"referencias de {here} usam esta copia local{via}. Se e a mesma variavel/funcao, apague esta "
                    f"definicao e declare extern {name}; se e outra, renomeie",
                    subject=name,
                    related=[self.p.location(gsym.site)] + [self.p.location(s) for i, s in extern_sites.get(name, [])
                                                            if i != u.index])
        return list(out.values())

    # ------------------------------------------------------------ HYG008
    def unused_wrappers(self) -> list[Finding]:
        refs: set[str] = set()
        for u in self.p.units:
            for st in u.table.statements:
                refs.update(_expr_symbols(st.op))
        texts = {p: p.read_text(encoding="utf-8", errors="replace") for p in self.p.cfg.c_sources if p.exists()}
        out = []
        for name, fn in sorted(self.protos.funcs.items()):
            if not fn.defined or fn.file not in texts or name in refs or name == "main":
                continue
            lines = texts[fn.file].splitlines()
            head = lines[fn.line - 1] if 0 < fn.line <= len(lines) else ""
            if re.match(r"\s*static\b", head):
                continue
            calls_in_c = sum(len(re.findall(rf"\b{re.escape(name)}\s*\(", t)) for t in texts.values())
            if calls_in_c > 1:  # a definicao conta uma vez; o resto sao chamadas em C
                continue
            rel = Location(os.path.relpath(fn.file, self.p.cfg.root).replace("\\", "/"), fn.line)
            out.append(Finding("HYG008", rel, f"{name} e definida em {Path(fn.file).name} e nunca chamada pelo asm nem "
                               "pelo C do projeto", subject=name))
        return out

    # ------------------------------------------------------------ INC001 / INC002
    def includes(self) -> list[Finding]:
        out = []
        contributes: dict[Path, list] = {}  # include -> [(unidade, statement da 1a definicao)]
        inc_sites: dict[Path, list] = {}
        for u in self.p.units:
            scan = u.table.parsed.pp.scan
            seen: dict[Path, int] = {}
            first: dict[Path, object] = {}
            for d in scan.directives:
                if d.name != "include" or not d.active or d.target is None:
                    continue
                t = d.target.resolve()
                seen[t] = seen.get(t, 0) + 1
                first.setdefault(t, d.pos)
                inc_sites.setdefault(t, []).append(d.pos)
                if seen[t] == 2 and not _guarded(t):
                    g = _guard_name(t)
                    prev = self.p.location(first[t])
                    out.append(Finding("INC001", self.p.location(d.pos),
                                       f"{t.name} e incluido de novo aqui (1a vez em {prev.file}:{prev.line}) e nao tem "
                                       f"guarda, entao struc, equ e macros dele sao definidos duas vezes; corrija em "
                                       f"{t.name} (nao neste %include): envolva todo o conteudo dele com %ifndef {g} + "
                                       f"%define {g} antes da primeira linha de codigo e %endif depois da ultima "
                                       f"({g} so marca que o arquivo ja foi incluido; nao e usado em outro lugar)",
                                       related=[prev], subject=t.name))
            for i, st in enumerate(u.table.statements):
                if not isinstance(st.op, (Instruction, Data, Reserve)):
                    continue
                sec = u.table.placement[i][0] if i < len(u.table.placement) else None
                if sec in (None, "*abs*"):
                    continue  # campos de struc / [absolute]: nao ocupam espaco na unidade
                f = Path(st.site.file).resolve()
                if f == Path(u.table.parsed.pp.unit.source).resolve() or f not in seen:
                    continue
                lst = contributes.setdefault(f, [])
                if not any(x[0] == u.index for x in lst):
                    lst.append((u.index, i))
        for inc, lst in sorted(contributes.items()):
            if len(lst) < 2:
                continue
            unit, i = lst[0]
            st = self.p.units[unit].table.statements[i]
            what = "codigo" if isinstance(st.op, Instruction) else "dados"
            out.append(Finding("INC002", self.p.location(st.site),
                               f"{inc.name} define {what} e e incluido por {len(lst)} unidades: cada uma recebe uma copia "
                               "propria (alteracoes numa nao aparecem nas outras; um global duplicado nao linka); "
                               "defina uma vez num .asm e deixe no include so extern/equ/struc/macros",
                               related=[self.p.location(pos) for pos in inc_sites.get(inc, [])], subject=inc.name))
        return out

    def defines(self) -> list[Finding]:
        out = []
        seen = set()
        for u in self.p.units:
            scan = u.table.parsed.pp.scan
            declared = set(u.table.externs) | set(u.table.globals) | {
                n for n, s in u.table.symbols.items() if s.kind != "extern"
            }
            macros = {m.name.lower() for m in scan.macros}
            define_names = {d.args.split()[0] for d in scan.directives if d.name.endswith("define") and d.args.split()}
            for d in scan.active_defines():
                parts = d.args.split(None, 1)
                if len(parts) != 2 or "(" in parts[0]:
                    continue
                value = parts[1].strip()
                if (d.pos.file, d.pos.line) in seen:
                    continue
                if not _IDENT.match(value) or value[0].isdigit():
                    continue
                low = value.lower()
                if (low in REGISTERS or low in MNEMONICS or low in DATA_SIZES or low in RES_SIZES or low in SIZE_KEYWORDS
                        or low in DIRECTIVES or low in _KEYWORDS or low in macros or value in define_names):
                    continue
                if value in declared:
                    continue
                seen.add((d.pos.file, d.pos.line))
                out.append(Finding("HYG002", self.p.location(d.pos),
                                   f"%define {parts[0]} aponta para {value}, que nao e extern, global nem label",
                                   subject=parts[0]))
        return out


def _logical(path: Path) -> list[str]:
    from asmdbg.frontend import overlay

    try:
        text = overlay.read_text(path)
    except OSError:
        return []
    return [line.split(";", 1)[0].strip() for line in text.splitlines() if line.split(";", 1)[0].strip()]


def _guarded(path: Path) -> bool:
    """%ifndef X / %define X no inicio e %endif no fim."""
    lines = _logical(path)
    if len(lines) < 3:
        return False
    m = re.match(r"%ifndef\s+(\S+)$", lines[0], re.I)
    return bool(m) and re.match(rf"%define\s+{re.escape(m.group(1))}\b", lines[1], re.I) is not None \
        and lines[-1].lower().startswith("%endif")


def _guard_name(path: Path) -> str:
    return re.sub(r"\W", "_", path.name).upper()


def check_hygiene(prog: Program, protos: CProtos) -> list[Finding]:
    return HygieneRules(prog, protos).run()
