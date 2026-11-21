"""Fluxo de valores por registrador: regras ABI001-ABI002 e PRT001-PRT004 (F3).

Analise por funcao (sem contexto de chamada), ponto fixo sobre o CFG de program.py:
- cada registrador guarda um Val (entry = valor de entrada; imm; addr/load de simbolo;
  ret = retorno de um call; out = saida deliberada de funcao asm; clob = destruido por call;
  unk = qualquer outra coisa), o ultimo local de definicao e, para callee-saved, a primeira
  escrita;
- push/pop guardam valores em slots indexados pela profundidade da pilha (salvar/restaurar);
- call destroi os caller-saved da ABI do destino (externo) ou o conjunto que a funcao asm
  realmente destroi (calculado no ponto fixo entre funcoes); rax/xmm0 = retorno.
Tipos: prototipos C (cprotos), conteudo de simbolos inferido por uso (lea passado em T**,
'mov [s], rax' apos call que retorna T*) ou [types]; parametro de funcao asm repassado
intacto a um call tipado herda o tipo (o achado vai para quem chama a funcao asm).
"""

from __future__ import annotations

from dataclasses import dataclass, field

from asmdbg.abi.models import ABIS, RETURN_REGS, Abi
from asmdbg.analysis.program import JCC, RETS, STOPS, Function, Program, Target
from asmdbg.analysis.regs import effects, family
from asmdbg.cprotos.cparse import CFunc, CProtos, CType, load_protos
from asmdbg.findings import Finding
from asmdbg.frontend.expr import ExprError, Sym, Unresolved, evaluate
from asmdbg.frontend.parser import Data, Imm, Instruction, Mem, Reg

Site = tuple[int, int]  # (unidade, statement)
SymKey = tuple[int | None, str]


@dataclass(frozen=True)
class Val:
    kind: str  # entry | imm | addr | load | ret | out | clob | unk
    data: object = None
    site: Site | None = None


UNK = Val("unk")


@dataclass
class RState:
    regs: dict[str, Val]
    defs: dict[str, Site | None]
    first: dict[str, Site]
    slots: dict[int, Val]
    d: int | None
    fpd: int | None  # profundidade salva por 'mov rbp, rsp'

    def copy(self) -> "RState":
        return RState(dict(self.regs), dict(self.defs), dict(self.first), dict(self.slots), self.d, self.fpd)

    def key(self):
        return (tuple(sorted(self.regs.items(), key=lambda kv: kv[0])), tuple(sorted(self.first.items())),
                tuple(sorted(self.slots.items())), self.d, self.fpd, tuple(sorted(self.defs.items(), key=lambda kv: kv[0])))


GPRS = ("rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15")
XMMS = tuple(f"xmm{i}" for i in range(16))


def _jv(a: Val, b: Val) -> Val:
    if a == b:
        return a
    if a.kind == "clob":
        return a
    if b.kind == "clob":
        return b
    return UNK


def _join(a: RState, b: RState) -> RState:
    regs = {r: _jv(a.regs.get(r, UNK), b.regs.get(r, UNK)) for r in set(a.regs) | set(b.regs)}
    defs = {r: (a.defs.get(r) if a.defs.get(r) == b.defs.get(r) else None) for r in set(a.defs) | set(b.defs)}
    first = dict(a.first)
    for r, s in b.first.items():
        if r not in first or s < first[r]:
            first[r] = s
    slots = {k: _jv(a.slots[k], b.slots[k]) for k in set(a.slots) & set(b.slots)}
    d = a.d if a.d == b.d else None
    fpd = a.fpd if a.fpd == b.fpd else None
    return RState(regs, defs, first, slots, d, fpd)


@dataclass
class CalleeEffect:
    destroyed: frozenset[str]
    outputs: frozenset[str]


@dataclass
class FuncResult:
    func: Function
    states: dict[int, RState] = field(default_factory=dict)  # estado de entrada por instrucao
    rets: list[tuple[int, RState]] = field(default_factory=list)


class ValueAnalysis:
    def __init__(self, prog: Program, protos: CProtos | None = None):
        self.p = prog
        cfg = prog.cfg
        self.internal_abi = ABIS[cfg.internal_abi]
        self.protos: CProtos = protos if protos is not None else project_protos(prog)
        self.effect: dict = {}
        self.results: dict = {}
        self.content: dict[SymKey, CType] = {}
        self.inherited: dict = {}  # FuncKey -> {registrador: CType}
        for name, t in cfg.types.items():
            ct = self.protos.ctype(t)
            for u in prog.units:
                du = prog.defined_in(u.index, name)
                self.content[(du, name)] = ct

    # ------------------------------------------------------------ util
    def symkey(self, unit: int, name: str) -> SymKey:
        return (self.p.defined_in(unit, name), name)

    def mem_symbol(self, unit: int, op) -> SymKey | None:
        if isinstance(op, Mem) and op.base is None and op.index is None and op.disp is not None and isinstance(op.disp.node, Sym):
            return self.symkey(unit, op.disp.node.name)
        return None

    def const(self, unit: int, op) -> int | None:
        if not isinstance(op, Imm):
            return None
        try:
            v = evaluate(op.expr.node, self.p.units[unit].table.lookup)
        except (Unresolved, ExprError):
            return None
        return v if isinstance(v, int) else None

    def is_float_symbol(self, key: SymKey) -> bool:
        du, name = key
        if du is None:
            return False
        t = self.content.get(key)
        if t is not None and t.kind == "float":
            return True
        table = self.p.units[du].table
        s = table.symbols.get(name)
        if s is None or s.kind != "label":
            return False
        op = table.statements[s.index].op
        if not isinstance(op, Data):
            nxt = s.index + 1
            op = table.statements[nxt].op if nxt < len(table.statements) else None
        return isinstance(op, Data) and any(i.kind == "float" for i in op.items)

    def callee(self, unit: int, ins: Instruction) -> tuple[Target, str | None, bool]:
        t = self.p.target(unit, ins)
        internal = t.kind in ("function", "label")
        return t, t.name, internal

    def proto(self, name: str | None, internal: bool) -> CFunc | None:
        if name is None or internal:
            return None
        return self.protos.funcs.get(name)

    def callee_effect(self, t: Target, name: str | None, internal: bool) -> CalleeEffect:
        if internal and t.func is not None:
            eff = self.effect.get(t.func.key)
            if eff is not None:
                return eff
            return CalleeEffect(frozenset(), frozenset())  # ainda desconhecido: otimista na 1a iteracao
        abi = ABIS[self.p.abi_of(name, False)]
        return CalleeEffect(frozenset(abi.caller_saved - RETURN_REGS), frozenset())

    # ------------------------------------------------------------ ponto fixo
    def run(self) -> list[Finding]:
        funcs = sorted(self.p.functions.values(), key=lambda f: (f.key.unit, f.label_index))
        for _ in range(10):
            changed = False
            for f in funcs:
                res = self.analyze(f)
                self.results[f.key] = res
                eff = self.summarize(res)
                if self.effect.get(f.key) != eff:
                    self.effect[f.key] = eff
                    changed = True
            if not changed:
                break
        for _ in range(10):
            if not self.collect_evidence(funcs):
                break
        out: dict = {}
        for f in funcs:
            for fd in self.check(self.results[f.key]):
                out.setdefault(fd.key(), fd)
        return list(out.values())

    def entry_state(self) -> RState:
        regs = {r: Val("entry", r) for r in GPRS + XMMS}
        return RState(regs, {r: None for r in regs}, {}, {}, 0, None)

    def analyze(self, f: Function) -> FuncResult:
        res = FuncResult(f)
        if f.entry is None:
            return res
        unit = f.key.unit
        view = self.p.units[unit]
        work = [(f.entry, self.entry_state())]
        visits: dict[int, int] = {}
        while work:
            i, s = work.pop()
            old = res.states.get(i)
            if old is not None:
                new = _join(old, s)
                if new.key() == old.key():
                    continue
                visits[i] = visits.get(i, 0) + 1
                if visits[i] > 20:
                    continue
                s = new
            res.states[i] = s
            ins = view.instr(i)
            m = ins.mnemonic
            if m in RETS:
                res.rets.append((i, s))
                continue
            if m in STOPS:
                continue
            nxt = view.next_instr(i)
            if m == "jmp" or m in JCC:
                t = self.p.target(unit, ins)
                if m in JCC and nxt is not None:
                    work.append((nxt, s))
                if t.kind == "label" and t.index is not None:
                    work.append((t.index, s))
                elif t.kind == "function" and t.func is not None and t.func.key == f.key and t.index is not None:
                    work.append((t.index, s))
                continue
            ns = self.transfer(unit, i, ins, s)
            if nxt is not None:
                work.append((nxt, ns))
        return res

    def transfer(self, unit: int, i: int, ins: Instruction, s: RState) -> RState:
        ns = s.copy()
        m = ins.mnemonic
        ops = ins.operands
        site = (unit, i)

        def setv(r: str, v: Val) -> None:
            ns.regs[r] = v
            ns.defs[r] = site
            if r in self.internal_abi.callee_saved and r not in ns.first and v != Val("entry", r):
                ns.first[r] = site

        if m == "call":
            t, name, internal = self.callee(unit, ins)
            eff = self.callee_effect(t, name, internal)
            for r in eff.destroyed:
                if r in ns.regs:
                    ns.regs[r] = Val("clob", name, site)
                    ns.defs[r] = site
            for r in eff.outputs:
                ns.regs[r] = Val("out", (name, r), site)
                ns.defs[r] = site
            ns.regs["rax"] = Val("ret", name, site)
            ns.regs["xmm0"] = Val("ret", name, site)
            ns.defs["rax"] = ns.defs["xmm0"] = site
            return ns
        dst = ops[0] if ops else None
        # pilha
        if m == "push":
            v = ns.regs.get(family(dst) or "", UNK) if isinstance(dst, Reg) else UNK
            ns.d = None if ns.d is None else ns.d + 8
            if ns.d is not None:
                ns.slots[ns.d] = v
            return ns
        if m == "pop":
            v = ns.slots.pop(ns.d, UNK) if ns.d is not None else UNK
            ns.d = None if ns.d is None else ns.d - 8
            r = family(dst)
            if r and r != "rsp":
                ns.regs[r] = v
                ns.defs[r] = site
                if r in self.internal_abi.callee_saved and v != Val("entry", r) and r not in ns.first:
                    ns.first[r] = site
            return ns
        if m == "leave":
            ns.d = ns.fpd
            v = ns.slots.pop(ns.d, UNK) if ns.d is not None else UNK
            ns.regs["rbp"] = v
            ns.d = None if ns.d is None else ns.d - 8
            return ns
        if isinstance(dst, Reg) and dst.reg.family == "rsp":
            src = ops[1] if len(ops) > 1 else None
            n = self.const(unit, src)
            if m in ("sub", "add") and n is not None and ns.d is not None:
                ns.d += n if m == "sub" else -n
                ns.slots = {k: v for k, v in ns.slots.items() if k <= ns.d}
            elif m == "mov" and isinstance(src, Reg) and src.reg.family == "rbp":
                ns.d = ns.fpd
            elif m not in ("cmp", "test"):
                ns.d = None
            return ns
        if m == "mov" and isinstance(dst, Reg) and dst.reg.family == "rbp" and isinstance(ops[1], Reg) and ops[1].reg.family == "rsp":
            ns.fpd = ns.d
            setv("rbp", UNK)
            return ns
        e = effects(ins)
        src = ops[1] if len(ops) > 1 else None
        r = family(dst)
        if r is not None and m in ("mov", "movss", "movsd", "movd", "movq", "movaps", "movups", "lea") and len(ops) == 2:
            if isinstance(src, Reg) and family(src):
                v = ns.regs.get(family(src) or "", UNK)
                setv(r, v)
                return ns
            if isinstance(src, Imm) and m == "mov":
                c = self.const(unit, src)
                setv(r, Val("imm", c, site) if c is not None else UNK)
                return ns
            key = self.mem_symbol(unit, src)
            if key is not None:
                setv(r, Val("addr" if m == "lea" else "load", key, site))
                return ns
        if e.writes and m in ("xor", "sub", "pxor", "xorps", "xorpd") and not e.reads - {"rsp"} and r:
            setv(r, Val("imm", 0, site))
            return ns
        for w in e.writes:
            if w != "rsp":
                setv(w, Val("unk", None, site))
        return ns

    def summarize(self, res: FuncResult) -> CalleeEffect:
        destroyed: set[str] = set()
        defined: set[str] = set()
        for _i, s in res.rets:
            for r in self.internal_abi.caller_saved | {"rax", "xmm0"}:
                v = s.regs.get(r, UNK)
                if v == Val("entry", r):
                    continue
                if v.kind == "clob":
                    destroyed.add(r)
                else:
                    defined.add(r)
        outputs = (defined - destroyed) - RETURN_REGS
        return CalleeEffect(frozenset(destroyed - RETURN_REGS), frozenset(outputs))

    # ------------------------------------------------------------ tipos
    def vtype(self, v: Val) -> tuple[str, CType | None]:
        if v.kind == "imm":
            return "int", None
        if v.kind == "clob":
            return "clob", None
        if v.kind == "addr":
            c = self.content.get(v.data)  # type: ignore[arg-type]
            return "ptr", (c.addr() if c is not None else None)
        if v.kind == "load":
            key = v.data
            if self.is_float_symbol(key):  # type: ignore[arg-type]
                return "float", None
            c = self.content.get(key)  # type: ignore[arg-type]
            if c is None:
                return "unknown", None
            return _cls(c), c
        if v.kind == "ret":
            fn = self.protos.funcs.get(v.data) if isinstance(v.data, str) else None
            if fn is None or self.p.is_internal(v.data):  # type: ignore[arg-type]
                return "unknown", None
            return _cls(fn.ret), fn.ret
        return "unknown", None

    def deref(self, t: CType) -> CType:
        if t.level > 1:
            return CType("ptr", 64, t.base, t.level - 1)
        return self.protos.ctype(t.base)

    def signature(self, f_unit: int, t: Target, name: str | None, internal: bool):
        """[(registrador, tipo)] dos parametros conhecidos do destino, ABI, prototipo."""
        abi = ABIS[self.p.abi_of(name, internal)]
        if internal:
            if t.func is None:
                return [], abi, None
            inh = self.inherited.get(t.func.key, {})
            return sorted(inh.items()), abi, None
        fn = self.proto(name, internal)
        if fn is None:
            return [], abi, None
        kinds = ["float" if p.type.kind == "float" else "int" for p in fn.params]
        regs = abi.arg_registers(kinds)
        return [(r, p.type) for r, p in zip(regs, fn.params) if r is not None], abi, fn

    def collect_evidence(self, funcs: list[Function]) -> bool:
        changed = False
        for f in funcs:
            res = self.results[f.key]
            unit = f.key.unit
            view = self.p.units[unit]
            for i, s in res.states.items():
                ins = view.instr(i)
                if ins.mnemonic == "call":
                    t, name, internal = self.callee(unit, ins)
                    params, _abi, _fn = self.signature(unit, t, name, internal)
                    for reg, ty in params:
                        v = s.regs.get(reg, UNK)
                        if v.kind == "addr" and ty.is_ptr and v.data not in self.content:
                            self.content[v.data] = self.deref(ty)  # type: ignore[index]
                            changed = True
                        if v.kind == "entry" and v.data in self.internal_abi.int_args + self.internal_abi.float_args:
                            inh = self.inherited.setdefault(f.key, {})
                            if v.data not in inh:
                                inh[v.data] = ty  # type: ignore[index]
                                changed = True
                elif ins.mnemonic == "mov" and len(ins.operands) == 2 and isinstance(ins.operands[1], Reg):
                    key = self.mem_symbol(unit, ins.operands[0])
                    v = s.regs.get(family(ins.operands[1]) or "", UNK)
                    if key is not None and key not in self.content and v.kind == "ret":
                        cls, ct = self.vtype(v)
                        if ct is not None and cls == "ptr":
                            self.content[key] = ct
                            changed = True
        return changed

    # ------------------------------------------------------------ regras
    def check(self, res: FuncResult) -> list[Finding]:
        out: list[Finding] = []
        f = res.func
        unit = f.key.unit
        view = self.p.units[unit]

        def fd(id_: str, i: int, msg: str, related: list[Site] | None = None) -> None:
            owner = self.p.owner(unit, i) or f
            out.append(Finding(id_, self.p.location(self.p.site(unit, i)), msg, owner.name,
                               related=[self.p.location(self.p.site(*r)) for r in related or []]))

        for i, s in sorted(res.states.items()):
            ins = view.instr(i)
            m = ins.mnemonic
            e = effects(ins)
            # ABI002: leitura de registrador destruido por call
            if m != "call":
                for r in sorted(e.reads):
                    v = s.regs.get(r)
                    if v is not None and v.kind == "clob" and v.site is not None:
                        fd("ABI002", i, f"{r} lido depois de call {v.data or '(indireto)'}, que o destroi", [v.site])
            if m in ("test", "cmp"):
                self._prt004(fd, i, ins, s)
            if m == "call":
                self._call_checks(fd, unit, i, ins, s)
        for i, s in res.rets:
            for r in sorted(self.internal_abi.callee_saved):
                v = s.regs.get(r, UNK)
                if v != Val("entry", r) and r in s.first:
                    fu, fi = s.first[r]
                    owner = self.p.owner(fu, fi) or f
                    out.append(Finding("ABI001", self.p.location(self.p.site(fu, fi)),
                                       f"{r} (callee-saved) alterado e nao restaurado antes do ret", owner.name,
                                       related=[self.p.location(self.p.site(unit, i))]))
        return out

    def _prt004(self, fd, i: int, ins: Instruction, s: RState) -> None:
        for op in ins.operands:
            if not (isinstance(op, Reg) and op.reg.family == "rax" and op.reg.bank == "gpr"):
                continue
            v = s.regs.get("rax", UNK)
            if v.kind != "ret":
                return
            cls, ct = self.vtype(v)
            if ct is None:
                return
            w = op.reg.width
            if ct.kind == "bool" and w > 8:
                fd("PRT004", i, f"retorno bool de {v.data} testado em {op.reg.name} (so AL e definido)")
            elif (ct.kind == "ptr" or (ct.kind == "int" and ct.bits == 64)) and w < 64:
                fd("PRT004", i, f"retorno de 64 bits ({ct}) de {v.data} testado so em {op.reg.name}")
            return

    def _call_checks(self, fd, unit: int, i: int, ins: Instruction, s: RState) -> None:
        t, name, internal = self.callee(unit, ins)
        params, abi, fn = self.signature(unit, t, name, internal)
        if not params and fn is None:
            return
        label = name or "(indireto)"
        used = set()
        for reg, ty in params:
            used.add(reg)
            v = s.regs.get(reg, UNK)
            cls, ct = self.vtype(v)
            rel = [v.site] if v.site else []
            if ty.kind == "float":
                if cls == "clob":
                    fd("PRT003", i, f"parametro float de {label} em {reg}, destruido por call anterior", rel)
                continue
            if cls == "float":
                fd("PRT003", i, f"valor float em {reg}, parametro inteiro/ponteiro ({ty}) de {label}", rel)
                continue
            if ty.is_ptr:
                if cls == "int" and v.kind == "imm" and v.data not in (0, None):
                    fd("PRT001", i, f"inteiro {v.data} passado em {reg} para parametro ponteiro ({ty}) de {label}", rel)
                elif cls == "ptr" and ct is not None and ct.level != ty.level:
                    how = "conteudo" if ct.level < ty.level else "endereco"
                    fd("PRT002", i, f"{reg} recebe {ct} ({how} do simbolo) mas {label} espera {ty}", rel)
            elif ty.kind in ("int", "bool") and cls == "ptr" and v.kind in ("addr", "ret"):
                fd("PRT001", i, f"ponteiro passado em {reg} para parametro inteiro ({ty}) de {label}", rel)
        # mesmo valor em dois parametros de tipos incompativeis
        for a in range(len(params)):
            for b in range(a + 1, len(params)):
                (ra, ta), (rb, tb) = params[a], params[b]
                va, vb = s.regs.get(ra, UNK), s.regs.get(rb, UNK)
                if va != vb or va.kind in ("imm", "unk", "clob"):
                    continue
                if ta.is_ptr != tb.is_ptr and "float" not in (ta.kind, tb.kind):
                    dsite = s.defs.get(rb) or s.defs.get(ra)
                    fd("PRT001", i, f"o mesmo valor vai em {ra} ({ta}) e {rb} ({tb}) para {label}",
                       [dsite] if dsite else [])
        # float em registrador inteiro de argumento nao usado
        for reg in abi.int_args:
            if reg in used:
                continue
            v = s.regs.get(reg, UNK)
            if v.kind == "load" and self.is_float_symbol(v.data) and v.site is not None:  # type: ignore[arg-type]
                fd("PRT003", i, f"valor float em {reg} (registrador inteiro) na chamada de {label}", [v.site])


def _cls(t: CType) -> str:
    if t.kind == "ptr":
        return "ptr"
    if t.kind in ("int", "bool"):
        return "int"
    if t.kind == "float":
        return "float"
    return "unknown"


def project_protos(prog: Program) -> CProtos:
    """Prototipos dos c_sources + declaracoes dos externs encontradas nos headers."""
    cfg = prog.cfg
    wanted: set[str] = set()
    for u in prog.units:
        wanted |= set(u.table.externs)
    return load_protos(cfg.c_sources, cfg.c_include_dirs, wanted, llp64=cfg.default_abi == "win64")


def check_values(prog: Program, protos: CProtos | None = None) -> list[Finding]:
    return ValueAnalysis(prog, protos).run()
