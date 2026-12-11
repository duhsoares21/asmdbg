"""Expressoes NASM: tokenizador, arvore e avaliacao.

Cobre o que aparece em operandos, dados, times, res*, equ: numeros em todos os formatos
do NASM, constantes de caractere, strings, floats, simbolos, registradores (para
decompor operandos de memoria), $ e $$, operadores unarios/binarios e ?:.

Valores avaliados: int ou Addr(secao, offset). Diferenca de Addr da mesma secao vira int.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from dataclasses import dataclass

MASK64 = (1 << 64) - 1


class ExprError(Exception):
    pass


class Unresolved(Exception):
    """Valor ainda desconhecido (simbolo indefinido/externo, offset de codigo...)."""


# ------------------------------------------------------------------ arvore
@dataclass(frozen=True)
class Num:
    value: int


@dataclass(frozen=True)
class Flt:
    text: str


@dataclass(frozen=True)
class Str:
    data: bytes
    quote: str


@dataclass(frozen=True)
class Sym:
    name: str  # ja canonico (local .x expandido para Pai.x)


@dataclass(frozen=True)
class RegRef:
    name: str  # minusculo


@dataclass(frozen=True)
class Here:  # $
    pass


@dataclass(frozen=True)
class SectBase:  # $$
    pass


@dataclass(frozen=True)
class Unary:
    op: str
    x: "Node"


@dataclass(frozen=True)
class Bin:
    op: str
    a: "Node"
    b: "Node"


@dataclass(frozen=True)
class Cond:
    c: "Node"
    a: "Node"
    b: "Node"


Node = Num | Flt | Str | Sym | RegRef | Here | SectBase | Unary | Bin | Cond


@dataclass(frozen=True)
class Expr:
    text: str
    node: Node

    def symbols(self) -> list[str]:
        out: list[str] = []
        _walk(self.node, lambda n: out.append(n.name) if isinstance(n, Sym) else None)
        return out

    def registers(self) -> list[str]:
        out: list[str] = []
        _walk(self.node, lambda n: out.append(n.name) if isinstance(n, RegRef) else None)
        return out


def _walk(n: Node, fn: Callable[[Node], None]) -> None:
    fn(n)
    if isinstance(n, Unary):
        _walk(n.x, fn)
    elif isinstance(n, Bin):
        _walk(n.a, fn)
        _walk(n.b, fn)
    elif isinstance(n, Cond):
        _walk(n.c, fn)
        _walk(n.a, fn)
        _walk(n.b, fn)


# ------------------------------------------------------------------ numeros e strings
_FLOAT = re.compile(r"^(?:\d[\d_]*\.[\d_]*(?:[eE][+-]?\d+)?|\d[\d_]*[eE][+-]?\d+|0[xX][0-9a-fA-F_]*\.[0-9a-fA-F_]*(?:[pP][+-]?\d+)?)$")


def is_float_literal(text: str) -> bool:
    t = text.strip().lstrip("+-").strip()
    return bool(_FLOAT.match(t)) or t.lower() in {"__infinity__", "__qnan__", "__snan__", "__?infinity?__", "__?qnan?__", "__?snan?__"}


def parse_number(tok: str) -> int:
    """Inteiro no formato do NASM (0x.., ..h, $.., ..q/..o, ..b/..y, ..d, 0b/0o/0q/0y/0d/0t)."""
    t = tok.replace("_", "").lower()
    if not t:
        raise ExprError(f"numero invalido: {tok!r}")
    try:
        if t.startswith("$"):
            return int(t[1:], 16)
        # sufixo h vence o prefixo: 0B800h e hexa (nao 0b + "800h"), como no NASM
        if t[-1] == "h" and len(t) > 1 and all(c in "0123456789abcdef" for c in t[:-1]):
            return int(t[:-1], 16)
        if len(t) > 2 and t[0] == "0" and t[1] in "xhobqytd":
            base = {"x": 16, "h": 16, "o": 8, "q": 8, "b": 2, "y": 2, "t": 10, "d": 10}[t[1]]
            return int(t[2:], base)
        suffix = t[-1]
        if suffix in "hx":
            return int(t[:-1], 16)
        if suffix in "qo":
            return int(t[:-1], 8)
        if suffix in "by" and all(c in "01" for c in t[:-1]):
            return int(t[:-1], 2)
        if suffix in "dt" and t[:-1].isdigit():
            return int(t[:-1], 10)
        return int(t, 10)
    except ValueError:
        raise ExprError(f"numero invalido: {tok!r}") from None


_ESCAPES = {"n": 10, "t": 9, "r": 13, "a": 7, "b": 8, "f": 12, "v": 11, "e": 27, "\\": 92, "'": 39, '"': 34, "`": 96, "?": 63}


def decode_string(tok: str) -> bytes:
    """Bytes de uma string NASM ('..' e ".." literais; `..` com escapes estilo C)."""
    q, body = tok[0], tok[1:-1]
    if q != "`":
        return body.encode("utf-8")
    out = bytearray()
    i = 0
    while i < len(body):
        ch = body[i]
        if ch != "\\" or i + 1 >= len(body):
            out += ch.encode("utf-8")
            i += 1
            continue
        e = body[i + 1]
        i += 2
        if e in _ESCAPES:
            out.append(_ESCAPES[e])
        elif e in "01234567":
            j = i
            while j < len(body) and j < i + 2 and body[j] in "01234567":
                j += 1
            out.append(int(body[i - 1 : j], 8) & 0xFF)
            i = j
        elif e == "x":
            j = i
            while j < len(body) and j < i + 2 and body[j] in "0123456789abcdefABCDEF":
                j += 1
            out.append(int(body[i:j] or "0", 16))
            i = j
        elif e in "uU":
            n = 4 if e == "u" else 8
            out += chr(int(body[i : i + n], 16)).encode("utf-8")
            i += n
        else:
            out += ("\\" + e).encode("utf-8")
    return bytes(out)


def string_end(text: str, i: int) -> int:
    """Indice logo apos a string que comeca em text[i] (respeita escapes de `..`)."""
    q = text[i]
    j = i + 1
    while j < len(text):
        if q == "`" and text[j] == "\\":
            j += 2
            continue
        if text[j] == q:
            return j + 1
        j += 1
    raise ExprError(f"string nao terminada: {text[i:]!r}")


# ------------------------------------------------------------------ tokenizador
_TOKEN = re.compile(
    r"""
    (?P<num>0[xX][0-9a-fA-F_]*(?:\.[0-9a-fA-F_]*)?(?:[pP][+-]?\d+)?
        |\d[\d_]*\.[\d_]*(?:[eE][+-]?\d+)?
        |\d[\d_]*[eE][+-]?\d+(?![\w])
        |\$[0-9][0-9a-fA-F_]*
        |\d[0-9a-zA-Z_]*)
   |(?P<base>\$\$)
   |(?P<id>\$?(?:[A-Za-z_.@][\w.?$@#~]*|\?[\w.?$@#~]+))
   |(?P<here>\$)
   |(?P<op><<<|>>>|<<|>>|//|%%|==|!=|<>|<=|>=|&&|\|\||\^\^|[-+*/%&|^~!()<>=?:])
    """,
    re.VERBOSE,
)


def tokenize(text: str) -> list[tuple[str, str]]:
    toks: list[tuple[str, str]] = []
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if ch.isspace():
            i += 1
            continue
        if ch in "'\"`":
            j = string_end(text, i)
            toks.append(("str", text[i:j]))
            i = j
            continue
        m = _TOKEN.match(text, i)
        if not m:
            raise ExprError(f"caractere inesperado {ch!r} em {text!r}")
        kind = m.lastgroup or ""
        toks.append((kind, m.group(0)))
        i = m.end()
    return toks


# ------------------------------------------------------------------ parser
_BINARY_LEVELS: list[set[str]] = [
    {"||"},
    {"^^"},
    {"&&"},
    {"==", "!=", "<>", "<", ">", "<=", ">=", "="},
    {"|"},
    {"^"},
    {"&"},
    {"<<", ">>", "<<<", ">>>"},
    {"+", "-"},
    {"*", "/", "//", "%", "%%"},
]


class _Parser:
    def __init__(self, text: str, resolve: Callable[[str], str], is_register: Callable[[str], bool]):
        self.text = text
        self.toks = tokenize(text)
        self.i = 0
        self.resolve = resolve
        self.is_register = is_register

    def peek(self) -> tuple[str, str] | None:
        return self.toks[self.i] if self.i < len(self.toks) else None

    def take(self) -> tuple[str, str]:
        t = self.peek()
        if t is None:
            raise ExprError(f"fim inesperado em {self.text!r}")
        self.i += 1
        return t

    def parse(self) -> Node:
        node = self.cond()
        rest = self.peek()
        if rest is not None:
            raise ExprError(f"sobra {rest[1]!r} em {self.text!r}")
        return node

    def cond(self) -> Node:
        c = self.binary(0)
        t = self.peek()
        if t and t == ("op", "?"):
            self.take()
            a = self.cond()
            if self.take() != ("op", ":"):
                raise ExprError(f"esperado ':' em {self.text!r}")
            b = self.cond()
            return Cond(c, a, b)
        return c

    def binary(self, level: int) -> Node:
        if level == len(_BINARY_LEVELS):
            return self.unary()
        node = self.binary(level + 1)
        while True:
            t = self.peek()
            if t and t[0] == "op" and t[1] in _BINARY_LEVELS[level]:
                self.take()
                node = Bin(t[1], node, self.binary(level + 1))
            else:
                return node

    def unary(self) -> Node:
        t = self.peek()
        if t and t[0] == "op" and t[1] in {"-", "+", "~", "!"}:
            self.take()
            return Unary(t[1], self.unary())
        if t and t[0] == "id" and t[1].lower() in {"seg"}:
            self.take()
            return Unary("seg", self.unary())
        return self.atom()

    def atom(self) -> Node:
        kind, val = self.take()
        if kind == "op" and val == "(":
            node = self.cond()
            if self.take() != ("op", ")"):
                raise ExprError(f"esperado ')' em {self.text!r}")
            return node
        if kind == "num":
            if is_float_literal(val):
                return Flt(val)
            return Num(parse_number(val))
        if kind == "str":
            return Str(decode_string(val), val[0])
        if kind == "base":
            return SectBase()
        if kind == "here":
            return Here()
        if kind == "id":
            name = val[1:] if val.startswith("$") else val
            if not val.startswith("$") and self.is_register(name.lower()):
                return RegRef(name.lower())
            if name.lower() in {"__infinity__", "__qnan__", "__snan__"}:
                return Flt(name)
            nxt = self.peek()
            if nxt == ("op", "(") and name.lower().strip("_?").startswith(("float", "utf", "ilog2")):
                self.take()
                inner = self.cond()
                if self.take() != ("op", ")"):
                    raise ExprError(f"esperado ')' em {self.text!r}")
                return Unary(name.lower(), inner)
            return Sym(self.resolve(name))
        raise ExprError(f"token inesperado {val!r} em {self.text!r}")


def parse_expr(text: str, resolve: Callable[[str], str] = lambda s: s, is_register: Callable[[str], bool] = lambda s: False) -> Expr:
    text = text.strip()
    if not text:
        raise ExprError("expressao vazia")
    return Expr(text, _Parser(text, resolve, is_register).parse())


# ------------------------------------------------------------------ avaliacao
def to_text(n: Node) -> str:
    """Texto equivalente de um no (para exibicao; nomes ja canonicos)."""
    if isinstance(n, Num):
        return str(n.value)
    if isinstance(n, Flt):
        return n.text
    if isinstance(n, Str):
        return repr(n.data)
    if isinstance(n, Sym):
        return n.name
    if isinstance(n, RegRef):
        return n.name
    if isinstance(n, Here):
        return "$"
    if isinstance(n, SectBase):
        return "$$"

    def sub(x: Node) -> str:
        t = to_text(x)
        return f"({t})" if isinstance(x, (Bin, Cond)) else t

    if isinstance(n, Unary):
        return f"{n.op}{sub(n.x)}" if len(n.op) == 1 else f"{n.op}({to_text(n.x)})"
    if isinstance(n, Bin):
        return f"{sub(n.a)} {n.op} {sub(n.b)}"
    if isinstance(n, Cond):
        return f"{sub(n.c)} ? {sub(n.a)} : {sub(n.b)}"
    raise ExprError(f"no desconhecido {n!r}")


@dataclass(frozen=True)
class Addr:
    section: str
    offset: int


Value = int | Addr


def _signed(x: int) -> int:
    x &= MASK64
    return x - (1 << 64) if x >> 63 else x


def evaluate(node: Node, lookup: Callable[[str], Value], here: Value | None = None, base: Value | None = None) -> Value:
    """Avalia; lookup(nome) devolve o valor ou levanta Unresolved."""

    def ev(n: Node) -> Value:
        if isinstance(n, Num):
            return n.value
        if isinstance(n, Str):
            if len(n.data) > 8:
                raise ExprError("constante de caractere com mais de 8 bytes")
            return int.from_bytes(n.data, "little")
        if isinstance(n, Sym):
            return lookup(n.name)
        if isinstance(n, Here):
            if here is None:
                raise Unresolved("$")
            return here
        if isinstance(n, SectBase):
            if base is None:
                raise Unresolved("$$")
            return base
        if isinstance(n, (Flt, RegRef)):
            raise Unresolved(type(n).__name__)
        if isinstance(n, Cond):
            c = ev(n.c)
            if isinstance(c, Addr):
                raise Unresolved("condicao relocavel")
            return ev(n.a) if c else ev(n.b)
        if isinstance(n, Unary):
            x = ev(n.x)
            if isinstance(x, Addr):
                if n.op == "+":
                    return x
                raise Unresolved("unario sobre endereco")
            if n.op == "-":
                return -x
            if n.op == "+":
                return x
            if n.op == "~":
                return ~x
            if n.op == "!":
                return int(not x)
            raise Unresolved(n.op)
        if isinstance(n, Bin):
            a, b = ev(n.a), ev(n.b)
            if isinstance(a, Addr) or isinstance(b, Addr):
                if n.op == "+" and isinstance(a, Addr) and isinstance(b, int):
                    return Addr(a.section, a.offset + b)
                if n.op == "+" and isinstance(b, Addr) and isinstance(a, int):
                    return Addr(b.section, b.offset + a)
                if n.op == "-" and isinstance(a, Addr) and isinstance(b, int):
                    return Addr(a.section, a.offset - b)
                if n.op == "-" and isinstance(a, Addr) and isinstance(b, Addr) and a.section == b.section:
                    return a.offset - b.offset
                raise Unresolved("operacao sobre enderecos")
            return _binop(n.op, a, b)
        raise ExprError(f"no desconhecido {n!r}")

    return ev(node)


def _binop(op: str, a: int, b: int) -> int:
    if op == "+":
        return a + b
    if op == "-":
        return a - b
    if op == "*":
        return a * b
    if op in {"/", "%"}:
        if b == 0:
            raise ExprError("divisao por zero")
        ua, ub = a & MASK64, b & MASK64
        return ua // ub if op == "/" else ua % ub
    if op in {"//", "%%"}:
        if b == 0:
            raise ExprError("divisao por zero")
        sa, sb = _signed(a), _signed(b)
        q = abs(sa) // abs(sb) * (1 if (sa < 0) == (sb < 0) else -1)
        return q if op == "//" else sa - q * sb
    if op == "<<" or op == "<<<":
        return (a << b) & MASK64
    if op == ">>":
        return (a & MASK64) >> b
    if op == ">>>":
        return _signed(a) >> b
    if op == "&":
        return a & b
    if op == "|":
        return a | b
    if op == "^":
        return a ^ b
    if op in {"==", "="}:
        return int(a == b)
    if op in {"!=", "<>"}:
        return int(a != b)
    if op == "<":
        return int(_signed(a) < _signed(b))
    if op == ">":
        return int(_signed(a) > _signed(b))
    if op == "<=":
        return int(_signed(a) <= _signed(b))
    if op == ">=":
        return int(_signed(a) >= _signed(b))
    if op == "&&":
        return int(bool(a) and bool(b))
    if op == "||":
        return int(bool(a) or bool(b))
    if op == "^^":
        return int(bool(a) != bool(b))
    raise ExprError(f"operador {op!r}")
