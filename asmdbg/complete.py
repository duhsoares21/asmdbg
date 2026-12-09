"""E5: autocompletar e dica de assinatura.

Candidatos por contexto (asm): inicio de linha -> instrucoes, diretivas e macros do projeto; depois
de call/jmp/jcc -> labels (inclusive os locais da funcao), funcoes do projeto, externs e funcoes das
bibliotecas que o projeto usa (documentacao offline); dentro de [] -> registradores, dados, equ,
campos de struc; ``Struc.`` -> campos dela; demais operandos -> registradores e simbolos. No C:
palavras-chave, definicoes do projeto e funcoes/macros/tipos das bibliotecas. A assinatura vem da
documentacao (ou da linha da definicao em C) e mostra o registrador de cada argumento na ABI do
alvo (SysV para *_sysv e regras do asmdbg.toml, senao a ABI padrao do projeto).
"""

from __future__ import annotations

import fnmatch
import re
from dataclasses import dataclass
from importlib import resources
from pathlib import Path

from asmdbg.navigate import C_EXT, NavIndex, _lines

REGISTERS = (
    [f"r{x}" for x in ("ax", "bx", "cx", "dx", "si", "di", "bp", "sp")]
    + [f"e{x}" for x in ("ax", "bx", "cx", "dx", "si", "di", "bp", "sp")]
    + ["ax", "bx", "cx", "dx", "si", "di", "bp", "sp", "al", "bl", "cl", "dl", "ah", "bh", "ch", "dh", "sil", "dil", "bpl", "spl"]
    + [f"r{n}{s}" for n in range(8, 16) for s in ("", "d", "w", "b")]
    + [f"xmm{n}" for n in range(16)] + [f"ymm{n}" for n in range(16)] + ["rip"]
)
JUMPS = re.compile(r"^(call|jmp|j[a-z]{1,4}|loop\w*)$", re.I)
SIZE_WORDS = ("byte", "word", "dword", "qword", "tword", "oword", "yword", "zword", "rel", "abs")
C_KEYWORDS = ("auto break case char const continue default do double else enum extern float for goto if inline int long "
              "register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while "
              "bool true false _Alignas _Alignof _Atomic _Bool _Generic _Noreturn _Static_assert _Thread_local "
              "#include #define #ifdef #ifndef #endif #if #else #elif #pragma").split()
SYSV_INT = ["rdi", "rsi", "rdx", "rcx", "r8", "r9"]
WIN64_INT = ["rcx", "rdx", "r8", "r9"]

_WORDS: tuple[list[str], list[str]] | None = None


def _nasm_words() -> tuple[list[str], list[str]]:
    """(instrucoes, diretivas) da lista de palavras reservadas do NASM 3.02 (gerada do manual)."""
    global _WORDS
    if _WORDS is None:
        text = resources.files("asmdbg.docs").joinpath("nasm_reserved.txt").read_text(encoding="utf-8")
        words = [w.strip() for w in text.splitlines() if w.strip() and not w.startswith("#")]
        regs = set(REGISTERS) | set(SIZE_WORDS)
        directives = {"section", "segment", "global", "extern", "common", "bits", "default", "org", "align", "alignb",
                      "times", "db", "dw", "dd", "dq", "dt", "do", "dy", "dz", "resb", "resw", "resd", "resq", "rest",
                      "reso", "resy", "resz", "equ", "incbin", "struc", "endstruc", "istruc", "iend", "at", "absolute",
                      "cpu", "float", "static", "required", "sectalign", "warning"}
        instr = [w for w in words if re.fullmatch(r"[a-z][a-z0-9]*", w) and w not in regs and w not in directives
                 and not re.fullmatch(r"(r\d+[dwb]?|[xyz]mm\d+|k\d|st\d|cr\d+|dr\d+|tr\d|[c-gs]s|a(16|32|64)|o(16|32|64))", w)]
        pp = ["%define", "%xdefine", "%idefine", "%undef", "%assign", "%macro", "%endmacro", "%imacro", "%include",
              "%if", "%ifdef", "%ifndef", "%elif", "%else", "%endif", "%rep", "%endrep", "%error", "%warning", "%push",
              "%pop", "%local", "%strlen", "%substr", "%line"]
        _WORDS = (sorted(set(instr)), sorted(directives) + pp)
    return _WORDS


@dataclass
class Item:
    label: str
    kind: str
    detail: str = ""
    insert: str | None = None
    rank: int = 5

    def as_dict(self) -> dict:
        return {"label": self.label, "insert": self.insert or self.label, "kind": self.kind, "detail": self.detail}


class LibCatalog:
    """Funcoes (e no C tambem macros/tipos) da documentacao offline, por biblioteca."""

    def __init__(self, docs) -> None:
        self.by_lib: dict[str, list[tuple[str, str, str]]] = {}   # lib -> [(nome, kind, assinatura)]
        self.sig: dict[str, tuple[str, str]] = {}                   # nome -> (assinatura, lib)
        if docs is None:
            return
        rows = docs.con.execute("SELECT library, title, kind, signature FROM pages WHERE kind IN "
                                "('function', 'macro', 'datatype', 'struct', 'enum', 'enumerator', 'symbol')").fetchall()
        for lib, title, kind, sig in rows:
            names = [t.strip() for t in re.split(r",\s*", title or "")] if lib == "c" else [re.sub(r"\s.*$", "", title or "")]
            for name in names:
                if not re.fullmatch(r"[A-Za-z_]\w*", name or ""):
                    continue
                self.by_lib.setdefault(lib, []).append((name, kind, (sig or "").replace("\n", " ")))
                if kind == "function" and sig and re.search(r"\b" + re.escape(name) + r"\s*\(", sig) and name not in self.sig:
                    self.sig[name] = (" ".join(sig.split()), lib)

    def libraries_for(self, text: str) -> list[str]:
        libs = ["c"]
        if "SDL" in text:
            libs.append("sdl3")
        for prefix, lib in (("TTF_", "sdl3_ttf"), ("MIX_", "sdl3_mixer"), ("IMG_", "sdl3_image")):
            if prefix in text:
                libs.append(lib)
        win = {n for n, k, _ in self.by_lib.get("win32", []) if k == "function"}
        if any(re.search(r"(?<![A-Za-z0-9])" + re.escape(n[:-1] if n.endswith("W") else n) + r"W?\b", text) for n in win) or "user32" in text.lower():
            libs.append("win32")
        return libs


def _project_text(index: NavIndex, root: Path | None) -> str:
    parts = []
    for f in index.files:
        try:
            parts.append("\n".join(_lines(f)))
        except OSError:
            pass
    if root is not None and (Path(root) / "CMakeLists.txt").is_file():
        parts.append((Path(root) / "CMakeLists.txt").read_text(encoding="utf-8", errors="replace"))
    return "\n".join(parts)


def _prefix(text: str) -> str:
    m = re.search(r"[\w.$@?%#]*$", text)
    return m.group(0) if m else ""


def _match(label: str, prefix: str) -> int | None:
    """0 = comeca igual (caixa exata), 1 = comeca igual sem caixa, 2 = contem; None = nao serve."""
    if not prefix:
        return 1
    if label.startswith(prefix):
        return 0
    if label.lower().startswith(prefix.lower()):
        return 1
    if len(prefix) >= 3 and prefix.lower() in label.lower():
        return 2
    return None


_KIND_RANK = {"local": 0, "label": 1, "function": 1, "data": 1, "field": 0, "equ": 2, "define": 2, "macro": 2,
              "struc": 3, "extern": 2, "register": 2, "instruction": 1, "directive": 3, "keyword": 3, "lib": 4, "type": 3}


def completions(index: NavIndex, catalog: LibCatalog, libs: list[str], file: str, line: int, text: str, col: int,
                limit: int = 80) -> dict:
    before = text[:col]
    prefix = _prefix(before)
    head = before[: len(before) - len(prefix)]
    is_c = file.lower().endswith(C_EXT)
    items: list[Item] = []
    seen: set[str] = set()

    def add(label, kind, detail="", insert=None):
        if label in seen:
            return
        seen.add(label)
        items.append(Item(label, kind, detail, insert))

    defs = index.defs
    if is_c:
        for k in C_KEYWORDS:
            add(k, "keyword")
        for name, lst in defs.items():
            d = lst[0]
            if d.file.lower().endswith(C_EXT):
                add(name, d.kind, f"{Path(d.file).name}:{d.line}")
        for lib in libs:
            for name, kind, sig in catalog.by_lib.get(lib, []):
                add(name, "lib", sig or f"{lib} {kind}")
        context = "c"
    else:
        code = head.split(";")[0]
        tokens = code.replace(",", " , ").split()
        words = [t for t in tokens if t != ","]
        if code.rstrip().endswith(":") and words and len(words) == 1:
            words = []
        if words and words[0].endswith(":"):
            words = words[1:]
        in_mem = code.count("[") > code.count("]")
        struc_head = prefix.rsplit(".", 1)[0] if "." in prefix and not prefix.startswith(".") else None
        if struc_head and any(d.kind == "struc" for d in defs.get(struc_head, [])):
            context = "field"
            for name, lst in defs.items():
                if name.startswith(struc_head + ".") and lst[0].kind == "field":
                    add(name, "field", f"{Path(lst[0].file).name}:{lst[0].line}")
        elif not words:
            context = "start"
            instr, directives = _nasm_words()
            for w in instr:
                add(w, "instruction")
            for w in directives:
                add(w, "directive")
            for name, lst in defs.items():
                if lst[0].kind == "macro":
                    add(name, "macro", f"{Path(lst[0].file).name}:{lst[0].line}")
        elif words and JUMPS.match(words[0]) and len(words) == 1:
            context = "target"
            enc = index.enclosing_label(file, line)
            for name, lst in defs.items():
                d = lst[0]
                if d.kind == "local" and enc and name.startswith(enc + "."):
                    add(name[len(enc):], "local", f"{Path(d.file).name}:{d.line}")
                elif d.kind in ("label", "function"):
                    add(name, d.kind, f"{Path(d.file).name}:{d.line}")
            for name, lst in index.externs.items():
                add(name, "extern", catalog.sig.get(name, ("extern", ""))[0])
            if words[0].lower() == "call":
                for lib in libs:
                    for name, kind, sig in catalog.by_lib.get(lib, []):
                        if kind == "function":
                            add(name, "lib", sig)
        else:
            context = "memory" if in_mem else "operand"
            for r in REGISTERS:
                add(r, "register")
            if not in_mem:
                for w in SIZE_WORDS:
                    add(w, "keyword")
            enc = index.enclosing_label(file, line)
            for name, lst in defs.items():
                d = lst[0]
                if d.kind == "local":
                    if enc and name.startswith(enc + "."):
                        add(name[len(enc):], "local", f"{Path(d.file).name}:{d.line}")
                    continue
                if d.kind in ("data", "equ", "define", "field", "struc", "label", "common", "macro"):
                    add(name, d.kind, f"{Path(d.file).name}:{d.line}")
            for name in index.externs:
                add(name, "extern")
    out = []
    for it in items:
        m = _match(it.label, prefix)
        if m is None:
            continue
        it.rank = m
        out.append(it)
    out.sort(key=lambda it: (it.rank, _KIND_RANK.get(it.kind, 5), len(it.label), it.label.lower()))
    return {"prefix": prefix, "context": context, "items": [it.as_dict() for it in out[:limit]], "total": len(out)}


# ------------------------------------------------------------------ assinatura

def _abi_for(name: str, config) -> str:
    if name.endswith("_sysv"):
        return "sysv"
    if config is not None:
        for rule in config.abi_rules:
            if fnmatch.fnmatchcase(name, rule.match):
                return rule.abi
        return config.default_abi
    return "sysv"


def _params(sig: str) -> tuple[str, list[str], bool]:
    m = re.search(r"\(([^()]*(?:\([^()]*\)[^()]*)*)\)\s*;?\s*$", sig)
    inner = m.group(1).strip() if m else ""
    parts, depth, cur = [], 0, ""
    for ch in inner:
        if ch == "," and depth == 0:
            parts.append(cur.strip())
            cur = ""
            continue
        depth += ch in "(["
        depth -= ch in ")]"
        cur += ch
    if cur.strip():
        parts.append(cur.strip())
    variadic = bool(parts) and parts[-1] == "..."
    if variadic:
        parts = parts[:-1]
    if parts == ["void"]:
        parts = []
    return sig[: m.start()].strip() if m else sig, parts, variadic


def _is_float(param: str) -> bool:
    t = re.sub(r"\b\w+\s*$", "", param) if re.search(r"[\w*]\s+\w+$", param) else param
    return "*" not in t and bool(re.search(r"\b(float|double)\b", t))


def arg_locations(params: list[str], abi: str) -> list[str]:
    out = []
    ni = nf = 0
    stack = 0
    for i, p in enumerate(params):
        fl = _is_float(p)
        if abi == "win64":
            if i < 4:
                out.append(f"xmm{i}" if fl else WIN64_INT[i])
            else:
                out.append(f"[rsp+{32 + 8 * (i - 4)}]")
        else:
            if fl and nf < 8:
                out.append(f"xmm{nf}")
                nf += 1
            elif not fl and ni < 6:
                out.append(SYSV_INT[ni])
                ni += 1
            else:
                out.append(f"[rsp+{8 * stack}]")
                stack += 1
    return out


def signature(index: NavIndex, catalog: LibCatalog, config, name: str, file: str) -> dict | None:
    sig = None
    source = ""
    base = name[:-5] if name.endswith("_sysv") else name
    for cand in (name, base):
        for d in index.defs.get(cand, []):
            if d.kind == "function":
                try:
                    text = " ".join(_lines(d.file)[d.line - 1 : d.line + 3])
                except OSError:
                    continue
                m = re.search(r"[^;{]*\b" + re.escape(cand) + r"\s*\([^)]*\)", text)
                if m:
                    sig, source = " ".join(m.group(0).split()), f"{Path(d.file).name}:{d.line}"
                    break
        if sig:
            break
        if cand in catalog.sig:
            sig, source = catalog.sig[cand][0], catalog.sig[cand][1]
            break
    if not sig:
        return None
    head, params, variadic = _params(sig)
    abi = _abi_for(name, config)
    res = {"name": name, "signature": sig, "params": params, "variadic": variadic, "source": source, "abi": abi}
    if not file.lower().endswith(C_EXT):
        res["registers"] = arg_locations(params, abi)
        notes = []
        if abi == "win64":
            notes.append("Win64: 32 bytes de shadow space antes do call; argumentos 5+ acima dele")
            if variadic:
                notes.append("variadica: float/double tambem no registrador inteiro correspondente")
        else:
            if variadic:
                notes.append("variadica: al = numero de registradores xmm usados")
        res["notes"] = notes
    return res
