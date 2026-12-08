"""Leitura simples de prototipos C (sem libclang): funcoes, typedefs, macros objeto.

Suficiente para wrappers e headers comuns: tira comentarios, diretivas e corpos de funcao,
expande macros objeto (#define NOME valor; sem avaliar #if: vale a primeira definicao),
remove __attribute__((...)) e palavras de decoracao (extern, static, inline, SDLCALL...).
Tipo desconhecido sem '*' vira kind 'unknown' (as regras nao checam esse parametro).
Leitor proprio de proposito: o asmdbg nao usa bibliotecas de terceiros (ver CONTINUIDADE).
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path

INT_BITS_LP64 = {"char": 8, "short": 16, "int": 32, "long": 64, "long long": 64}
INT_BITS_LLP64 = {"char": 8, "short": 16, "int": 32, "long": 32, "long long": 64}
FIXED = {
    "int8_t": 8, "uint8_t": 8, "int16_t": 16, "uint16_t": 16, "int32_t": 32, "uint32_t": 32,
    "int64_t": 64, "uint64_t": 64, "size_t": 64, "ssize_t": 64, "intptr_t": 64, "uintptr_t": 64,
    "ptrdiff_t": 64, "Uint8": 8, "Sint8": 8, "Uint16": 16, "Sint16": 16, "Uint32": 32, "Sint32": 32,
    "Uint64": 64, "Sint64": 64, "SDL_InitFlags": 32, "SDL_AudioDeviceID": 32, "SDL_PropertiesID": 32,
    "SDL_WindowFlags": 64, "SDL_Keycode": 32, "SDL_Scancode": 32, "SDL_TimerID": 32, "wchar_t": 16,
}
DECOR = {"extern", "static", "inline", "__inline", "__inline__", "const", "volatile", "register", "restrict",
         "__restrict", "SDLCALL", "SDL_DECLSPEC", "DECLSPEC", "__cdecl", "__stdcall", "__declspec", "_Noreturn",
         "SDL_FORCE_INLINE", "SDL_NORETURN", "SDL_MALLOC", "SDL_ALLOC_SIZE", "SDL_PRINTF_FORMAT_STRING",
         "SDL_OUT_BYTECAP", "SDL_INOUT_Z_CAP", "SDL_OUT_Z_CAP", "SDL_SCANF_FORMAT_STRING", "struct", "enum", "union"}


@dataclass(frozen=True)
class CType:
    kind: str  # int | float | bool | ptr | void | unknown
    bits: int | None = None  # int/float/bool; ptr = 64
    base: str = ""  # nome base sem '*' (ptr: o tipo apontado)
    level: int = 0  # niveis de ponteiro

    @property
    def is_ptr(self) -> bool:
        return self.kind == "ptr"

    def deref(self) -> "CType":
        if self.level > 1:
            return CType("ptr", 64, self.base, self.level - 1)
        return CType("unknown", None, self.base, 0)

    def addr(self) -> "CType":
        return CType("ptr", 64, self.base, self.level + 1)

    def __str__(self) -> str:
        return (self.base or self.kind) + "*" * self.level


@dataclass
class CParam:
    name: str
    type: CType


@dataclass
class CFunc:
    name: str
    ret: CType
    params: list[CParam]
    variadic: bool
    defined: bool  # tem corpo (definida no projeto C)
    file: Path
    line: int
    sysv_attr: bool = False


@dataclass
class CProtos:
    funcs: dict[str, CFunc] = field(default_factory=dict)
    typedefs: dict[str, str] = field(default_factory=dict)  # nome -> texto do tipo
    defines: dict[str, str] = field(default_factory=dict)
    variables: dict[str, Path] = field(default_factory=dict)  # globais definidas/declaradas
    llp64: bool = False

    def ctype(self, text: str) -> CType:
        return resolve_type(text, self.typedefs, self.llp64)


_COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def _strip(text: str, defines: dict[str, str]) -> str:
    text = _COMMENT.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    lines = []
    cont = False
    for ln in text.splitlines():
        s = ln.strip()
        if cont or s.startswith("#"):
            m = re.match(r"#\s*define\s+([A-Za-z_]\w*)(?!\()\s*(.*?)\\?$", s)
            if m and not cont and m.group(1) not in defines:
                defines[m.group(1)] = m.group(2).strip()
            cont = s.endswith("\\")
            lines.append("")
            continue
        lines.append(ln)
    return "\n".join(lines)


def _expand(text: str, defines: dict[str, str]) -> str:
    for _ in range(3):
        new = re.sub(r"\b([A-Za-z_]\w*)\b", lambda m: defines.get(m.group(1), m.group(1)) if defines.get(m.group(1), "") != m.group(1) else m.group(1), text)
        if new == text:
            break
        text = new
    return text


def _remove_attributes(text: str) -> tuple[str, bool]:
    sysv = "sysv_abi" in text
    out, i = [], 0
    while True:
        m = re.search(r"__attribute__\s*\(\(|__declspec\s*\(", text[i:])
        if not m:
            out.append(text[i:])
            break
        out.append(text[i : i + m.start()])
        j = i + m.end()
        depth = 2 if "attribute" in m.group(0) else 1
        while j < len(text) and depth:
            if text[j] == "(":
                depth += 1
            elif text[j] == ")":
                depth -= 1
            j += 1
        i = j
    return "".join(out), sysv


def resolve_type(text: str, typedefs: dict[str, str], llp64: bool, depth: int = 0) -> CType:
    text = text.replace("*", " * ")
    words = [w for w in text.split() if w not in DECOR and not w.startswith("SDL_IN") and not w.startswith("SDL_OUT")]
    level = words.count("*")
    words = [w for w in words if w != "*"]
    base = " ".join(words)
    core = " ".join(w for w in words if w not in ("signed", "unsigned")) or "int"
    if level:
        b = resolve_type(base, typedefs, llp64, depth + 1) if base in typedefs and depth < 8 else None
        if b is not None and b.kind == "ptr":
            return CType("ptr", 64, b.base, b.level + level)
        return CType("ptr", 64, base or "void", level)
    if base in typedefs and depth < 8:
        t = resolve_type(typedefs[base], typedefs, llp64, depth + 1)
        if t.kind == "unknown" and not t.base:
            return CType("unknown", None, base)
        return t if t.kind != "unknown" else CType("unknown", None, base)
    if base in FIXED:
        return CType("int", FIXED[base], base)
    if core in ("bool", "_Bool"):
        return CType("bool", 8, "bool")
    if core == "float":
        return CType("float", 32, "float")
    if core in ("double", "long double"):
        return CType("float", 64, "double")
    if core == "void":
        return CType("void", None, "void")
    ints = INT_BITS_LLP64 if llp64 else INT_BITS_LP64
    c2 = core.replace(" int", "") if core not in ("int",) else core
    if c2 in ints:
        return CType("int", ints[c2], base)
    if core in ints:
        return CType("int", ints[core], base)
    return CType("unknown", None, base)


def _split_params(text: str) -> list[str]:
    parts, depth, cur = [], 0, []
    for ch in text:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    parts.append("".join(cur))
    return [p.strip() for p in parts if p.strip()]


_FUNC = re.compile(r"^(?P<ret>.*?[\s*])(?P<name>[A-Za-z_]\w*)\s*\((?P<params>.*)\)\s*$", re.S)


def _param(text: str, k: int, typedefs, llp64) -> CParam:
    if "(" in text:  # ponteiro para funcao
        m = re.search(r"\(\s*\*\s*([A-Za-z_]\w*)?", text)
        return CParam(m.group(1) if m and m.group(1) else f"p{k}", CType("ptr", 64, "fn", 1))
    text = re.sub(r"\[[^\]]*\]", "*", text)
    m = re.match(r"^(.*?)([A-Za-z_]\w*)\s*$", text)
    if m and m.group(1).strip() and m.group(2) not in DECOR and m.group(1).strip() not in ("unsigned", "signed"):
        return CParam(m.group(2), resolve_type(m.group(1), typedefs, llp64))
    return CParam(f"p{k}", resolve_type(text, typedefs, llp64))


def parse_c(text: str, file: Path, protos: CProtos) -> None:
    raw = _strip(text, protos.defines)
    # tira corpos { ... } guardando a posicao (linha) de cada declaracao
    chunks: list[tuple[str, int, bool]] = []
    cur: list[str] = []
    depth, line, start_line = 0, 1, 1
    text_seen = False  # o chunk atual ja tem caractere nao branco?
    for ch in raw:
        if ch == "\n":
            line += 1
        if depth == 0:
            if ch == "{":
                chunks.append(("".join(cur), start_line, True))
                cur, text_seen = [], False
                depth = 1
                continue
            if ch == ";":
                chunks.append(("".join(cur), start_line, False))
                cur, text_seen = [], False
                start_line = line
                continue
            if not text_seen:
                start_line = line  # linha do primeiro caractere nao branco do chunk
                text_seen = not ch.isspace()
            cur.append(ch)
        else:
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    start_line = line
    for text_, ln, body in chunks:
        decl = " ".join(text_.split())
        if not decl:
            continue
        # ln ja aponta para a linha do primeiro caractere nao branco (start_line acompanha os
        # brancos iniciais); somar as quebras de linha iniciais contaria duas vezes.
        decl, sysv = _remove_attributes(_expand(decl, protos.defines))
        decl = " ".join(decl.split())
        if decl.startswith("typedef"):
            body_t = decl[len("typedef"):].strip()
            if "(" in body_t:
                m = re.search(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)", body_t)
                if m:
                    protos.typedefs[m.group(1)] = "void *"
                continue
            m = re.match(r"^(.*?)([A-Za-z_]\w*)$", body_t)
            if m:
                name, t = m.group(2), m.group(1).strip()
                if re.fullmatch(r"(struct|union|enum)\s+\w+", t) or t in ("struct", "union", "enum"):
                    protos.typedefs[name] = "enum_int" if t.startswith("enum") else ""
                    if t.startswith("enum"):
                        protos.typedefs[name] = "int"
                else:
                    protos.typedefs[name] = t
            continue
        if decl.startswith(("struct", "union", "enum")) and "(" not in decl:
            continue
        m = _FUNC.match(decl)
        if m and "=" not in m.group("ret"):
            params_txt = m.group("params").strip()
            params: list[CParam] = []
            variadic = False
            if params_txt and params_txt != "void":
                for k, p in enumerate(_split_params(params_txt)):
                    if p == "...":
                        variadic = True
                        continue
                    params.append(_param(p, k, protos.typedefs, protos.llp64))
            ret = resolve_type(m.group("ret"), protos.typedefs, protos.llp64)
            name = m.group("name")
            old = protos.funcs.get(name)
            if old is None or (body and not old.defined):
                protos.funcs[name] = CFunc(name, ret, params, variadic, body, file, ln, sysv)
            continue
        mv = re.match(r"^(.*?)([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*(=.*)?$", decl)
        if mv and mv.group(1).strip():
            protos.variables.setdefault(mv.group(2), file)


def load_protos(sources: list[Path], include_dirs: list[Path], wanted: set[str], llp64: bool) -> CProtos:
    """Le c_sources inteiros; dos headers so as declaracoes dos simbolos em 'wanted' ainda ausentes."""
    protos = CProtos(llp64=llp64)
    for src in sources:
        try:
            parse_c(Path(src).read_text(encoding="utf-8", errors="replace"), Path(src), protos)
        except Exception:  # noqa: BLE001 - prototipo ilegivel nao derruba a analise
            continue
    missing = {w for w in wanted if w not in protos.funcs}
    if missing and include_dirs:
        pat = re.compile(r"\b(" + "|".join(re.escape(w) for w in sorted(missing)) + r")\s*\(")
        for d in include_dirs:
            for h in sorted(Path(d).rglob("*.h")):
                try:
                    text = h.read_text(encoding="utf-8", errors="replace")
                except OSError:
                    continue
                if not pat.search(text):
                    continue
                try:
                    sub = CProtos(typedefs=protos.typedefs, defines=protos.defines, llp64=llp64)
                    parse_c(text, h, sub)
                except Exception:  # noqa: BLE001
                    continue
                for n, f in sub.funcs.items():
                    if n in missing:
                        protos.funcs[n] = f
                for n, v in sub.variables.items():
                    protos.variables.setdefault(n, v)
                missing -= set(sub.funcs)
                if not missing:
                    break
    return protos
