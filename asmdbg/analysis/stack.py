"""Regras de pilha STK001-STK006 (F2).

Modelo (catalogo): e = RSP mod 16 na entrada (correto: 8). Por contexto (funcao, e) a
analise percorre as instrucoes alcancaveis rastreando:
  d  = bytes empilhados desde a entrada (None = desconhecido),
  a  = RSP mod 16 (None = desconhecido); antes de um call, r = a; o callee entra com (a-8)%16,
  fp = (d, a) salvos em rbp por 'mov rbp, rsp',
  sh = pilha de 'bytes reservados por sub rsp desde o ultimo push' (shadow space Win64).
Contextos se propagam pelos calls a partir dos entry points; funcoes nao alcancadas entram
com e = 8.
"""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass, field

from asmdbg.analysis.program import JCC, RETS, STOPS, FuncKey, Function, Program, Target, is_reg
from asmdbg.findings import Finding, Location
from asmdbg.frontend.expr import ExprError, Unresolved, evaluate
from asmdbg.frontend.parser import Imm, Instruction, Mem, Reg

SIZE = {8: 8, 4: 4, 2: 2}


@dataclass(frozen=True)
class State:
    d: int | None
    a: int | None
    fp: tuple[int | None, int | None] | None
    sh: tuple[int, ...]  # topo = sh[-1]
    cause: int | None = None  # instrucao que tornou d/a desconhecidos


@dataclass
class Context:
    func: Function
    e: int
    pred: tuple["Context", int, int] | None  # (contexto chamador, unidade, instrucao do call)


@dataclass
class _Acc:
    findings: dict[tuple[str, str, int], Finding] = field(default_factory=dict)

    def add(self, f: Finding) -> None:
        self.findings.setdefault(f.key(), f)


class StackAnalysis:
    def __init__(self, prog: Program):
        self.p = prog
        self.contexts: dict[tuple[FuncKey, int], Context] = {}
        self.queue: deque[Context] = deque()
        self.acc = _Acc()
        self.causes: dict[tuple[int, int], str] = {}
        # profundidade (d) antes de cada instrucao, por (unidade, statement); None = varia/desconhecida
        self.depth: dict[tuple[int, int], int | None] = {}
        self.align: dict[tuple[int, int], set[int]] = {}  # RSP mod 16 observados por contexto

    def _inconclusive(self, ctx: Context, unit: int, i: int, s: State, msg: str) -> None:
        related = []
        if s.cause is not None:
            why = self.causes.get((unit, s.cause), "rsp realinhado sem restaurar a profundidade")
            msg += f" ({why})"
            related.append(self.p.location(self.p.site(unit, s.cause)))
        self._finding("STK006", unit, i, f"analise de pilha inconclusiva: {msg}", ctx, related=related)

    # ------------------------------------------------------------ contexto
    def _enter(self, func: Function, e: int, pred) -> None:
        k = (func.key, e)
        if k not in self.contexts:
            c = Context(func, e, pred)
            self.contexts[k] = c
            self.queue.append(c)

    def run(self) -> list[Finding]:
        roots = [f for f in self.p.functions.values() if "entry" in f.reasons]
        for f in roots:
            self._enter(f, 8, None)
        self._drain()
        for f in sorted(self.p.functions.values(), key=lambda f: (f.key.unit, f.label_index)):
            if not any(k[0] == f.key for k in self.contexts):
                self._enter(f, 8, None)
                self._drain()
        return list(self.acc.findings.values())

    def _drain(self) -> None:
        while self.queue:
            self._analyze(self.queue.popleft())

    def chain(self, ctx: Context) -> list[str]:
        out = []
        c: Context | None = ctx
        seen = set()
        while c is not None and id(c) not in seen:
            seen.add(id(c))
            out.append(c.func.name)
            c = c.pred[0] if c.pred else None
        return out[::-1]

    def origin(self, ctx: Context, unit: int, call: int) -> Location:
        c, u, i = ctx, unit, call
        seen = set()
        while c.e != 8 and c.pred is not None and id(c) not in seen:
            seen.add(id(c))
            c, u, i = c.pred
        return self.p.location(self.p.site(u, i))

    # ------------------------------------------------------------ util
    def _const(self, unit: int, op) -> int | None:
        if not isinstance(op, Imm):
            return None
        table = self.p.units[unit].table
        try:
            v = evaluate(op.expr.node, table.lookup)
        except (Unresolved, ExprError):
            return None
        return v if isinstance(v, int) else None

    def _finding(self, id_: str, unit: int, i: int, msg: str, ctx: Context, **kw) -> None:
        site = self.p.site(unit, i)
        owner = self.p.owner(unit, i)
        self.acc.add(Finding(id_, self.p.location(site), msg, owner.name if owner else ctx.func.name, **kw))

    # ------------------------------------------------------------ analise
    def _analyze(self, ctx: Context) -> None:
        f = ctx.func
        if f.entry is None:
            return
        unit = f.key.unit
        view = self.p.units[unit]
        start = State(0, ctx.e, None, (0,))
        seen: dict[int, State] = {}
        work: deque[tuple[int, State]] = deque([(f.entry, start)])
        while work:
            i, s = work.popleft()
            old = seen.get(i)
            if old is not None:
                if old.d is not None and s.d is not None and old.d != s.d:
                    self._finding("STK003", unit, i,
                                  f"caminhos chegam aqui com profundidades de pilha diferentes ({old.d} e {s.d} bytes)", ctx)
                continue
            seen[i] = s
            k = (unit, i)
            if k in self.depth and self.depth[k] != s.d:
                self.depth[k] = None
            else:
                self.depth.setdefault(k, s.d)
            if s.a is not None:
                self.align.setdefault(k, set()).add(s.a)
            ins = view.instr(i)
            for nxt, ns in self._step(ctx, unit, i, ins, s):
                if nxt is not None:
                    work.append((nxt, ns))

    def _step(self, ctx: Context, unit: int, i: int, ins: Instruction, s: State):
        view = self.p.units[unit]
        m = ins.mnemonic
        nxt = view.next_instr(i)
        ops = ins.operands

        def unknown(why: str) -> State:
            # so vira achado (STK006) onde o valor importa: call, ret, tail call
            self.causes[(unit, i)] = why
            return State(None, None, s.fp, s.sh, i)

        if m in RETS:
            if s.d is not None and s.d != 0 and m != "iretq":
                self._finding("STK003", unit, i, f"ret com {s.d} bytes ainda empilhados", ctx)
            elif s.d is None:
                self._inconclusive(ctx, unit, i, s, "ret com profundidade de pilha desconhecida")
            return []
        if m in STOPS:
            return []
        if m == "call":
            self._call(ctx, unit, i, ins, s)
            return [(nxt, s)]
        if m == "jmp" or m in JCC:
            t = self.p.target(unit, ins)
            out = []
            if m in JCC and nxt is not None:
                out.append((nxt, s))
            self._stk004(ctx, unit, i, ins, t)
            if t.kind == "indirect":
                self._finding("STK006", unit, i, "salto indireto: destino desconhecido", ctx)
                return out
            if t.kind == "external" or (t.kind == "function" and m == "jmp" and t.func is not None and t.func.key != ctx.func.key):
                if s.d is None:
                    self._inconclusive(ctx, unit, i, s, "tail call com profundidade de pilha desconhecida")
                elif s.d != 0:
                    self._finding("STK003", unit, i, f"tail call com {s.d} bytes ainda empilhados", ctx)
                elif s.a is not None and t.kind == "function" and t.func is not None:
                    self._enter(t.func, s.a, (ctx, unit, i))
                elif s.a is not None and t.kind == "external" and s.a != 8:
                    self._finding("STK001", unit, i, f"tail call para {t.name} com RSP desalinhado", ctx,
                                  chain=self.chain(ctx) + [t.name or "?"], origin=self.origin(ctx, unit, i))
                return out
            if t.index is not None:
                out.append((t.index, s))
            return out
        # efeitos em RSP/RBP
        dst = ops[0] if ops else None
        if m == "push":
            n = 8
            if ops and isinstance(ops[0], Imm) and ops[0].size in (2,):
                n = 2
            if ops and isinstance(ops[0], Reg) and ops[0].reg.width == 16:
                n = 2
            return [(nxt, _push(s, n))]
        if m == "pop":
            n = 2 if (ops and isinstance(ops[0], Reg) and ops[0].reg.width == 16) else 8
            ns = _push(s, -n)
            if is_reg(dst, "rbp"):
                ns = State(ns.d, ns.a, None, ns.sh, ns.cause)
            if is_reg(dst, "rsp"):
                ns = unknown("pop rsp")
            return [(nxt, ns)]
        if m in ("pushf", "pushfq"):
            return [(nxt, _push(s, 8))]
        if m in ("popf", "popfq"):
            return [(nxt, _push(s, -8))]
        if m == "leave":
            if s.fp is None:
                return [(nxt, unknown("leave sem 'mov rbp, rsp' rastreavel"))]
            d, a = s.fp
            ns = State(d, a, None, s.sh[:1] if s.sh else (0,), s.cause if d is None else None)
            return [(nxt, _push(ns, -8))]
        if m == "enter":
            n = self._const(unit, ops[0]) if ops else None
            ns = _push(s, 8)
            ns = State(ns.d, ns.a, (ns.d, ns.a), ns.sh)
            if n is None:
                return [(nxt, unknown("enter com tamanho nao constante"))]
            return [(nxt, _sub(ns, n))]
        if is_reg(dst, "rsp"):
            src = ops[1] if len(ops) > 1 else None
            if m in ("sub", "add"):
                n = self._const(unit, src)
                if n is None:
                    return [(nxt, unknown(f"{m} rsp com valor nao constante"))]
                return [(nxt, _sub(s, n if m == "sub" else -n))]
            if m == "and":
                n = self._const(unit, src)
                if n is not None and n < 0 and ((-n) & (-n - 1)) == 0 and -n >= 16:
                    return [(nxt, State(None, 0, s.fp, s.sh, i))]
                return [(nxt, unknown("and rsp com mascara desconhecida"))]
            if m == "mov" and is_reg(src, "rbp"):
                if s.fp is None:
                    return [(nxt, unknown("mov rsp, rbp sem 'mov rbp, rsp' rastreavel"))]
                return [(nxt, State(s.fp[0], s.fp[1], s.fp, s.sh[:1] if s.sh else (0,), s.cause if s.fp[0] is None else None))]
            if m == "lea" and isinstance(src, Mem) and src.index is None and src.base is not None:
                k = 0
                if src.disp is not None:
                    try:
                        v = evaluate(src.disp.node, self.p.units[unit].table.lookup)
                    except (Unresolved, ExprError):
                        v = None
                    if not isinstance(v, int):
                        return [(nxt, unknown("lea rsp com deslocamento nao constante"))]
                    k = v
                if src.base.family == "rsp":
                    return [(nxt, _sub(s, -k))]
                if src.base.family == "rbp" and s.fp is not None and s.fp[0] is not None and s.fp[1] is not None:
                    return [(nxt, State(s.fp[0] - k, (s.fp[1] + k) % 16, s.fp, s.sh))]
            if m in ("cmp", "test"):
                return [(nxt, s)]
            return [(nxt, unknown(f"{m} altera rsp de forma nao rastreavel"))]
        if is_reg(dst, "rbp") and m not in ("cmp", "test", "push"):
            src = ops[1] if len(ops) > 1 else None
            if m == "mov" and is_reg(src, "rsp"):
                return [(nxt, State(s.d, s.a, (s.d, s.a), s.sh, s.cause))]
            return [(nxt, State(s.d, s.a, None, s.sh, s.cause))]
        return [(nxt, s)]

    def _call(self, ctx: Context, unit: int, i: int, ins: Instruction, s: State) -> None:
        t = self.p.target(unit, ins)
        internal = t.kind in ("function", "label")
        abi = self.p.abi_of(t.name, internal)
        name = t.name or "(destino indireto)"
        if s.a is None:
            self._inconclusive(ctx, unit, i, s, f"call para {name} com alinhamento de RSP desconhecido")
            return
        r = s.a
        if t.kind in ("external", "indirect") and r != 0:
            self._finding("STK001", unit, i, f"call para {name} com RSP desalinhado ({r} mod 16)", ctx,
                          chain=self.chain(ctx) + [name], origin=self.origin(ctx, unit, i))
        if r == 0 and ctx.e != 8:
            related = []
            if ctx.pred is not None:
                _pc, pu, pi = ctx.pred
                related.append(self.p.location(self.p.site(pu, pi)))
            self._finding("STK002", unit, i,
                          f"call para {name} alinhado por acaso: {ctx.func.name} entra desalinhado (e={ctx.e}) e o ajuste local compensa",
                          ctx, related=related, chain=self.chain(ctx) + [name])
        if abi == "win64" and s.sh and s.sh[-1] < 32:
            self._finding("STK005", unit, i, f"call Win64 para {name} com {s.sh[-1]} bytes de shadow space (minimo 32)", ctx)
        if t.kind == "function" and t.func is not None:
            self._enter(t.func, (r - 8) % 16, (ctx, unit, i))
        elif t.kind == "label" and t.unit is not None and t.index is not None:
            f = self.p.owner(t.unit, t.index)
            # call para label que nao e funcao (nao deveria ocorrer: todo alvo de call e funcao)
            if f is not None:
                self._enter(f, (r - 8) % 16, (ctx, unit, i))

    def _stk004(self, ctx: Context, unit: int, i: int, ins: Instruction, t: Target) -> None:
        if t.kind != "label" or t.name is None or t.unit != unit or "." in t.name.lstrip("."):
            return
        if t.name.startswith("."):
            return
        view = self.p.units[unit]
        li = view.code_label(t.name)
        if li is None:
            return
        target_owner = self.p.owner(unit, li)
        src_owner = self.p.owner(unit, i)
        if target_owner is not None and src_owner is not None and target_owner.key != src_owner.key:
            self._finding("STK004", unit, i,
                          f"salto de {src_owner.name} para {t.name}, que pertence a {target_owner.name}", ctx)


def _push(s: State, n: int) -> State:
    d = None if s.d is None else s.d + n
    a = None if s.a is None else (s.a - n) % 16
    sh = s.sh
    if n > 0:
        sh = sh + (0,)
    elif n < 0 and len(sh) > 1:
        sh = sh[:-1]
    return State(d, a, s.fp, sh, s.cause)


def _sub(s: State, n: int) -> State:
    d = None if s.d is None else s.d + n
    a = None if s.a is None else (s.a - n) % 16
    top = max(0, (s.sh[-1] if s.sh else 0) + n)
    return State(d, a, s.fp, (s.sh[:-1] if s.sh else ()) + (top,), s.cause)


def stack_model(prog: Program) -> StackAnalysis:
    """Roda a analise e devolve o objeto (achados em .acc, profundidades em .depth)."""
    sa = StackAnalysis(prog)
    sa.run()
    return sa


def check_stack(prog: Program) -> list[Finding]:
    return StackAnalysis(prog).run()
