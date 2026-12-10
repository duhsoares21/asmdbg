"""Verificador de alinhamento em runtime (F6) e watchpoints tipados por simbolo.

Breakpoints silenciosos (o programa continua sozinho) em:
- entrada de cada funcao asm: RSP tem de ser 8 mod 16 (o call acabou de empilhar o retorno);
- cada call para destino externo/indireto: RSP tem de ser 0 mod 16.
Cada ponto e desarmado apos a primeira violacao ou depois de tres passagens corretas.
Isso limita a amostragem de cada local e evita interromper repetidamente loops quentes.
"""

from __future__ import annotations

from dataclasses import dataclass, field

from asmdbg.gdb.mi import MIError
from asmdbg.gdb.session import Session, Stop


@dataclass
class Probe:
    kind: str  # entry | call
    addr: int
    unit: int
    stmt: int
    func: str
    target: str | None = None
    hits: int = 0
    bp: str | None = None


@dataclass
class Violation:
    kind: str
    file: str
    line: int
    func: str
    rsp: int
    target: str | None
    chain: list[str] = field(default_factory=list)

    def text(self) -> str:
        if self.kind == "entry":
            msg = f"{self.func} entrou com RSP {self.rsp % 16} mod 16 (esperado 8)"
        else:
            msg = f"call para {self.target} com RSP {self.rsp % 16} mod 16 (esperado 0)"
        s = f"{self.file}:{self.line}: alinhamento em runtime: {msg}"
        if self.chain:
            s += "\n    pilha: " + " <- ".join(self.chain)
        return s


class AlignmentChecker:
    def __init__(self, s: Session, max_good_hits: int = 3):
        if s.srcmap is None:
            raise MIError("--check-alignment precisa do asmdbg.toml do projeto (--config)")
        self.s = s
        self.max_good = max_good_hits
        self.probes: dict[str, Probe] = {}
        self.violations: list[Violation] = []
        self.hits = 0

    def _plan(self) -> list[Probe]:
        an = self.s.analysis()
        assert an is not None and self.s.srcmap is not None
        prog, _sm, _f = an
        by_stmt = {(cl.unit, cl.stmt): cl for um in self.s.srcmap.units for cl in um.lines}
        out = []
        for f in prog.functions.values():
            if f.entry is None:
                continue
            cl = by_stmt.get((f.key.unit, f.entry))
            a = self.s.srcmap.address(cl) if cl else None
            if a is not None:
                out.append(Probe("entry", a, f.key.unit, f.entry, f.name))
        for u in prog.units:
            for sec in u.order.values():
                for i in sec:
                    op = u.st(i).op
                    if getattr(op, "mnemonic", None) != "call":
                        continue
                    t = prog.target(u.index, op)
                    if t.kind not in ("external", "indirect"):
                        continue
                    cl = by_stmt.get((u.index, i))
                    a = self.s.srcmap.address(cl) if cl else None
                    if a is not None:
                        owner = prog.owner(u.index, i)
                        out.append(Probe("call", a, u.index, i, owner.name if owner else "?", t.name or "(indireto)"))
        return out

    def run(self, timeout: float = 120.0) -> Stop:
        st = self.s.start(timeout)
        if st.exited or st.crashed:
            return st
        for p in self._plan():
            try:
                rec = self.s.mi.command(f"-break-insert *{p.addr:#x}")
            except MIError:
                continue
            p.bp = str(rec.data.get("bkpt", {}).get("number"))
            self.probes[p.bp] = p
        while True:
            st = self.s.cont(timeout)
            if st.reason != "breakpoint-hit" or st.bkpt not in self.probes:
                return st
            self.hits += 1
            p = self.probes[st.bkpt]
            p.hits += 1
            try:
                rsp = int(self.s.evaluate("$rsp"), 0)
            except (MIError, ValueError):
                rsp = None
            ok = rsp is not None and (rsp % 16 == (8 if p.kind == "entry" else 0))
            if not ok and rsp is not None:
                site = self.s.srcmap.units[p.unit].lines  # type: ignore[union-attr]
                cl = next(c for c in site if c.stmt == p.stmt)
                frames = self.s.full_backtrace(16)
                chain = [f.func or "??" for f in frames]
                rel = cl.site.file
                if self.s.config is not None:
                    try:
                        rel = cl.site.file.relative_to(self.s.config.root)
                    except ValueError:
                        pass
                self.violations.append(Violation(p.kind, str(rel).replace("\\", "/"), cl.site.line, p.func, rsp, p.target, chain))
            if not ok or p.hits >= self.max_good:
                try:
                    self.s.mi.command(f"-break-disable {p.bp}")
                except MIError:
                    pass

    def report(self) -> str:
        lines = [v.text() for v in self.violations]
        lines.append(f"verificador de alinhamento: {len(self.probes)} pontos, ate {self.max_good} passagens corretas por ponto, "
                     f"{self.hits} passagens observadas, "
                     f"{len(self.violations)} violacao(oes)")
        return "\n".join(lines) + "\n"


# ------------------------------------------------------------------ watchpoints tipados
_C_TYPES = {1: "unsigned char", 2: "unsigned short", 4: "unsigned int", 8: "unsigned long long"}


def watch_symbol(s: Session, name: str, field_name: str | None = None, kind: str = "write") -> tuple[str, str]:
    """Watchpoint de hardware no simbolo (ou campo de struc), com o tamanho certo.

    Devolve (numero, expressao). Tamanho = campo do struc ou o tamanho do simbolo
    (maximo 8 bytes por watchpoint de hardware)."""
    if s.tables is None:
        raise MIError("watchpoint tipado precisa do asmdbg.toml do projeto")
    addr = s.symbol_address(name)
    if addr is None:
        raise MIError(f"simbolo {name} nao encontrado no executavel")
    size = None
    offset = 0
    float_data = False
    for t in s.tables:
        sym = t.symbols.get(name)
        if sym is None or sym.kind != "label":
            continue
        size = sym.size
        op = t.statements[sym.index].op
        float_data = any(getattr(i, "kind", "") == "float" for i in getattr(op, "items", ()))
        if field_name:
            for st in t.strucs.values():
                if field_name in st.fields:
                    f = st.fields[field_name]
                    offset, size = f.offset, f.size
                    break
        break
    if size is None or size <= 0:
        size = 8
    size = 8 if size > 8 else size if size in _C_TYPES else 4
    ctype = "float" if float_data and size == 4 else "double" if float_data and size == 8 else _C_TYPES[size]
    expr = f"*({ctype}*){addr + offset:#x}"
    return s.watch(expr, kind), expr
