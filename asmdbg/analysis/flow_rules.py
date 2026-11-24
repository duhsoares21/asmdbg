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


# ------------------------------------------------------------------ FLAGS002
# Conjunto de combinacoes possiveis de (CF, ZF, SF, OF, PF) depois do ultimo escritor de flags,
# estreitado pelos Jcc ja decididos no caminho. Jcc cujo lado tomado (ou nao tomado) e vazio
# em todos os caminhos tem resultado determinado.
_CF, _ZF, _SF, _OF, _PF = 1, 2, 4, 8, 16
ALL_FLAGS = frozenset(range(32))
_CONDS = {
    "o": lambda f: bool(f & _OF), "no": lambda f: not f & _OF,
    "b": lambda f: bool(f & _CF), "c": lambda f: bool(f & _CF), "nae": lambda f: bool(f & _CF),
    "ae": lambda f: not f & _CF, "nb": lambda f: not f & _CF, "nc": lambda f: not f & _CF,
    "e": lambda f: bool(f & _ZF), "z": lambda f: bool(f & _ZF),
    "ne": lambda f: not f & _ZF, "nz": lambda f: not f & _ZF,
    "be": lambda f: bool(f & (_CF | _ZF)), "na": lambda f: bool(f & (_CF | _ZF)),
    "a": lambda f: not f & (_CF | _ZF), "nbe": lambda f: not f & (_CF | _ZF),
    "s": lambda f: bool(f & _SF), "ns": lambda f: not f & _SF,
    "p": lambda f: bool(f & _PF), "pe": lambda f: bool(f & _PF), "np": lambda f: not f & _PF, "po": lambda f: not f & _PF,
    "l": lambda f: bool(f & _SF) != bool(f & _OF), "nge": lambda f: bool(f & _SF) != bool(f & _OF),
    "ge": lambda f: bool(f & _SF) == bool(f & _OF), "nl": lambda f: bool(f & _SF) == bool(f & _OF),
    "le": lambda f: bool(f & _ZF) or bool(f & _SF) != bool(f & _OF),
    "ng": lambda f: bool(f & _ZF) or bool(f & _SF) != bool(f & _OF),
    "g": lambda f: not f & _ZF and bool(f & _SF) == bool(f & _OF),
    "nle": lambda f: not f & _ZF and bool(f & _SF) == bool(f & _OF),
}
# Instrucoes que certamente nao alteram EFLAGS (o resto, por seguranca, volta a "qualquer").
_PRESERVE = {"mov", "movzx", "movsx", "movsxd", "lea", "push", "pop", "xchg", "nop", "not", "bswap", "cdq", "cqo",
             "cwd", "cdqe", "cbw", "cwde", "jmp"}
_PRESERVE_PREFIX = ("mov", "vmov", "cvt", "vcvt", "set", "cmov", "pshuf", "punpck", "unpck", "shufp", "vshufp")
_SSE_ARITH = {f"{v}{op}{t}" for v in ("", "v") for op in ("add", "sub", "mul", "div", "min", "max", "sqrt", "and",
                                                           "andn", "or", "xor") for t in ("ss", "sd", "ps", "pd")}


def _preserves_flags(m: str) -> bool:
    return m in _PRESERVE or m in _SSE_ARITH or m.startswith(_PRESERVE_PREFIX)


def check_decided_branches(p: Program) -> list[Finding]:
    out: dict = {}
    for f in p.functions.values():
        if f.entry is None:
            continue
        unit = f.key.unit
        view = p.units[unit]
        state: dict[int, tuple[frozenset, int | None]] = {}
        work = deque([(f.entry, ALL_FLAGS, None)])
        while work:
            i, flags, writer = work.popleft()
            old = state.get(i)
            if old is not None:
                merged = old[0] | flags
                w = old[1] if old[1] == writer else None
                if merged == old[0] and w == old[1]:
                    continue
                flags, writer = merged, w
            state[i] = (flags, writer)
            ins = view.instr(i)
            m = ins.mnemonic
            if m in FLAG_JCC:
                cond = _CONDS[m[1:]]
                taken = frozenset(c for c in flags if cond(c))
                fall = flags - taken
                succ = _successors(p, f, unit, i, ins)
                nxt = view.next_instr(i)
                for s in succ:
                    work.append((s, fall if s == nxt and s != p.target(unit, ins).index else taken, writer))
                continue
            if not _preserves_flags(m):
                flags, writer = ALL_FLAGS, i
            for s in _successors(p, f, unit, i, ins):
                work.append((s, flags, writer))
        for i, (flags, writer) in state.items():
            ins = view.instr(i)
            m = ins.mnemonic
            if m not in FLAG_JCC or flags == ALL_FLAGS:
                continue
            cond = _CONDS[m[1:]]
            taken = [c for c in flags if cond(c)]
            if taken and len(taken) < len(flags):
                continue
            how = "sempre tomado" if taken else "nunca tomado"
            advice = "use jmp" if taken else "remova o salto ou corrija a condicao"
            owner = p.owner(unit, i) or f
            related = [p.location(p.site(unit, writer))] if writer is not None else []
            fd = Finding("FLAGS002", p.location(p.site(unit, i)),
                         f"{m} e {how}: os saltos anteriores sobre as mesmas flags (do '{view.instr(writer).mnemonic}' "
                         f"em 'related') ja decidiram este caso; {advice}" if writer is not None else
                         f"{m} e {how}; {advice}", owner.name, related=related)
            out.setdefault(fd.dedup_key(), fd)
    return list(out.values())
