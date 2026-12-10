"""Modelo unico de pagina da documentacao (ver asmdbg/docs/__init__.py) e conversor de HTML
simples (p, ul/ol/li, pre, code, em, strong, a, table) para blocos."""

from __future__ import annotations

import html
import re
from dataclasses import dataclass, field
from html.parser import HTMLParser


@dataclass
class Page:
    id: str
    library: str
    title: str
    kind: str = "section"          # section | chapter | index | function | struct | ...
    signature: str = ""
    blocks: list[dict] = field(default_factory=list)
    keywords: list[str] = field(default_factory=list)   # termos exatos (diretiva, instrucao, macro)
    anchors: dict[str, str] = field(default_factory=dict)  # ancora -> titulo (para resultados)
    parent: str = ""

    def to_json(self) -> dict:
        return {"id": self.id, "library": self.library, "title": self.title, "kind": self.kind,
                "signature": self.signature, "parent": self.parent, "blocks": self.blocks}


def split_keyword(k: str) -> tuple[str, str, str]:
    """'@!termo#ancora' -> ('@!', 'termo', 'ancora'). O '#' inicial do termo e parte dele
    ('!#include' = termo '#include'); a ancora comeca no primeiro '#' depois disso."""
    body = k.lstrip("@!~")
    prefix = k[: len(k) - len(body)]
    cut = body.find("#", 1)
    if cut < 0:
        return prefix, body, ""
    return prefix, body[:cut], body[cut + 1:]


def span(text: str, f: str = "", link: str | None = None) -> dict:
    s = {"x": text, "f": f}
    if link:
        s["l"] = link
    return s


def spans_text(spans: list[dict]) -> str:
    return "".join(s["x"] for s in spans)


def blocks_text(blocks: list[dict]) -> str:
    """Texto corrido dos blocos (corpo do indice de busca)."""
    out: list[str] = []
    for b in blocks:
        t = b["t"]
        if t in ("h", "p"):
            out.append(spans_text(b["spans"]))
        elif t == "code":
            out.append(b["text"])
        elif t == "example":   # so a variante C entra no texto (a NASM e gerada)
            out += [v["text"] for v in b["variants"] if v["lang"] == "c"]
        elif t == "list":
            for item in b["items"]:
                out.append(blocks_text(item))
        elif t == "table":
            for row in b["rows"]:
                out.append(" ".join(spans_text(c) for c in row))
    return "\n".join(x for x in out if x)


_WS = re.compile(r"[ \t\r\n\f\v\u00a0]+")
BR = "\u2028"   # quebra de linha forcada (<br>) dentro de um paragrafo: vira "\n" depois de normalizar


def _norm_spans(spans: list[dict]) -> list[dict]:
    """Junta espacos em branco (fora de codigo de bloco), tira as pontas e funde spans iguais."""
    out: list[dict] = []
    for s in spans:
        x = _WS.sub(" ", s["x"])
        if not x:
            continue
        if out and out[-1]["f"] == s["f"] and out[-1].get("l") == s.get("l"):
            out[-1]["x"] += x
        else:
            out.append({**s, "x": x})
    for s in out:
        if BR in s["x"]:
            s["x"] = re.sub(r" ?\u2028 ?", "\n", s["x"])
    for k in range(1, len(out)):   # espaco logo depois de uma quebra vinda do span anterior
        if out[k - 1]["x"].endswith("\n"):
            out[k]["x"] = out[k]["x"].lstrip(" ")
    if out:
        out[0]["x"] = out[0]["x"].lstrip()
        out[-1]["x"] = out[-1]["x"].rstrip()
    return [s for s in out if s["x"]]


class HtmlBlocks(HTMLParser):
    """Converte um trecho de HTML em blocos. ``link`` traduz um href em alvo do modelo (ou None).

    ``heading`` recebe (nivel_html, id, spans) e decide o que fazer com o titulo: devolve
    o bloco a inserir (ou None para descartar)."""

    def __init__(self, link=None, heading=None, code_lang=None):
        super().__init__(convert_charrefs=True)
        self.link = link or (lambda href: href)
        self.heading = heading
        self.code_lang = code_lang or (lambda text: "text")
        self.root: list[dict] = []
        self.stack: list[list[dict]] = [self.root]   # listas de blocos abertas
        self.lists: list[dict] = []                  # blocos "list" abertos
        self.inline: list[dict] | None = None        # spans do bloco de texto atual
        self.inline_kind: tuple | None = None        # ("p",) ou ("h", level, id)
        self.fmt: list[str] = []
        self.href: list[str | None] = []
        self.pre: list[str] | None = None
        self.table: dict | None = None
        self.cell: list[dict] | None = None
        self.skip = 0

    # -------------------------------------------------- texto em linha
    def _cur_fmt(self) -> str:
        for f in reversed(self.fmt):
            if f:
                return f
        return ""

    def _cur_href(self) -> str | None:
        for h in reversed(self.href):
            if h:
                return h
        return None

    def _open_inline(self, kind=("p",)):
        self._close_inline()
        self.inline = []
        self.inline_kind = kind

    def _close_inline(self):
        if self.inline is None:
            return
        spans = _norm_spans(self.inline)
        kind = self.inline_kind
        self.inline = None
        self.inline_kind = None
        if not spans:
            return
        if kind[0] == "h":
            blk = {"t": "h", "level": kind[1], "id": kind[2], "spans": spans}
            if self.heading is not None:
                blk = self.heading(kind[1], kind[2], spans)
            if blk:
                self.stack[-1].append(blk)
        else:
            self.stack[-1].append({"t": "p", "spans": spans})

    # -------------------------------------------------- parser
    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if self.skip:
            if tag in ("nav", "script", "style"):
                self.skip += 1
            return
        if tag in ("nav", "script", "style"):
            self.skip = 1
            return
        if self.pre is not None:
            return
        if tag == "pre":
            self._close_inline()
            self.pre = []
        elif tag in ("h1", "h2", "h3", "h4", "h5", "h6"):
            self._open_inline(("h", int(tag[1]), a.get("id", "")))
        elif tag == "p":
            if self.cell is None:
                self._open_inline()
        elif tag in ("ul", "ol"):
            self._close_inline()
            blk = {"t": "list", "ordered": tag == "ol", "items": []}
            self.stack[-1].append(blk)
            self.lists.append(blk)
        elif tag == "li":
            self._close_inline()
            if self.lists:
                item: list[dict] = []
                self.lists[-1]["items"].append(item)
                self.stack.append(item)
        elif tag == "table":
            self._close_inline()
            self.table = {"t": "table", "header": False, "rows": []}
        elif tag == "tr" and self.table is not None:
            self.table["rows"].append([])
        elif tag in ("td", "th") and self.table is not None:
            if tag == "th" and len(self.table["rows"]) == 1:
                self.table["header"] = True
            self.cell = []
        elif tag == "br":
            self.handle_data(BR)
        elif tag in ("code", "tt", "kbd", "samp"):
            self.fmt.append("c")
        elif tag in ("em", "i", "var", "cite"):
            self.fmt.append("i")
        elif tag in ("strong", "b"):
            self.fmt.append("b")
        elif tag == "a":
            href = a.get("href")
            self.href.append(self.link(href) if href else None)
        elif tag == "span":
            self.fmt.append("")

    def handle_endtag(self, tag):
        if self.skip:
            if tag in ("nav", "script", "style"):
                self.skip -= 1
            return
        if self.pre is not None:
            if tag == "pre":
                text = "".join(self.pre).replace("\r\n", "\n").replace("\r", "\n")
                text = "\n".join(l.rstrip() for l in text.split("\n")).strip("\n")
                self.pre = None
                if text.strip():
                    self.stack[-1].append({"t": "code", "lang": self.code_lang(text), "text": text})
            return
        if tag in ("h1", "h2", "h3", "h4", "h5", "h6", "p"):
            if self.cell is None:
                self._close_inline()
        elif tag == "li":
            self._close_inline()
            if len(self.stack) > 1:
                self.stack.pop()
        elif tag in ("ul", "ol"):
            self._close_inline()
            if self.lists:
                self.lists.pop()
        elif tag in ("td", "th") and self.table is not None and self.cell is not None:
            if self.table["rows"]:
                self.table["rows"][-1].append(_norm_spans(self.cell))
            self.cell = None
        elif tag == "table" and self.table is not None:
            self.table["rows"] = [r for r in self.table["rows"] if r]
            if self.table["rows"]:
                self.stack[-1].append(self.table)
            self.table = None
        elif tag in ("code", "tt", "kbd", "samp", "em", "i", "var", "cite", "strong", "b", "span"):
            if self.fmt:
                self.fmt.pop()
        elif tag == "a":
            if self.href:
                self.href.pop()

    def handle_data(self, data):
        if self.skip:
            return
        if self.pre is not None:
            self.pre.append(data)
            return
        s = span(data, self._cur_fmt(), self._cur_href())
        if self.cell is not None:
            self.cell.append(s)
            return
        if self.inline is None:
            if not data.strip():
                return
            self._open_inline()
        self.inline.append(s)

    def close(self):
        super().close()
        self._close_inline()
        return self.root


def html_to_blocks(text: str, **kw) -> list[dict]:
    p = HtmlBlocks(**kw)
    p.feed(text)
    return p.close()


def unescape(s: str) -> str:
    return html.unescape(s)
