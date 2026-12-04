"""Importador do manual do NASM (nasm-<versao>-xdoc.zip, HTML) para o modelo de pagina.

Uma pagina por capitulo/apendice (introducao + lista das secoes) e uma por secao (h3); no
apendice F (lista de instrucoes) cada subsecao (h4) vira pagina. O indice remissivo do manual
(nasmix.html) vira termos exatos de busca apontando para a ancora certa.
"""

from __future__ import annotations

import html
import re
import zipfile
from pathlib import Path

from asmdbg.docs.model import Page, html_to_blocks, span, spans_text

LIB = "nasm"
_HEAD = re.compile(r'<h([234]) id="([^"]+)">(.*?)</h\1>', re.S)
_NUM = re.compile(r"^(?:Chapter|Appendix)?\s*([0-9A-Z]+(?:\.[0-9]+)*)[.:]\s+(.*)$", re.S)
_INSN = re.compile(r"^([A-Z][A-Z0-9]*(?:\.[A-Z0-9]+)?)\b")


def _strip_tags(s: str) -> str:
    return html.unescape(re.sub(r"<[^>]+>", "", s))


def _codes(s: str) -> list[str]:
    return [html.unescape(re.sub(r"<[^>]+>", "", c)).strip() for c in re.findall(r"<code>(.*?)</code>", s, re.S)]


def _split_title(raw: str) -> tuple[str, str]:
    """'5.6.&ensp;Multi-Line Macros: <code>%macro</code>' -> ('5.6', 'Multi-Line Macros: %macro')."""
    text = _strip_tags(raw).strip()
    m = _NUM.match(text)
    if not m:
        return "", re.sub(r"\s+", " ", text)
    return m.group(1), re.sub(r"\s+", " ", m.group(2)).strip()


def _term_forms(code: str) -> list[str]:
    """Formas exatas de busca de um termo de codigo: '%macro', '[WARNING]' -> 'warning' etc."""
    c = code.strip().lower()
    out = []
    if c:
        out.append(c)
    inner = c.strip("[]").strip()
    if inner and inner != c:
        out.append(inner)
    return out


_LEAD = re.compile(r"^((?:<code>.*?</code>(?:\s*(?:,|and|or|&amp;)\s*)?)+):", re.S)


def _heading_terms(raw: str, anchor: str) -> list[str]:
    """Termos de codigo de um titulo; "!" marca os termos que o titulo define
    ("<code>TIMES</code>: Repeating...", "<code>STRUC</code> and <code>ENDSTRUC</code>: ...")."""
    after = raw.split("&ensp;", 1)[-1].strip()
    m = _LEAD.match(after)
    lead = set(_codes(m.group(1))) if m else set()
    out = []
    for c in _codes(raw):
        for t in _term_forms(c):
            out.append(("!" if c in lead else "") + t + (f"#{anchor}" if anchor else ""))
    return out


def _code_lang(text: str, appendix_f: bool) -> str:
    if appendix_f:
        return "text"
    first = text.lstrip().split("\n", 1)[0]
    if re.match(r"(nasm|ndisasm|ld|gcc|cc|tlink|link|alink|make|\./configure|djlink)\b", first):
        return "shell"
    if "#include" in text or (re.search(r"\b(int|void|char|struct)\s+\**\w+\s*\(", text) and "{" in text):
        return "c"
    return "nasm"


class _Doc:
    def __init__(self, files: dict[str, str]):
        self.files = files                    # nome do arquivo html -> conteudo
        self.anchor_page: dict[str, str] = {}  # id do heading -> id da pagina
        self.anchor_file: dict[tuple[str, str], str] = {}
        self.file_page: dict[str, str] = {}   # arquivo -> pagina do capitulo

    @staticmethod
    def _body(text: str) -> str:
        i = text.find('<div class="contents')
        if i < 0:
            return ""
        j = text.rfind("</div>")
        return text[i:j]

    @staticmethod
    def _splits(fname: str, level: int) -> bool:
        return level <= 3 or (level == 4 and fname == "nasmaf.html")

    def pass1(self) -> list[tuple[str, list[tuple]]]:
        chapters = []
        for fname in sorted(self.files):
            if not re.match(r"nasm(\d\d|a[a-z])\.html$", fname) or fname == "nasm00.html":
                continue
            body = self._body(self.files[fname])
            heads = list(_HEAD.finditer(body))
            if not heads:
                continue
            segs = []
            cur = None
            for m in heads:
                level, hid, raw = int(m.group(1)), m.group(2), m.group(3)
                num, title = _split_title(raw)
                if self._splits(fname, level):
                    pid = f"{LIB}/{num}" if num else f"{LIB}/{hid}"
                    cur = pid
                    segs.append((pid, level, hid, num, title, raw, m.start()))
                    if level == 2:
                        self.file_page[fname] = pid
                self.anchor_page[hid] = cur
            chapters.append((fname, segs))
        return chapters

    def link(self, fname: str, href: str) -> str | None:
        if href.startswith(("http://", "https://", "ftp://", "news:", "mailto:")):
            return href
        target, _, anchor = href.partition("#")
        target = target or fname
        if not target.endswith(".html"):
            return None
        if target == "nasm00.html":
            return LIB
        if not anchor:
            return self.file_page.get(target)
        pid = self.anchor_page.get(anchor)
        if pid is None:
            return self.file_page.get(target)
        own = pid.split("/", 1)[1]
        if anchor in (f"section-{own}", f"chapter-{own}", f"appendix-{own}"):
            return pid
        return f"{pid}#{anchor}"


def convert_files(files: dict[str, str], version: str = "") -> list[Page]:
    doc = _Doc(files)
    chapters = doc.pass1()
    pages: dict[str, Page] = {}
    root = Page(id=LIB, library=LIB, title=f"NASM - The Netwide Assembler {version}".strip(), kind="index")
    root_items = []

    for fname, segs in chapters:
        body = doc._body(files[fname])
        appendix_f = fname == "nasmaf.html"
        chapter_pid = segs[0][0]
        for k, (pid, level, hid, num, title, raw, start) in enumerate(segs):
            end = segs[k + 1][6] if k + 1 < len(segs) else len(body)
            chunk = body[start:end]
            # o proprio titulo vira bloco h1; subtitulos internos (h4/h5) viram h2/h3
            chunk = chunk[chunk.find(">", chunk.find("</h")) + 1:]
            kind = "chapter" if level == 2 else "section"
            full_title = f"{num} {title}".strip()
            if level == 2:
                full_title = _strip_tags(raw).replace("\u2002", " ").strip()
            page = Page(id=pid, library=LIB, title=full_title, kind=kind,
                        parent=LIB if level == 2 else (chapter_pid if level == 3 else
                                                         pid.rsplit(".", 1)[0]))

            def heading(hlevel, h_id, spans, _page=page):
                n, t = _split_title(spans_text(spans))
                lvl = max(2, min(3, hlevel - 2))
                _page.anchors[h_id] = f"{n} {t}".strip()
                # tira o numero "5.6.1.\u2002" do inicio dos spans
                out = [dict(s) for s in spans]
                if n and out:
                    out[0]["x"] = re.sub(r"^\s*[0-9A-Z]+(?:\.[0-9]+)*[.:]\s+", f"{n} ", out[0]["x"])
                return {"t": "h", "level": lvl, "id": h_id, "spans": out}

            blocks = html_to_blocks(
                chunk,
                link=lambda href, _f=fname: doc.link(_f, href),
                heading=heading,
                code_lang=lambda text, _af=appendix_f: _code_lang(text, _af),
            )
            prefix = full_title.split(":", 1)[0] + ": " if level == 2 else (f"{num} " if num else "")
            head_block = {"t": "h", "level": 1, "id": hid, "spans": _title_spans(raw, prefix)}
            page.blocks = [head_block] + blocks
            page.keywords += _heading_terms(raw, "")
            # h4 internos: termos de codigo apontam para a ancora
            for m in _HEAD.finditer(chunk):
                page.keywords += _heading_terms(m.group(3), m.group(2))
            if appendix_f:
                for b in blocks:
                    if b["t"] == "code":
                        for line in b["text"].split("\n"):
                            mm = _INSN.match(line)
                            if mm:
                                page.keywords.append(mm.group(1).lower())
            pages[pid] = page
        # pagina do capitulo: lista das secoes
        chap = pages[chapter_pid]
        items = [[{"t": "p", "spans": [span(pages[s[0]].title, "", s[0])]}]
                 for s in segs[1:] if pages[s[0]].parent == chapter_pid]
        if items:
            chap.blocks.append({"t": "list", "ordered": False, "items": items})
        root_items.append([{"t": "p", "spans": [span(chap.title, "", chapter_pid)]}])

    root.blocks = [{"t": "h", "level": 1, "id": "", "spans": [span(root.title)]},
                   {"t": "list", "ordered": False, "items": root_items}]
    pages[LIB] = root

    # indice remissivo -> termos exatos
    ix = files.get("nasmix.html", "")
    for term_html, refs in re.findall(r'<div class="term">\s*(.*?)\s*</div>\s*<div class="ref">\s*(.*?)\s*</div>',
                                      ix, re.S):
        codes = _codes(term_html)
        plain = re.sub(r"\s+", " ", _strip_tags(term_html)).strip()
        for href in re.findall(r'href="([^"]+)"', refs):
            target = doc.link("nasmix.html", href)
            if not target or target.startswith(("http", "ftp", "news")):
                continue
            pid, _, anchor = target.partition("#")
            page = pages.get(pid)
            if page is None:
                continue
            for c in codes:
                page.keywords += [f"@{t}#{anchor}" if anchor else f"@{t}" for t in _term_forms(c)]
            if plain:
                page.keywords.append("~" + plain)   # texto livre do indice (so FTS)
    return list(pages.values())


def _title_spans(raw: str, prefix: str) -> list[dict]:
    """Spans do titulo preservando <code> (ex.: 'Multi-Line Macros: %macro' com %macro em codigo)."""
    parts = re.split(r"(<code>.*?</code>)", raw.split("&ensp;", 1)[-1], flags=re.S)
    out = [span(prefix)] if prefix else []
    for p in parts:
        if p.startswith("<code>"):
            out.append(span(html.unescape(re.sub(r"<[^>]+>", "", p)), "c"))
        elif p:
            t = re.sub(r"\s+", " ", _strip_tags(p))
            if t:
                out.append(span(t))
    return out


def read_zip(path: Path) -> dict[str, str]:
    files = {}
    with zipfile.ZipFile(path) as z:
        for n in z.namelist():
            if n.startswith("doc/html/") and n.endswith(".html"):
                files[n.rsplit("/", 1)[1]] = z.read(n).decode("utf-8", "replace")
    return files


def convert_zip(path: Path, version: str = "") -> list[Page]:
    return convert_files(read_zip(path), version)
