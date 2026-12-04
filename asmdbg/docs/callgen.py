"""Exemplos de chamada gerados do prototipo C (D3/D4): chamada em C e chamada minima em NASM.

So mostram como chamar a funcao: cada parametro vira uma variavel com o nome dele (em C, o nome
do parametro; em NASM, um label em .bss do tamanho do tipo) e o resultado vai para ``result``.
Sem comentarios e sem logica alem da chamada.

ABIs:
    sysv  - System V AMD64 (Linux, elf64): inteiros/ponteiros em rdi, rsi, rdx, rcx, r8, r9;
            float/double em xmm0-7; structs ate 16 bytes classificados por eightbyte (INTEGER/SSE),
            maiores na pilha; retorno em rax/rdx ou xmm0/xmm1, struct grande por ponteiro oculto
            em rdi; funcao variadica recebe em al o numero de registradores vetoriais usados;
            chamada de biblioteca compartilhada com ``wrt ..plt``.
    win64 - Microsoft x64 (D4): rcx, rdx, r8, r9 / xmm0-3 por posicao, demais na pilha acima de
            32 bytes de shadow space, rsp alinhado em 16 no call; struct de 1, 2, 4 ou 8 bytes
            por valor, outros tamanhos por ponteiro para uma copia.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from importlib import resources

_COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
_DECOR = {"extern", "static", "inline", "const", "volatile", "restrict", "__restrict", "SDLCALL", "SDL_DECLSPEC",
          "DECLSPEC", "struct", "union", "enum", "SDL_NORETURN", "SDL_MALLOC", "SDL_ANALYZER_NORETURN",
          "WINAPI", "APIENTRY", "CALLBACK", "WINUSERAPI", "WINBASEAPI", "_In_", "_Out_", "_In_opt_",
          "_Out_opt_", "_Inout_", "_Inout_opt_", "__stdcall", "__cdecl", "SDL_PRINTF_FORMAT_STRING",
          "SDL_SCANF_FORMAT_STRING", "SDL_WPRINTF_FORMAT_STRING", "SDL_OUT_BYTECAP", "SDL_INOUT_Z_CAP",
          "SDL_OUT_Z_CAP", "SDL_OUT_CAP", "SDL_IN_BYTECAP"}

# tipo escalar -> (tamanho, classe, com sinal); classe "i" inteiro, "f" float/double
_SCALARS = {
    "void": (0, "v", False), "bool": (1, "i", False), "_Bool": (1, "i", False),
    "char": (1, "i", True), "signed char": (1, "i", True), "unsigned char": (1, "i", False),
    "short": (2, "i", True), "unsigned short": (2, "i", False), "int": (4, "i", True), "unsigned": (4, "i", False),
    "unsigned int": (4, "i", False), "long": (8, "i", True), "unsigned long": (8, "i", False),
    "long long": (8, "i", True), "unsigned long long": (8, "i", False), "float": (4, "f", True),
    "double": (8, "f", True), "size_t": (8, "i", False), "ssize_t": (8, "i", True), "intptr_t": (8, "i", True),
    "uintptr_t": (8, "i", False), "ptrdiff_t": (8, "i", True), "wchar_t": (4, "i", True),
    "int8_t": (1, "i", True), "uint8_t": (1, "i", False), "int16_t": (2, "i", True), "uint16_t": (2, "i", False),
    "int32_t": (4, "i", True), "uint32_t": (4, "i", False), "int64_t": (8, "i", True), "uint64_t": (8, "i", False),
    "Uint8": (1, "i", False), "Sint8": (1, "i", True), "Uint16": (2, "i", False), "Sint16": (2, "i", True),
    "Uint32": (4, "i", False), "Sint32": (4, "i", True), "Uint64": (8, "i", False), "Sint64": (8, "i", True),
    "va_list": (8, "p", False), "time_t": (8, "i", True), "off_t": (8, "i", True), "FILE": (0, "o", False),
}
_SIGNED_WORDS = {"signed", "unsigned"}


@dataclass
class CType:
    """Tipo resolvido: kind 'void' | 'int' | 'float' | 'ptr' | 'struct' | 'unknown'."""
    kind: str
    size: int = 0
    align: int = 1
    signed: bool = False
    name: str = ""
    fields: list = field(default_factory=list)   # struct/union: [(offset, CType)]
    union: bool = False


@dataclass
class Param:
    text: str      # tipo como escrito
    name: str


@dataclass
class Proto:
    ret: str
    name: str
    params: list[Param]
    variadic: bool
    inline: bool = False   # static inline no header: nao existe simbolo para chamar do asm


def strip_comments(code: str) -> str:
    return _COMMENT.sub(" ", code)


def _split_top(text: str, sep: str = ",") -> list[str]:
    parts, depth, cur = [], 0, []
    for ch in text:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    parts.append("".join(cur))
    return [p.strip() for p in parts if p.strip()]


def parse_proto(code: str) -> Proto | None:
    """'SDL_Window * SDL_CreateWindow(const char *title, int w, ...);' -> Proto."""
    code = strip_comments(code)
    code = re.sub(r"^\s*#.*$", "", code, flags=re.M)
    code = re.split(r"[;{]", code, maxsplit=1)[0]   # so o prototipo (funcao inline traz o corpo)
    code = " ".join(code.split())
    code = re.sub(r"\b(SDL_ACQUIRE|SDL_RELEASE|SDL_TRY_ACQUIRE|SDL_ACQUIRE_SHARED|SDL_RELEASE_SHARED|"
                  r"SDL_TRY_ACQUIRE_SHARED|SDL_RELEASE_GENERIC|SDL_ALLOC_SIZE|SDL_ALLOC_SIZE2|"
                  r"SDL_PRINTF_VARARG_FUNC|SDL_PRINTF_VARARG_FUNCV|SDL_WPRINTF_VARARG_FUNC|SDL_SCANF_VARARG_FUNC|"
                  r"SDL_SCANF_VARARG_FUNCV|SDL_WPRINTF_VARARG_FUNCV|SDL_DEPRECATED|__attribute__)\s*\((?:[^()]|\([^()]*\))*\)",
                  " ", code)
    m = re.match(r"^(?P<ret>.*?)\b(?P<name>[A-Za-z_]\w*)\s*\((?P<params>.*)\)\s*;?\s*$", code)
    if not m or not m.group("ret").strip():
        return None
    ret = m.group("ret").strip()
    inline = bool(re.search(r"\b(SDL_FORCE_INLINE|static|inline|__inline|FORCEINLINE)\b", ret))
    ret = re.sub(r"\b(SDL_FORCE_INLINE|static|inline|__inline|FORCEINLINE|extern|SDL_DECLSPEC|SDLCALL|WINAPI|"
                 r"WINUSERAPI|WINBASEAPI|APIENTRY)\b", " ", ret)
    ret = " ".join(ret.split())
    params: list[Param] = []
    variadic = False
    for i, p in enumerate(_split_top(m.group("params"))):
        if p == "void":
            continue
        if p == "...":
            variadic = True
            continue
        fm = re.match(r"^(.*)\(\s*\w*\s*\*\s*([A-Za-z_]\w*)\s*\)\s*\((.*)\)$", p)
        if fm:   # ponteiro para funcao declarado no parametro
            params.append(Param(p, fm.group(2)))
            continue
        am = re.match(r"^(.*?)([A-Za-z_]\w*)\s*(\[[^\]]*\])+$", p)
        if am:   # array no parametro = ponteiro
            params.append(Param(am.group(1).strip() + " *", am.group(2)))
            continue
        nm = re.match(r"^(.*?[\s*])([A-Za-z_]\w*)$", p)
        if nm and nm.group(1).strip() and nm.group(1).strip() not in ("const", "unsigned", "signed"):
            params.append(Param(nm.group(1).strip(), nm.group(2)))
        else:
            params.append(Param(p, f"arg{i + 1}"))
    return Proto(ret, m.group("name"), params, variadic, inline)


class TypeDB:
    """Typedefs, structs e unions lidos dos blocos de sintaxe da propria documentacao."""

    def __init__(self, scalars: dict | None = None):
        self.scalars = dict(_SCALARS, **(scalars or {}))
        self.alias: dict[str, str] = {}            # typedef nome -> texto do tipo
        self.records: dict[str, tuple[bool, str]] = {}   # struct/union nome -> (union?, corpo)
        self.funcptrs: set[str] = set()
        self.enums: set[str] = set()
        self._cache: dict[str, CType] = {}

    # ---- leitura
    def add_code(self, code: str) -> None:
        code = strip_comments(code)
        code = re.sub(r"^\s*#.*?(?<!\\)$", "", code, flags=re.M)
        i = 0
        while True:
            m = re.search(r"\btypedef\b|\b(struct|union)\s+([A-Za-z_]\w*)\s*\{", code[i:])
            if not m:
                break
            start = i + m.start()
            if m.group(0) == "typedef":
                end = self._stmt_end(code, start)
                self._typedef(code[start + 7:end].strip())
            else:
                end = self._stmt_end(code, start)
                self._record(code[start:end].strip(), None)
            i = end + 1

    @staticmethod
    def _stmt_end(code: str, start: int) -> int:
        depth = 0
        for j in range(start, len(code)):
            ch = code[j]
            if ch in "{(":
                depth += 1
            elif ch in "})":
                depth -= 1
            elif ch == ";" and depth == 0:
                return j
        return len(code)

    def _typedef(self, body: str) -> None:
        body = " ".join(body.split())
        m = re.match(r"^(struct|union|enum)\s*([A-Za-z_]\w*)?\s*\{(.*)\}\s*(.*)$", body)
        if m:
            kind, tag, inner, names = m.groups()
            for nm in _split_top(names):
                nm = nm.strip()
                ptr = nm.count("*")
                nm = nm.replace("*", "").strip()
                if not re.match(r"^[A-Za-z_]\w*$", nm):
                    continue
                if kind == "enum":
                    self.enums.add(nm)
                    self.alias[nm] = "int" if not ptr else "void *"
                else:
                    key = tag or nm
                    self.records[key] = (kind == "union", inner)
                    self.alias[nm] = f"{kind} {key}" + (" *" if ptr else "")
            if kind == "enum" and tag:
                self.enums.add(tag)
            return
        fm = re.match(r"^.*\(\s*(?:\w+\s+)*\*\s*([A-Za-z_]\w*)\s*\)\s*\(.*\)$", body)
        if fm:
            self.funcptrs.add(fm.group(1))
            self.alias[fm.group(1)] = "void *"
            return
        am = re.match(r"^(.*?)([A-Za-z_]\w*)\s*\[\s*(\w*)\s*\]$", body)
        if am:   # typedef de array (ex.: va_list, GUID data): passa como ponteiro
            self.alias[am.group(2)] = am.group(1).strip() + " *"
            return
        nm = re.match(r"^(.*?)([A-Za-z_]\w*)$", body)
        if nm and nm.group(1).strip():
            self.alias.setdefault(nm.group(2), nm.group(1).strip())

    def _record(self, text: str, _name) -> None:
        m = re.match(r"^(struct|union)\s+([A-Za-z_]\w*)\s*\{(.*)\}", " ".join(text.split()))
        if m:
            self.records.setdefault(m.group(2), (m.group(1) == "union", m.group(3)))

    # ---- resolucao
    def resolve(self, text: str, depth: int = 0) -> CType:
        key = " ".join(text.split())
        if key in self._cache:
            return self._cache[key]
        t = self._resolve(key, depth)
        self._cache[key] = t
        return t

    def _resolve(self, text: str, depth: int) -> CType:
        if "(" in text:   # ponteiro para funcao escrito por extenso
            return CType("ptr", 8, 8, name=text)
        t = text.replace("*", " * ")
        words = [w for w in t.split() if w not in _DECOR or w in ("struct", "union", "enum")]
        record_kw = None
        if words and words[0] in ("struct", "union", "enum"):
            record_kw = words.pop(0)
        if "*" in words:
            return CType("ptr", 8, 8, name=text)
        base = " ".join(w for w in words if w not in ("const", "volatile", "restrict"))
        if record_kw == "enum":
            return CType("int", 4, 4, True, base)
        if record_kw in ("struct", "union"):
            return self._record_type(base, depth)
        if base in self.scalars:
            size, cls, signed = self.scalars[base]
            if cls == "v":
                return CType("void", name=base)
            if cls == "f":
                return CType("float", size, size, True, base)
            if cls == "p":
                return CType("ptr", 8, 8, name=base)
            if cls == "o":
                return CType("unknown", name=base)
            return CType("int", size, size, signed, base)
        norm = " ".join(w for w in base.split() if w != "int") if base not in ("int",) else base
        if base.startswith(("unsigned", "signed")) or norm in self.scalars:
            sz, cls, signed = self.scalars.get(norm, self.scalars.get("unsigned" if "unsigned" in base else "int"))
            if "unsigned" in base:
                signed = False
            return CType("int", sz, sz, signed, base)
        if base in self.alias and depth < 12:
            r = self.resolve(self.alias[base], depth + 1)
            if r.kind != "unknown":
                return CType(r.kind, r.size, r.align, r.signed, base, r.fields, r.union)
            return r
        if base in self.records:
            return self._record_type(base, depth)
        return CType("unknown", name=base)

    def _record_type(self, tag: str, depth: int) -> CType:
        if tag not in self.records or depth > 12:
            return CType("unknown", name=tag)   # opaco: so existe por ponteiro
        union, body = self.records[tag]
        fields: list = []
        off = size = 0
        align = 1
        for decl in _split_top(body, ";"):
            decl = decl.strip()
            if not decl:
                continue
            m = re.match(r"^((?:struct|union)\s*\w*\s*\{.*\})\s*(.*)$", decl)
            if m:   # struct/union anonimo aninhado
                inner_kind = "union" if m.group(1).startswith("union") else "struct"
                key = f"__anon_{tag}_{len(fields)}"
                im = re.match(r"^(?:struct|union)\s*\w*\s*\{(.*)\}$", m.group(1))
                self.records[key] = (inner_kind == "union", im.group(1) if im else "")
                decl = f"{inner_kind} {key} {m.group(2) or key}"
            for one in self._declarators(decl):
                ftext, count = one
                ft = self.resolve(ftext, depth + 1)
                if ft.kind in ("unknown", "void") or ft.size <= 0:
                    return CType("unknown", name=tag)
                total = ft.size * count
                if union:
                    fields.append((0, ft))
                    size = max(size, total)
                else:
                    off = (off + ft.align - 1) // ft.align * ft.align
                    for k in range(count):
                        fields.append((off + k * ft.size, ft))
                    off += total
                align = max(align, ft.align)
        if not union:
            size = off
        size = (size + align - 1) // align * align
        return CType("struct", size, align, name=tag, fields=fields, union=union)

    @staticmethod
    def _declarators(decl: str) -> list[tuple[str, int]]:
        """'int x, *y, z[4]' -> [('int', 1), ('int *', 1), ('int', 4)]; bitfields contam como o tipo."""
        decl = re.sub(r":\s*\d+", "", decl)
        fm = re.match(r"^(.*)\(\s*\w*\s*\*\s*\w+\s*\)\s*\(.*\)$", decl)
        if fm:
            return [("void *", 1)]
        m = re.match(r"^(.*?)([A-Za-z_]\w*(?:\s*\[[^\]]*\])*)\s*((?:,\s*\**\s*[A-Za-z_]\w*(?:\s*\[[^\]]*\])*)*)$", decl)
        if not m:
            return [(decl, 1)]
        base = m.group(1).strip()
        names = [m.group(2)] + [x for x in re.split(r"\s*,\s*", m.group(3)) if x]
        out = []
        stars0 = base.count("*")
        base_clean = base.replace("*", "").strip()
        for i, n in enumerate(names):
            stars = (stars0 if i == 0 else 0) + n.count("*")
            n = n.replace("*", "").strip()
            count = 1
            for dim in re.findall(r"\[\s*([^\]]*)\]", n):
                count *= int(dim, 0) if re.match(r"^(0x[0-9a-fA-F]+|\d+)$", dim.strip()) else 1
            out.append((base_clean + (" *" * stars if stars else ""), count))
        return out


# ------------------------------------------------------------------ NASM

_RESERVED: set[str] | None = None


def nasm_reserved() -> set[str]:
    global _RESERVED
    if _RESERVED is None:
        text = resources.files("asmdbg.docs").joinpath("nasm_reserved.txt").read_text(encoding="utf-8")
        _RESERVED = {l.strip() for l in text.splitlines() if l.strip() and not l.startswith("#")}
    return _RESERVED


def nasm_label(name: str) -> str:
    return "$" + name if name.lower() in nasm_reserved() else name


_GPR = {8: ["rdi", "rsi", "rdx", "rcx", "r8", "r9"], 4: ["edi", "esi", "edx", "ecx", "r8d", "r9d"]}
_W64 = {8: ["rcx", "rdx", "r8", "r9"], 4: ["ecx", "edx", "r8d", "r9d"]}


def _res(size: int) -> str:
    return {1: "resb 1", 2: "resw 1", 4: "resd 1", 8: "resq 1"}.get(size) or (
        f"resq {size // 8}" if size % 8 == 0 else f"resb {size}")


def _eightbytes(t: CType) -> list[str] | None:
    """Classes SysV de cada eightbyte de uma struct ate 16 bytes ('i' ou 'f'); None = MEMORY."""
    if t.size > 16 or t.size == 0:
        return None
    n = (t.size + 7) // 8
    cls = ["f"] * n
    for off, ft in _flatten(t):
        if off % ft.align:
            return None
        k = off // 8
        if ft.kind != "float":
            cls[k] = "i"
    return cls


def _flatten(t: CType, base: int = 0) -> list[tuple[int, CType]]:
    out = []
    for off, ft in t.fields:
        if ft.kind == "struct":
            out += _flatten(ft, base + off)
        else:
            out.append((base + off, ft))
    return out


class GenError(ValueError):
    pass


@dataclass
class _Arg:
    label: str
    t: CType
    size: int     # bytes reservados em .bss


def _labels(proto: Proto, db: TypeDB) -> tuple[list[_Arg], CType, str]:
    used: set[str] = set()
    args = []
    for p in proto.params:
        t = db.resolve(p.text)
        if t.kind in ("unknown", "void"):
            raise GenError(f"{proto.name}: tipo desconhecido '{p.text}' no parametro {p.name}")
        lab = nasm_label(p.name)
        used.add(p.name.lower())
        args.append(_Arg(lab, t, t.size))
    ret = db.resolve(proto.ret)
    if ret.kind == "unknown":
        raise GenError(f"{proto.name}: tipo de retorno desconhecido '{proto.ret}'")
    rname = "result"
    while rname in used:
        rname += "_"
    return args, ret, nasm_label(rname)


def _load_int(reg64: str, a: _Arg, off: int = 0, size: int | None = None) -> str:
    size = size if size is not None else a.t.size
    mem = f"[{a.label}{'+' + str(off) if off else ''}]"
    r32 = {"rdi": "edi", "rsi": "esi", "rdx": "edx", "rcx": "ecx", "r8": "r8d", "r9": "r9d", "rax": "eax"}[reg64]
    if size == 8:
        return f"mov {reg64}, {mem}"
    if size == 4:
        return f"mov {r32}, {mem}"
    ext = "movsx" if a.t.signed and a.t.kind == "int" else "movzx"
    return f"{ext} {r32}, {'word' if size == 2 else 'byte'} {mem}"


def nasm_sysv(proto: Proto, db: TypeDB) -> str:
    if proto.inline:
        raise GenError(f"{proto.name}: funcao inline do header (sem simbolo para o call)")
    args, ret, rlabel = _labels(proto, db)
    gpr = list(_GPR[8])
    xmm = [f"xmm{i}" for i in range(8)]
    body: list[str] = []
    bss: list[tuple[str, int]] = []
    stack: list[tuple[_Arg, int]] = []      # (arg, offset) de cada qword na pilha, em ordem
    ret_mem = ret.kind == "struct" and _eightbytes(ret) is None
    if ret_mem:
        gpr.pop(0)
        body.append(f"lea rdi, [{rlabel}]")
    sse_used = 0
    for a in args:
        t = a.t
        if t.kind in ("int", "ptr"):
            if gpr:
                body.append(_load_int(gpr.pop(0), a))
            else:
                stack.append((a, 0))
        elif t.kind == "float":
            if xmm:
                r = xmm.pop(0)
                sse_used += 1
                body.append(f"{'movss' if t.size == 4 else 'movsd'} {r}, [{a.label}]")
            else:
                stack.append((a, 0))
        elif t.kind == "struct":
            a.size = (t.size + 7) // 8 * 8
            cls = _eightbytes(t)
            if cls is not None and cls.count("i") <= len(gpr) and cls.count("f") <= len(xmm):
                for k, c in enumerate(cls):
                    mem = f"[{a.label}{'+' + str(k * 8) if k else ''}]"
                    if c == "i":
                        body.append(f"mov {gpr.pop(0)}, {mem}")
                    else:
                        sse_used += 1
                        body.append(f"movq {xmm.pop(0)}, {mem}")
            else:
                for k in range(a.size // 8):
                    stack.append((a, k * 8))
        else:
            raise GenError(f"{proto.name}: tipo nao suportado {t.kind}")
        bss.append((a.label, a.size))
    pre: list[str] = []
    post: list[str] = []
    if stack:
        slots = len(stack)
        if slots % 2:
            pre.append("sub rsp, 8")
        for a, off in reversed(stack):
            if a.t.kind != "struct" and a.t.size < 8:   # escalar menor que 8: via rax
                pre += [_load_int("rax", a), "push rax"]
            else:
                pre.append(f"push qword [{a.label}{'+' + str(off) if off else ''}]")
        post.append(f"add rsp, {(slots + slots % 2) * 8}")
    if proto.variadic:
        body.append(f"mov eax, {sse_used}" if sse_used else "xor eax, eax")
    lines = pre + body + [f"call {proto.name} wrt ..plt"] + post
    rsize = 0
    if ret.kind == "int" or ret.kind == "ptr":
        rsize = ret.size
        reg = {8: "rax", 4: "eax", 2: "ax", 1: "al"}[ret.size]
        lines.append(f"mov [{rlabel}], {reg}")
    elif ret.kind == "float":
        rsize = ret.size
        lines.append(f"{'movss' if ret.size == 4 else 'movsd'} [{rlabel}], xmm0")
    elif ret.kind == "struct":
        rsize = (ret.size + 7) // 8 * 8
        cls = _eightbytes(ret)
        if cls is not None:
            gi, xi = iter(["rax", "rdx"]), iter(["xmm0", "xmm1"])
            for k, c in enumerate(cls):
                mem = f"[{rlabel}{'+' + str(k * 8) if k else ''}]"
                lines.append(f"mov {mem}, {next(gi)}" if c == "i" else f"movq {mem}, {next(xi)}")
    if rsize:
        bss.append((rlabel, rsize))
    return _assemble_text(proto.name, bss, lines)


def nasm_win64(proto: Proto, db: TypeDB) -> str:
    if proto.inline:
        raise GenError(f"{proto.name}: funcao inline do header (sem simbolo para o call)")
    args, ret, rlabel = _labels(proto, db)
    lines: list[str] = []
    bss: list[tuple[str, int]] = []
    hidden = ret.kind == "struct" and ret.size not in (1, 2, 4, 8)
    slots: list[tuple[str, str]] = []   # por posicao: ('reg', instrucao) ou ('stack', fonte)
    pos = 0
    loads: list[str] = []
    stack_src: list[str] = []
    if hidden:
        loads.append(f"lea rcx, [{rlabel}]")
        pos = 1
    for a in args:
        t = a.t
        if t.kind == "struct" and t.size not in (1, 2, 4, 8):
            # copia temporaria: o chamador passa o endereco dela
            a.size = (t.size + 7) // 8 * 8
            src = ("lea", a)
        else:
            if t.kind == "struct":
                a.size = max(a.size, t.size)
            src = ("val", a)
        if pos < 4:
            if src[0] == "lea":
                loads.append(f"lea {_W64[8][pos]}, [{a.label}]")
            elif t.kind == "float":
                loads.append(f"{'movss' if t.size == 4 else 'movsd'} xmm{pos}, [{a.label}]")
            elif t.kind == "struct":
                reg = {8: _W64[8][pos], 4: _W64[4][pos]}.get(t.size)
                if reg:
                    loads.append(f"mov {reg}, [{a.label}]")
                else:
                    r32 = _W64[4][pos]
                    loads.append(f"movzx {r32}, {'word' if t.size == 2 else 'byte'} [{a.label}]")
            else:
                loads.append(_w64_int(_W64[8][pos], a))
        else:
            stack_src.append(("lea" if src[0] == "lea" else "val", a))
        bss.append((a.label, a.size))
        pos += 1
    nstack = len(stack_src)
    frame = 32 + nstack * 8
    frame = (frame + 15) // 16 * 16
    pre = [f"sub rsp, {frame}"]
    for k, (kind, a) in enumerate(stack_src):
        dst = f"[rsp+{32 + k * 8}]"
        if kind == "lea":
            pre += [f"lea rax, [{a.label}]", f"mov {dst}, rax"]
        elif a.t.kind == "float":
            pre += [f"{'movss' if a.t.size == 4 else 'movsd'} xmm4, [{a.label}]",
                    f"{'movss' if a.t.size == 4 else 'movsd'} {dst}, xmm4"]
        elif a.t.size < 8:   # inteiro/struct menor que 8: carrega so o tamanho dele, grava o qword
            pre += [_w64_int("rax", a), f"mov {dst}, rax"]
        else:
            pre += [f"mov rax, [{a.label}]", f"mov {dst}, rax"]
    if proto.variadic:
        # variadica no Win64: float tambem vai no registrador inteiro correspondente
        for k, a in enumerate(args[:4 - (1 if hidden else 0)]):
            if a.t.kind == "float":
                p = k + (1 if hidden else 0)
                loads.append(f"movq {_W64[8][p]}, xmm{p}")
    lines = pre + loads + [f"call [rel __imp_{proto.name}]", f"add rsp, {frame}"]
    rsize = 0
    if ret.kind in ("int", "ptr") or (ret.kind == "struct" and ret.size in (1, 2, 4, 8)):
        rsize = ret.size
        lines.append(f"mov [{rlabel}], {({8: 'rax', 4: 'eax', 2: 'ax', 1: 'al'})[ret.size]}")
    elif ret.kind == "float":
        rsize = ret.size
        lines.append(f"{'movss' if ret.size == 4 else 'movsd'} [{rlabel}], xmm0")
    elif hidden:
        rsize = (ret.size + 7) // 8 * 8
    if rsize:
        bss.append((rlabel, rsize))
    return _assemble_text(proto.name, bss, lines, extern=f"__imp_{proto.name}")


def _w64_int(reg64: str, a: _Arg) -> str:
    size = a.t.size
    r32 = {"rcx": "ecx", "rdx": "edx", "r8": "r8d", "r9": "r9d", "rax": "eax"}[reg64]
    if size == 8:
        return f"mov {reg64}, [{a.label}]"
    if size == 4:
        return f"mov {r32}, [{a.label}]"
    ext = "movsx" if a.t.signed else "movzx"
    return f"{ext} {r32}, {'word' if size == 2 else 'byte'} [{a.label}]"


def _assemble_text(name: str, bss: list[tuple[str, int]], lines: list[str], extern: str | None = None) -> str:
    out = ["default rel", f"extern {extern or name}", ""]
    if bss:
        w = max(len(l) for l, _ in bss) + 2
        out.append("section .bss")
        for lab, size in bss:
            out.append(f"{(lab + ':').ljust(w)}{_res(size)}")
        out.append("")
    out.append("section .text")
    out += ["    " + l for l in lines]
    return "\n".join(out)


# ------------------------------------------------------------------ notas dos exemplos

def _sp(x: str, f: str = "", l: str | None = None) -> dict:
    d = {"x": x, "f": f}
    if l:
        d["l"] = l
    return d


def sysv_notes(text: str) -> list[list[dict]]:
    """Notas do exemplo NASM System V: o que pode ser omitido em certos casos e o que parece
    opcional mas nao e. Cada nota e uma lista de spans (texto em ingles, como o resto da doc)."""
    notes: list[list[dict]] = []
    if "wrt ..plt" in text:
        notes.append([
            _sp("wrt ..plt", "c"), _sp(" makes the call go through the PLT (relocation "), _sp("R_X86_64_PLT32", "c"),
            _sp("). It is required in a PIE executable (the default of gcc/clang on current distributions) and in "
                "shared libraries. If the program is linked with "), _sp("-no-pie", "c"), _sp(", a plain "),
            _sp("call " + _call_target(text), "c"),
            _sp(" also works: the linker creates the PLT entry by itself. See NASM "),
            _sp("9.10.3", "", "nasm/9.10#section-9.10.3"), _sp(".")])
    if text.startswith("default rel"):
        notes.append([
            _sp("default rel", "c"), _sp(" makes "), _sp("[label]", "c"),
            _sp(" RIP-relative. Without it the address is an absolute 32-bit value, which only links with "),
            _sp("-no-pie", "c"), _sp(" (in a PIE the linker rejects it); writing "), _sp("[rel label]", "c"),
            _sp(" on each operand is the same thing (NASM 3 warns, "), _sp("implicit-abs-deprecated", "c"),
            _sp(", when neither is written). See NASM "), _sp("8.2", "", "nasm/8.2"), _sp(".")])
    if re.search(r"\bmov[sz]x\b", text):
        notes.append([
            _sp("movzx", "c"), _sp("/"), _sp("movsx", "c"),
            _sp(" widen 8- and 16-bit arguments (bool, Uint8, Sint16...) to 32 bits. The ABI text does not "
                "require the upper bits, but clang-compiled code relies on them, so a plain 8/16-bit "),
            _sp("mov", "c"), _sp(" may work with one build of the library and fail with another: keep the extension.")])
    if re.search(r"^\s*(xor eax, eax|mov eax, \d+)\s*$", text, re.M):
        notes.append([
            _sp("al", "c"), _sp(" = number of vector registers used is part of the variadic call (the callee may use "
                                "it to decide whether to save xmm0-7). It is not optional, even when no "),
            _sp("...", "c"), _sp(" argument is passed.")])
    notes.append([
        _sp("The block assumes rsp is a multiple of 16 before it, so it is aligned at the "), _sp("call", "c"),
        _sp(" (the "), _sp("sub rsp, 8", "c"),
        _sp(" before an odd number of pushed arguments keeps it that way). At a function's entry rsp is 8 mod 16: "
            "one push or "), _sp("sub rsp, 8", "c"), _sp(" in the prologue fixes it.")])
    if "section .bss" in text:
        notes.append([
            _sp("The "), _sp(".bss", "c"),
            _sp(" labels only stand for the arguments and the result; in a real program the values can come "
                "from any register, memory or immediate of the right size.")])
    return notes


def _call_target(text: str) -> str:
    m = re.search(r"call (\S+)", text)
    return m.group(1) if m else "func"


def c_call(proto: Proto) -> str:
    """Chamada em C montada do prototipo: argumentos com o nome dos parametros."""
    args = ", ".join(p.name for p in proto.params)
    call = f"{proto.name}({args});"
    ret = " ".join(proto.ret.split())
    if ret == "void":
        return call
    names = {p.name for p in proto.params}
    rname = "result"
    while rname in names:
        rname += "_"
    sep = "" if ret.endswith("*") else " "
    return f"{ret}{sep}{rname} = {call}"
