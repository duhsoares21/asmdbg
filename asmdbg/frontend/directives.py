"""Varredura do fonte original (antes do nasm -E).

O pre-processador do NASM some com as diretivas (%define, %if, %macro...). Esta
varredura reconstroi o que o nasm -E nao mostra:
  - cada diretiva com posicao no fonte e se estava num ramo %if ativo;
  - os corpos de macros multilinha (o nasm -E mapeia a expansao para a linha da
    definicao, nao para a chamada - ver preprocess.py);
  - os arquivos incluidos.

Condicoes suportadas: %ifdef/%ifndef/%elifdef/%elifndef, %ifidn/%ifidni (e negacoes),
%ifmacro, %if/%elif com expressao inteira simples. Outras viram "desconhecido" (None)
e sao resolvidas depois pela saida do nasm -E (reconcile).
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.frontend.units import NasmUnit

DIRECTIVE = re.compile(r"^\s*%\s*([A-Za-z_]\w*)\b\s*(.*)$")
IDENT = re.compile(r"[A-Za-z_.?$@][\w.?$@#~]*")
# [label:] palavra  -> palavra e candidata a chamada de macro
_INVOKE = re.compile(r"^\s*(?:[A-Za-z_.?$@][\w.?$@#~]*:)?\s*([A-Za-z_.?$@][\w.?$@#~]*)")

COND_OPEN = re.compile(r"^(?:if|ifn)(?:def|idn|idni|macro|ctx|id|num|str|token|empty|env|usable|using)?$")
COND_ELIF = re.compile(r"^(?:elif|elifn)(?:def|idn|idni|macro|ctx|id|num|str|token|empty|env|usable|using)?$")
MACRO_OPEN = {"macro", "imacro", "rmacro", "irmacro"}
MACRO_CLOSE = {"endmacro", "endm"}


@dataclass(frozen=True)
class SrcPos:
    file: Path
    line: int  # 1-based


@dataclass
class Directive:
    name: str  # minusculo, sem '%'
    args: str
    pos: SrcPos
    active: bool | None  # None = condicao nao avaliada
    branch: int  # indice em DirectiveScan.branches (-1 = nivel do arquivo)
    target: Path | None = None  # %include: arquivo resolvido


@dataclass
class Branch:
    """Um ramo de %if/%elif/%else ate a proxima diretiva do mesmo nivel."""

    file: Path
    start: int  # linha da diretiva que abre o ramo
    end: int  # linha da diretiva que fecha o ramo
    parent: int  # -1 = nivel do arquivo
    active: bool | None
    content: list[int] = field(default_factory=list)  # linhas de codigo diretamente no ramo


@dataclass
class MacroDef:
    name: str
    params: str
    pos: SrcPos  # linha do %macro
    end: int  # linha do %endmacro
    active: bool | None

    def body(self) -> range:
        return range(self.pos.line + 1, self.end)


@dataclass
class DirectiveScan:
    directives: list[Directive] = field(default_factory=list)
    branches: list[Branch] = field(default_factory=list)
    macros: list[MacroDef] = field(default_factory=list)
    files: list[Path] = field(default_factory=list)
    defines: dict[str, str] = field(default_factory=dict)  # estado final (ramos ativos)
    unresolved_includes: list[tuple[SrcPos, str]] = field(default_factory=list)
    # Linhas que chamam uma macro multilinha definida no fonte (com %macro).
    invocations: set[tuple[Path, int]] = field(default_factory=set)

    def macro_body_lines(self) -> set[tuple[Path, int]]:
        return set(self.macro_body_map())

    def macro_body_map(self) -> dict[tuple[Path, int], int]:
        """(arquivo, linha) do corpo -> indice da macro em self.macros."""
        return {(m.pos.file, n): i for i, m in enumerate(self.macros) for n in m.body()}

    def active_defines(self) -> list[Directive]:
        return [d for d in self.directives if d.active and d.name in ("define", "xdefine", "idefine", "xidefine")]


def strip_comment(line: str) -> str:
    """Remove comentario ';' fora de strings ('..', "..", `..`)."""
    quote = None
    for i, ch in enumerate(line):
        if quote:
            if ch == quote:
                quote = None
        elif ch in "'\"`":
            quote = ch
        elif ch == ";":
            return line[:i]
    return line


def logical_lines(text: str):
    """(numero da primeira linha, codigo sem comentario, ultima linha), juntando '\\' no fim."""
    buf: list[str] = []
    start = 0
    for n, raw in enumerate(text.splitlines(), 1):
        if not buf:
            start = n
        code = strip_comment(raw).rstrip()
        if code.endswith("\\"):
            buf.append(code[:-1])
            continue
        buf.append(code)
        yield start, " ".join(buf), n
        buf = []
    if buf:
        yield start, " ".join(buf), start


@dataclass
class _Cond:
    """Bloco %if aberto: ramo atual, se algum ramo anterior ja foi verdadeiro, ativo do pai."""

    parent: int
    parent_act: bool | None
    branch: int = -1
    taken: bool | None = False


class _Scanner:
    def __init__(self, unit: NasmUnit):
        self.unit = unit
        self.out = DirectiveScan()
        self.defines: dict[str, str] = {}
        fmt = unit.format
        for name in ("__OUTPUT_FORMAT__", "__?OUTPUT_FORMAT?__"):
            self.defines[name] = fmt
        for d in unit.defines:
            name, _, value = d.partition("=")
            self.defines[name] = value
        self.macros: set[str] = set()  # %macro (sensivel a caixa)
        self.imacros: set[str] = set()  # %imacro (minusculo)

    def is_invocation(self, code: str) -> bool:
        m = _INVOKE.match(code)
        if not m:
            return False
        word = m.group(1)
        return word in self.macros or word.lower() in self.imacros

    # ---------------------------------------------------------------- expressoes
    def expand(self, text: str, depth: int = 0) -> str:
        if depth > 16:
            return text

        def sub(m: re.Match) -> str:
            name = m.group(0)
            if name in self.defines:
                return self.expand(self.defines[name], depth + 1)
            return name

        return IDENT.sub(sub, text)

    def eval_expr(self, text: str) -> int | None:
        try:
            return _Expr(self.expand(text)).parse()
        except _ExprError:
            return None

    def condition(self, name: str, args: str) -> bool | None:
        neg = name.startswith(("ifn", "elifn"))
        kind = re.sub(r"^(?:elif|if)n?", "", name)
        if kind == "def":
            value: bool | None = args.split()[0] in self.defines if args.split() else None
        elif kind in ("idn", "idni"):
            if "," not in args:
                return None
            a, b = (self.expand(x).strip().replace(" ", "") for x in args.split(",", 1))
            value = a.lower() == b.lower() if kind == "idni" else a == b
        elif kind == "macro":
            if not args.split():
                return None
            word = args.split()[0]
            value = word in self.macros or word.lower() in self.imacros
        elif kind == "":
            r = self.eval_expr(args)
            value = None if r is None else r != 0
        else:
            return None
        if value is None:
            return None
        return (not value) if neg else value

    # ---------------------------------------------------------------- includes
    def resolve_include(self, arg: str, current: Path) -> Path | None:
        m = re.match(r"""\s*(?:"([^"]*)"|'([^']*)'|<([^>]*)>|(\S+))""", arg)
        if not m:
            return None
        name = next(g for g in m.groups() if g is not None)
        if Path(name).is_absolute():
            candidates = [Path(name)]
        else:
            # Ordem do NASM: diretorio corrente, depois cada -I (prefixo concatenado ao nome).
            candidates = [self.unit.cwd / name]
            for prefix in self.unit.include_prefixes():
                c = Path(prefix + name)
                candidates.append(c if c.is_absolute() else self.unit.cwd / c)
        for c in candidates:
            if c.is_file():
                return c.resolve()
        return None

    # ---------------------------------------------------------------- varredura
    def scan_file(self, path: Path, parent_active: bool | None, depth: int = 0) -> None:
        path = path.resolve()
        if depth > 32:
            return
        if path not in self.out.files:
            self.out.files.append(path)
        from asmdbg.frontend import overlay

        text = overlay.read_text(path)

        stack: list[_Cond] = []
        macro_stack: list[MacroDef] = []

        def current_branch() -> int:
            return stack[-1].branch if stack else -1

        def active() -> bool | None:
            if not stack:
                return parent_active
            return self.out.branches[stack[-1].branch].active

        def next_branch(cond: _Cond, start: int, value: bool | None) -> None:
            """Abre o proximo ramo do bloco; value = resultado da condicao deste ramo."""
            if cond.parent_act is False or cond.taken is True:
                act: bool | None = False
            elif value is None or cond.taken is None or cond.parent_act is None:
                act = None if value is not False else False
            else:
                act = value
            if cond.taken is not True:
                if value is True and cond.taken is False:
                    cond.taken = True
                elif value is None or cond.taken is None:
                    cond.taken = None
            self.out.branches.append(Branch(path, start, start, cond.parent, act))
            cond.branch = len(self.out.branches) - 1

        for first, code, _last in logical_lines(text):
            m = DIRECTIVE.match(code)
            if macro_stack:
                # Corpo de macro: so acompanha aninhamento de %macro/%endmacro.
                if m and m.group(1).lower() in MACRO_OPEN:
                    macro_stack.append(MacroDef("", "", SrcPos(path, first), first, None))
                elif m and m.group(1).lower() in MACRO_CLOSE:
                    mdef = macro_stack.pop()
                    mdef.end = first
                    if not macro_stack and mdef.name:
                        self.out.macros.append(mdef)
                continue

            if not m:
                if code.strip():
                    b = current_branch()
                    if b >= 0:
                        self.out.branches[b].content.append(first)
                    if active() is not False and self.is_invocation(code):
                        self.out.invocations.add((path, first))
                continue

            name, args = m.group(1).lower(), m.group(2).strip()
            pos = SrcPos(path, first)
            if COND_OPEN.match(name):
                cond = _Cond(parent=current_branch(), parent_act=active())
                self.out.directives.append(Directive(name, args, pos, cond.parent_act, cond.parent))
                stack.append(cond)
                value = self.condition(name, args) if cond.parent_act is not False else False
                next_branch(cond, first, value)
                continue
            if COND_ELIF.match(name) or name == "else":
                if not stack:
                    continue
                cond = stack[-1]
                self.out.branches[cond.branch].end = first
                self.out.directives.append(Directive(name, args, pos, cond.parent_act, cond.parent))
                if name == "else":
                    value = True
                elif cond.parent_act is False or cond.taken is True:
                    value = False
                else:
                    value = self.condition(name.replace("elif", "if", 1), args)
                next_branch(cond, first, value)
                continue
            if name == "endif":
                if stack:
                    cond = stack.pop()
                    self.out.branches[cond.branch].end = first
                    self.out.directives.append(Directive(name, args, pos, cond.parent_act, cond.parent))
                continue

            act = active()
            self.out.directives.append(Directive(name, args, pos, act, current_branch()))
            if name in MACRO_OPEN:
                parts = args.split(None, 1)
                mdef = MacroDef(parts[0] if parts else "", parts[1] if len(parts) > 1 else "", pos, first, act)
                macro_stack.append(mdef)
                if act is not False and mdef.name:
                    if name.startswith("i"):
                        self.imacros.add(mdef.name.lower())
                    else:
                        self.macros.add(mdef.name)
                continue
            if act is not True:
                continue
            if name in ("define", "xdefine", "idefine", "xidefine"):
                dm = re.match(r"([A-Za-z_.?$@][\w.?$@#~]*)(\([^)]*\))?\s*(.*)$", args)
                if dm:
                    body = dm.group(3)
                    if name.startswith("x"):
                        body = self.expand(body)
                    self.defines[dm.group(1)] = body if not dm.group(2) else "\x00"
            elif name == "undef":
                self.defines.pop(args.split()[0] if args.split() else "", None)
            elif name in ("assign", "iassign"):
                parts = args.split(None, 1)
                if len(parts) == 2:
                    r = self.eval_expr(parts[1])
                    self.defines[parts[0]] = str(r) if r is not None else "\x00"
            elif name == "include":
                target = self.resolve_include(args, path)
                self.out.directives[-1].target = target
                if target is None:
                    self.out.unresolved_includes.append((pos, args))
                else:
                    self.scan_file(target, True, depth + 1)

    def run(self) -> DirectiveScan:
        self.scan_file(self.unit.source, True)
        self.out.defines = {k: v for k, v in self.defines.items() if v != "\x00"}
        return self.out


def scan_directives(unit: NasmUnit) -> DirectiveScan:
    return _Scanner(unit).run()


# -------------------------------------------------------------------- expressao
class _ExprError(Exception):
    pass


_TOKEN = re.compile(r"\s*(0x[0-9a-fA-F]+|[0-9][0-9a-fA-F]*[hH]\b|\d+|<<|>>|<=|>=|==|!=|<>|&&|\|\||\^\^|[-+*/%()<>=!~&|^])")
_BINARY = [
    ("||", "^^"),
    ("&&",),
    ("|",),
    ("^",),
    ("&",),
    ("==", "=", "!=", "<>", "<", ">", "<=", ">="),
    ("<<", ">>"),
    ("+", "-"),
    ("*", "/", "%"),
]


class _Expr:
    """Avaliador inteiro para %if: so numeros e operadores (macros ja expandidas)."""

    def __init__(self, text: str):
        self.toks: list[str] = []
        pos = 0
        text = text.strip()
        while pos < len(text):
            m = _TOKEN.match(text, pos)
            if not m:
                raise _ExprError(text[pos:])
            self.toks.append(m.group(1))
            pos = m.end()
            while pos < len(text) and text[pos].isspace():
                pos += 1
        self.i = 0

    def parse(self) -> int:
        if not self.toks:
            raise _ExprError("vazia")
        v = self.binary(0)
        if self.i != len(self.toks):
            raise _ExprError("sobra")
        return v

    def peek(self) -> str | None:
        return self.toks[self.i] if self.i < len(self.toks) else None

    def binary(self, level: int) -> int:
        if level == len(_BINARY):
            return self.unary()
        left = self.binary(level + 1)
        while self.peek() in _BINARY[level]:
            op = self.toks[self.i]
            self.i += 1
            right = self.binary(level + 1)
            left = _apply(op, left, right)
        return left

    def unary(self) -> int:
        t = self.peek()
        if t in ("-", "+", "~", "!"):
            self.i += 1
            v = self.unary()
            return {"-": -v, "+": v, "~": ~v, "!": int(not v)}[t]
        if t == "(":
            self.i += 1
            v = self.binary(0)
            if self.peek() != ")":
                raise _ExprError(")")
            self.i += 1
            return v
        if t is None:
            raise _ExprError("fim")
        self.i += 1
        if t.lower().startswith("0x"):
            return int(t, 16)
        if t[-1] in "hH":
            return int(t[:-1], 16)
        if t.isdigit():
            return int(t)
        raise _ExprError(t)


def _apply(op: str, a: int, b: int) -> int:
    if op in ("/", "%") and b == 0:
        raise _ExprError("divisao por zero")
    return {
        "||": lambda: int(bool(a) or bool(b)),
        "^^": lambda: int(bool(a) != bool(b)),
        "&&": lambda: int(bool(a) and bool(b)),
        "|": lambda: a | b,
        "^": lambda: a ^ b,
        "&": lambda: a & b,
        "==": lambda: int(a == b),
        "=": lambda: int(a == b),
        "!=": lambda: int(a != b),
        "<>": lambda: int(a != b),
        "<": lambda: int(a < b),
        ">": lambda: int(a > b),
        "<=": lambda: int(a <= b),
        ">=": lambda: int(a >= b),
        "<<": lambda: a << b,
        ">>": lambda: a >> b,
        "+": lambda: a + b,
        "-": lambda: a - b,
        "*": lambda: a * b,
        "/": lambda: int(a / b),
        "%": lambda: a % b,
    }[op]()
