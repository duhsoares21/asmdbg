"""Regras de fluxo de flags e Direction Flag (FLAGS001, ABI003).

FLAGS001: um CMP/TEST cujas flags ainda nao foram consumidas e substituido por outra instrucao
que escreve flags antes de um Jcc. Depois que um Jcc/setcc/cmovcc/adc consome a comparacao, uma
nova escrita de flags e deliberada (ex.: 'cmp; je; ...; dec ecx; jnz .loop') e nao e achado.
inc/dec preservam CF: um Jcc que so testa CF (jc/jb/jae...) continua usando a comparacao.

ABI003: DF ativo (std sem cld) em call, ret ou tail call. popf/iret deixam DF desconhecido
(nao acusa); depois de um call o DF e limpo (a ABI garante na volta).
"""

from __future__ import annotations

from collections import deque

from asmdbg.analysis.program import JCC, RETS, STOPS, Function, Program, falls_through
from asmdbg.findings import Finding
from asmdbg.frontend.parser import Instruction, Mem

# Instrucoes que escrevem flags (substituem as de uma comparacao anterior).
FLAG_WRITERS = {
    "add", "adc", "sub", "sbb", "and", "or", "xor", "cmp", "test", "inc", "dec", "neg", "not",
    "mul", "imul", "div", "idiv", "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "shld", "shrd",
    "bt", "bts", "btr", "btc", "bsf", "bsr", "popcnt", "lzcnt", "tzcnt", "xadd", "cmpxchg", "cmpxchg8b",
    "cmpxchg16b", "andn", "bextr", "blsi", "blsr", "blsmsk", "bzhi", "adcx", "adox",
    "scasb", "scasw", "scasd", "scasq", "cmpsb", "cmpsw", "cmpsd", "cmpsq",
    "clc", "stc", "cmc", "popf", "popfd", "popfq", "sahf", "call", "syscall",
}
COMPARES = {
    "cmp", "test", "ptest", "vptest",
    # Comparacoes escalares FP tambem definem EFLAGS para Jcc (ex.: ucomiss; ja).
    "comiss", "ucomiss", "comisd", "ucomisd",
    "vcomiss", "vucomiss", "vcomisd", "vucomisd",
}
FLAG_WRITERS |= COMPARES
# Leem flags de proposito (consomem a comparacao); adc/sbb/rcl/rcr tambem escrevem.
FLAG_READ_WRITE = {"adc", "sbb", "rcl", "rcr", "adcx", "adox"}
CF_PRESERVING = {"inc", "dec"}
FLAG_JCC = JCC - {"jcxz", "jecxz", "jrcxz", "loop", "loope", "loopne", "loopz", "loopnz", "xbegin"}
CF_ONLY_JCC = {"jc", "jb", "jnae", "jnc", "jae", "jnb"}

# Estados da comparacao pendente
NONE, LIVE, CLOBBERED, CLOBBERED_KEEP_CF, CONSUMED = range(5)


def _consumes(m: str) -> bool:
    return m in FLAG_JCC or m.startswith(("set", "cmov")) or m in ("pushf", "pushfq", "pushfd", "lahf")


def _successors(p: Program, f: Function, unit: int, i: int, ins: Instruction):
    """Sucessores dentro da funcao: nao entra em outra funcao por tail call."""
    view = p.units[unit]
    nxt = view.next_instr(i)
    m = ins.mnemonic
    out = []
    if m in RETS or m in STOPS:
        return out
    if m != "jmp" and falls_through(ins) and nxt is not None:
        out.append(nxt)
    if m == "jmp" or m in JCC:
        t = p.target(unit, ins)
        if t.kind == "function" and t.func is not None and t.func.key != f.key:
            return out
        if t.index is not None and t.unit == unit:
            out.append(t.index)
    return out


def _is_tail_call(p: Program, f: Function, unit: int, ins: Instruction) -> bool:
    if ins.mnemonic != "jmp":
        return False
    t = p.target(unit, ins)
    if t.kind == "external":
        return True
    if t.kind == "function":
        return t.func is not None and t.func.key != f.key
    if t.kind == "indirect":
        op = ins.operands[0] if ins.operands else None
        return not (isinstance(op, Mem) and op.index is not None)  # tabela de saltos fica na funcao
    return False


def check_flags(p: Program) -> list[Finding]:
    """FLAGS001: Jcc que usa flags de uma instrucao que substituiu um CMP/TEST nao consumido."""
    out: dict = {}
    for f in p.functions.values():
        if f.entry is None:
            continue
        unit = f.key.unit
        view = p.units[unit]
        work = deque([(f.entry, NONE, None)])
        seen = set()
        while work:
            i, pending, clobber = work.popleft()
            if (i, pending) in seen:
                continue
            seen.add((i, pending))
            ins = view.instr(i)
            m = ins.mnemonic
            if m in FLAG_JCC and (pending == CLOBBERED or (pending == CLOBBERED_KEEP_CF and m not in CF_ONLY_JCC)):
                owner = p.owner(unit, i) or f
                related = [p.location(p.site(unit, clobber))] if clobber is not None else []
                finding = Finding("FLAGS001", p.location(p.site(unit, i)),
                                  f"as flags do CMP/TEST anterior foram substituidas antes de {m}; o salto usa as flags "
                                  "da instrucao intermediaria (em 'related')", owner.name, related=related)
                out.setdefault(finding.dedup_key(), finding)
            if m in FLAG_READ_WRITE:
                pending, clobber = NONE, None
            elif m in COMPARES:
                pending, clobber = LIVE, None
            elif _consumes(m):
                pending = CONSUMED if pending == LIVE else NONE
            elif m in FLAG_WRITERS:
                if pending in (LIVE, CLOBBERED_KEEP_CF):
                    keep_cf = m in CF_PRESERVING and pending in (LIVE, CLOBBERED_KEEP_CF)
                    pending, clobber = (CLOBBERED_KEEP_CF if keep_cf else CLOBBERED), i
                elif pending == CONSUMED:
                    pending = NONE
            for nxt in _successors(p, f, unit, i, ins):
                work.append((nxt, pending, clobber))
    return list(out.values())


def check_direction_flag(p: Program) -> list[Finding]:
    """ABI003: DF ativo em call, retorno ou tail call."""
    out: dict = {}
    for f in p.functions.values():
        if f.entry is None:
            continue
        unit = f.key.unit
        view = p.units[unit]
        work = deque([(f.entry, False)])  # ABI garante DF limpo na entrada; None = desconhecido
        seen: set = set()
        while work:
            i, dirty = work.popleft()
            if (i, dirty) in seen:
                continue
            seen.add((i, dirty))
            ins = view.instr(i)
            m = ins.mnemonic
            boundary = m == "call" or m in RETS or _is_tail_call(p, f, unit, ins)
            if dirty is True and boundary:
                owner = p.owner(unit, i) or f
                what = {"call": "call"}.get(m, "retorno" if m in RETS else "tail call")
                finding = Finding("ABI003", p.location(p.site(unit, i)),
                                  f"{what} com DF ativo (std sem cld); execute cld antes para cumprir a ABI", owner.name)
                out.setdefault(finding.dedup_key(), finding)
            if m == "std":
                dirty = True
            elif m == "cld" or m == "call":
                dirty = False
            elif m in ("popf", "popfq", "popfd"):
                dirty = None
            for nxt in _successors(p, f, unit, i, ins):
                work.append((nxt, dirty))
    return list(out.values())
