"""Importador do cppreference (html-book) so com a parte C (linguagem + biblioteca padrao).

O HTML do MediaWiki e lido para uma arvore propria e convertido direto em blocos do modelo, com
tratamento das estruturas do cppreference: declaracoes (t-dcl), parametros (t-par), listas de
descricao (t-dsc), revisoes (t-rev), sintaxe (t-sdsc), itens numerados (t-li), exemplos e
referencias. A barra de navegacao do site e descartada.
"""

from __future__ import annotations

import posixpath
import re
import tarfile
import zipfile
from html.parser import HTMLParser
from pathlib import Path

from asmdbg.docs.model import BR, Page, _norm_spans, span, spans_text, split_keyword

LIB = "c"
SITE = "https://en.cppreference.com/w/"
LICENSE_NOTE = "cppreference.com, CC-BY-SA 3.0 / GFDL"
_VOID = {"br", "img", "hr", "meta", "link", "input", "wbr", "col", "area", "base", "source"}
_SKIP_CLASSES = {"t-navbar", "t-example-live-link", "coliru-btn", "printfooter", "catlinks", "editsection",
                 "mjax", "toc", "t-inheritance-diagram", "noprint", "t-dcl-sep", "t-sdsc-sep"}
_IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


# ------------------------------------------------------------------ arvore HTML

class _Node:
    __slots__ = ("tag", "attrs", "kids", "parent")

    def __init__(self, tag, attrs, parent):
        self.tag = tag
        self.attrs = dict(attrs)
        self.kids: list = []
        self.parent = parent

    @property
    def cls(self) -> set[str]:
        return set((self.attrs.get("class") or "").split())


class _Tree(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.root = _Node("root", {}, None)
        self.cur = self.root

    def handle_starttag(self, tag, attrs):
        n = _Node(tag, attrs, self.cur)
        self.cur.kids.append(n)
        if tag not in _VOID:
            self.cur = n

    def handle_startendtag(self, tag, attrs):
        self.cur.kids.append(_Node(tag, attrs, self.cur))

    def handle_endtag(self, tag):
        x = self.cur
        while x is not None and x.tag != tag:
            x = x.parent
        if x is not None and x.parent is not None:
            self.cur = x.parent

    def handle_data(self, data):
        self.cur.kids.append(data)


def _parse(text: str) -> _Node:
    t = _Tree()
    t.feed(text)
    t.close()
    return t.root


def _find(n: _Node, pred):
    for k in n.kids:
        if isinstance(k, _Node):
            if pred(k):
                yield k
            yield from _find(k, pred)


def _first(n: _Node, pred):
    return next(_find(n, pred), None)


def _text(n) -> str:
    if isinstance(n, str):
        return n
    if n.tag == "br":
        return "\n"
    return "".join(_text(k) for k in n.kids)


def _words(n) -> str:
    """Texto com espaco entre as linhas de t-lines (nomes empilhados) e no lugar de <br>."""
    if isinstance(n, str):
        return n
    if n.tag == "br":
        return " "
    sep = " " if "t-lines" in n.cls else ""
    return sep.join(_words(k) for k in n.kids)


def _skipped(n: _Node) -> bool:
    return bool(n.cls & _SKIP_CLASSES) or n.tag in ("script", "style", "img") or \
        n.attrs.get("id") in ("toc", "catlinks")


# ------------------------------------------------------------------ conversao

_BLOCK = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "dl", "dd", "dt", "table", "pre",
          "blockquote", "center", "hr"}


class _Conv:
    def __init__(self, page_path: str, link):
        self.path = page_path
        self.link = link          # href -> alvo do modelo (ou None)
        self.decls: list[str] = []
        self.syntax: list[str] = []   # palavras em negrito das linhas de sintaxe (t-sdsc): for, #include...

    # ---- spans
    def inline(self, n, out: list, f: str = "", href: str | None = None) -> None:
        if isinstance(n, str):
            out.append(span(n, f, href))
            return
        if _skipped(n):
            return
        tag, cls = n.tag, n.cls
        if tag == "br":
            out.append(span(BR, f, href))
            return
        if "t-dsc-member-div" in cls:
            self.member_div(n, out, f, href)
            return
        if tag in _BLOCK:   # bloco dentro de texto (celula de tabela): separa por quebra
            if out:
                out.append(span(BR, f, href))
            for k in n.kids:
                self.inline(k, out, f, href)
            out.append(span(BR, f, href))
            return
        nf = f
        if tag in ("code", "tt", "kbd", "samp") or cls & {"t-c", "t-lc", "mw-geshi", "t-dsc-see-tt"}:
            nf = "c"
        elif tag in ("b", "strong") and f != "c":
            nf = "b"
        elif (tag in ("i", "em", "var", "cite") or "t-spar" in cls) and f != "c":
            nf = "i"
        nh = href
        if tag == "a":
            h = n.attrs.get("href")
            nh = self.link(h) if h and "new" not in cls else None
        if "t-lines" in cls:   # nomes empilhados (um por linha)
            first = True
            for k in n.kids:
                if isinstance(k, _Node):
                    if not first:
                        out.append(span(BR, nf, nh))
                    self.inline(k, out, nf, nh)
                    first = False
            return
        if cls & {"t-mark-rev", "t-mark"} and out and not out[-1]["x"].endswith((" ", BR, "\n")):
            out.append(span(" ", "", None))
        for k in n.kids:
            self.inline(k, out, nf, nh)

    def member_div(self, n: _Node, out: list, f: str, href) -> None:
        """Coluna de nomes do t-dsc: 1a div = nomes (t-lines), 2a = marcas (C11) por linha."""
        divs = [k for k in n.kids if isinstance(k, _Node)]
        cols = []
        for d in divs[:2]:
            lines = _first(d, lambda x: "t-lines" in x.cls)
            if lines is None:
                cols.append([d])
                continue
            link = d if d.tag == "a" else _first(d, lambda x: x.tag == "a")
            h = self.link(link.attrs["href"]) if link is not None and link.attrs.get("href") and "new" not in link.cls else None
            cols.append([(k, h) for k in lines.kids if isinstance(k, _Node)])
        names = cols[0] if cols else []
        marks = cols[1] if len(cols) > 1 else []
        for i, item in enumerate(names):
            if i:
                out.append(span(BR, f, href))
            node, h = item if isinstance(item, tuple) else (item, href)
            self.inline(node, out, "c", h)
            if i < len(marks):
                m = marks[i][0] if isinstance(marks[i], tuple) else marks[i]
                t = _text(m).strip()
                if t:
                    out.append(span(" " + t, "", None))

    def spans(self, n) -> list[dict]:
        out: list[dict] = []
        if isinstance(n, _Node):
            for k in n.kids:
                self.inline(k, out)
        else:
            self.inline(n, out)
        return _norm_spans(out)

    # ---- blocos
    def blocks(self, n: _Node) -> list[dict]:
        out: list[dict] = []
        buf: list[dict] = []

        def flush():
            if buf:
                sp = _norm_spans(buf)
                if sp:
                    out.append({"t": "p", "spans": sp})
                buf.clear()

        for k in n.kids:
            if isinstance(k, str):
                buf.append(span(k))
                continue
            if _skipped(k):
                continue
            if k.tag not in _BLOCK and not (k.tag == "span" and k.cls & {"t-li"}):
                self.inline(k, buf)
                continue
            flush()
            self.block(k, out)
        flush()
        return out

    def block(self, k: _Node, out: list) -> None:
        tag, cls = k.tag, k.cls
        if tag in ("h1", "h2", "h3", "h4", "h5", "h6"):
            hl = _first(k, lambda x: "mw-headline" in x.cls)
            hid = (hl.attrs.get("id") if hl is not None else None) or k.attrs.get("id") or ""
            sp = self.spans(hl if hl is not None else k)
            if sp:
                lvl = 2 if tag in ("h1", "h2", "h3") else 3
                out.append({"t": "h", "level": lvl, "id": hid, "spans": sp})
            return
        if tag == "pre":
            self.code(k, out)
            return
        if tag == "hr":
            return
        if tag in ("ul", "ol"):
            items = [self.blocks(li) for li in k.kids if isinstance(li, _Node) and li.tag == "li"]
            items = [i for i in items if i]
            if items:
                out.append({"t": "list", "ordered": tag == "ol", "items": items})
            return
        if tag == "dl":
            items = [self.blocks(d) for d in k.kids if isinstance(d, _Node) and d.tag in ("dd", "dt")]
            items = [i for i in items if i]
            if items:
                out.append({"t": "list", "ordered": False, "items": items, "labels": [""] * len(items)})
            return
        if tag == "table":
            self.table(k, out)
            return
        if tag == "div" and cls & {"t-li1", "t-li2", "t-li3"}:
            self.li(k, out)
            return
        if tag == "p":
            sp = self.spans(k)
            if sp:
                out.append({"t": "p", "spans": sp})
            return
        out.extend(self.blocks(k))   # div e afins: transparente

    def li(self, k: _Node, out: list) -> None:
        """Item numerado do cppreference ("1)", "5-8)"); itens consecutivos viram uma lista."""
        level = 1 if "t-li1" in k.cls else 2 if "t-li2" in k.cls else 3
        lab_node = next((x for x in k.kids if isinstance(x, _Node) and "t-li" in x.cls), None)
        label = re.sub(r"\s+", "", _text(lab_node)) if lab_node is not None else ""
        rest = _Node("div", {}, None)
        rest.kids = [x for x in k.kids if x is not lab_node]
        item = self.blocks(rest)
        if not item:
            return
        target = out
        for _ in range(level - 1):   # desce para a lista do ultimo item
            if target and target[-1]["t"] == "list" and target[-1].get("labels") is not None and target[-1]["items"]:
                last = target[-1]["items"][-1]
                target = last
            else:
                break
        if target and target[-1]["t"] == "list" and "labels" in target[-1] and target[-1].get("li"):
            target[-1]["items"].append(item)
            target[-1]["labels"].append(label)
        else:
            target.append({"t": "list", "ordered": False, "items": [item], "labels": [label], "li": True})

    def code(self, k: _Node, out: list) -> None:
        lang = "text"
        x = k
        while x is not None:
            if "source-c" in x.cls or "source-cpp" in x.cls:
                lang = "c"
                break
            if "source-text" in x.cls:
                break
            x = x.parent
        text = _text(k).replace("\r\n", "\n").replace("\u00a0", " ")
        text = "\n".join(l.rstrip() for l in text.split("\n")).strip("\n")
        if text.strip():
            out.append({"t": "code", "lang": lang, "text": text})

    # ---- tabelas
    def rows(self, t: _Node):
        for x in t.kids:
            if isinstance(x, _Node):
                if x.tag == "tr":
                    yield x
                elif x.tag in ("tbody", "thead", "tfoot"):
                    yield from self.rows(x)

    @staticmethod
    def cells(tr: _Node) -> list[_Node]:
        return [c for c in tr.kids if isinstance(c, _Node) and c.tag in ("td", "th")]

    def table(self, t: _Node, out: list) -> None:
        cls = t.cls
        if cls & {"t-nv-begin"}:
            return
        if "mainpagetable" in cls:
            for tr in self.rows(t):
                for c in self.cells(tr):
                    out.extend(self.blocks(c))
            return
        if "t-dcl-begin" in cls:
            self.dcl(t, out)
            return
        if "t-sdsc-begin" in cls:
            for tr in self.rows(t):
                cs = self.cells(tr)
                if cs and "t-sdsc" in tr.cls:
                    for b in _find(cs[0], lambda x: x.tag == "b"):
                        w = _text(b).strip()
                        if re.match(r"^#?\s*[A-Za-z_]\w*$", w):
                            self.syntax.append(re.sub(r"\s+", "", w))
        if "t-rev-begin" in cls:
            for tr in self.rows(t):
                cs = self.cells(tr)
                if not cs:
                    continue
                body = self.blocks(cs[0])
                mark = " ".join(_text(c).strip() for c in cs[1:] if _text(c).strip())
                if mark:
                    if body and body[-1]["t"] == "p":
                        body[-1]["spans"].append(span(" " + mark, "i"))
                    else:
                        body.append({"t": "p", "spans": [span(mark, "i")]})
                out.extend(body)
            return
        rows = []
        header = False
        for i, tr in enumerate(self.rows(t)):
            cs = self.cells(tr)
            if not cs:
                continue
            trc = tr.cls
            if trc & {"t-sdsc-sep", "t-dcl-sep", "t-dsc-sep"}:
                continue
            if "t-par-begin" in cls:
                cs = [c for c in cs if _text(c).strip() not in ("-", "\u2212")]
            cells = [self.spans(c) for c in cs]
            if "t-par-begin" in cls and cells and "t-par" in trc:   # nome do parametro
                cells[0] = [{**x, "f": "c"} if x["f"] == "" else x for x in cells[0]]
            if trc & {"t-dsc-header", "t-dsc-h1", "t-dsc-h2", "t-par-hitem"}:
                cells = [[span(spans_text(c) if isinstance(c, list) else "", "b")] for c in cells if c][:1] or [[]]
                cells = [[{**s, "f": "b"} for s in self.spans(cs[0])]] if cs else cells
            while cells and not cells[-1] and len(cells) > 1:
                cells.pop()
            if not any(cells):
                continue
            if not rows and all(c.tag == "th" for c in cs):
                header = True
            rows.append(cells)
        if rows:
            out.append({"t": "table", "header": header, "rows": rows})

    def dcl(self, t: _Node, out: list) -> None:
        """Declaracoes: "Defined in header" vira paragrafo; cada declaracao vira uma linha da tabela
        [declaracao, marca (since C99), numero]."""
        rows = []
        num = ""

        def emit_table():
            if rows:
                out.append({"t": "table", "header": False, "rows": list(rows)})
                rows.clear()

        for tr in self.rows(t):
            cs = self.cells(tr)
            trc = tr.cls
            if "t-dsc-header" in trc:
                emit_table()
                sp = self.spans(cs[0]) if cs else []
                if sp:
                    out.append({"t": "p", "spans": sp})
                continue
            if "t-dcl-rev-aux" in trc:
                num = " ".join(_text(c).strip() for c in cs if _text(c).strip())
                continue
            if not trc & {"t-dcl"} or not cs:
                continue
            decl = _text(cs[0]).replace("\u00a0", " ")
            decl = "\n".join(re.sub(r"\s+", " ", l).strip() for l in decl.strip().split("\n") if l.strip())
            if not decl:
                continue
            self.decls.append(decl)
            extra = [re.sub(r"\s+", " ", _text(c)).strip() for c in cs[1:]]
            extra = [e for e in extra if e]
            nums = [e for e in extra if re.match(r"^\(\d[\d,\- ]*\)$", e)]
            mark = " ".join(e for e in extra if e not in nums)
            n = " ".join(nums) or num
            row = [[span(decl, "c")]]
            row.append([span(mark, "i")] if mark else [])
            row.append([span(n)] if n else [])
            rows.append(row)
            if "t-dcl-rev" not in (tr.parent.cls if tr.parent is not None else set()):
                num = ""
        emit_table()


# ------------------------------------------------------------------ paginas

def _page_id(path: str) -> str:
    """'reference/en/c/memory/malloc.html' -> 'c/memory/malloc'."""
    p = path.split("reference/en/", 1)[-1]
    return p[:-5] if p.endswith(".html") else p


def _wanted(pid: str) -> bool:
    return (pid == "c" or pid.startswith("c/")) and not pid.startswith("c/experimental")


def _in_dsc_names(a: _Node) -> bool:
    """Link dentro da 1a celula de uma linha t-dsc (lista de funcoes/tipos de uma pagina)."""
    x, cell = a.parent, None
    while x is not None:
        if x.tag == "td":
            cell = x
        elif x.tag == "tr":
            if "t-dsc" not in x.cls or cell is None:
                return False
            tds = [c for c in x.kids if isinstance(c, _Node) and c.tag == "td"]
            return bool(tds) and tds[0] is cell
        x = x.parent
    return False


def _keywords_from_title(title: str) -> list[str]:
    out = []
    m = re.match(r"^C keywords?: (.+)$", title)
    if m:
        return ["!" + w.strip().lower() for w in m.group(1).split(",") if w.strip()]
    m = re.search(r"<([\w/.]+\.h)>", title)
    if m:
        return ["!" + m.group(1).lower(), "!<" + m.group(1).lower() + ">"]
    for part in title.split(","):
        w = part.strip()
        w = re.sub(r"\(\)$", "", w)
        if _IDENT.match(w):
            out.append("!" + w.lower())
    return out


def _decl_names(decls: list[str]) -> list[str]:
    names = []
    for d in decls:
        m = re.match(r"#define\s+([A-Za-z_]\w*)", d)
        if m:
            names.append(m.group(1))
            continue
        m = re.search(r"([A-Za-z_]\w*)\s*\(", d)
        if m and m.group(1) not in ("__attribute__", "_Alignas"):
            names.append(m.group(1))
            continue
        m = re.search(r"\b(?:typedef\b.*?|struct|union|enum)\s*\b([A-Za-z_]\w*)\s*[;{]?\s*$", d)
        if m:
            names.append(m.group(1))
    return names


def convert_files(files: dict[str, str], version: str = "") -> list[Page]:
    """``files``: caminho dentro do arquivo -> HTML (so as paginas 'reference/en/c...')."""
    by_id = {_page_id(p): p for p in files if p.endswith(".html") and _wanted(_page_id(p))}

    def make_link(page_path: str):
        base = posixpath.dirname(page_path)

        def link(href: str) -> str | None:
            if href.startswith(("http://", "https://")):
                return href
            if href.startswith(("#",)):
                return f"{_page_id(page_path)}{href}" if len(href) > 1 else None
            if ":" in href.split("/")[0] or "index.php" in href:
                return None
            target, _, anchor = href.partition("#")
            full = posixpath.normpath(posixpath.join(base, target))
            pid = _page_id(full)
            if pid in by_id:
                return pid + (f"#{anchor}" if anchor else "")
            if full.startswith("reference/en/") and full.endswith(".html"):
                return SITE + pid + (f"#{anchor}" if anchor else "")
            return None
        return link

    pages: dict[str, Page] = {}
    index_terms: list[tuple[str, str]] = []    # (termo, alvo) dos links de listas e do indice de simbolos
    for pid, path in sorted(by_id.items()):
        root = _parse(files[path])
        h1 = _first(root, lambda x: x.attrs.get("id") == "firstHeading")
        title = re.sub(r"\s+", " ", _text(h1)).strip() if h1 is not None else pid
        content = _first(root, lambda x: x.attrs.get("id") == "mw-content-text")
        if content is None:
            continue
        conv = _Conv(path, make_link(path))
        blocks = conv.blocks(content)
        for b in blocks:
            b.pop("li", None)
        _strip_li(blocks)
        parent = ""
        sub = _first(root, lambda x: x.attrs.get("id") == "contentSub")
        if sub is not None:
            links = [a.attrs.get("href") for a in _find(sub, lambda x: x.tag == "a")]
            if links and links[-1]:
                tgt = conv.link(links[-1])
                parent = tgt if tgt and not tgt.startswith("http") else ""
        kind = "page"
        if pid.startswith("c/header/") or pid == "c/header":
            kind = "header"
        elif pid.startswith("c/keyword/"):
            kind = "keyword"
        elif conv.decls:
            kind = "function" if any("(" in d for d in conv.decls) else "symbol"
        page = Page(id=pid, library=LIB, title=title, kind=kind, signature=conv.decls[0] if conv.decls else "",
                    parent=parent)
        page.blocks = [{"t": "h", "level": 1, "id": "", "spans": [span(title)]}] + blocks + [
            {"t": "p", "spans": [span("Source: "), span(SITE + pid, "", SITE + pid), span(" \u00b7 " + LICENSE_NOTE)]}]
        page.keywords += _keywords_from_title(title)
        page.keywords += ["!" + n.lower() for n in _decl_names(conv.decls)]
        for w in dict.fromkeys(conv.syntax):
            if w.startswith("#"):
                page.keywords += ["!" + w.lower(), w[1:].lower()]
            elif pid.startswith("c/language/"):
                page.keywords.append(w.lower())
        if pid == "c":
            page.keywords += ["c", "c reference"]
        page.keywords.append("~" + title)
        pages[pid] = page
        # termos de listas: nomes na 1a coluna das tabelas t-dsc e o indice de simbolos
        is_index = pid in ("c/index", "c/symbol_index/macro", "c/header")
        for a in _find(content, lambda x: x.tag == "a" and x.attrs.get("href")):
            if not is_index and not _in_dsc_names(a):
                continue
            tgt = conv.link(a.attrs["href"])
            if not tgt or tgt.startswith("http"):
                continue
            for w in re.split(r"[\s,]+", _words(a)):
                w = re.sub(r"\(\)$", "", w.strip())
                if _IDENT.match(w) or re.match(r"^<[\w/.]+\.h>$", w):
                    index_terms.append((w.lower(), tgt))
                    if w.startswith("<"):
                        index_terms.append((w[1:-1].lower(), tgt))
    for term, tgt in index_terms:
        pid, _, anchor = tgt.partition("#")
        if pid in pages and pid not in ("c/index", "c/symbol_index/macro", "c/header"):
            pages[pid].keywords.append(f"@{term}#{anchor}" if anchor else f"@{term}")
    _fix_anchors(pages)
    return list(pages.values())


def _strip_li(blocks: list[dict]) -> None:
    for b in blocks:
        b.pop("li", None)
        if b.get("t") == "list":
            for item in b["items"]:
                _strip_li(item)


def _anchors(blocks: list[dict], out: set) -> set:
    for b in blocks:
        if b["t"] == "h" and b.get("id"):
            out.add(b["id"])
        elif b["t"] == "list":
            for item in b["items"]:
                _anchors(item, out)
    return out


def _fix_anchors(pages: dict[str, Page]) -> None:
    """Link para ancora que nao virou titulo (ids soltos do MediaWiki) aponta so para a pagina."""
    anchors = {pid: _anchors(p.blocks, set()) for pid, p in pages.items()}

    def fix_spans(spans):
        for s in spans:
            link = s.get("l")
            if link and "://" not in link and "#" in link:
                pid, _, a = link.partition("#")
                if a not in anchors.get(pid, ()):
                    s["l"] = pid
            elif link and "://" not in link and link not in pages:
                s.pop("l")

    def walk(blocks):
        for b in blocks:
            if b["t"] in ("h", "p"):
                fix_spans(b["spans"])
            elif b["t"] == "list":
                for item in b["items"]:
                    walk(item)
            elif b["t"] == "table":
                for row in b["rows"]:
                    for c in row:
                        fix_spans(c)

    for p in pages.values():
        walk(p.blocks)
    for p in pages.values():
        kws = []
        for k in p.keywords:
            prefix, term, a = split_keyword(k)
            kws.append(k if not a or a in anchors[p.id] else prefix + term)
        p.keywords = kws


def read_archive(path: Path) -> dict[str, str]:
    files: dict[str, str] = {}

    def take(name: str) -> bool:
        return name.endswith(".html") and _wanted(_page_id(name)) and "reference/en/" in name

    if path.name.endswith((".tar.xz", ".tar.gz", ".tar")):
        with tarfile.open(path) as tf:
            for m in tf:
                if m.isfile() and take(m.name):
                    files[m.name.split("reference/en/", 1)[0] and "reference/en/" + m.name.split("reference/en/", 1)[1] or m.name] = \
                        tf.extractfile(m).read().decode("utf-8", "replace")
    else:
        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if take(n):
                    files["reference/en/" + n.split("reference/en/", 1)[1]] = z.read(n).decode("utf-8", "replace")
    return files


def convert_archive(path: Path, version: str = "") -> list[Page]:
    return convert_files(read_archive(path), version)
