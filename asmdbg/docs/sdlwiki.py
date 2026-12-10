"""Importador do SDL Wiki (repositorio libsdl-org/sdlwiki, markdown) para SDL3, SDL3_ttf,
SDL3_image e SDL3_mixer.

Paginas de funcao ganham um bloco ``example`` com duas variantes: C (o exemplo oficial da pagina,
quando existe, senao a chamada montada do prototipo) e NASM (chamada minima System V gerada do
prototipo por callgen). A UI mostra uma variante por vez (seletor C/NASM global).
"""

from __future__ import annotations

import re
import zipfile
from pathlib import Path

from asmdbg.docs import callgen
from asmdbg.docs.model import BR, Page, _norm_spans, span

DIRS = {"SDL3": "sdl3", "SDL3_ttf": "sdl3_ttf", "SDL3_image": "sdl3_image", "SDL3_mixer": "sdl3_mixer"}
WIKI = "https://wiki.libsdl.org/"
LICENSE_NOTE = "SDL Wiki, CC-BY 4.0 (code examples: public domain)"
# tipos de outras APIs que aparecem em prototipos (Vulkan, OpenXR, WebGPU): handles de 8 bytes
EXTERNAL_TYPES = {k: (8, "p", False) for k in (
    "VkInstance", "VkSurfaceKHR", "VkPhysicalDevice", "VkDevice", "VkQueue", "VkAllocationCallbacks",
    "XrInstance", "XrSession", "XrSwapchain", "XrSystemId", "PFN_xrGetInstanceProcAddr",
    "PFN_vkGetInstanceProcAddr", "WGPUInstance", "WGPUSurface", "WGPUDevice", "WGPUAdapter")}
EXTERNAL_TYPES["XrResult"] = (4, "i", True)

_KINDS = [("CategoryAPIFunction", "function"), ("CategoryAPIStruct", "struct"), ("CategoryAPIEnum", "enum"),
          ("CategoryAPIDatatype", "datatype"), ("CategoryAPIMacro", "macro"),
          ("CategoryAPIEnumerators", "enumerator"), ("CategoryAPICategory", "category")]


# ------------------------------------------------------------------ markdown

class _Md:
    def __init__(self, link):
        self.link = link   # alvo do markdown -> alvo do modelo (ou None)

    # ---- inline
    _TOKEN = re.compile(
        r"(?P<code>`+)(?P<ctext>.+?)(?P=code)"
        r"|\[(?P<ltext>(?:`[^`]*`|[^\]])+)\]\((?P<lhref>[^)\s]+)(?:\s+\"[^\"]*\")?\)"
        r"|<(?P<auto>https?://[^>\s]+)>"
        r"|\*\*(?P<b1>.+?)\*\*|__(?P<b2>[^_].*?)__"
        r"|(?<![\w*])\*(?P<i1>[^*\s][^*]*?)\*(?!\w)|(?<![\w])_(?P<i2>[^_\s][^_]*?)_(?![\w])"
        r"|(?P<br><br\s*/?>)"
        r"|\\(?P<esc>[\\`*_{}\[\]()#+\-.!<>|])", re.S)

    def inline(self, text: str, f: str = "", href: str | None = None) -> list[dict]:
        out: list[dict] = []
        pos = 0
        for m in self._TOKEN.finditer(text):
            if m.start() > pos:
                out.append(span(text[pos:m.start()], f, href))
            if m.group("code"):
                out.append(span(m.group("ctext").strip(" ") if len(m.group("code")) > 1 else m.group("ctext"), "c", href))
            elif m.group("ltext") is not None:
                tgt = self.link(m.group("lhref"))
                out += self.inline(m.group("ltext"), f, tgt)
            elif m.group("auto"):
                out.append(span(m.group("auto"), f, m.group("auto")))
            elif m.group("b1") is not None or m.group("b2") is not None:
                out += self.inline(m.group("b1") or m.group("b2"), "b" if f != "c" else f, href)
            elif m.group("i1") is not None or m.group("i2") is not None:
                out += self.inline(m.group("i1") or m.group("i2"), "i" if f != "c" else f, href)
            elif m.group("br"):
                out.append(span(BR, f, href))
            elif m.group("esc"):
                out.append(span(m.group("esc"), f, href))
            pos = m.end()
        if pos < len(text):
            out.append(span(text[pos:], f, href))
        return out

    def spans(self, text: str) -> list[dict]:
        return _norm_spans(self.inline(text))

    # ---- blocos
    def blocks(self, lines: list[str]) -> list[dict]:
        out: list[dict] = []
        i = 0
        n = len(lines)
        while i < n:
            line = lines[i]
            s = line.strip()
            if not s:
                i += 1
                continue
            fm = re.match(r"^(\s*)(```+|~~~+)\s*([\w+-]*)", line)
            if fm:
                fence, lang = fm.group(2), fm.group(3).lower()
                body = []
                i += 1
                while i < n and not lines[i].strip().startswith(fence):
                    body.append(lines[i])
                    i += 1
                i += 1
                text = "\n".join(l.rstrip() for l in body).strip("\n")
                if text.strip():
                    out.append({"t": "code", "lang": "c" if lang in ("c", "cpp", "c++", "h") else
                                ("shell" if lang in ("sh", "bash", "shell", "console", "cmd", "bat") else "text"),
                                "text": text})
                continue
            hm = re.match(r"^(#{1,6})\s+(.*?)\s*#*\s*$", s)
            if hm:
                level = len(hm.group(1))
                text = hm.group(2)
                if level == 6:   # "(This function is part of SDL_ttf...)"
                    out.append({"t": "p", "spans": [{**x, "f": "i"} for x in self.spans(text)]})
                else:
                    out.append({"t": "h", "level": 1 if level == 1 else (2 if level == 2 else 3),
                                "id": _anchor(text), "spans": self.spans(text)})
                i += 1
                continue
            if re.match(r"^-{3,}$|^\*{3,}$|^_{3,}$", s):
                i += 1
                continue
            if s.startswith("|"):
                rows = []
                while i < n and lines[i].strip().startswith("|"):
                    rows.append(lines[i].strip())
                    i += 1
                out.append(self.table(rows))
                continue
            if re.match(r"^\s*([-*+]|\d+[.)])\s+", line):
                start = i
                base = len(line) - len(line.lstrip())
                ordered = bool(re.match(r"^\s*\d+[.)]\s+", line))

                def other_kind(l: str) -> bool:   # marcador do mesmo nivel, mas de outro tipo de lista
                    mm = re.match(r"^(\s*)([-*+]|\d+[.)])\s+", l)
                    return bool(mm) and len(mm.group(1)) == base and (mm.group(2)[0].isdigit()) != ordered

                i += 1
                while i < n:
                    l = lines[i]
                    if not l.strip():
                        nxt = next((x for x in lines[i + 1:] if x.strip()), None)
                        if nxt is None:
                            break
                        ind = len(nxt) - len(nxt.lstrip())
                        if (ind > base or re.match(r"^\s*([-*+]|\d+[.)])\s+", nxt) and ind >= base) and not other_kind(nxt):
                            i += 1
                            continue
                        break
                    ind = len(l) - len(l.lstrip())
                    if ind < base or other_kind(l) or (ind == base and not re.match(r"^\s*([-*+]|\d+[.)])\s+", l)
                                                       and lines[i - 1].strip() == ""):
                        break
                    i += 1
                out.append(self.list_block(lines[start:i], base))
                continue
            if s.startswith(">"):
                quote = []
                while i < n and lines[i].strip().startswith(">"):
                    quote.append(re.sub(r"^\s*>\s?", "", lines[i]))
                    i += 1
                inner = self.blocks(quote)
                out.append({"t": "list", "ordered": False, "items": [inner], "labels": [""]} if inner else None)
                if out[-1] is None:
                    out.pop()
                continue
            para = []
            while i < n and lines[i].strip() and not re.match(
                    r"^(\s*(```|~~~)|\s*#{1,6}\s|\s*\||\s*([-*+]|\d+[.)])\s+|\s*>)", lines[i]):
                para.append(lines[i].strip())
                i += 1
            sp = self.spans(" ".join(para))
            if sp:
                out.append({"t": "p", "spans": sp})
        return out

    def list_block(self, lines: list[str], base: int) -> dict:
        items: list[list[str]] = []
        ordered = bool(re.match(r"^\s*\d+[.)]\s+", lines[0]))
        for l in lines:
            m = re.match(r"^(\s*)([-*+]|\d+[.)])\s+(.*)$", l)
            if m and len(m.group(1)) <= base + 1:
                items.append([m.group(3)])
            elif items:
                items[-1].append(l[base + 2:] if l[:base + 2].strip() == "" else l.strip())
        return {"t": "list", "ordered": ordered, "items": [self.blocks(it) or [] for it in items]}

    def table(self, rows: list[str]) -> dict:
        cells = [[c.strip() for c in _split_row(r)] for r in rows]
        header = False
        if len(cells) >= 2 and all(re.match(r"^:?-{2,}:?$", c) for c in cells[1] if c):
            head = cells[0]
            cells = cells[2:]
            if any(head):
                cells.insert(0, head)
                header = True
        out_rows = [[self.spans(c) for c in r] for r in cells]
        return {"t": "table", "header": header, "rows": [r for r in out_rows if any(r)]}


def _split_row(row: str) -> list[str]:
    row = row.strip()
    if row.startswith("|"):
        row = row[1:]
    if row.endswith("|") and not row.endswith("\\|"):
        row = row[:-1]
    parts, cur, code = [], [], False
    i = 0
    while i < len(row):
        ch = row[i]
        if ch == "\\" and i + 1 < len(row) and row[i + 1] == "|":
            cur.append("|")
            i += 2
            continue
        if ch == "`":
            code = not code
        if ch == "|" and not code:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
        i += 1
    parts.append("".join(cur))
    return parts


def _anchor(text: str) -> str:
    t = re.sub(r"[`*\[\]()]", "", text).strip().lower()
    return re.sub(r"[^\w]+", "-", t).strip("-")


# ------------------------------------------------------------------ paginas

def _kind(cats: list[str]) -> str:
    for c, k in _KINDS:
        if c in cats:
            return k
    return "page"


def _syntax(text: str) -> str | None:
    m = re.search(r"^## Syntax\s*\n+```c?\n(.*?)```", text, re.S | re.M)
    return m.group(1) if m else None


def convert_files(files: dict[tuple[str, str], str], version: str = "") -> list[Page]:
    """``files``: (pasta, nome da pagina) -> markdown."""
    by_name: dict[str, list[str]] = {}
    for d, name in files:
        by_name.setdefault(name.lower(), []).append(d)

    def pid(d: str, name: str) -> str:
        return f"{DIRS[d]}/{name}"

    db = callgen.TypeDB(EXTERNAL_TYPES)
    meta: dict[tuple[str, str], tuple[str, list[str], str | None]] = {}
    for (d, name), text in files.items():
        foot = re.search(r"\n----+\n(.*)\s*$", text, re.S)
        cats = re.findall(r"\[(Category\w+)\]", foot.group(1)) if foot else []
        kind = _kind(cats)
        syn = _syntax(text)
        meta[(d, name)] = (kind, cats, syn)
        if syn and kind != "function":
            db.add_code(syn)

    pages: list[Page] = []
    for (d, name), text in sorted(files.items()):
        kind, cats, syn = meta[(d, name)]

        def link(href: str, _d=d) -> str | None:
            for prefix in (WIKI, WIKI.replace("https:", "http:")):
                if href.startswith(prefix):
                    rest = href[len(prefix):].split("#", 1)[0]
                    parts = rest.split("/")
                    if len(parts) == 2 and (parts[0], parts[1]) in files:
                        return pid(parts[0], parts[1])
            if href.startswith(("http://", "https://", "mailto:")):
                return href
            h = href.split("#", 1)[0].strip("/")
            parts = h.split("/")
            if len(parts) == 2 and parts[0] in DIRS and (parts[0], parts[1]) in files:
                return pid(parts[0], parts[1])
            if len(parts) == 2 and parts[0] in DIRS:
                return WIKI + h
            cand = by_name.get(parts[-1].lower(), [])
            if _d in cand:
                real = next(n for (dd, n) in files if dd == _d and n.lower() == parts[-1].lower())
                return pid(_d, real)
            for dd in ("SDL3", "SDL3_ttf", "SDL3_image", "SDL3_mixer"):
                if dd in cand:
                    real = next(n for (x, n) in files if x == dd and n.lower() == parts[-1].lower())
                    return pid(dd, real)
            return None

        body = re.split(r"\n----+\n(?=\[Category)", text)[0]
        body = re.sub(r"<!--.*?-->", "", body, flags=re.S)
        lines = body.replace("\r\n", "\n").split("\n")
        md = _Md(link)
        blocks = md.blocks(lines)
        title = name
        for b in blocks:
            if b["t"] == "h" and b["level"] == 1:
                title = "".join(x["x"] for x in b["spans"]) or name
                break
        if kind == "function" and syn:
            _add_example(blocks, syn, db)
        blocks.append({"t": "p", "spans": [span("Source: "), span(WIKI + f"{d}/{name}", "", WIKI + f"{d}/{name}"),
                                           span(" \u00b7 " + LICENSE_NOTE)]})
        if cats:
            catspans = [span("Categories: ")]
            for k, c in enumerate(cats):
                if k:
                    catspans.append(span(", "))
                catspans.append(span(c, "", link(c)))
            blocks.append({"t": "p", "spans": catspans})
        page = Page(id=pid(d, name), library=DIRS[d], title=title, kind=kind,
                    signature=" ".join(syn.split()) if kind == "function" and syn else "")
        page.keywords.append("!" + name.lower())
        page.keywords.append("~" + title)
        if syn and kind in ("datatype", "enum", "struct"):
            for nm in re.findall(r"^\s*#define\s+([A-Za-z_]\w*)", syn, re.M):
                page.keywords.append("@" + nm.lower())
            if kind == "enum":
                inner = re.search(r"\{(.*)\}", callgen.strip_comments(syn), re.S)
                if inner:
                    for nm in re.findall(r"^\s*([A-Z_][A-Z0-9_]+)\s*(?:=|,|$)", inner.group(1), re.M):
                        page.keywords.append("@" + nm.lower())
        pages.append(page)
        page.blocks = blocks
    return pages


def _add_example(blocks: list[dict], syn: str, db: callgen.TypeDB) -> None:
    """Exemplo C/NASM: no lugar do primeiro bloco de "Code Examples" ou, sem ele, depois da sintaxe."""
    proto = callgen.parse_proto(syn)
    if proto is None:
        return
    try:
        nasm = callgen.nasm_sysv(proto, db)
        missing = {}
    except callgen.GenError as e:
        nasm = None
        missing = {"nasm": "inline" if proto.inline else str(e)}
    ex_idx = next((k for k, b in enumerate(blocks) if b["t"] == "h" and b["id"] == "code-examples"), None)
    if ex_idx is not None:
        code_idx = next((k for k in range(ex_idx + 1, len(blocks)) if blocks[k]["t"] == "code"), None)
        if code_idx is not None and not any(blocks[k]["t"] == "h" for k in range(ex_idx + 1, code_idx)):
            blocks[code_idx] = _example(blocks[code_idx]["text"], nasm, missing, official=True)
            return
    syn_idx = next((k for k, b in enumerate(blocks) if b["t"] == "h" and b["id"] == "syntax"), None)
    at = len(blocks)
    if syn_idx is not None:
        at = next((k + 1 for k in range(syn_idx + 1, len(blocks)) if blocks[k]["t"] == "code"), syn_idx + 1)
    blocks[at:at] = [{"t": "h", "level": 2, "id": "example", "spans": [span("Example")]},
                     _example(callgen.c_call(proto), nasm, missing, official=False)]


def _example(c: str, nasm: str | None, missing: dict, official: bool) -> dict:
    variants = [{"lang": "c", "text": c}]
    if nasm:
        variants.append({"lang": "nasm", "text": nasm})
    b = {"t": "example", "variants": variants, "official": official}
    if nasm:
        b["notes"] = {"nasm": callgen.sysv_notes(nasm)}
    if missing:
        b["missing"] = missing
    return b


def read_archive(path: Path) -> dict[tuple[str, str], str]:
    files = {}
    with zipfile.ZipFile(path) as z:
        for n in z.namelist():
            m = re.match(r"^[^/]+/(SDL3(?:_ttf|_image|_mixer)?)/([^/]+)\.md$", n)
            if m:
                files[(m.group(1), m.group(2))] = z.read(n).decode("utf-8", "replace")
    return files


def convert_archive(path: Path, version: str = "") -> list[Page]:
    return convert_files(read_archive(path), version)
