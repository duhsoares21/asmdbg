"""Regras de higiene HYG001-HYG003 (F4): externs e %define."""

from __future__ import annotations

import fnmatch
import re

from asmdbg.analysis.program import Program
from asmdbg.cprotos.cparse import CProtos
from asmdbg.findings import Finding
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
                f = Finding("HYG001", loc, f"extern {name} nao e definido em nenhum .asm (global), nos fontes/headers C "
                            "nem em known_externs", subject=name)
                out.setdefault(f.dedup_key(), f)
            if not used_at[site]:
                f = Finding("HYG003", loc, f"extern {name} declarado e nunca usado", subject=name)
                out.setdefault(f.dedup_key(), f)
        for f in self.defines():
            out.setdefault(f.dedup_key(), f)
        return list(out.values())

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


def check_hygiene(prog: Program, protos: CProtos) -> list[Finding]:
    return HygieneRules(prog, protos).run()
