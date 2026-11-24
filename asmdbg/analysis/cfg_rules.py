"""Regras de fluxo de controle (R2): CFG001-CFG004.

Alcancabilidade global: a partir das entradas de todas as funcoes e de todo label de codigo
cujo endereco e usado fora de jmp/jcc/call (tabelas, lea, mov de endereco), seguindo queda de
fluxo, saltos diretos e calls. call para funcao que nao retorna (exit, abort, ExitProcess...)
termina o caminho.
"""

from __future__ import annotations

from collections import deque

from asmdbg.analysis.program import JCC, RETS, STOPS, Program, branch_symbol
from asmdbg.findings import Finding
from asmdbg.frontend.parser import Data, Imm, Instruction, Mem

NORETURN = {"exit", "_exit", "_Exit", "abort", "quick_exit", "ExitProcess", "ExitThread", "longjmp", "_longjmp",
            "__stack_chk_fail", "__assert_fail", "_assert", "pthread_exit", "SDL_TriggerBreakpoint"}
PADDING = {"nop", "int3", "ud2"}

Site = tuple[int, int]


def is_terminator(p: Program, unit: int, ins: Instruction) -> bool:
    m = ins.mnemonic
    if m in RETS or m in STOPS or m == "jmp":
        return True
    if m == "call":
        name = branch_symbol(ins)
        return name is not None and name in NORETURN and p.defined_in(unit, name) is None
    return False


def address_taken(p: Program) -> set[Site]:
    """Instrucoes de entrada de labels de codigo cujo endereco e usado como dado."""
    out: set[Site] = set()
    for u in p.units:
        for i, st in enumerate(u.table.statements):
            op = st.op
            names: list[str] = []
            if isinstance(op, Data):
                for it in op.items:
                    if it.expr is not None:
                        names += it.expr.symbols()
            elif isinstance(op, Instruction):
                direct = op.mnemonic in ("jmp", "call") or op.mnemonic in JCC
                for k, o in enumerate(op.operands):
                    if direct and k == 0 and isinstance(o, Imm):
                        continue
                    if isinstance(o, Imm):
                        names += o.expr.symbols()
                    elif isinstance(o, Mem):
                        names += o.symbols
            for n in names:
                du = p.defined_in(u.index, n)
                if du is None:
                    continue
                li = p.units[du].code_label(n)
                if li is not None:
                    j = p.units[du].first_instr_from(li)
                    if j is not None:
                        out.add((du, j))
    return out


def reachable(p: Program) -> set[Site]:
    seen: set[Site] = set()
    work: deque[Site] = deque()
    for f in p.functions.values():
        if f.entry is not None:
            work.append((f.key.unit, f.entry))
    work.extend(address_taken(p))
    while work:
        u, i = work.popleft()
        if (u, i) in seen:
            continue
        seen.add((u, i))
        view = p.units[u]
        ins = view.instr(i)
        m = ins.mnemonic
        if not is_terminator(p, u, ins):
            nxt = view.next_instr(i)
            if nxt is not None:
                work.append((u, nxt))
        if m == "jmp" or m in JCC or m == "call":
            t = p.target(u, ins)
            if t.index is not None and t.unit is not None:
                work.append((t.unit, t.index))
    return seen


def check_cfg(p: Program) -> list[Finding]:
    out: dict = {}
    live = reachable(p)
    entry_of = {(f.key.unit, f.entry): f for f in p.functions.values() if f.entry is not None}

    def add(id_: str, unit: int, i: int, msg: str, related: list[Site] | None = None, subject: str | None = None):
        owner = p.owner(unit, i)
        f = Finding(id_, p.location(p.site(unit, i)), msg, owner.name if owner else None,
                    related=[p.location(p.site(*r)) for r in related or []], subject=subject)
        out.setdefault(f.dedup_key(), f)

    for u in p.units:
        for sec, order in u.order.items():
            instrs = [i for i in order if isinstance(u.st(i).op, Instruction)]
            run_start = None
            for i in instrs:
                ins = u.instr(i)
                here = (u.index, i)
                # CFG003: sequencias inalcancaveis (ignora preenchimento de align)
                if here not in live and ins.mnemonic not in PADDING:
                    if run_start is None:
                        run_start = i
                        add("CFG003", u.index, i, "codigo inalcancavel: nenhum caminho (queda de fluxo, salto, call ou "
                            "endereco tomado) chega a esta instrucao")
                elif here in live:
                    run_start = None
                if here not in live:
                    continue
                nxt = u.next_instr(i)
                term = is_terminator(p, u.index, ins)
                if not term and nxt is None:
                    add("CFG001", u.index, i, f"depois de '{ins.mnemonic}' a execucao continua alem do fim do codigo da "
                        f"secao {sec} (fim do arquivo ou dados a seguir): falta ret ou jmp")
                if not term and nxt is not None and (u.index, nxt) in entry_of:
                    f2 = entry_of[(u.index, nxt)]
                    cur = p.owner(u.index, i)
                    if cur is not None and cur.key != f2.key:
                        add("CFG002", u.index, i, f"{cur.name} cai em {f2.name} sem ret/jmp: a execucao entra na "
                            "funcao seguinte", subject=f2.name)
                if ins.mnemonic == "jmp" or ins.mnemonic in JCC:
                    t = p.target(u.index, ins)
                    if t.unit == u.index and t.index is not None and t.index == nxt:
                        add("CFG004", u.index, i, f"{ins.mnemonic} {t.name} salta para a instrucao seguinte: o salto nao "
                            "tem efeito", subject=t.name)
    return list(out.values())
