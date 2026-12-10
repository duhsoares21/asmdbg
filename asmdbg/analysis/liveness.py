"""REG001 (R2): valor escrito em registrador e nunca lido (liveness por funcao, interprocedural).

Vivos no ret: rax, rdx, xmm0, xmm1, os callee-saved da ABI da funcao e o que algum chamador le
depois do call (saida deliberada de funcao asm). Em call: o que o destino le (protótipo C, ou o
conjunto vivo na entrada da funcao asm chamada; destino desconhecido/variadico le todos os
registradores de argumento e rax). Tail call, salto indireto e funcao com endereco tomado:
tudo vivo. So acusa instrucoes cujo unico efeito e escrever o registrador (mov, lea, movzx,
cvt..., movss...), para nao confundir resultado descartado com flags usadas.
"""

from __future__ import annotations

from asmdbg.abi.models import ABIS
from asmdbg.analysis.cfg_rules import address_taken, is_terminator
from asmdbg.analysis.flow_rules import _successors
from asmdbg.analysis.program import JCC, RETS, STOPS, Function, Program, branch_symbol
from asmdbg.analysis.regs import effects, family
from asmdbg.cprotos.cparse import CProtos
from asmdbg.findings import Finding
from asmdbg.frontend.parser import Instruction, Mem, Reg

GPRS = ("rax", "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15")
XMMS = tuple(f"xmm{i}" for i in range(16))
ALL = frozenset(GPRS + XMMS)
REPORTABLE = {"mov", "movzx", "movsx", "movsxd", "lea", "movss", "movsd", "movaps", "movups", "movapd", "movupd",
              "movd", "movq", "movdqa", "movdqu", "cvtsi2ss", "cvtsi2sd", "cvtss2sd", "cvtsd2ss", "cvttss2si",
              "cvttsd2si", "cvtss2si", "cvtsd2si", "vmovss", "vmovsd", "vmovaps", "vmovups", "vmovdqa", "vmovdqu"}
IMPLICIT = {"loop": {"rcx"}, "loope": {"rcx"}, "loopne": {"rcx"}, "loopz": {"rcx"}, "loopnz": {"rcx"},
            "jrcxz": {"rcx"}, "jecxz": {"rcx"}, "jcxz": {"rcx"}, "xlat": {"rax", "rbx"}, "xlatb": {"rax", "rbx"},
            "cmpxchg": {"rax"}, "in": {"rdx"}, "out": {"rax", "rdx"}, "insb": {"rdx", "rdi"}, "outsb": {"rdx", "rsi"}}


def _partial_xmm(ins: Instruction) -> bool:
    m = ins.mnemonic
    ops = ins.operands
    if m in ("movss", "movsd") and len(ops) == 2 and isinstance(ops[1], Reg):
        return True
    return m.startswith(("pinsr", "vpinsr", "insertps", "movlp", "movhp", "cvtsi2"))


class Liveness:
    def __init__(self, prog: Program, protos: CProtos):
        self.p = prog
        self.protos = protos
        self.entry_live: dict = {f.key: ALL for f in prog.functions.values()}
        self.extra_ret: dict = {f.key: frozenset() for f in prog.functions.values()}
        taken = address_taken(prog)
        self.open_ret = set()  # funcoes cujo ret volta para lugar desconhecido
        for f in prog.functions.values():
            if (f.key.unit, f.entry) in taken:
                self.open_ret.add(f.key)
        for u in prog.units:
            for sec in u.order.values():
                for i in sec:
                    op = u.st(i).op
                    if isinstance(op, Instruction) and op.mnemonic == "jmp":
                        t = prog.target(u.index, op)
                        owner = prog.owner(u.index, i)
                        if t.kind == "function" and t.func is not None and (owner is None or owner.key != t.func.key):
                            self.open_ret.add(t.func.key)
        self.results: dict = {}
        self.converged = False

    # ------------------------------------------------------------ efeitos
    def call_reads(self, unit: int, ins: Instruction) -> frozenset:
        t = self.p.target(unit, ins)
        if t.kind == "function" and t.func is not None:
            return self.entry_live[t.func.key]
        if t.kind == "label":
            return ALL
        name = t.name
        abi = ABIS[self.p.abi_of(name, False)]
        regs = set(abi.int_args) | set(abi.float_args) | {"rax"}
        fn = self.protos.funcs.get(name) if name else None
        if fn is not None and not fn.variadic:
            kinds = ["float" if q.type.kind == "float" else "int" for q in fn.params]
            regs = {r for r in abi.arg_registers(kinds) if r}
        for o in ins.operands:  # call rax / call [rbx+8]
            regs |= {r.family for r in ((o.base, o.index) if isinstance(o, Mem) else ()) if r is not None}
            if isinstance(o, Reg):
                regs.add(o.reg.family)
        return frozenset(regs)

    def ret_live(self, f: Function) -> frozenset:
        if f.key in self.open_ret:
            return ALL
        abi = ABIS[self.p.function_abi(f.name)]
        base = {"rax", "rdx", "xmm0", "xmm1"} | set(abi.callee_saved)
        return frozenset(base & ALL) | self.extra_ret[f.key]

    def step(self, f: Function, unit: int, i: int, ins: Instruction, live_out: frozenset) -> frozenset:
        m = ins.mnemonic
        if m == "call":
            t = self.p.target(unit, ins)
            killed: frozenset = frozenset()
            if t.kind in ("external", "indirect"):
                # o call externo define rax/xmm0. Os outros caller-saved que ele destroi nao sao
                # "mortos" aqui: se o codigo os le depois, o achado certo e ABI002, nao REG001.
                killed = frozenset({"rax", "xmm0"})
            return (live_out - killed) | self.call_reads(unit, ins)
        e = effects(ins)
        kill = set()
        for w in e.writes:
            if w in e.partial or (w.startswith("xmm") and _partial_xmm(ins)):
                continue
            kill.add(w)
        reads = set(e.reads) | IMPLICIT.get(m, set())
        if m in ("int", "syscall", "sysenter"):
            reads |= ALL
        return frozenset((live_out - kill) | (reads & ALL))

    def exit_live(self, f: Function, unit: int, i: int, ins: Instruction) -> frozenset:
        """Vivos depois de uma instrucao sem sucessor dentro da funcao."""
        m = ins.mnemonic
        if m in RETS:
            return self.ret_live(f)
        if m in STOPS or is_terminator(self.p, unit, ins) and m == "call":
            return frozenset()
        return ALL  # tail call, salto indireto, salto para fora

    # ------------------------------------------------------------ analise
    def analyze(self, f: Function) -> dict[int, frozenset]:
        unit = f.key.unit
        view = self.p.units[unit]
        nodes, succ = [], {}
        stack, seen = [f.entry], set()
        while stack:
            i = stack.pop()
            if i is None or i in seen:
                continue
            seen.add(i)
            nodes.append(i)
            ins = view.instr(i)
            ss = [] if is_terminator(self.p, unit, ins) and ins.mnemonic == "call" else _successors(self.p, f, unit, i, ins)
            succ[i] = ss
            stack.extend(ss)
        live_out: dict[int, frozenset] = {}
        live_in: dict[int, frozenset] = {i: frozenset() for i in nodes}
        changed = True
        rounds = 0
        while changed and rounds < 200:
            changed = False
            rounds += 1
            for i in reversed(nodes):
                ins = view.instr(i)
                ss = succ[i]
                out = frozenset().union(*(live_in[s] for s in ss)) if ss else self.exit_live(f, unit, i, ins)
                m = ins.mnemonic
                if m == "jmp" or m in JCC:
                    t = self.p.target(unit, ins)
                    if t.index is None or t.unit != unit or (t.kind == "function" and t.func and t.func.key != f.key):
                        out = out | ALL  # destino fora da funcao
                new_in = self.step(f, unit, i, ins, out)
                if out != live_out.get(i) or new_in != live_in[i]:
                    live_out[i] = out
                    live_in[i] = new_in
                    changed = True
        return live_out if not changed else {}

    def run(self) -> None:
        funcs = [f for f in self.p.functions.values() if f.entry is not None]
        for _ in range(20):
            changed = False
            for f in funcs:
                lo = self.analyze(f)
                self.results[f.key] = lo
                entry_in = self.step(f, f.key.unit, f.entry, self.p.units[f.key.unit].instr(f.entry),
                                     lo.get(f.entry, ALL)) if lo else ALL
                if entry_in != self.entry_live[f.key]:
                    self.entry_live[f.key] = entry_in
                    changed = True
                view = self.p.units[f.key.unit]
                for i, out in lo.items():
                    ins = view.instr(i)
                    if ins.mnemonic == "call":
                        t = self.p.target(f.key.unit, ins)
                        if t.kind == "function" and t.func is not None:
                            add = out - self.extra_ret[t.func.key]
                            if add:
                                self.extra_ret[t.func.key] |= add
                                changed = True
            if not changed:
                self.converged = True
                return

    def findings(self) -> list[Finding]:
        if not self.converged:
            return []
        out: dict = {}
        for fkey, lo in self.results.items():
            view = self.p.units[fkey.unit]
            for i, live in lo.items():
                ins = view.instr(i)
                if ins.mnemonic not in REPORTABLE or not ins.operands or not isinstance(ins.operands[0], Reg):
                    continue
                dst = ins.operands[0]
                fam = family(dst)
                if fam is None or fam in ("rsp", "rbp") or fam not in ALL or fam in live:
                    continue
                owner = self.p.owner(fkey.unit, i)
                nxt = view.next_instr(i)
                nins = view.instr(nxt) if nxt is not None else None
                if nins is not None and nins.mnemonic == "call":
                    callee = self.p.target(fkey.unit, nins).name or "(indireto)"
                    why = (f"o call {callee} logo a seguir nao le {dst.reg.name} (nao e argumento dele) e o valor e "
                           "sobrescrito antes de outro uso; confira se o argumento foi para o registrador certo")
                else:
                    why = "e sobrescrito ou a funcao termina antes de qualquer uso"
                fd = Finding("REG001", self.p.location(self.p.site(fkey.unit, i)),
                             f"o valor escrito em {dst.reg.name} por '{ins.mnemonic}' nunca e lido: {why}",
                             owner.name if owner else fkey.name, subject=dst.reg.name)
                out.setdefault(fd.dedup_key(), fd)
        return list(out.values())


def check_liveness(prog: Program, protos: CProtos) -> list[Finding]:
    lv = Liveness(prog, protos)
    lv.run()
    return lv.findings()
