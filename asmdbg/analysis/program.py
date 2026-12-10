"""Visao do projeto inteiro para as analises: unidades, funcoes, fluxo de controle.

Funcao (catalogo): label nao-local em secao de codigo que e alvo de call, declarado global,
entry point, ou orfao (a instrucao anterior nao cai nele por fluxo e nenhum salto o alcanca).
Dono de um label/instrucao = a funcao cujo inicio o precede no fonte (mesma unidade e secao).
"""

from __future__ import annotations

import fnmatch
import os
from dataclasses import dataclass, field

from asmdbg.config import ProjectConfig
from asmdbg.findings import Location
from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.expr import Sym
from asmdbg.frontend.parser import Data, Equ, Imm, Incbin, Instruction, Mem, Reg, Reserve, Statement
from asmdbg.frontend.symbols import SymbolTable, load_unit
from asmdbg.frontend.units import load_units

JCC = {"j" + cc for cc in "o no b c nae ae nb nc e z ne nz be na a nbe s ns p pe np po l nge ge nl le ng g nle".split()}
JCC |= {"jcxz", "jecxz", "jrcxz", "loop", "loope", "loopne", "loopz", "loopnz", "xbegin"}
RETS = {"ret", "retn", "retq", "retf", "iret", "iretd", "iretq", "sysret", "sysexit"}
STOPS = {"ud2", "ud0", "ud1", "hlt"}


@dataclass(frozen=True)
class FuncKey:
    unit: int
    name: str


@dataclass
class Function:
    key: FuncKey
    label_index: int  # statement do label
    entry: int | None  # primeira instrucao
    site: SrcPos
    reasons: set[str] = field(default_factory=set)  # call | global | entry | orphan

    @property
    def name(self) -> str:
        return self.key.name


@dataclass
class Target:
    """Destino de call/jmp."""

    kind: str  # function | label | external | indirect
    name: str | None = None
    func: Function | None = None
    index: int | None = None  # instrucao destino (function/label)
    unit: int | None = None


class UnitView:
    def __init__(self, index: int, table: SymbolTable):
        self.index = index
        self.table = table
        self.code_sections = {n for n, s in table.sections.items() if s.has_code}
        self.order: dict[str, list[int]] = {}
        self.pos: dict[int, tuple[str, int]] = {}
        for i, (sec, _off) in enumerate(table.placement):
            st = table.statements[i]
            if sec in self.code_sections and (st.label is not None or st.op is not None) and not isinstance(st.op, Equ):
                lst = self.order.setdefault(sec, [])
                self.pos[i] = (sec, len(lst))
                lst.append(i)

    def st(self, i: int) -> Statement:
        return self.table.statements[i]

    def instr(self, i: int) -> Instruction:
        op = self.table.statements[i].op
        assert isinstance(op, Instruction)
        return op

    def first_instr_from(self, i: int) -> int | None:
        """Primeira instrucao no statement i ou depois dele, na mesma secao."""
        if i not in self.pos:
            return None
        sec, k = self.pos[i]
        for j in self.order[sec][k:]:
            op = self.table.statements[j].op
            if isinstance(op, Instruction):
                return j
            if isinstance(op, (Data, Reserve, Incbin)):
                return None
        return None

    def next_instr(self, i: int) -> int | None:
        sec, k = self.pos[i]
        lst = self.order[sec]
        return self.first_instr_from(lst[k + 1]) if k + 1 < len(lst) else None

    def prev_instr(self, i: int) -> int | None:
        sec, k = self.pos[i]
        for j in reversed(self.order[sec][:k]):
            op = self.table.statements[j].op
            if isinstance(op, Instruction):
                return j
            if isinstance(op, (Data, Reserve, Incbin)):
                return None
        return None

    def code_label(self, name: str) -> int | None:
        s = self.table.symbols.get(name)
        if s is None or s.kind != "label" or s.section not in self.code_sections:
            return None
        return s.index


def falls_through(ins: Instruction) -> bool:
    return ins.mnemonic not in RETS and ins.mnemonic not in STOPS and ins.mnemonic != "jmp"


def branch_symbol(ins: Instruction) -> str | None:
    """Nome do destino direto de call/jmp/jcc (None = indireto ou sem operando)."""
    if not ins.operands:
        return None
    op = ins.operands[0]
    if isinstance(op, Imm) and isinstance(op.expr.node, Sym):
        return op.expr.node.name
    return None


class Program:
    def __init__(self, cfg: ProjectConfig, tables: list[SymbolTable] | None = None):
        self.cfg = cfg
        if tables is None:
            tables = [load_unit(u) for u in load_units(cfg)]
        self.units = [UnitView(i, t) for i, t in enumerate(tables)]
        self.global_defs: dict[str, int] = {}
        for u in self.units:
            for n in u.table.globals:
                s = u.table.symbols.get(n)
                if s is not None and s.kind not in ("extern", "common"):
                    self.global_defs.setdefault(n, u.index)
        self.functions: dict[FuncKey, Function] = {}
        self._find_functions()
        self._owner_cache: dict[tuple[int, int], Function | None] = {}

    # ------------------------------------------------------------ resolucao
    def defined_in(self, unit: int, name: str) -> int | None:
        """Unidade que define 'name' visto de 'unit' (local primeiro, depois global)."""
        s = self.units[unit].table.symbols.get(name)
        if s is not None and s.kind not in ("extern", "common"):
            return unit
        return self.global_defs.get(name)

    def is_internal(self, name: str) -> bool:
        return name in self.global_defs or any(
            (s := u.table.symbols.get(name)) is not None and s.kind not in ("extern", "common") for u in self.units
        )

    def abi_of(self, name: str | None, internal: bool) -> str:
        if internal:
            return self.function_abi(name)
        if name is not None:
            for r in self.cfg.abi_rules:
                if fnmatch.fnmatchcase(name, r.match):
                    return r.abi
        return self.cfg.default_abi

    def function_abi(self, name: str | None) -> str:
        """ABI de uma funcao asm do projeto: [[abi_rule]] que case com o nome dela (ex.: main,
        chamada pela CRT na ABI da plataforma), senao internal_abi."""
        if name is not None:
            for r in self.cfg.abi_rules:
                if fnmatch.fnmatchcase(name, r.match):
                    return r.abi
        return self.cfg.internal_abi

    def jump_targets(self, unit: int) -> set[int]:
        """Instrucoes (statement) alvo de jmp/jcc nesta unidade."""
        cache = self.__dict__.setdefault("_jt_cache", {})
        if unit not in cache:
            out: set[int] = set()
            view = self.units[unit]
            for sec in view.order.values():
                for i in sec:
                    op = view.st(i).op
                    if isinstance(op, Instruction) and op.mnemonic != "call" and (op.mnemonic == "jmp" or op.mnemonic in JCC):
                        t = self.target(unit, op)
                        if t.unit == unit and t.index is not None:
                            out.add(t.index)
            cache[unit] = out
        return cache[unit]

    def target(self, unit: int, ins: Instruction) -> Target:
        name = branch_symbol(ins)
        if name is None:
            return Target("indirect")
        u = self.defined_in(unit, name)
        if u is None:
            return Target("external", name)
        view = self.units[u]
        li = view.code_label(name)
        if li is None:
            return Target("external", name)  # simbolo de dados chamado: trata como externo
        f = self.functions.get(FuncKey(u, name))
        if f is not None:
            return Target("function", name, f, f.entry, u)
        return Target("label", name, None, view.first_instr_from(li), u)

    # ------------------------------------------------------------ funcoes
    def _find_functions(self) -> None:
        seeds: dict[FuncKey, set[str]] = {}
        jumped: set[tuple[int, str]] = set()
        for u in self.units:
            for sec in u.order.values():
                for i in sec:
                    op = u.st(i).op
                    if not isinstance(op, Instruction):
                        continue
                    name = branch_symbol(op)
                    if name is None:
                        continue
                    du = self.defined_in(u.index, name)
                    if du is None or self.units[du].code_label(name) is None:
                        continue
                    if op.mnemonic == "call":
                        seeds.setdefault(FuncKey(du, name), set()).add("call")
                    else:
                        jumped.add((du, name))
            for n in u.table.globals:
                if u.code_label(n) is not None:
                    seeds.setdefault(FuncKey(u.index, n), set()).add("global")
        for n in self.cfg.entry_points:
            du = self.defined_in(0, n) if self.units else None
            if du is None:
                for u in self.units:
                    if u.code_label(n) is not None:
                        du = u.index
                        break
            if du is not None and self.units[du].code_label(n) is not None:
                seeds.setdefault(FuncKey(du, n), set()).add("entry")
        for u in self.units:
            for sec in u.order.values():
                prev_start: int | None = None  # posicao (na secao) do inicio da funcao anterior
                for k, i in enumerate(sec):
                    lab = u.st(i).label
                    if lab is None or lab.local or lab.special:
                        continue
                    key = FuncKey(u.index, lab.name)
                    sym = u.table.symbols.get(lab.name)
                    if sym is None or sym.index != i:
                        continue
                    if key in seeds:
                        prev_start = k
                        continue
                    prev = u.prev_instr(i)
                    fall = prev is not None and falls_through(u.instr(prev))
                    if fall:
                        continue
                    # orfao: a funcao anterior nao salta para ele (saltos de outras funcoes nao contam)
                    lo = prev_start if prev_start is not None else 0
                    jumped_by_prev = any(
                        isinstance(op := u.st(j).op, Instruction)
                        and op.mnemonic != "call"
                        and branch_symbol(op) == lab.name
                        for j in sec[lo:k]
                    )
                    if not jumped_by_prev:
                        seeds[key] = {"orphan"}
                        prev_start = k
        for key, reasons in seeds.items():
            view = self.units[key.unit]
            li = view.code_label(key.name)
            assert li is not None
            self.functions[key] = Function(key, li, view.first_instr_from(li), view.st(li).site, reasons)

    def functions_in(self, unit: int) -> list[Function]:
        return [f for f in self.functions.values() if f.key.unit == unit]

    def owner(self, unit: int, i: int) -> Function | None:
        """Funcao cujo inicio precede o statement i no fonte (mesma secao)."""
        key = (unit, i)
        if key in self._owner_cache:
            return self._owner_cache[key]
        view = self.units[unit]
        best = None
        if i in view.pos:
            sec, k = view.pos[i]
            starts = {f.label_index: f for f in self.functions_in(unit)}
            for j in reversed(view.order[sec][: k + 1]):
                if j in starts:
                    best = starts[j]
                    break
        self._owner_cache[key] = best
        return best

    # ------------------------------------------------------------ locais
    def location(self, site: SrcPos) -> Location:
        rel = os.path.relpath(site.file, self.cfg.root).replace("\\", "/")
        return Location(rel, site.line)

    def site(self, unit: int, i: int) -> SrcPos:
        return self.units[unit].st(i).site


def is_reg(op, family: str) -> bool:
    return isinstance(op, Reg) and op.reg.family == family and op.reg.bank == "gpr"


def is_mem(op) -> bool:
    return isinstance(op, Mem)
