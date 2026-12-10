"""Leituras e escritas de registradores por instrucao (familias: rax..r15, xmm0..xmm31)."""

from __future__ import annotations

from dataclasses import dataclass

from asmdbg.frontend.parser import Instruction, Mem, Reg

NO_WRITE = {"cmp", "test", "bt", "comiss", "comisd", "ucomiss", "ucomisd", "ptest", "vptest", "push",
            "jmp", "call", "ret", "nop", "vcomiss", "vcomisd", "vucomiss", "vucomisd", "prefetch",
            "prefetchnta", "prefetcht0", "prefetcht1", "prefetcht2", "clflush"}
PURE_WRITE = {"mov", "movzx", "movsx", "movsxd", "lea", "movss", "movsd", "movaps", "movups", "movapd",
              "movupd", "movd", "movq", "movdqa", "movdqu", "pop", "cvtsi2ss", "cvtsi2sd", "cvtss2sd",
              "cvtsd2ss", "cvttss2si", "cvttsd2si", "cvtss2si", "cvtsd2si", "cvtdq2ps", "cvtps2dq",
              "cvttps2dq", "movbe", "popcnt", "lzcnt", "tzcnt", "bsf", "bsr", "rdtsc", "vmovss",
              "vmovsd", "vmovaps", "vmovups", "vmovd", "vmovq", "vmovdqa", "vmovdqu", "pmovmskb",
              "movmskps", "movmskpd", "pshufd", "sqrtss", "sqrtsd", "rcpss", "rsqrtss"}
ZERO_IDIOM = {"xor", "sub", "pxor", "xorps", "xorpd", "vpxor", "vxorps", "vxorpd", "sbb"}


@dataclass(frozen=True)
class Effects:
    reads: frozenset[str]
    writes: tuple[str, ...]
    partial: frozenset[str]  # escritas de 8/16 bits (mesclam com o valor anterior)


def family(op) -> str | None:
    if isinstance(op, Reg) and op.reg.bank in ("gpr", "xmm", "ymm", "zmm"):
        return op.reg.family
    return None


def _mem_regs(op) -> set[str]:
    out = set()
    if isinstance(op, Mem):
        for r in (op.base, op.index):
            if r is not None and r.bank == "gpr" and r.family != "rip":
                out.add(r.family)
    return out


def effects(ins: Instruction) -> Effects:
    m = ins.mnemonic
    ops = ins.operands
    reads: set[str] = set()
    writes: list[str] = []
    partial: set[str] = set()
    for op in ops:
        reads |= _mem_regs(op)
    regs = [family(o) for o in ops]
    dst = regs[0] if regs else None
    srcs = [r for r in regs[1:] if r]

    def w(f: str | None, op=None) -> None:
        if f is None:
            return
        writes.append(f)
        if isinstance(op, Reg) and op.reg.bank == "gpr" and op.reg.width < 32:
            partial.add(f)

    if m in ("cdq", "cqo", "cwd"):
        return Effects(frozenset({"rax"}), ("rdx",), frozenset())
    if m in ("cdqe", "cwde", "cbw"):
        return Effects(frozenset({"rax"}), ("rax",), frozenset())
    if m in ("mul", "div", "idiv") or (m == "imul" and len(ops) == 1):
        reads |= {"rax"} | ({"rdx"} if m in ("div", "idiv") else set()) | set(r for r in regs if r)
        return Effects(frozenset(reads), ("rax", "rdx"), frozenset())
    if m == "syscall":
        return Effects(frozenset({"rax", "rdi", "rsi", "rdx", "r10", "r8", "r9"}), ("rax", "rcx", "r11"), frozenset())
    if m == "cpuid":
        return Effects(frozenset({"rax", "rcx"}), ("rax", "rbx", "rcx", "rdx"), frozenset())
    if m in ("movsb", "movsw", "movsd", "movsq", "stosb", "stosw", "stosd", "stosq", "lodsb", "lodsw",
             "lodsd", "lodsq", "scasb", "scasw", "scasd", "scasq", "cmpsb", "cmpsw", "cmpsq") and not ops:
        rd = {"rsi", "rdi", "rcx", "rax"}
        return Effects(frozenset(rd), ("rsi", "rdi", "rcx") if ins.prefixes else ("rsi", "rdi"), frozenset())
    if m == "xchg":
        rd = set(r for r in regs if r)
        return Effects(frozenset(reads | rd), tuple(r for r in regs if r), frozenset())
    if m in ("shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "shld", "shrd") and srcs and "rcx" in srcs:
        reads.add("rcx")
    if m in NO_WRITE:
        reads |= set(r for r in regs if r)
        return Effects(frozenset(reads), (), frozenset())
    if m.startswith("set"):
        w(dst, ops[0] if ops else None)
        return Effects(frozenset(reads), tuple(writes), frozenset(partial))
    if m.startswith("cmov"):
        reads |= set(r for r in regs if r)
        w(dst, ops[0])
        return Effects(frozenset(reads), tuple(writes), frozenset(partial))
    if m in ZERO_IDIOM and len(regs) == 2 and regs[0] is not None and regs[0] == regs[1]:
        if isinstance(ops[0], Reg) and isinstance(ops[1], Reg) and ops[0].reg.name == ops[1].reg.name:
            w(dst, ops[0])
            return Effects(frozenset(reads), tuple(writes), frozenset(partial))
    if m in PURE_WRITE or (m == "imul" and len(ops) == 3) or (m.startswith("v") and len(ops) == 3):
        reads |= set(srcs)
        if m.startswith("cvtsi2") and dst:
            partial.add(dst)
        w(dst, ops[0] if ops else None)
        return Effects(frozenset(r for r in reads if r), tuple(writes), frozenset(partial))
    # padrao: le todos os registradores, escreve o primeiro
    reads |= set(r for r in regs if r)
    w(dst, ops[0] if ops else None)
    return Effects(frozenset(reads), tuple(writes), frozenset(partial))
