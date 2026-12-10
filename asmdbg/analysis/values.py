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
from asmdbg.analysis.memory import access_width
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
    bits: int = 64  # ret copiado por registrador menor (mov ebx, eax): so os bits baixos sobrevivem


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
    converged: bool = True  # False = limite de iteracoes atingido: achados da funcao nao sao confiaveis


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
        self.abi: Abi = self.internal_abi  # ABI da funcao sendo analisada (function_abi)
        self.unconverged: set = set()  # FuncKey sem ponto fixo (achados omitidos)
        self.result_uses: dict = {}  # FuncKey -> local de um chamador que le o rax devolvido (RET001)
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

    def func_abi(self, f: Function) -> Abi:
        return ABIS[self.p.function_abi(f.name)]

    # ------------------------------------------------------------ ponto fixo
    def run(self) -> list[Finding]:
        funcs = sorted(self.p.functions.values(), key=lambda f: (f.key.unit, f.label_index))
        changed = True
        for _ in range(30):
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
        if changed:  # efeitos entre funcoes nao estabilizaram: nada e confiavel
            self.unconverged |= {f.key for f in funcs}
        for _ in range(30):
            if not self.collect_evidence(funcs):
                break
        out: dict = {}
        self.result_uses: dict = {}  # FuncKey -> local de um chamador que le o rax devolvido
        for f in funcs:
            res = self.results[f.key]
            if not res.converged:
                self.unconverged.add(f.key)
            if f.key in self.unconverged:
                continue
            for fd in self.check(res):
                out.setdefault(fd.dedup_key(), fd)
        for fd in self.check_returns():
            out.setdefault(fd.dedup_key(), fd)
        return list(out.values())

    def check_returns(self) -> list[Finding]:
        """RET001: funcao asm cujo rax e usado por chamadores, com caminho de ret sem definir rax."""
        out = []
        for fkey, use in self.result_uses.items():
            res = self.results.get(fkey)
            if res is None or fkey in self.unconverged:
                continue
            for i, s in res.rets:
                v = s.regs.get("rax", UNK)
                if v.kind == "entry":
                    why = "rax nao e definido em nenhuma instrucao deste caminho"
                elif v.kind == "clob":
                    why = f"rax ficou com o lixo deixado por call {v.data or '(indireto)'} (sem valor de retorno)"
                else:
                    continue
                owner = self.p.owner(fkey.unit, i) or res.func
                out.append(Finding("RET001", self.p.location(self.p.site(fkey.unit, i)),
                                   f"{res.func.name} devolve valor em rax (usado pelo chamador em 'related'), mas neste "
                                   f"caminho {why}; defina rax antes do ret (ex.: xor eax, eax para falha)",
                                   owner.name, related=[self.p.location(self.p.site(*use))], subject="rax"))
        return out

    def entry_state(self) -> RState:
        regs = {r: Val("entry", r) for r in GPRS + XMMS}
        return RState(regs, {r: None for r in regs}, {}, {}, 0, None)

    def analyze(self, f: Function) -> FuncResult:
        res = FuncResult(f)
        if f.entry is None:
            return res
        self.abi = self.func_abi(f)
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
                if visits[i] > 50:
                    res.converged = False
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
            if r in self.abi.callee_saved and r not in ns.first and v != Val("entry", r):
                ns.first[r] = site

        if m == "call":
            t, name, internal = self.callee(unit, ins)
            eff = self.callee_effect(t, name, internal)
            for r in eff.destroyed:
                if r in ns.regs:
                    ns.regs[r] = Val("clob", name, site)
                    ns.defs[r] = site
                    # callee com outra ABI destroi um registrador que ESTA funcao tem de preservar
                    # (ex.: main Win64 chamando codigo SysV, que destroi rsi/rdi/xmm6-15)
                    if r in self.abi.callee_saved and r not in ns.first:
                        ns.first[r] = site
            for r in eff.outputs:
                ns.regs[r] = Val("out", (name, r), site)
                ns.defs[r] = site
            fn = self.proto(name, internal)
            if fn is not None and fn.ret.kind == "void":
                ns.regs["rax"] = Val("clob", name, site)  # funcao void: rax fica com lixo
                ns.regs["xmm0"] = Val("clob", name, site)
            else:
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
                if r in self.abi.callee_saved and v != Val("entry", r) and r not in ns.first:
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
        slot = self.stack_slot(unit, ns, dst) if isinstance(dst, Mem) else None
        if slot is not None:
            width = access_width(ins, dst) or 16
            # escrita em [entrada - slot, +width) invalida slots que ela sobrepoe
            ns.slots = {k: v for k, v in ns.slots.items()
                        if not (-k < -slot + width and -slot < -k + _slot_width(v))}
            if len(ops) == 2 and isinstance(ops[1], Reg) and self._full_move(m, ops[1]):
                ns.slots[slot] = ns.regs.get(family(ops[1]) or "", UNK)  # salva registrador na pilha
                return ns
        src0 = ops[1] if len(ops) > 1 else None
        if isinstance(dst, Reg) and isinstance(src0, Mem) and self._full_move(m, dst):
            sl = self.stack_slot(unit, ns, src0)
            if sl is not None and family(dst):
                setv(family(dst) or "", ns.slots.get(sl, UNK))  # restaura (ou le) slot da pilha
                return ns
        e = effects(ins)
        src = ops[1] if len(ops) > 1 else None
        r = family(dst)
        if r is not None and m in ("mov", "movss", "movsd", "movd", "movq", "movaps", "movups", "lea") and len(ops) == 2:
            if isinstance(src, Reg) and family(src):
                v = ns.regs.get(family(src) or "", UNK)
                if v.kind == "ret" and isinstance(dst, Reg) and dst.reg.bank == "gpr" and dst.reg.width < v.bits:
                    v = Val(v.kind, v.data, v.site, dst.reg.width)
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

    def stack_slot(self, unit: int, s: RState, mem: Mem) -> int | None:
        """Chave do slot de pilha (mesma escala de 'd' do push) para [rsp+k] / [rbp+k]."""
        if mem.index is not None or mem.base is None or mem.base.family not in ("rsp", "rbp"):
            return None
        k = 0
        if mem.disp is not None:
            try:
                v = evaluate(mem.disp.node, self.p.units[unit].table.lookup)
            except (Unresolved, ExprError):
                return None
            if not isinstance(v, int):
                return None
            k = v
        depth = s.d if mem.base.family == "rsp" else s.fpd
        return None if depth is None else depth - k

    @staticmethod
    def _full_move(m: str, reg: Reg) -> bool:
        """mov de registrador inteiro (64 bits) ou xmm completo (128 bits) de/para a memoria."""
        if reg.reg.bank == "gpr":
            return m == "mov" and reg.reg.width == 64
        if reg.reg.bank == "xmm":
            return m in ("movdqu", "movdqa", "movups", "movaps", "movupd", "movapd",
                         "vmovdqu", "vmovdqa", "vmovups", "vmovaps", "vmovupd", "vmovapd")
        return False

    def summarize(self, res: FuncResult) -> CalleeEffect:
        destroyed: set[str] = set()
        defined: set[str] = set()
        abi = self.func_abi(res.func)
        for _i, s in res.rets:
            for r in abi.caller_saved | {"rax", "xmm0"}:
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
                        fabi = self.func_abi(f)
                        if v.kind == "entry" and v.data in fabi.int_args + fabi.float_args:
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

        fabi = self.func_abi(f)

        def fd(id_: str, i: int, msg: str, related: list[Site] | None = None, subject: str | None = None) -> None:
            owner = self.p.owner(unit, i) or f
            out.append(Finding(id_, self.p.location(self.p.site(unit, i)), msg, owner.name,
                               related=[self.p.location(self.p.site(*r)) for r in related or []], subject=subject))

        for i, s in sorted(res.states.items()):
            ins = view.instr(i)
            m = ins.mnemonic
            e = effects(ins)
            rv = s.regs.get("rax")
            if m != "call" and "rax" in e.reads and rv is not None and rv.kind == "ret" and rv.site is not None:
                cu, ci = rv.site
                t = self.p.target(cu, self.p.units[cu].instr(ci))
                if t.kind == "function" and t.func is not None:
                    self.result_uses.setdefault(t.func.key, (unit, i))
            # ABI002: leitura de registrador destruido por call
            if m != "call":
                for r in sorted(e.reads):
                    v = s.regs.get(r)
                    if v is not None and v.kind == "clob" and v.site is not None:
                        fd("ABI002", i, f"{r} lido depois de call {v.data or '(indireto)'}, que o destroi "
                           "(em pelo menos um caminho)", [v.site], subject=r)
            if m in ("test", "cmp"):
                self._prt004(fd, i, ins, s)
            if m == "call":
                self._call_checks(fd, unit, i, ins, s, fabi)
        # um achado por (regra, local da primeira escrita), com todos os registradores e rets
        groups: dict[tuple[str, Site], tuple[set[str], set[Site]]] = {}
        for i, s in res.rets:
            for r in sorted(fabi.callee_saved):
                v = s.regs.get(r, UNK)
                if v != Val("entry", r) and r in s.first:
                    rule = "ABI004" if fabi.name == "win64" and r.startswith("xmm") else "ABI001"
                    regs, rets = groups.setdefault((rule, s.first[r]), (set(), set()))
                    regs.add(r)
                    rets.add((unit, i))
        for (rule, (fu, fi)), (regs, rets) in sorted(groups.items()):
            owner = self.p.owner(fu, fi) or f
            names = sorted(regs, key=lambda r: (len(r), r))
            kind = "callee-saved Win64" if rule == "ABI004" else "callee-saved"
            ins = self.p.units[fu].instr(fi)
            how = f" pelo call {self.p.target(fu, ins).name or '(indireto)'}" if ins.mnemonic == "call" else ""
            out.append(Finding(rule, self.p.location(self.p.site(fu, fi)),
                               f"{', '.join(names)} ({kind}) alterado(s){how} e nao restaurado(s) antes do ret",
                               owner.name, related=[self.p.location(self.p.site(*r)) for r in sorted(rets)],
                               subject=",".join(names)))
        return out

    def _prt004(self, fd, i: int, ins: Instruction, s: RState) -> None:
        """Retorno (em rax ou copiado para outro registrador) testado com largura errada."""
        for op in ins.operands:
            if not (isinstance(op, Reg) and op.reg.bank == "gpr"):
                continue
            v = s.regs.get(op.reg.family, UNK)
            if v.kind != "ret":
                continue
            _cls, ct = self.vtype(v)
            if ct is None:
                continue
            w = min(op.reg.width, v.bits)
            via = op.reg.name if v.bits >= op.reg.width else f"{op.reg.name} (copia de {v.bits} bits)"
            if ct.kind == "bool" and op.reg.width > 8:
                fd("PRT004", i, f"retorno bool de {v.data} testado em {op.reg.name} (so AL e definido)",
                   subject=op.reg.family)
            elif (ct.kind == "ptr" or (ct.kind == "int" and ct.bits == 64)) and w < 64:
                fd("PRT004", i, f"retorno de 64 bits ({ct}) de {v.data} testado so em {via}", subject=op.reg.family)
            elif ct.kind == "int" and ct.bits == 32 and op.reg.width == 64 and v.bits == 64:
                fd("PRT004", i, f"retorno de 32 bits ({ct}) de {v.data} testado em {op.reg.name}: "
                   "os bits 32-63 nao sao definidos pela ABI", subject=op.reg.family)
            return

    def _call_checks(self, fd, unit: int, i: int, ins: Instruction, s: RState, fabi: Abi) -> None:
        t, name, internal = self.callee(unit, ins)
        params, abi, fn = self.signature(unit, t, name, internal)
        if not params and fn is None:
            return
        label = name or "(indireto)"
        for k, (reg, ty) in enumerate(params, 1):
            v = s.regs.get(reg, UNK)
            if v.kind == "clob" and ty.kind != "float" and v.site is not None:
                fd("ABI002", i, f"{reg} (argumento {k} de {label}) foi destruido pelo call {v.data or '(indireto)'} "
                   "e nao foi recarregado antes deste call", [v.site], subject=reg)
        used = set()
        for reg, ty in params:
            used.add(reg)
            v = s.regs.get(reg, UNK)
            cls, ct = self.vtype(v)
            rel = [v.site] if v.site else []
            if ty.kind == "float":
                if cls == "clob":
                    fd("PRT003", i, f"parametro float de {label} em {reg}, destruido por call anterior", rel,
                       subject=reg)
                elif v.kind == "entry" and v.data not in fabi.float_args:
                    fd("PRT003", i, f"parametro float de {label} em {reg}, que nao foi definido nesta funcao "
                       "(nem e argumento dela)", subject=reg)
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


def _slot_width(v: Val) -> int:
    """Bytes ocupados por um valor salvo na pilha (xmm = 16, resto = 8)."""
    reg = v.data if v.kind == "entry" else None
    return 16 if isinstance(reg, str) and reg.startswith("xmm") else 8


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
