"""Regras de memoria MEM001-MEM004 (F4): largura do acesso vs tamanho do simbolo."""

from __future__ import annotations

from asmdbg.analysis.program import Program
from asmdbg.findings import Finding
from asmdbg.frontend.expr import Bin, ExprError, Sym, Unary, Unresolved, evaluate
from asmdbg.frontend.parser import Instruction, Mem, Reg
from asmdbg.frontend.symbols import Symbol

SSE4 = {"movss", "addss", "subss", "mulss", "divss", "minss", "maxss", "sqrtss", "comiss", "ucomiss", "cvtss2sd",
        "cvtss2si", "cvttss2si", "movd", "rcpss", "rsqrtss", "vmovss", "vaddss", "vsubss", "vmulss", "vdivss",
        "vcomiss", "vucomiss", "insertps", "extractps"}
SSE8 = {"movsd", "addsd", "subsd", "mulsd", "divsd", "minsd", "maxsd", "sqrtsd", "comisd", "ucomisd", "cvtsd2ss",
        "cvtsd2si", "cvttsd2si", "movq", "movlps", "movhps", "movlpd", "movhpd", "vmovsd", "vaddsd", "vsubsd",
        "vmulsd", "vdivsd", "vcomisd", "vucomisd"}
SSE16 = {"movaps", "movups", "movapd", "movupd", "movdqa", "movdqu", "addps", "subps", "mulps", "divps", "andps",
         "orps", "xorps", "pand", "por", "pxor", "paddd", "psubd", "lddqu", "pshufd", "shufps"}
NO_DATA_WRITE = {"cmp", "test", "bt", "push", "comiss", "comisd", "ucomiss", "ucomisd", "vcomiss", "vucomiss"}
# instrucoes inteiras em que o tamanho do operando vem dos operandos (base da MEM004)
INT_SIZED = {"mov", "add", "sub", "adc", "sbb", "and", "or", "xor", "cmp", "test", "inc", "dec", "neg", "not",
             "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "bt", "bts", "btr", "btc", "mul", "div",
             "idiv", "imul", "xadd", "cmpxchg"}
SHIFTS = {"shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr"}


def access_width(ins: Instruction, mem: Mem) -> int | None:
    if mem.size is not None:
        return mem.size
    m = ins.mnemonic
    if m in SSE4:
        return 4
    if m in SSE8:
        return 8
    if m in SSE16:
        return 16
    if m in ("push", "pop"):
        return 8
    if m.startswith("cvtsi2"):
        return None
    if m in ("movzx", "movsx", "lea") or m.startswith(("j", "call", "set")):
        return None
    if m == "movsxd":
        return 4
    for op in ins.operands:
        if isinstance(op, Reg) and op.reg.bank == "gpr":
            if m in SHIFTS and op.reg.name == "cl":
                continue
            return op.reg.width // 8
    return None


def _split(node, sign=1, out=None):
    """Termos assinados de uma soma."""
    if out is None:
        out = []
    if isinstance(node, Bin) and node.op in ("+", "-"):
        _split(node.a, sign, out)
        _split(node.b, sign if node.op == "+" else -sign, out)
    elif isinstance(node, Unary) and node.op in ("+", "-"):
        _split(node.x, sign if node.op == "+" else -sign, out)
    else:
        out.append((sign, node))
    return out


class MemoryRules:
    def __init__(self, prog: Program):
        self.p = prog

    def symbol(self, unit: int, name: str) -> Symbol | None:
        du = self.p.defined_in(unit, name)
        if du is None:
            return None
        s = self.p.units[du].table.symbols.get(name)
        return s if s is not None and s.kind == "label" else None

    def field(self, name: str):
        base, _, f = name.rpartition(".")
        for u in self.p.units:
            st = u.table.strucs.get(base)
            if st is not None and f in st.fields:
                return st.fields[f]
        return None

    def target(self, unit: int, mem: Mem):
        """(simbolo de dados, offset constante) quando o endereco e simbolo + constante, senao None."""
        if mem.base is not None or mem.index is not None or mem.disp is None:
            return None
        table = self.p.units[unit].table
        sym = None
        off = 0
        for sign, n in _split(mem.disp.node):
            if isinstance(n, Sym):
                s = self.symbol(unit, n.name)
                if s is not None and s.section not in (None, "*abs*") and sign > 0 and sym is None:
                    sym = s
                    continue
            try:
                v = evaluate(n, table.lookup)
            except (Unresolved, ExprError):
                return None
            if not isinstance(v, int):
                return None
            off += sign * v
        if sym is None or sym.size is None:
            return None
        return sym, off

    def run(self) -> list[Finding]:
        out: dict = {}
        for u in self.p.units:
            for sec in u.order.values():
                for i in sec:
                    ins = u.st(i).op
                    if not isinstance(ins, Instruction):
                        continue
                    for f in self.check(u.index, i, ins):
                        out.setdefault(f.key(), f)
        return list(out.values())

    def check(self, unit: int, i: int, ins: Instruction) -> list[Finding]:
        out = []
        loc = self.p.location(self.p.site(unit, i))
        owner = self.p.owner(unit, i)
        fname = owner.name if owner else None
        m = ins.mnemonic
        for k, op in enumerate(ins.operands):
            if not isinstance(op, Mem) or m == "lea":
                continue
            # MEM004
            if m in INT_SIZED and op.size is None:
                others = [o for j, o in enumerate(ins.operands) if j != k]
                sized = any(isinstance(o, Reg) and o.reg.bank == "gpr" and not (m in SHIFTS and o.reg.name == "cl") for o in others)
                if not sized and not self.provably_byte(unit, op):
                    out.append(Finding("MEM004", loc, f"{m} com operando de memoria sem tamanho: o NASM monta como byte; "
                                       f"use byte/word/dword/qword", fname))
                    continue
            w = access_width(ins, op)
            t = self.target(unit, op)
            if w is None or t is None:
                continue
            sym, off = t
            if off == 0 and w > sym.size:
                write = k == 0 and m not in NO_DATA_WRITE
                kind = "MEM001" if write else "MEM002"
                verb = "escrita" if write else "leitura"
                out.append(Finding(kind, loc, f"{verb} de {w} bytes em {sym.name}, que tem {sym.size}", fname))
            elif off > 0 and off + w > sym.size:
                out.append(Finding("MEM003", loc, f"acesso de {w} bytes em {sym.name}+{off} passa do fim ({sym.size} bytes)", fname))
        return out

    def provably_byte(self, unit: int, mem: Mem) -> bool:
        syms = mem.symbols
        for n in syms:
            f = self.field(n)
            if f is not None:
                return f.unit == 1 and f.size == 1
        if mem.base is None and mem.index is None:
            for n in syms:
                s = self.symbol(unit, n)
                if s is not None and s.section not in (None, "*abs*"):
                    return s.unit == 1
        return False


def check_memory(prog: Program) -> list[Finding]:
    return MemoryRules(prog).run()



