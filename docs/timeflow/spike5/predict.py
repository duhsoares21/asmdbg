"""Prototipo descartavel da FX5a (docs/timeflow/MEDICAO5.md): estado global nao restaurado.

Uso: python docs/timeflow/spike5/predict.py ASMDBG_TOML [RAIZ] [--no-control] [--paths] [--only-n3]

Mede, num projeto NASM, quantos achados dariam versoes cada vez mais estreitas da regra:
  S   so estrutura: laco cujo contador proprio e uma global que chega ao laco sem ser escrita
      desde a entrada da funcao;
  N1  uso (indice/endereco/condicao de laco) de global exposta na entrada da funcao, com valores
      diferentes conforme o caminho (a proposta original da FX5);
  N3  S confirmado por caminhos: um traz uma constante e outro um valor que nao a contem;
  N4  como N3, aceitando tambem a sobra do proprio laco de uma chamada anterior da funcao;
  N5  como N4 mais o laco reentrado na mesma chamada, so para contador puro (todo incremento
      da global esta num laco que ela mesma controla);
  V2  funcao chamada de dois lugares: por um a global chega sempre com a constante de um reset,
      por outro chega com um acumulado (reset que falta num caminho); V2far: a funcao nao le a global.

O motor segue o programa a partir do entry point com um estado explicito por variavel estudada:
(variaveis de controle, registradores que as alimentam, valor da variavel, quem a escreveu).
Chamadas usam resumos por estado de entrada (o retorno volta so a quem chamou). Variavel de
controle = escalar so escrita com constante ou registrador e comparada com constante.
"""
import json
import sys
import time
from collections import defaultdict, deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from asmdbg.analysis.memory import writes_memory  # noqa: E402
from asmdbg.analysis.program import JCC, RETS, STOPS, Program  # noqa: E402
from asmdbg.analysis.regs import effects  # noqa: E402
from asmdbg.config import ProjectConfig  # noqa: E402
from asmdbg.frontend.expr import Addr, Unresolved, evaluate  # noqa: E402
from asmdbg.frontend.parser import Data, Imm, Instruction, Mem, Reg, Reserve  # noqa: E402

LIMIT = 400_000                 # estados por variavel; passar disso conta como "desistiu"
ARITH = {"inc", "dec", "add", "sub"}
MOVES = {"mov", "movzx", "movsx", "movsxd"}
KEEP_FLAGS = MOVES | {"lea", "push", "pop", "nop", "movss", "movaps", "movups", "xchg", "not", "cdq", "cdqe"}
NORETURN = {"exit", "_exit", "abort", "ExitProcess", "exit_sysv", "quick_exit"}


class Model:
    """O programa em forma de grafo: no = (unidade, statement)."""

    def __init__(self, cfg):
        self.prog = Program(cfg)
        self.ins, self.next, self.jump, self.call, self.stop = {}, {}, {}, {}, set()
        self.order, self.must = {}, {}
        self.escaped, self.vars = set(), {}
        self.reads, self.writes = defaultdict(set), defaultdict(set)      # no -> variaveis
        self.indirect_calls = self.pointer_writes = 0
        for u in self.prog.units:
            for sec in u.order.values():
                for i in sec:
                    if isinstance(u.st(i).op, Instruction):
                        self.add(u, i)
        self.entry = self.find_entry()

    def add(self, u, i):
        n, ins = (u.index, i), u.instr(i)
        m = ins.mnemonic
        self.order[n] = len(self.order)
        self.ins[n] = ins
        nx = u.next_instr(i)
        if m in RETS or m in STOPS or self.exits(u, i, ins):
            self.stop.add(n)
        elif m != "jmp" and nx is not None:
            self.next[n] = (u.index, nx)
        if m == "call" or m == "jmp" or m in JCC:
            t = self.prog.target(u.index, ins)
            if t.index is not None and t.unit is not None:
                (self.call if m == "call" else self.jump)[n] = (t.unit, t.index)
            elif t.kind == "external" and m == "call" and t.name in NORETURN:
                self.stop.add(n)
                self.next.pop(n, None)
            elif m == "jmp":
                self.stop.add(n)                                # salto para fora ou por tabela
            self.indirect_calls += t.kind == "indirect"
        for k, op in enumerate(ins.operands):
            if isinstance(op, Imm):
                self.escape(u.index, op.expr.symbols())
            if not isinstance(op, Mem):
                continue
            v = self.var(u.index, op)
            if m == "lea" or v is None:
                self.escape(u.index, op.symbols)
                self.pointer_writes += m != "lea" and v is None and writes_memory(ins, k)
                continue
            if writes_memory(ins, k):
                self.writes[n].add(v)
                if m in MOVES or m == "pop" or m.startswith(("movs", "movu", "mova", "set")):
                    continue
            self.reads[n].add(v)

    def exits(self, u, i, ins):
        """syscall exit, int 80h/1 e int 21h/4Ch: procura a constante logo antes."""
        if ins.mnemonic not in ("syscall", "int"):
            return False
        j = i
        for _ in range(5):
            j = u.prev_instr(j)
            if j is None:
                return False
            p = u.instr(j)
            if p.mnemonic == "mov" and isinstance(p.operands[0], Reg) and p.operands[0].reg.family == "rax":
                c = self.const(u.index, p.operands[1])
                if ins.mnemonic == "syscall":
                    return c in (60, 231)
                return c is not None and (c == 1 or c == 0x4C or c >> 8 == 0x4C)
        return False

    def const(self, unit, op):
        if not isinstance(op, Imm):
            return None
        try:
            v = evaluate(op.expr.node, self.prog.units[unit].table.lookup)
        except Exception:
            return None
        return v if isinstance(v, int) else None

    def escape(self, unit, names):
        for name in names:
            d = self.prog.defined_in(unit, name)
            if d is not None:
                self.escaped.add((d, name))

    def var(self, unit, mem):
        """(unidade, simbolo, deslocamento) de um acesso direto a dado do projeto, ou None."""
        if mem.disp is None or mem.base is not None or mem.index is not None:
            return None
        table = self.prog.units[unit].table
        found = []

        def lookup(name):
            d = self.prog.defined_in(unit, name)
            s = self.prog.units[d].table.symbols.get(name) if d is not None else None
            if s is not None and s.is_data:
                found.append((d, name))
                return Addr("@", 0)
            return table.lookup(name)

        try:
            v = evaluate(mem.disp.node, lookup)
        except Exception:
            return None
        if len(found) != 1 or not isinstance(v, Addr):
            return None
        key = (*found[0], v.offset)
        self.vars.setdefault(key, None)
        return key

    def initial(self, var):
        """Valor inicial (inteiro) da variavel, ou None."""
        unit, name, off = var
        t = self.prog.units[unit].table
        s = t.symbols[name]
        st = t.statements
        for j in range(s.index, min(s.index + 3, len(st))):
            op = st[j].op
            if isinstance(op, Reserve):
                return 0
            if isinstance(op, Data):
                if off or op.times is not None or op.items[0].kind != "expr":
                    return None
                try:
                    v = evaluate(op.items[0].expr.node, t.lookup)
                except Exception:
                    return None
                return v if isinstance(v, int) else None
        return None

    def find_entry(self):
        for f in self.prog.functions.values():
            if "entry" in f.reasons and f.entry is not None:
                return (f.key.unit, f.entry)
        for f in self.prog.functions.values():
            if f.name in ("_start", "start", "_main", "WinMain") and f.entry is not None:
                return (f.key.unit, f.entry)
        if self.prog.cfg.is_dos and self.ins:
            return next(iter(self.ins))
        return None

    def succ(self, n):
        return [x for x in (self.next.get(n), self.jump.get(n)) if x is not None]

    def owner(self, n):
        f = self.prog.owner(*n)
        return f.name if f else "?"

    def where(self, n):
        loc = self.prog.location(self.prog.site(*n))
        return f"{loc.file}:{loc.line}"

    def name(self, v):
        same = {x[0] for x in self.vars if x[1] == v[1]}
        return v[1] + (f"+{v[2]}" if v[2] else "") + (f"@{Path(self.prog.units[v[0]].table.parsed.pp.unit.source).stem}"
                                                      if len(same) > 1 and hasattr(self.prog.units[v[0]].table.parsed, "pp") else "")


# ------------------------------------------------------------------ fatos por estrutura
def carried_uses(model):
    """(no, var) -> usos {index, pointer, loop, cond}, e cmp que testam cada variavel (como facts.c)."""
    uses, tests, updates = defaultdict(set), defaultdict(set), defaultdict(set)
    carried, owner = {}, None
    for n in model.order:
        ins = model.ins[n]
        if model.owner(n) != owner:
            owner, carried = model.owner(n), {}
        value = set(model.reads[n])
        for op in ins.operands:
            if isinstance(op, Mem) and ins.mnemonic != "lea":
                for r, kind in ((op.index, "index"), (op.base, "index" if op.symbols or op.index else "pointer")):
                    for v in carried.get(r.family, ()) if r is not None else ():
                        uses[n, v].add(kind)
            elif isinstance(op, Reg):
                value |= carried.get(op.reg.family, set())
            if isinstance(op, Mem) and ins.mnemonic == "lea":
                for r in (op.base, op.index):
                    value |= carried.get(r.family, set()) if r is not None else set()
        if ins.mnemonic in MOVES and isinstance(ins.operands[0], Reg):
            value = set(model.reads[n]) | (carried.get(ins.operands[1].reg.family, set())
                                           if isinstance(ins.operands[1], Reg) else set())
        nx = model.next.get(n)
        if nx and model.ins[nx].mnemonic in JCC and ins.mnemonic not in KEEP_FLAGS:
            back = nx in model.jump and model.jump[nx][0] == n[0] and model.jump[nx][1] <= n[1]
            for v in value:
                tests[v].add(nx)
                uses[n, v].add("loop" if back else "cond")
        for v in model.writes[n]:
            if v in value:
                updates[v].add(n)
        for f in effects(ins).writes:
            carried[f] = set(value)
    return uses, tests, updates


def loops(model):
    """cabeca -> nos entre ela e o ultimo salto de volta (em ordem de fonte)."""
    out = {}
    for n, t in model.jump.items():
        if t[0] == n[0] and t[1] <= n[1] and model.owner(t) == model.owner(n):
            out[t] = max(out.get(t, n), n)
    return {h: {n for n in model.ins if n[0] == h[0] and h[1] <= n[1] <= e[1]} for h, e in out.items()}


def always_writes(model, var, start, busy=()):
    """A funcao em `start` escreve `var` em todo caminho ate retornar (resumo por variavel)."""
    memo = model.must.setdefault(var, {})
    if start not in memo:
        if start in busy:
            return False
        seen, todo, memo_value = {start}, [start], True
        while todo and memo_value:
            n = todo.pop()
            if var in model.writes[n] and var not in model.reads[n]:
                continue
            if n in model.call and always_writes(model, var, model.call[n], (*busy, start)):
                continue
            if n in model.stop and model.ins[n].mnemonic in RETS | {"jmp"}:
                memo_value = False
            for s in model.succ(n):
                if s not in seen:
                    seen.add(s)
                    todo.append(s)
        memo[start] = memo_value
    return memo[start]


def exposed(model, var, start):
    """Nos alcancados de `start` sem passar por uma escrita que nao dependa do valor anterior
    (nem por uma chamada que sempre escreve a variavel)."""
    seen, todo = {start}, [start]
    while todo:
        n = todo.pop()
        if var in model.writes[n] and var not in model.reads[n]:
            continue
        if n in model.call and always_writes(model, var, model.call[n]):
            continue
        for s in model.succ(n):
            if s not in seen and model.owner(s) == model.owner(start):
                seen.add(s)
                todo.append(s)
    return seen


# ------------------------------------------------------------------ motor
def shift(v, d):
    return None if v is None else (None if v[0] is None else v[0] + d, None if v[1] is None else v[1] + d)


def decide(cc, a, b):
    """True/False quando a comparacao dos intervalos decide o salto; None quando nao."""
    if a is None or b is None:
        return None
    lo = a[0] - b[1] if a[0] is not None and b[1] is not None else None
    hi = a[1] - b[0] if a[1] is not None and b[0] is not None else None
    nonneg = all(x[0] is not None and x[0] >= 0 for x in (a, b))
    if cc in ("je", "jz"):
        return True if lo == hi == 0 else False if (lo or 0) > 0 or (hi or 0) < 0 else None
    if cc in ("jne", "jnz"):
        r = decide("je", a, b)
        return None if r is None else not r
    if cc in ("jb", "jae", "ja", "jbe", "jc", "jnc", "jnae", "jnb", "jnbe", "jna") and not nonneg:
        return None
    less = True if hi is not None and hi < 0 else False if lo is not None and lo >= 0 else None
    leq = True if hi is not None and hi <= 0 else False if lo is not None and lo > 0 else None
    if cc in ("jl", "jb", "jnge", "jnae", "jc"):
        return less
    if cc in ("jge", "jae", "jnl", "jnb", "jnc"):
        return None if less is None else not less
    if cc in ("jle", "jbe", "jng", "jna"):
        return leq
    if cc in ("jg", "ja", "jnle", "jnbe"):
        return None if leq is None else not leq
    return None


class GaveUp(Exception):
    pass


class Engine:
    def __init__(self, model, control):
        self.m = model
        self.control = control
        self.written = set().union(*model.writes.values()) if model.writes else set()
        self.graph = defaultdict(set)
        self.reach_nodes()

    def reach_nodes(self):
        """Por entrada de funcao chamada: os nos que ela alcanca (com as chamadas dela)."""
        self.body = {}
        for t in set(self.m.call.values()) | ({self.m.entry} if self.m.entry else set()):
            seen, todo = {t}, [t]
            while todo:
                n = todo.pop()
                for s in self.m.succ(n) + ([self.m.call[n]] if n in self.m.call else []):
                    if s not in seen:
                        seen.add(s)
                        todo.append(s)
            self.body[t] = seen
        self.reachable = self.body.get(self.m.entry, set())

    def relevant_registers(self, vars_):
        regs = set()
        while True:
            new = set(regs)
            for n in self.reachable:
                ins = self.m.ins[n]
                ops = ins.operands
                touches = (self.m.writes[n] | self.m.reads[n]) & vars_
                dst = ops[0].reg.family if ops and isinstance(ops[0], Reg) else None
                if (touches and ins.mnemonic in MOVES | {"cmp", "test"} | ARITH and dst is None) or dst in new:
                    if ins.mnemonic in MOVES | ARITH | {"cmp", "test"}:
                        new |= {o.reg.family for o in ops if isinstance(o, Reg) and o.reg.bank == "gpr"}
                elif touches and ins.mnemonic in ("cmp", "test"):
                    new.add(dst)
            if new == regs:
                break
            regs = new
        # registradores so carregados de uma variavel e comparados com constante
        for n in self.reachable:
            ins = self.m.ins[n]
            if ins.mnemonic in MOVES and isinstance(ins.operands[0], Reg) and self.m.reads[n] & vars_:
                regs.add(ins.operands[0].reg.family)
        return sorted(regs - {"rsp", "rbp"})

    def run(self, var, stops):
        """Segue o programa; devolve {no em `stops`: {(valor, quem escreveu): no do grafo}}."""
        m = self.m
        self.var = var
        track = (*self.control, var) if var not in self.control else tuple(self.control)
        slot = {v: i for i, v in enumerate(track)}
        regs = self.relevant_registers(set(track))
        self.slot = slot
        rslot = {r: i for i, r in enumerate(regs)}
        interesting = {n for n in m.ins if (m.reads[n] | m.writes[n]) & set(track) or n in stops}
        busy = {t: bool(b & interesting) for t, b in self.body.items()}
        clobber = {t: {rslot[r] for n in b for r in effects(m.ins[n]).writes if r in rslot}
                   | ({rslot[r] for r in rslot if r in ("rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "rdi", "rsi")}
                      if any(m.ins[n].mnemonic == "call" and n not in m.call for n in b) else set())
                   for t, b in self.body.items()}
        start = (tuple((None if (i := m.initial(v)) is None or v[:2] in m.escaped else (i, i)) for v in track),
                 (None,) * len(regs), None, None)          # memoria, registradores, comparacao, escritor
        produced = defaultdict(set)

        def widen(n, v, d):
            if v is None:
                return None
            seen = produced[n]
            if v in seen or len(seen) < 3:
                seen.add(v)
                return v
            if d > 0:
                v = (min([x[0] for x in seen if x[0] is not None], default=None), None)
            else:
                v = (None, max([x[1] for x in seen if x[1] is not None], default=None))
            seen.add(v)
            return v

        entry = (m.entry, start)
        self.parent = {(entry, m.entry, start): None}
        todo = deque(self.parent)
        exits, callers = defaultdict(dict), defaultdict(set)
        hits = defaultdict(dict)

        def push(node, parent):
            if node not in self.parent:
                if len(self.parent) > LIMIT:
                    raise GaveUp
                self.parent[node] = parent
                todo.append(node)

        while todo:
            node = todo.popleft()
            frame, n, state = node
            mem, reg, flags, writer = state
            ins = m.ins[n]
            mn, ops = ins.mnemonic, ins.operands
            if n in stops:
                hits[n].setdefault((mem[slot[var]], writer), []).append(node)
            if n in m.stop:
                if state not in exits[frame]:
                    if mn in RETS or mn == "jmp":
                        out = (mem, reg, None, writer)
                        exits[frame][out] = node
                        for back, up, origin in list(callers[frame]):
                            push((up, back, out), (origin, node))
                continue

            def value(op):
                if isinstance(op, Imm):
                    c = m.const(n[0], op)
                    return None if c is None else (c, c)
                if isinstance(op, Reg):
                    return reg[rslot[op.reg.family]] if op.reg.family in rslot and not op.reg.high else None
                v = m.var(n[0], op)
                if v in slot:
                    return mem[slot[v]]
                if v is not None and v not in self.written and v[:2] not in m.escaped:
                    c = m.initial(v)
                    return None if c is None else (c, c)
                return None

            if mn == "call":
                target = m.call.get(n)
                back = m.next.get(n)
                if target is None or not busy[target]:
                    lost = clobber[target] if target else {rslot[r] for r in rslot if r not in ("rbx", "r12", "r13", "r14", "r15")}
                    if back is not None:
                        push((frame, back, (mem, tuple(None if i in lost else r for i, r in enumerate(reg)), None, writer)), node)
                    continue
                inner = (mem, reg, None, writer)
                sub = (target, inner)
                push((sub, target, inner), node)
                if back is not None:
                    callers[sub].add((back, frame, node))
                    for out, last in list(exits[sub].items()):
                        push((frame, back, out), (node, last))
                continue
            if mn in JCC:
                taken = decide(mn, *flags) if flags else None
                if n in m.jump and taken is not False:
                    push((frame, m.jump[n], state), node)
                if n in m.next and taken is not True:
                    push((frame, m.next[n], state), node)
                continue
            if mn == "jmp":
                push((frame, m.jump[n], state), node)
                continue
            new_mem, new_reg = list(mem), list(reg)
            if mn == "cmp":
                flags = (value(ops[0]), value(ops[1]))
            elif mn == "test" and isinstance(ops[0], Reg) and ops[0] == ops[1]:
                flags = (value(ops[0]), (0, 0))
            elif mn not in KEEP_FLAGS:
                flags = None
            result = None
            if mn in MOVES:
                result = value(ops[1])
            elif mn in ("inc", "dec"):
                result = widen(n, shift(value(ops[0]), 1 if mn == "inc" else -1), 1 if mn == "inc" else -1)
            elif mn in ("add", "sub"):
                k = value(ops[1])
                if k is not None and k[0] == k[1]:
                    d = k[0] if mn == "add" else -k[0]
                    result = widen(n, shift(value(ops[0]), d), d)
            elif mn == "xor" and isinstance(ops[0], Reg) and ops[0] == ops[1]:
                result = (0, 0)
            for f in effects(ins).writes:
                if f in rslot:
                    new_reg[rslot[f]] = result if isinstance(ops[0] if ops else None, Reg) and ops[0].reg.family == f else None
            for v in m.writes[n]:
                if v in slot:
                    new_mem[slot[v]] = result
                    if v == var:
                        writer = n
            if n in m.next:
                push((frame, m.next[n], (tuple(new_mem), tuple(new_reg), flags, writer)), node)
        return hits

    def path(self, node):
        """Eventos do caminho ate `node`: chamadas em aberto e escritas da variavel e do controle."""
        out, m = [], self.m
        while node is not None:
            up = self.parent[node]
            n = node[1]
            if (m.writes[n] & (set(self.control) | {self.var})) or n in m.call:
                out.append((n, node[2]))
            if up is not None and isinstance(up[0], tuple) and len(up) == 2:     # volta de uma chamada
                caller, last = up
                inner = []
                walk = last
                while walk is not None and walk[1] != walk[0][0]:
                    step = self.parent[walk]
                    if m.writes[walk[1]] & (set(self.control) | {self.var}):
                        inner.append((walk[1], walk[2]))
                    walk = step[0] if step is not None and len(step) == 2 else step
                out += inner
                node = caller
            else:
                node = up
        return out[::-1]


# ------------------------------------------------------------------ regra
def show(v):
    if v is None:
        return "?"
    if v[0] == v[1]:
        return str(v[0])
    return f">={v[0]}" if v[1] is None else f"<={v[1]}" if v[0] is None else f"{v[0]}..{v[1]}"


def disjoint(a, b):
    if a is None or b is None:
        return False
    return (a[1] is not None and b[0] is not None and a[1] < b[0]) or (b[1] is not None and a[0] is not None and b[1] < a[0])


def control_variables(model, updates):
    """Escalares so escritas com constante/registrador e comparadas com constante."""
    bad, tested, sets = set(), set(), defaultdict(int)
    loaded = {}
    for n, ins in model.ins.items():
        ops = ins.operands
        for v in model.writes[n]:
            sets[v] += 1
            if ins.mnemonic != "mov" or isinstance(ops[1], Reg) and ops[1].reg.family in loaded:
                bad.add(v)
        if ins.mnemonic in MOVES and isinstance(ops[0], Reg):
            loaded.pop(ops[0].reg.family, None)
            for v in model.reads[n]:
                loaded[ops[0].reg.family] = v
        elif ins.mnemonic == "cmp" and model.const(n[0], ops[1]) is not None:
            tested |= model.reads[n] | ({loaded[ops[0].reg.family]} if isinstance(ops[0], Reg) and ops[0].reg.family in loaded else set())
        elif ins.mnemonic in RETS or ins.mnemonic == "call":
            loaded.clear()
        else:
            for f in effects(ins).writes:
                loaded.pop(f, None)
    return sorted(v for v in tested if v not in bad and sets[v] and not updates[v] and v[:2] not in model.escaped and model.initial(v) is not None)


def measure(cfg, with_control=True, with_paths=False, only_n3=False, mutate=None):
    clock = time.perf_counter
    t0 = clock()
    model = Model(cfg)
    if mutate is not None:                          # apaga uma inicializacao (mede sensibilidade)
        model.writes[mutate].clear()
    t1 = clock()
    uses, tests, updates = carried_uses(model)
    regions = loops(model)
    scalars = [v for v in model.vars if v[:2] not in model.escaped]
    control = control_variables(model, updates) if with_control else []
    report = {"instructions": len(model.ins), "functions": len(model.prog.functions), "scalars": len(scalars),
              "control": [model.name(v) for v in control], "entry": model.entry and model.where(model.entry),
              "indirect_branches": model.indirect_calls, "pointer_writes": model.pointer_writes,
              "S": [], "N1": [], "N3": [], "N4": [], "N5": [], "V2": [], "V2far": [], "gave_up": [], "load_s": round(t1 - t0, 2)}

    owned = defaultdict(set)                        # var -> nos dos lacos que ela controla
    for body in regions.values():
        for v in scalars:
            if updates[v] & body and any(t in body and any(s not in body for s in model.succ(t)) for t in tests[v]):
                owned[v] |= body
    pure = {v for v in scalars if updates[v] and updates[v] <= owned[v]}
    heads = defaultdict(list)                       # S: var -> [(cabeca, funcao)]
    exposure = defaultdict(list)                    # N1: var -> [(funcao, uso)]
    for f in model.prog.functions.values():
        if f.entry is None:
            continue
        start = (f.key.unit, f.entry)
        for v in scalars:
            sites = [n for (n, x), k in uses.items() if x == v and k & {"index", "pointer", "loop"} and model.owner(n) == f.name and n[0] == f.key.unit]
            own = [h for h, body in regions.items() if model.owner(h) == f.name and h[0] == f.key.unit and updates[v] & body]
            if not sites and not own:
                continue
            seen = exposed(model, v, start)
            live = [n for n in sites if n in seen]
            if live:
                exposure[v].append((f, start, live[0]))
            for h in own:
                body = regions[h]
                leaves = any(t in body and any(s not in body for s in model.succ(t)) for t in tests[v])
                if h in seen and leaves and updates[v] & body & exposed(model, v, h):
                    heads[v].append((h, f))
                    report["S"].append(f"{model.name(v)} em {f.name} ({model.where(h)})")
    if model.entry is None:
        report["error"] = "sem entry point em asm"
        return report

    engine = Engine(model, control)
    report["reachable"] = len(engine.reachable)
    by_target = defaultdict(set)                    # V2: funcao -> lugares que a chamam
    entries = {(f.key.unit, f.entry): f for f in model.prog.functions.values() if f.entry is not None}
    for n, t in [*model.call.items(), *model.jump.items()]:
        if t in entries and n in engine.reachable and (n in model.call or model.owner(n) != model.owner(t)):
            by_target[t].add(n)
    shared = {t: s for t, s in by_target.items() if len(s) > 1}
    biggest = 0
    for v in sorted(set(scalars) & {x for w in model.writes.values() for x in w}):
        if only_n3 and not heads[v]:
            continue
        stops = {h for h, _ in heads[v]} | {s for _, s, _ in exposure[v]}
        sites = {n for t, s in shared.items() for n in s }
        try:
            hits = engine.run(v, stops | sites)
        except GaveUp:
            report["gave_up"].append(model.name(v))
            continue
        biggest = max(biggest, len(engine.parent))
        for f, start, use in exposure[v]:
            values = {k[0] for k in hits.get(start, {})}
            if any(disjoint(a, b) for a in values for b in values):
                report["N1"].append(f"{model.name(v)} em {f.name}: {{{', '.join(sorted(map(show, values)))}}} uso {model.where(use)}")
        for h, f in heads[v]:
            arrivals = defaultdict(list)
            for (val, writer), nodes in hits.get(h, {}).items():
                for node in nodes:
                    up = engine.parent[node]
                    prev = up[0] if up is not None and len(up) == 2 else up
                    if prev is None or prev[1] not in regions[h]:
                        arrivals[val, writer].append(node)
            # N4: tambem a sobra do proprio laco, de uma chamada anterior (valor igual ao da entrada)
            fresh = {k for k, nodes in arrivals.items() for x in nodes
                     if x[0][1][3] == k[1] and x[0][1][0][engine.slot[v]] == k[0]}
            pair = next(((c, k) for c in fresh for k in fresh if disjoint(c[0], k[0]) and c[0][0] == c[0][1]
                         and c[1] not in updates[v] and k[1] in updates[v]), None)
            if pair:
                (c, k) = pair
                report["N4"].append(text := f"{model.name(v)} em {f.name} ({model.where(h)}): {show(c[0])} de "
                                    f"{model.where(c[1]) if c[1] else 'valor inicial'} x {show(k[0])} de {model.where(k[1])}")
                if v in pure:
                    report["N5"].append(text)
            elif v in pure:                         # laco de dentro reentrado sem reiniciar o contador
                again = next(((c, k) for c in arrivals for k in arrivals if disjoint(c[0], k[0]) and c[0][0] == c[0][1]
                              and c[1] not in updates[v] and k[1] in updates[v] & regions[h]), None)
                if again:
                    c, k = again
                    report["N5"].append(f"{model.name(v)} em {f.name} ({model.where(h)}): {show(c[0])} de "
                                        f"{model.where(c[1]) if c[1] else 'valor inicial'} x {show(k[0])} de {model.where(k[1])}")
            constants = [k for k in arrivals if k[0] is not None and k[0][0] == k[0][1] and k[1] not in updates[v]]
            for c in constants:
                other = next((k for k in arrivals if disjoint(k[0], c[0]) and k[1] in updates[v]
                              and model.owner(k[1]) != f.name), None)
                if other is None:
                    continue
                item = {"var": model.name(v), "function": f.name, "loop": model.where(h),
                        "a": [show(c[0]), model.where(c[1]) if c[1] else "valor inicial"],
                        "b": [show(other[0]), model.where(other[1])]}
                if with_paths:
                    for side, key in (("path_a", c), ("path_b", other)):
                        item[side] = [f"{model.where(n)} {model.owner(n)} ({' '.join(model.prog.units[n[0]].st(n[1]).line.text.split())})"
                                      for n, _ in engine.path(arrivals[key][0])]
                report["N3"].append(item)
                break
        for t, s in ({} if only_n3 else shared).items():
            near = any(v in model.reads[x] for x in engine.body.get(t, ()))
            per = {n: {k for k in hits.get(n, {})} for n in s if hits.get(n)}
            clean = [n for n, ks in per.items() if all(k[0] is not None and k[0][0] == k[0][1] and k[1] is not None and k[1] not in updates[v] for k in ks)
                     and len({k[0] for k in ks}) == 1]
            dirty = [n for n, ks in per.items() if any(k[1] in updates[v] for k in ks)]
            if clean and dirty:
                report["V2" if near else "V2far"].append(f"{model.name(v)} em {entries[t].name}: limpo por {model.where(clean[0])}, sujo por {model.where(dirty[0])}")
    report["states_max"] = biggest
    report["analysis_s"] = round(clock() - t1, 2)
    return report


def initializers(cfg):
    """Escritas de constante que hoje impedem S: sem cada uma, o laco passa a depender da entrada."""
    model = Model(cfg)
    uses, tests, updates = carried_uses(model)
    regions, out = loops(model), []
    if model.entry is None:
        return out
    for n in model.ins:
        for v in list(model.writes[n]):
            if v in model.reads[n] or n in updates[v] or v[:2] in model.escaped:
                continue
            f = model.prog.owner(*n)
            if f is None or f.entry is None:
                continue
            start = (f.key.unit, f.entry)
            for h, body in regions.items():
                if model.owner(h) != f.name or h[0] != n[0] or n in body or not updates[v] & body:
                    continue
                if not any(t in body and any(s not in body for s in model.succ(t)) for t in tests[v]):
                    continue
                model.must.clear()
                if h in exposed(model, v, start):
                    continue
                model.writes[n].discard(v)
                model.must.clear()
                if h in exposed(model, v, start) and updates[v] & body & exposed(model, v, h):
                    out.append((n, model.name(v), f.name, model.where(n)))
                model.writes[n].add(v)
    return out


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    config = ProjectConfig.load(Path(args[0]), root=Path(args[1]) if len(args) > 1 else None)
    result = measure(config, "--no-control" not in sys.argv, "--paths" in sys.argv, "--only-n3" in sys.argv)
    print(json.dumps(result, ensure_ascii=False, indent=1))
