"""Regras de recursos (R2): RES001 e RES002.

Construtor = funcao externa com prototipo que devolve ponteiro (T*) e cujo nome (sem o sufixo
_sysv) tem verbo de criacao: Create, Open, Load, New, Alloc, Dup, Clone (ou malloc/calloc/
realloc/strdup/fopen). Destrutor = funcao externa com verbo de liberacao (Destroy, Close, Free,
Delete, Release, Unload, Dispose; free/fclose) e um parametro T*.

RES001: o ponteiro devolvido por um construtor (que pode ser NULL) e descartado, passado como
argumento ponteiro de outra funcao externa ou usado como endereco ([rax+k]) sem antes passar
por test/cmp. O valor e seguido por copias entre registradores e por mov para/de variavel global.
RES002: um construtor de T* e chamado no projeto e nenhum destrutor de T* e chamado. Funcoes de
encerramento de biblioteca documentadas como destruidoras de todos os objetos (_TEARDOWN, ex.:
MIX_Quit) contam como destrutor de cada tipo listado.
"""

from __future__ import annotations

import re
from collections import deque

from asmdbg.abi.models import ABIS
from asmdbg.analysis.flow_rules import _successors
from asmdbg.analysis.program import Program
from asmdbg.analysis.regs import effects
from asmdbg.cprotos.cparse import CFunc, CProtos
from asmdbg.findings import Finding
from asmdbg.frontend.expr import Sym
from asmdbg.frontend.parser import Instruction, Mem, Reg

_CTOR = re.compile(r"(?:^|_|[a-z])(Create|Open|Load|New|Alloc|Dup|Duplicate|Clone)(?=[A-Z_]|$)")
_DTOR = re.compile(r"(?:^|_|[a-z])(Destroy|Close|Free|Delete|Release|Unload|Dispose)(?=[A-Z_]|$)")
_C_CTOR = {"malloc", "calloc", "realloc", "strdup", "strndup", "fopen", "SDL_malloc", "SDL_calloc", "SDL_strdup"}
_C_DTOR = {"free", "fclose", "SDL_free"}
_PAIR = {"Create": "Destroy", "Open": "Close", "Load": "Destroy", "New": "Delete", "Alloc": "Free", "Dup": "Free",
         "Duplicate": "Free", "Clone": "Destroy"}
# Encerramento de biblioteca que destroi os objetos ainda vivos (so com documentacao explicita).
_TEARDOWN = {
    # https://wiki.libsdl.org/SDL3_mixer/MIX_Quit
    "MIX_Quit": {"MIX_Mixer", "MIX_Track", "MIX_Audio", "MIX_Group", "MIX_AudioDecoder"},
}


def _base_name(name: str) -> str:
    return name[:-5] if name.endswith("_sysv") else name


def is_ctor(name: str, fn: CFunc | None) -> bool:
    if fn is None or fn.ret.kind != "ptr":
        return False
    b = _base_name(name)
    return b in _C_CTOR or bool(_CTOR.search(b))


def dtor_types(name: str, fn: CFunc | None) -> set[str]:
    if fn is None:
        return set()
    b = _base_name(name)
    if not (b in _C_DTOR or _DTOR.search(b)):
        return set()
    return {q.type.base or "void" for q in fn.params if q.type.kind == "ptr"}


def teardown_types(name: str) -> set[str]:
    return _TEARDOWN.get(_base_name(name), set())


def _guess_dtor(name: str) -> str:
    b = _base_name(name)
    m = _CTOR.search(b)
    if not m:
        return "free"
    verb = m.group(1)
    return b[:m.start(1)] + _PAIR.get(verb, "Destroy") + b[m.end(1):]


def _sym_loc(op) -> str | None:
    if isinstance(op, Mem) and op.base is None and op.index is None and op.disp is not None and isinstance(op.disp.node, Sym):
        return "@" + op.disp.node.name
    return None


def _loc(op) -> str | None:
    if isinstance(op, Reg) and op.reg.bank == "gpr" and op.reg.width == 64:
        return op.reg.family
    return _sym_loc(op)


class ResourceRules:
    def __init__(self, prog: Program, protos: CProtos):
        self.p = prog
        self.protos = protos

    def fn(self, name: str | None) -> CFunc | None:
        if name is None or self.p.is_internal(name):
            return None
        return self.protos.funcs.get(name)

    def calls(self):
        for u in self.p.units:
            for sec in u.order.values():
                for i in sec:
                    op = u.st(i).op
                    if isinstance(op, Instruction) and op.mnemonic == "call":
                        yield u.index, i, op, self.p.target(u.index, op).name

    # ------------------------------------------------------------ RES002
    def unreleased(self) -> list[Finding]:
        ctors: dict[str, list[tuple[int, int, str]]] = {}
        released: set[str] = set()
        for unit, i, _op, name in self.calls():
            fn = self.fn(name)
            if is_ctor(name or "", fn):
                ctors.setdefault(fn.ret.base or "void", []).append((unit, i, name or ""))
            released |= dtor_types(name or "", fn)
            if name and not self.p.is_internal(name):
                released |= teardown_types(name)
        out = []
        for t, sites in sorted(ctors.items()):
            if t in released or (t in ("void", "char") and "void" in released):
                continue
            unit, i, name = sites[0]
            owner = self.p.owner(unit, i)
            more = f" (e mais {len(sites) - 1} criacao(oes))" if len(sites) > 1 else ""
            out.append(Finding("RES002", self.p.location(self.p.site(unit, i)),
                               f"{name} cria {t}*{more}, mas nenhuma funcao que libera {t}* e chamada no projeto; chame "
                               f"a funcao de liberacao (ex.: {_guess_dtor(name)}) no encerramento ou antes de recriar",
                               owner.name if owner else None,
                               related=[self.p.location(self.p.site(u, j)) for u, j, _ in sites[1:]], subject=t))
        return out

    # ------------------------------------------------------------ RES001
    def unchecked(self) -> list[Finding]:
        out: dict = {}
        for f in self.p.functions.values():
            if f.entry is None:
                continue
            unit = f.key.unit
            view = self.p.units[unit]
            states: dict[int, dict[str, frozenset]] = {}
            created: dict[tuple[int, int], str] = {}
            used: set[tuple[int, int]] = set()
            reported: set[tuple[int, int]] = set()
            work = deque([(f.entry, {})])

            def report(i: int, sites, msg: str) -> None:
                for site in sites:
                    if site in reported:
                        continue
                    reported.add(site)
                    owner = self.p.owner(unit, i) or f
                    fd = Finding("RES001", self.p.location(self.p.site(unit, i)), msg.format(name=created[site]),
                                 owner.name, related=[self.p.location(self.p.site(*site))], subject=created[site])
                    out.setdefault(fd.dedup_key(), fd)

            while work:
                i, st = work.popleft()
                old = states.get(i)
                if old is not None:
                    merged = dict(old)
                    for k, v in st.items():
                        merged[k] = merged.get(k, frozenset()) | v
                    if merged == old:
                        continue
                    st = merged
                states[i] = st
                ins = view.instr(i)
                ns = self.transfer(unit, i, ins, dict(st), created, used, report)
                for s in _successors(self.p, f, unit, i, ins):
                    work.append((s, ns))
            for site, name in created.items():
                if site not in used and site not in reported:
                    owner = self.p.owner(*site) or f
                    fd = Finding("RES001", self.p.location(self.p.site(*site)),
                                 f"o ponteiro devolvido por {name} e descartado: rax nunca e lido; guarde-o, teste-o "
                                 "e libere-o quando nao for mais usado", owner.name, subject=name)
                    out.setdefault(fd.dedup_key(), fd)
        return list(out.values())

    def transfer(self, unit, i, ins: Instruction, st: dict, created, used, report) -> dict:
        m = ins.mnemonic
        ops = ins.operands

        def tokens_of(loc):
            return st.get(loc, frozenset()) if loc else frozenset()

        def drop_sites(sites):
            for k in list(st):
                st[k] = st[k] - sites
                if not st[k]:
                    del st[k]

        if m == "call":
            t = self.p.target(unit, ins)
            fn = self.fn(t.name)
            if fn is not None:
                abi = ABIS[self.p.abi_of(t.name, False)]
                kinds = ["float" if q.type.kind == "float" else "int" for q in fn.params]
                for reg, q in zip(abi.arg_registers(kinds), fn.params):
                    if reg is None:
                        continue
                    sites = tokens_of(reg)
                    if sites:
                        used |= sites
                        if q.type.kind == "ptr":
                            report(i, sites, "o ponteiro devolvido por {name} (pode ser NULL) e passado a "
                                   f"{t.name} sem verificacao; teste-o (test rax, rax / jz erro) logo apos a criacao")
                            drop_sites(sites)
            else:
                for reg in list(st):
                    if not reg.startswith("@"):
                        used |= st[reg]
            keep = set(ABIS[self.p.function_abi(None)].callee_saved)
            st = {k: v for k, v in st.items() if k.startswith("@") and fn is not None or k in keep}
            if fn is not None and is_ctor(t.name or "", fn):
                created[(unit, i)] = t.name or ""
                st["rax"] = frozenset({(unit, i)})
            return st
        locs_read = [_loc(o) for o in ops]
        # endereco: [reg + ...] com ponteiro nao verificado
        for o in ops:
            if isinstance(o, Mem):
                for r in (o.base, o.index):
                    if r is not None and r.family in st:
                        sites = st[r.family]
                        used |= sites
                        report(i, sites, "o ponteiro devolvido por {name} (pode ser NULL) e usado como endereco sem "
                               "verificacao; teste-o (test rax, rax / jz erro) antes de acessar a memoria")
                        drop_sites(sites)
        if m in ("test", "cmp"):
            for loc in locs_read:
                sites = tokens_of(loc)
                if sites:
                    used |= sites
                    drop_sites(sites)
            return st
        if m == "mov" and len(ops) == 2:
            dst, src = _loc(ops[0]), _loc(ops[1])
            sites = tokens_of(src)
            if dst is not None:
                if sites:
                    used |= sites
                    st[dst] = sites
                else:
                    st.pop(dst, None)
                return st
        # qualquer outra leitura consome; escrita apaga
        e = effects(ins)
        for r in e.reads:
            if r in st:
                used |= st[r]
                del st[r]
        for o in ops[1:]:
            loc = _sym_loc(o)
            if loc in st:
                used |= st.pop(loc)
        for w in e.writes:
            st.pop(w, None)
        if ops:
            loc = _sym_loc(ops[0])
            if loc in st:
                st.pop(loc)
        return st


def check_resources(prog: Program, protos: CProtos) -> list[Finding]:
    rr = ResourceRules(prog, protos)
    return rr.unreleased() + rr.unchecked()
