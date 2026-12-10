"""E4: navegacao no codigo do projeto - ir para a definicao e achar os usos.

Fontes da verdade: as tabelas de simbolos do analisador (labels, labels locais ``.x`` com o nome
completo ``Funcao.x``, equ, struc e campos, global/extern, com o arquivo/linha de origem depois do
%include), as diretivas do pre-processador (%define, %macro, %assign) e, para C, uma leitura de texto
dos .c/.h do projeto (definicao de funcao, #define, struct/union/enum/typedef). Os usos sao uma
busca de texto com fronteira de palavra, sem comentarios; label local so dentro da funcao dele.
"""

from __future__ import annotations

import os
import re
from dataclasses import dataclass, field
from pathlib import Path

DEF_DIRECTIVES = {"define", "xdefine", "idefine", "ixdefine", "assign", "iassign", "defstr", "deftok"}
ASM_EXT = (".asm", ".nasm", ".inc", ".mac", ".s")
C_EXT = (".c", ".h")
WORD_CHARS = r"[\w.$@?#]"


@dataclass
class Def:
    name: str
    kind: str          # label | local | equ | data | struc | field | macro | define | function | type | extern
    file: str
    line: int
    col: int = 0
    scope: str = ""    # global | local | extern

    def as_dict(self) -> dict:
        return {"name": self.name, "kind": self.kind, "file": self.file, "line": self.line, "col": self.col,
                "scope": self.scope}


def _norm(p) -> str:
    return os.path.normcase(str(Path(p).resolve()))


@dataclass
class NavIndex:
    defs: dict[str, list[Def]] = field(default_factory=dict)        # nome -> definicoes (asm, macro, C)
    labels: dict[str, list[tuple[int, str]]] = field(default_factory=dict)  # arquivo -> [(linha, label nao local)]
    externs: dict[str, list[Def]] = field(default_factory=dict)
    files: list[str] = field(default_factory=list)                 # arquivos do projeto (busca de usos)
    ci_names: dict[str, str] = field(default_factory=dict)          # nome minusculo -> nome (%idefine, %imacro)

    def add(self, d: Def) -> None:
        lst = self.defs.setdefault(d.name, [])
        if not any(x.file == d.file and x.line == d.line and x.kind == d.kind for x in lst):
            lst.append(d)

    def enclosing_label(self, file: str, line: int) -> str | None:
        best = None
        for ln, name in self.labels.get(_norm(file), []):
            if ln <= line:
                best = name
            else:
                break
        return best

    def function_range(self, file: str, line: int) -> tuple[int, int]:
        """Linhas [inicio, fim) do label nao local que contem a linha (escopo de label local)."""
        lst = self.labels.get(_norm(file), [])
        start, end = 1, 10 ** 9
        for ln, _ in lst:
            if ln <= line:
                start = ln
            else:
                end = ln
                break
        return start, end


def _c_defs(index: NavIndex, files: list[str]) -> None:
    """Definicoes em C por texto: funcao (linha sem ';' com o nome seguido de '('), #define e tipos."""
    func = re.compile(r"^(?!\s*(?:return|if|while|for|switch|else|case|do)\b)[A-Za-z_][\w\s\*]*?\b([A-Za-z_]\w*)\s*\(([^;]*)$")
    define = re.compile(r"^\s*#\s*define\s+([A-Za-z_]\w*)")
    tagged = re.compile(r"^\s*(?:typedef\s+)?(?:struct|union|enum)\s+([A-Za-z_]\w*)\s*(?:\{|$)")
    closing = re.compile(r"^\s*\}\s*([A-Za-z_]\w*)\s*;")
    simple_td = re.compile(r"^\s*typedef\b[^;{]*?\b([A-Za-z_]\w*)\s*;")
    for f in files:
        if not f.lower().endswith(C_EXT):
            continue
        try:
            lines = Path(f).read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            continue
        depth = 0
        for n, raw in enumerate(lines, 1):
            code = re.sub(r"//.*$", "", raw)
            m = define.match(code)
            if m:
                index.add(Def(m.group(1), "define", f, n, code.find(m.group(1))))
            elif depth == 0 and (m := func.match(code)) and "=" not in code.split("(")[0]:
                # definicao: a proxima linha nao vazia (ou esta) abre o corpo
                rest = code[m.end(1):] + "\n" + "\n".join(lines[n:n + 3])
                if re.match(r"\s*\([^;]*\)\s*(?:__attribute__\s*\(\(.*?\)\)\s*)?\{", rest, re.S):
                    index.add(Def(m.group(1), "function", f, n, code.find(m.group(1)), "global"))
            for rx in (tagged, closing, simple_td):
                mm = rx.match(code)
                if mm and depth <= (1 if rx is closing else 0):
                    index.add(Def(mm.group(1), "type", f, n, code.find(mm.group(1))))
            depth += code.count("{") - code.count("}")
            depth = max(depth, 0)


def build_index(config, tables, extra_files: list[str] | None = None) -> NavIndex:
    index = NavIndex()
    files: list[str] = []
    seen: set[str] = set()

    def add_file(p) -> None:
        k = _norm(p)
        if k not in seen and Path(p).is_file():
            seen.add(k)
            files.append(str(Path(p).resolve()))

    field_names = {f"{st.name}.{fl.name}" for t in tables for st in t.strucs.values() for fl in st.fields.values()}
    for t in tables:
        scan = t.parsed.pp.scan
        for f in scan.files:
            add_file(f)
        for s in t.symbols.values():
            if s.special or s.name in field_names:     # campo de struc: vem como Def "field" abaixo
                continue
            f = str(Path(s.site.file).resolve())
            kind = "local" if s.local else ("equ" if s.kind == "equ" else "data" if s.is_data else s.kind)
            if s.kind == "extern":
                continue
            index.add(Def(s.name, kind, f, s.site.line, 0, s.scope))
            if s.kind == "label" and not s.local:
                index.labels.setdefault(_norm(f), []).append((s.site.line, s.name))
        for name, pos in t.externs.items():
            index.externs.setdefault(name, []).append(Def(name, "extern", str(Path(pos.file).resolve()), pos.line, 0, "extern"))
        for st in t.strucs.values():
            index.add(Def(st.name, "struc", str(Path(st.site.file).resolve()), st.site.line))
            for fl in st.fields.values():
                index.add(Def(f"{st.name}.{fl.name}", "field", str(Path(fl.site.file).resolve()), fl.site.line))
        for d in scan.directives:
            if d.name in DEF_DIRECTIVES and d.args.strip():
                name = re.split(r"[\s(]", d.args.strip(), maxsplit=1)[0]
                index.add(Def(name, "define", str(Path(d.pos.file).resolve()), d.pos.line))
                if d.name.startswith("i"):
                    index.ci_names[name.lower()] = name
        for m in scan.macros:
            index.add(Def(m.name, "macro", str(Path(m.pos.file).resolve()), m.pos.line))
    for lst in index.labels.values():
        lst.sort()
    c_files: list[str] = []
    if config is not None:
        for c in config.c_sources:
            add_file(c)
            c_files.append(str(Path(c).resolve()))
        root = Path(config.root)
        # headers do proprio projeto (fora de external/ e das pastas de build)
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in {".git", ".idea", "external", "build", "out", ".venv", "__pycache__",
                                                             ".asmdbg"} and not d.startswith("cmake-build")]
            for fn in filenames:
                if fn.lower().endswith(".h"):
                    add_file(Path(dirpath) / fn)
                    c_files.append(str((Path(dirpath) / fn).resolve()))
    for f in extra_files or []:
        add_file(f)
    _c_defs(index, [f for f in files if f.lower().endswith(C_EXT)])
    index.files = files
    for name, lst in index.defs.items():
        # posicao da coluna: primeira ocorrencia do nome na linha (para selecionar)
        for d in lst:
            if d.col:
                continue
            try:
                text = _line(d.file, d.line)
            except OSError:
                continue
            short = d.name.rsplit(".", 1)[-1] if d.kind in ("local", "field") else d.name
            i = _find_word(text, "." + short if d.kind in ("local", "field") else short)
            d.col = max(i, 0)
    return index


_LINE_CACHE: dict[str, tuple[float, list[str]]] = {}


def _lines(path: str) -> list[str]:
    st = os.stat(path).st_mtime
    hit = _LINE_CACHE.get(path)
    if hit and hit[0] == st:
        return hit[1]
    lines = Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    _LINE_CACHE[path] = (st, lines)
    return lines


def _line(path: str, n: int) -> str:
    lines = _lines(path)
    return lines[n - 1] if 0 < n <= len(lines) else ""


def _find_word(text: str, word: str) -> int:
    m = re.search(r"(?<![\w.$@?])" + re.escape(word) + r"(?![\w$@?])", text)
    return m.start() if m else -1


def _strip_comment(text: str, asm: bool) -> str:
    """Tira o comentario (';' no asm, '//' no C) sem cortar dentro de string."""
    out, q = [], None
    i = 0
    while i < len(text):
        c = text[i]
        if q:
            if c == q:
                q = None
        elif c in "\"'`":
            q = c
        elif asm and c == ";":
            break
        elif not asm and text.startswith("//", i):
            break
        out.append(c)
        i += 1
    return "".join(out)


def _candidates(index: NavIndex, file: str, line: int, word: str) -> list[str]:
    """Nomes a procurar, do mais especifico ao mais geral."""
    out: list[str] = []
    w = word.lstrip("%")
    if w.startswith(".") and not w.startswith(".."):
        enc = index.enclosing_label(file, line)
        if enc:
            out.append(enc + w)
        out.append(w)
    else:
        out.append(w)
        if "." in w.strip("."):
            head, _, tail = w.partition(".")
            out += [w, head, tail.rsplit(".", 1)[-1]]
    if w.lower() in index.ci_names:
        out.append(index.ci_names[w.lower()])
    return list(dict.fromkeys(x for x in out if x))


_PRIORITY = {"label": 0, "data": 0, "local": 0, "function": 0, "equ": 1, "struc": 1, "field": 1, "macro": 2, "define": 2,
             "type": 3, "common": 1}


def definition(index: NavIndex, file: str, line: int, word: str) -> dict:
    fn = _norm(file)
    in_c = file.lower().endswith(C_EXT)
    for name in _candidates(index, file, line, word):
        defs = index.defs.get(name, [])
        if in_c:   # no C so valem definicoes em C (as macros do NASM nao existem para o compilador C)
            defs = [d for d in defs if d.file.lower().endswith(C_EXT)]
        if not defs:
            continue
        # mesmo arquivo primeiro (label local/estatico), depois os globais, depois o resto
        def rank(d: Def):
            same = _norm(d.file) == fn
            return (0 if same else 1 if d.scope == "global" else 2, _PRIORITY.get(d.kind, 5), d.file, d.line)
        defs = sorted(defs, key=rank)
        return {"word": name, "defs": [d.as_dict() for d in defs], "external": False}
    base = word.lstrip("%")
    ext = index.externs.get(base, [])
    return {"word": base, "defs": [], "external": bool(ext), "externs": [d.as_dict() for d in ext]}


def references(index: NavIndex, file: str, line: int, word: str, limit: int = 2000) -> dict:
    """Usos do simbolo (inclui a definicao, marcada). Label local: so na funcao dele, no mesmo arquivo."""
    w = word.lstrip("%")
    local = w.startswith(".") and not w.startswith("..")
    res = definition(index, file, line, word)
    full = res["word"]
    def_sites = {(_norm(d["file"]), d["line"]) for d in res["defs"]}
    hits: list[dict] = []
    if local:
        enc = full[: -len(w)] if full.endswith(w) and full != w else None
        start, end = index.function_range(file, line)
        pats = [re.compile(r"(?<![\w.$@?])" + re.escape(w) + r"(?![\w$@?])")]
        if enc:
            pats.append(re.compile(r"(?<![\w.$@?])" + re.escape(enc + w) + r"(?![\w$@?])"))
        targets = [(str(Path(file).resolve()), start, end)]
    else:
        names = {full}
        if "." in full and not full.startswith("."):
            names.add(full)
        flags = re.IGNORECASE if w.lower() in index.ci_names else 0
        pats = [re.compile(r"(?<![\w.$@?#])" + re.escape(n) + r"(?![\w$@?])", flags) for n in names]
        targets = [(f, 1, 10 ** 9) for f in index.files]
        # campo de struc: os usos aparecem como Struc.campo
    for f, start, end in targets:
        try:
            lines = _lines(f)
        except OSError:
            continue
        asm = f.lower().endswith(ASM_EXT)
        for n, raw in enumerate(lines, 1):
            if n < start or n >= end:
                continue
            code = _strip_comment(raw, asm)
            for p in pats:
                m = p.search(code)
                if m:
                    hits.append({"file": f, "line": n, "col": m.start(), "length": m.end() - m.start(), "text": raw.strip(),
                                 "definition": (_norm(f), n) in def_sites})
                    break
            if len(hits) >= limit:
                return {"word": full, "hits": hits, "truncated": True}
    return {"word": full, "hits": hits, "truncated": False}
