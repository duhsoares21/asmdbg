"""Tabela de simbolos por unidade: secoes, offsets de dados/bss, tamanhos, struc.

Percorre os Statements na ordem do nasm -E, como o montador:
- secao corrente (padrao .text), offsets por secao; [absolute N] abre um bloco absoluto
  (struc) cujos labels sao constantes;
- dados (d*, res*, times, incbin nao) tem tamanho exato; codigo nao e codificado: depois da
  primeira instrucao (exceto 'nop', 1 byte, usado por align) o offset da secao fica
  desconhecido (None) e labels de codigo so registram secao e ordem;
- equ avaliado no ponto da definicao ($ incluso); referencia adiante e resolvida no fim.

Tamanho de simbolo (regra do catalogo): bytes ate o proximo label nao-local da mesma secao
(ou o fim da secao). Labels locais (.x) dentro de um dado nao encerram o simbolo do pai; o
tamanho do proprio label local vai ate o proximo label de qualquer tipo. Labels '..@'
(istruc, locais de macro) nao contam como fronteira. Label sem bytes proprios (outro label
no mesmo offset logo depois) e apelido: o tamanho conta a partir do primeiro label em
offset maior (ex.: 'level_1_bricks_end:' seguido de 'level_2_bricks:' herda o tamanho deste).
"""

from __future__ import annotations

from dataclasses import dataclass, field

from asmdbg.frontend.directives import SrcPos
from asmdbg.frontend.expr import Addr, ExprError, Unresolved, Value, evaluate, parse_expr
from asmdbg.frontend.parser import (
    Data,
    Directive,
    Equ,
    Incbin,
    Instruction,
    ParsedUnit,
    Reserve,
    Statement,
    Unknown,
)

ABS = "*abs*"
NOBITS_NAMES = (".bss", ".tbss")


@dataclass
class Section:
    name: str
    nobits: bool
    size: int | None = 0  # None quando ha codigo (offsets nao calculados)
    has_code: bool = False


@dataclass
class Symbol:
    name: str
    kind: str  # label | equ | extern | common
    section: str | None  # nome da secao, ABS (absoluto/equ numerico) ou None (extern)
    value: int | None  # offset na secao ou valor; None = desconhecido (codigo)
    site: SrcPos
    index: int  # indice do Statement
    scope: str = "local"  # local | global | extern
    local: bool = False  # label .x
    special: bool = False  # label ..@x / ..x
    size: int | None = None
    unit: int | None = None  # tamanho do elemento do primeiro dado/res no label (db=1, dd=4...)

    @property
    def is_data(self) -> bool:
        return self.kind == "label" and self.section not in (None, ABS) and self.unit is not None


@dataclass
class Field:
    name: str  # sem o ponto: 'x' em SDL_FRect.x
    offset: int
    size: int
    unit: int | None  # resb=1, resd=4...
    site: SrcPos


@dataclass
class Struc:
    name: str
    size: int
    fields: dict[str, Field]
    site: SrcPos


@dataclass
class SymbolTable:
    parsed: ParsedUnit
    sections: dict[str, Section] = field(default_factory=dict)
    symbols: dict[str, Symbol] = field(default_factory=dict)
    strucs: dict[str, Struc] = field(default_factory=dict)
    globals: dict[str, SrcPos] = field(default_factory=dict)
    externs: dict[str, SrcPos] = field(default_factory=dict)
    placement: list[tuple[str, int | None]] = field(default_factory=list)  # (secao, offset) por statement
    unresolved: list[tuple[int, str]] = field(default_factory=list)  # (statement, motivo)
    redefined: list[tuple[str, SrcPos]] = field(default_factory=list)  # redefinicao com valor diferente

    @property
    def statements(self) -> list[Statement]:
        return self.parsed.statements

    def lookup(self, name: str) -> Value:
        s = self.symbols.get(name)
        if s is None or s.kind in ("extern", "common") or s.value is None:
            raise Unresolved(name)
        if s.section == ABS:
            return s.value
        return Addr(s.section or "", s.value)

    def constant(self, name: str) -> int | None:
        """Valor inteiro de um simbolo (equ, campo de struc, label absoluto) ou None."""
        try:
            v = self.lookup(name)
        except Unresolved:
            return None
        return v if isinstance(v, int) else None

    def data_symbols(self) -> list[Symbol]:
        return [s for s in self.symbols.values() if s.is_data]


class _Builder:
    def __init__(self, parsed: ParsedUnit):
        self.t = SymbolTable(parsed)
        self.cur = ".text"
        self.offsets: dict[str, int | None] = {}
        self.abs_off: int | None = 0
        self.pending_unit: list[Symbol] = []  # labels esperando o primeiro dado
        self.deferred: list[tuple[int, Statement, Value | None]] = []
        self.res_fields: dict[str, int] = {}

    # secoes ---------------------------------------------------------
    def section(self, name: str) -> Section:
        sec = self.t.sections.get(name)
        if sec is None:
            sec = Section(name, name.startswith(NOBITS_NAMES))
            self.t.sections[name] = sec
            self.offsets[name] = 0
        return sec

    def here(self) -> Value | None:
        if self.cur == ABS:
            return self.abs_off
        self.section(self.cur)
        off = self.offsets[self.cur]
        return None if off is None else Addr(self.cur, off)

    def base(self) -> Value | None:
        return 0 if self.cur == ABS else Addr(self.cur, 0)

    def eval(self, expr) -> Value:
        return evaluate(expr.node, self.t.lookup, self.here(), self.base())

    def eval_int(self, expr) -> int:
        v = self.eval(expr)
        if not isinstance(v, int):
            raise Unresolved(f"{expr.text} nao e constante")
        return v

    def advance(self, n: int | None) -> None:
        if self.cur == ABS:
            self.abs_off = None if (n is None or self.abs_off is None) else self.abs_off + n
            return
        self.section(self.cur)
        off = self.offsets[self.cur]
        self.offsets[self.cur] = None if (n is None or off is None) else off + n

    # simbolos -------------------------------------------------------
    def define(self, sym: Symbol) -> None:
        old = self.t.symbols.get(sym.name)
        if old is not None and old.kind != "extern":
            if (old.section, old.value) != (sym.section, sym.value):
                self.t.redefined.append((sym.name, sym.site))
            return
        if old is not None:  # extern definido localmente
            sym.scope = "extern"
        self.t.symbols[sym.name] = sym

    def run(self) -> SymbolTable:
        for i, st in enumerate(self.t.statements):
            self.statement(i, st)
        self.resolve_deferred()
        self.finish()
        return self.t

    def statement(self, i: int, st: Statement) -> None:
        op = st.op
        if isinstance(op, Directive):
            self.directive(i, st, op)
            self.t.placement.append((self.cur, self._off()))
            return
        self.t.placement.append((self.cur, self._off()))
        if st.label is not None and not isinstance(op, Equ):
            lab = st.label
            if self.cur == ABS:
                sym = Symbol(lab.name, "label", ABS, self.abs_off, st.site, i, local=lab.local, special=lab.special)
            else:
                sec = self.section(self.cur)
                sym = Symbol(lab.name, "label", sec.name, self.offsets[sec.name], st.site, i, local=lab.local, special=lab.special)
            self.define(sym)
            if self.t.symbols.get(lab.name) is sym:
                self.pending_unit.append(sym)
        if isinstance(op, Equ):
            self.equ(i, st, self.here())
        elif isinstance(op, (Data, Reserve, Incbin, Instruction)):
            self.emit(i, st, op)
        elif isinstance(op, Unknown):
            self.t.unresolved.append((i, f"linha nao reconhecida: {op.text}"))

    def _off(self) -> int | None:
        if self.cur == ABS:
            return self.abs_off
        return self.offsets.get(self.cur, 0)

    def directive(self, i: int, st: Statement, d: Directive) -> None:
        if d.name in ("section", "segment"):
            name = d.args.split()[0] if d.args.split() else ".text"
            self.cur = name
            self.section(name)
        elif d.name == "absolute":
            try:
                v = self.eval(parse_expr(d.args, lambda s: s))
                self.abs_off = v if isinstance(v, int) else None
            except (Unresolved, ExprError) as e:
                self.abs_off = None
                self.t.unresolved.append((i, f"absolute: {e}"))
            self.cur = ABS
        elif d.name == "global":
            for n in d.names:
                self.t.globals.setdefault(n, st.site)
        elif d.name == "extern":
            for n in d.names:
                self.t.externs.setdefault(n, st.site)
                if n not in self.t.symbols:
                    self.t.symbols[n] = Symbol(n, "extern", None, None, st.site, i, scope="extern")
        elif d.name == "common":
            parts = d.args.split()
            if parts:
                n = parts[0].split(":")[0]
                self.t.symbols.setdefault(n, Symbol(n, "common", None, None, st.site, i, scope="global"))

    def equ(self, i: int, st: Statement, here: Value | None) -> None:
        assert st.label is not None and isinstance(st.op, Equ)
        try:
            v = evaluate(st.op.expr.node, self.t.lookup, here, self.base())
        except Unresolved:
            self.deferred.append((i, st, here))
            return
        except ExprError as e:
            self.t.unresolved.append((i, f"equ: {e}"))
            return
        self._define_equ(i, st, v)

    def _define_equ(self, i: int, st: Statement, v: Value) -> None:
        assert st.label is not None
        if isinstance(v, Addr):
            sym = Symbol(st.label.name, "equ", v.section, v.offset, st.site, i)
        else:
            sym = Symbol(st.label.name, "equ", ABS, v, st.site, i)
        self.define(sym)

    def resolve_deferred(self) -> None:
        progress = True
        while self.deferred and progress:
            progress = False
            for item in list(self.deferred):
                i, st, here = item
                assert isinstance(st.op, Equ)
                try:
                    v = evaluate(st.op.expr.node, self.t.lookup, here, None)
                except (Unresolved, ExprError):
                    continue
                self.deferred.remove(item)
                self._define_equ(i, st, v)
                progress = True
        for i, st, _ in self.deferred:
            self.t.unresolved.append((i, f"equ sem valor: {st.line.text.strip()}"))

    def emit(self, i: int, st: Statement, op) -> None:
        times = 1
        if op.times is not None:
            try:
                times = self.eval_int(op.times)
            except (Unresolved, ExprError) as e:
                self.t.unresolved.append((i, f"times: {e}"))
                times = None
            if times is not None and times < 0:
                self.t.unresolved.append((i, f"times negativo ({times})"))
                times = 0
        size: int | None
        unit: int | None = None
        if isinstance(op, Data):
            size, unit = op.size_once(), op.unit
        elif isinstance(op, Reserve):
            unit = op.unit
            try:
                size = op.unit * self.eval_int(op.count)
            except (Unresolved, ExprError) as e:
                self.t.unresolved.append((i, f"{op.keyword}: {e}"))
                size = None
        elif isinstance(op, Instruction) and op.mnemonic == "nop" and not op.operands and not op.prefixes:
            size = 1
        else:
            size = None
            if isinstance(op, Instruction) and self.cur != ABS:
                self.section(self.cur).has_code = True
            elif isinstance(op, Incbin):
                self.t.unresolved.append((i, "incbin: tamanho nao calculado"))
        total = None if (size is None or times is None) else size * times
        if total != 0:
            for sym in self.pending_unit:
                sym.unit = unit
            self.pending_unit.clear()
        self.advance(total)

    # fechamento -----------------------------------------------------
    def finish(self) -> None:
        t = self.t
        for name, sec in t.sections.items():
            off = self.offsets.get(name)
            sec.size = None if sec.has_code else off
        for n in t.globals:
            s = t.symbols.get(n)
            if s is not None and s.kind != "extern":
                s.scope = "global"
        self.sizes()
        self.strucs()

    def sizes(self) -> None:
        by_sec: dict[str, list[tuple[int, Symbol]]] = {}
        for s in self.t.symbols.values():
            if s.kind == "label" and s.section not in (None, ABS) and s.value is not None and not s.special:
                by_sec.setdefault(s.section or "", []).append((s.value, s))
        for name, syms in by_sec.items():
            end = self.t.sections[name].size
            syms.sort(key=lambda p: (p[0], p[1].index))
            for k, (val, s) in enumerate(syms):
                stop = end
                for oval, o in syms[k + 1 :]:
                    if oval > val and (s.local or not o.local):
                        stop = oval
                        break
                s.size = None if stop is None else stop - val

    def strucs(self) -> None:
        t = self.t
        for s in list(t.symbols.values()):
            if s.kind != "label" or s.section != ABS or s.local or s.special or s.value is None:
                continue
            size = t.constant(s.name + "_size")
            if size is None:
                continue
            start, prefix = s.value, s.name + "."
            fields = sorted(
                ((f.value, f) for f in t.symbols.values()
                 if f.name.startswith(prefix) and f.section == ABS and f.local and f.value is not None),
                key=lambda p: (p[0], p[1].index),
            )
            out: dict[str, Field] = {}
            for k, (val, f) in enumerate(fields):
                stop = fields[k + 1][0] if k + 1 < len(fields) else start + size
                short = f.name[len(prefix):]
                f.size = stop - val
                out[short] = Field(short, val - start, f.size, f.unit, f.site)
            s.size = size
            t.strucs[s.name] = Struc(s.name, size, out, s.site)


def build_symbols(parsed: ParsedUnit) -> SymbolTable:
    return _Builder(parsed).run()


def load_unit(unit) -> SymbolTable:
    """nasm -E + parser + tabela de simbolos de uma NasmUnit."""
    from asmdbg.frontend.parser import parse_unit
    from asmdbg.frontend.preprocess import preprocess

    return build_symbols(parse_unit(preprocess(unit)))
