"""D1: documentacao offline (modelo de pagina, importador do NASM, indice FTS5, servidor, CLI).

Os testes do manual real usam o zip ja baixado por 'asmdbg docs build' (pasta padrao ou
ASMDBG_DOCS_DIR); sem ele sao pulados. Nada e baixado durante os testes."""

from __future__ import annotations

import hashlib
import io
import json
import shutil
import urllib.request
import zipfile
from pathlib import Path

import pytest

from asmdbg.docs import build as docs_build
from asmdbg.docs import index as docs_index
from asmdbg.docs import nasm, sources
from asmdbg.docs.model import Page, blocks_text, html_to_blocks, span

# ---------------------------------------------------------------- modelo


def test_html_to_blocks_basic():
    blocks = html_to_blocks(
        '<p>Use <code>mov</code> and <em>see</em> <a href="x.html#a">this</a>.</p>'
        "<ul><li><p>one</p></li><li>two <code>x</code></li></ul>"
        "<pre>\r\n  mov eax, 1\r\n</pre>"
        "<table><tr><th>A</th><th>B</th></tr><tr><td>1</td><td><code>2</code></td></tr></table>",
        link=lambda h: "L:" + h, code_lang=lambda t: "nasm")
    assert [b["t"] for b in blocks] == ["p", "list", "code", "table"]
    p = blocks[0]["spans"]
    assert p[1] == {"x": "mov", "f": "c"}
    assert p[3]["f"] == "i" and p[5] == {"x": "this", "f": "", "l": "L:x.html#a"}
    assert blocks[1]["items"][1][0]["spans"][-1] == {"x": "x", "f": "c"}
    assert blocks[2] == {"t": "code", "lang": "nasm", "text": "  mov eax, 1"}
    assert blocks[3]["header"] is True and blocks[3]["rows"][1][1] == [{"x": "2", "f": "c"}]
    assert "mov eax, 1" in blocks_text(blocks)


# ---------------------------------------------------------------- NASM (sintetico)

def _chapter(fname: str, body: str) -> str:
    return (f'<html><body><div class="header"><nav><ul><li><a href="nasm00.html">Contents</a></li></ul></nav>'
            f'</div><div class="contents chapter">{body}</div></body></html>')


MINI = {
    "nasm05.html": _chapter("nasm05.html",
        '<h2 id="chapter-5">Chapter 5:&ensp;The NASM Preprocessor</h2><p>Intro.</p>'
        '<h3 id="section-5.6">5.6.&ensp;Multi-Line Macros: <code>%macro</code></h3>'
        '<p>See <a href="#section-5.6.1">5.6.1</a> and <a href="nasm08.html#section-8.1">8.1</a>.</p>'
        '<pre>\r\n%macro prologue 1\r\n</pre>'
        '<h4 id="section-5.6.1">5.6.1.&ensp;<code>%rotate</code>: Rotating</h4><p>Rotate.</p>'),
    "nasm08.html": _chapter("nasm08.html",
        '<h2 id="chapter-8">Chapter 8:&ensp;Assembler Directives</h2>'
        '<h3 id="section-8.1">8.1.&ensp;<code>BITS</code>: Target Processor Mode</h3><p>Bits.</p>'
        '<p>Ext <a href="https://www.nasm.us/">site</a>, <a href="nasm05.html">chapter</a>.</p>'),
    "nasmaf.html": _chapter("nasmaf.html",
        '<h2 id="appendix-F">Appendix F:&ensp;Instruction List</h2>'
        '<h3 id="section-F.1">F.1.&ensp;Introduction</h3><p>Intro.</p>'
        '<h4 id="section-F.1.3">F.1.3.&ensp;Integer data move instructions</h4>'
        '<pre>\r\nMOV              rm8,reg8                 SM0-1,8086\r\nMOVZX            reg16,rm8   8086\r\n</pre>'),
    "nasmix.html": '<div class="contents index"><ul><li><div class="term">\r\n<code>%macro</code>\r\n</div>'
                   '<div class="ref">\r\n<a href="nasm05.html#section-5.6">5.6</a>\r\n</div></li>'
                   '<li><div class="term">\r\nstructure types\r\n</div>'
                   '<div class="ref">\r\n<a href="nasm08.html#section-8.1">8.1</a>\r\n</div></li></ul></div>',
}


@pytest.fixture
def mini_pages():
    return {p.id: p for p in nasm.convert_files(dict(MINI), "9.99")}


def test_nasm_pages_split(mini_pages):
    assert set(mini_pages) == {"nasm", "nasm/5", "nasm/5.6", "nasm/8", "nasm/8.1", "nasm/F",
                               "nasm/F.1", "nasm/F.1.3"}
    p = mini_pages["nasm/5.6"]
    assert p.title == "5.6 Multi-Line Macros: %macro" and p.parent == "nasm/5"
    assert p.blocks[0] == {"t": "h", "level": 1, "id": "section-5.6",
                           "spans": [span("5.6 "), span("Multi-Line Macros: "), span("%macro", "c")]}
    h = [b for b in p.blocks if b["t"] == "h" and b["level"] == 2]
    assert h[0]["id"] == "section-5.6.1" and h[0]["spans"][0]["x"].startswith("5.6.1 ")
    assert [b for b in p.blocks if b["t"] == "code"][0]["lang"] == "nasm"
    assert mini_pages["nasm/F.1.3"].parent == "nasm/F.1"
    # capitulo lista as secoes; raiz lista os capitulos
    chap = mini_pages["nasm/5"]
    assert chap.blocks[-1]["items"][0][0]["spans"][0]["l"] == "nasm/5.6"
    assert [i[0]["spans"][0]["l"] for i in mini_pages["nasm"].blocks[-1]["items"]] == ["nasm/5", "nasm/8", "nasm/F"]


def test_nasm_links(mini_pages):
    links = [s.get("l") for b in mini_pages["nasm/5.6"].blocks if b["t"] == "p" for s in b["spans"]]
    assert "nasm/5.6#section-5.6.1" in links and "nasm/8.1" in links
    links = [s.get("l") for b in mini_pages["nasm/8.1"].blocks if b["t"] == "p" for s in b["spans"]]
    assert "https://www.nasm.us/" in links and "nasm/5" in links


def test_nasm_keywords(mini_pages):
    assert "%macro" in mini_pages["nasm/5.6"].keywords
    assert "!%rotate#section-5.6.1" in mini_pages["nasm/5.6"].keywords
    assert "@%macro" in mini_pages["nasm/5.6"].keywords
    assert "!bits" in mini_pages["nasm/8.1"].keywords
    assert "~structure types" in mini_pages["nasm/8.1"].keywords
    assert {"mov", "movzx"} <= set(mini_pages["nasm/F.1.3"].keywords)
    code = [b for b in mini_pages["nasm/F.1.3"].blocks if b["t"] == "code"][0]
    assert code["lang"] == "text"


# ---------------------------------------------------------------- indice

@pytest.fixture
def mini_index(tmp_path, mini_pages):
    path = tmp_path / "docs.sqlite"
    pages = list(mini_pages.values()) + [docs_build.licenses_page([sources.NASM])]
    docs_index.write(path, pages, {"sources": {}})
    idx = docs_index.DocsIndex(path)
    yield idx
    idx.close()


def test_index_exact_then_prefix_then_fts(mini_index):
    r = mini_index.search("%macro")
    assert r[0]["id"] == "nasm/5.6" and r[0]["anchor"] == ""
    r = mini_index.search("%rot")
    assert (r[0]["id"], r[0]["anchor"]) == ("nasm/5.6", "section-5.6.1")
    assert r[0]["section"] == "5.6.1 %rotate: Rotating"
    assert mini_index.search("BITS")[0]["id"] == "nasm/8.1"
    assert mini_index.search("movzx")[0]["id"] == "nasm/F.1.3"
    r = mini_index.search("rotate")             # texto do corpo (FTS)
    assert any(x["id"] == "nasm/5.6" for x in r)
    assert mini_index.search("structure types")[0]["id"] == "nasm/8.1"
    assert mini_index.search("   ") == []
    assert mini_index.search("bits", library="about") == []


def test_index_lookup_and_page(mini_index):
    assert mini_index.lookup("BITS") == {"id": "nasm/8.1", "anchor": "", "title": "8.1 BITS: Target Processor Mode"}
    assert mini_index.lookup("prologue") is None
    page = mini_index.page("nasm/5.6")
    assert page["library"] == "nasm" and page["blocks"][0]["t"] == "h"
    assert mini_index.page("nada") is None
    lic = mini_index.page("about/licenses")
    text = blocks_text(lic["blocks"])
    assert sources.NASM.sha256 in text and "BSD-2-Clause" in text
    assert {"library": "nasm", "pages": 8} in mini_index.libraries()


# ---------------------------------------------------------------- download (sem rede)

def _src_for(tmp_path, payload: bytes, sha: str | None = None) -> sources.Source:
    f = tmp_path / "remote" / "pkg.zip"
    f.parent.mkdir(parents=True, exist_ok=True)
    f.write_bytes(payload)
    return sources.Source(key="x", title="X", version="1", url=f.as_uri(),
                          sha256=sha or hashlib.sha256(payload).hexdigest(), filename="pkg.zip",
                          license="L", license_url="", homepage="", attribution="")


def test_fetch_checks_sha(tmp_path):
    src = _src_for(tmp_path, b"abc")
    got = sources.fetch(src, tmp_path / "dl")
    assert got.read_bytes() == b"abc"
    assert sources.fetch(src, tmp_path / "dl", offline=True) == got   # ja baixado: sem rede
    bad = _src_for(tmp_path, b"abc", sha="0" * 64)
    with pytest.raises(sources.SourceError, match="SHA256"):
        sources.fetch(bad, tmp_path / "dl2")
    assert not (tmp_path / "dl2" / "pkg.zip").exists() and not (tmp_path / "dl2" / "pkg.zip.part").exists()
    with pytest.raises(sources.SourceError, match="nao foi baixado"):
        sources.fetch(src, tmp_path / "dl3", offline=True)
    (tmp_path / "dl4").mkdir()
    (tmp_path / "dl4" / "pkg.zip").write_bytes(b"corrompido")
    with pytest.raises(sources.SourceError, match="diferente"):
        sources.fetch(src, tmp_path / "dl4", offline=True)
    assert sources.fetch(src, tmp_path / "dl4").read_bytes() == b"abc"   # com rede: baixa de novo


def test_docs_dir_env(monkeypatch, tmp_path):
    monkeypatch.setenv("ASMDBG_DOCS_DIR", str(tmp_path / "d"))
    assert sources.docs_dir() == tmp_path / "d"
    assert docs_build.index_path() == tmp_path / "d" / "docs.sqlite"


# ---------------------------------------------------------------- manual real

def _real_archive(src: sources.Source) -> Path | None:
    for folder in (sources.docs_dir(), Path.home() / "AppData" / "Local" / "asmdbg" / "docs"):
        z = folder / "downloads" / src.filename
        if z.exists() and sources.sha256_file(z) == src.sha256:
            return z
    return None


@pytest.fixture(scope="module")
def real_index(tmp_path_factory):
    """Indice real com todas as fontes ja baixadas (build offline, sem rede)."""
    found = {k: _real_archive(s) for k, s in sources.SOURCES.items()}
    found = {k: v for k, v in found.items() if v is not None}
    if "nasm" not in found:
        pytest.skip("manual do NASM nao baixado (rode 'asmdbg docs build')")
    folder = tmp_path_factory.mktemp("docs")
    (folder / "downloads").mkdir()
    for z in found.values():
        shutil.copy(z, folder / "downloads" / z.name)

    def no_net(*a, **k):
        raise AssertionError("o build offline tentou usar a rede")

    orig = urllib.request.urlopen
    urllib.request.urlopen = no_net
    try:
        info = docs_build.build(folder, only=list(found), offline=True, progress=lambda *_: None)
    finally:
        urllib.request.urlopen = orig
    idx = docs_index.DocsIndex(Path(info["path"]))
    yield idx
    idx.close()


@pytest.mark.parametrize("query, page, anchor", [
    ("%macro", "nasm/5.6", ""),
    ("%define", "nasm/5.3", "section-5.3.1"),
    ("%include", "nasm/5.9", "section-5.9.1"),
    ("%if", "nasm/5.7", "section-5.7.1"),
    ("%rep", "nasm/5.8", ""),
    ("%assign", "nasm/5.3", "section-5.3.8"),
    ("%strcat", "nasm/5.4", "section-5.4.1"),
    ("BITS", "nasm/8.1", ""),
    ("default", "nasm/8.2", ""),
    ("section", "nasm/8.3", ""),
    ("extern", "nasm/8.5", ""),
    ("global", "nasm/8.7", ""),
    ("times", "nasm/3.2", "section-3.2.5"),
    ("resb", "nasm/3.2", "section-3.2.2"),
    ("equ", "nasm/3.2", "section-3.2.4"),
    ("incbin", "nasm/3.2", "section-3.2.3"),
    ("struc", "nasm/6.14", "section-6.14.1"),
    ("istruc", "nasm/6.14", "section-6.14.2"),
    ("align", "nasm/6.15", "section-6.15.1"),
    ("win64", "nasm/9.7", ""),
    ("mov", "nasm/F.1.3", ""),
    ("lea", "nasm/F.1.4", ""),
    ("syscall", "nasm/F.1.21", ""),
    ("license", "about/licenses", ""),
])
def test_real_manual_search(real_index, query, page, anchor):
    r = real_index.search(query, limit=5, library="about" if page.startswith("about/") else "nasm")
    assert r and (r[0]["id"], r[0]["anchor"]) == (page, anchor), r[:3]


def test_real_manual_shape(real_index):
    libs = {x["library"]: x["pages"] for x in real_index.libraries()}
    assert libs["nasm"] > 200 and libs["about"] == 2
    meta = real_index.meta()
    assert meta["sources"]["nasm"]["sha256"] == sources.NASM.sha256
    # todo link interno aponta para uma pagina e ancora que existem
    con = real_index.con
    pages = {pid: json.loads(js) for pid, js in con.execute("SELECT id, json FROM pages")}
    anchors = {pid: {b.get("id") for b in p["blocks"] if b["t"] == "h"} for pid, p in pages.items()}
    broken = []

    def walk(blocks, pid):
        for b in blocks:
            spans = b.get("spans", [])
            if b["t"] == "list":
                for item in b["items"]:
                    walk(item, pid)
            if b["t"] == "table":
                spans = [s for row in b["rows"] for c in row for s in c]
            for s in spans:
                link = s.get("l")
                if not link or "://" in link or link.startswith(("news:", "mailto:")):
                    continue
                target, _, anchor = link.partition("#")
                if target not in pages or (anchor and anchor not in anchors[target]):
                    broken.append((pid, link))

    for pid, p in pages.items():
        walk(p["blocks"], pid)
    assert not broken, broken[:10]
    assert real_index.lookup("%macro")["id"] == "nasm/5.6"
    home = real_index.page("about/index")
    assert home and any(s.get("l") == "nasm" for s in home["blocks"][1]["items"][0][0]["spans"])
    assert real_index.lookup("rsp") is None or real_index.lookup("rsp")["id"].startswith("nasm/")


# ---------------------------------------------------------------- servidor e CLI

def test_server_docs_commands(monkeypatch, tmp_path, mini_pages):
    from asmdbg.ui.server import INLINE_CMDS, Server

    monkeypatch.setenv("ASMDBG_DOCS_DIR", str(tmp_path))
    assert {"docs_search", "docs_page", "docs_lookup", "docs_status"} <= INLINE_CMDS
    out = io.StringIO()
    srv = Server(out=out)
    assert srv.cmd_docs_status()["installed"] is False
    with pytest.raises(FileNotFoundError, match="docs build"):
        srv.cmd_docs_search("x")
    docs_index.write(tmp_path / "docs.sqlite", list(mini_pages.values()), {"sources": {}})
    st = srv.cmd_docs_status()
    assert st["installed"] and {"library": "nasm", "pages": 8} in st["libraries"]
    assert srv.cmd_docs_search("%macro")["results"][0]["id"] == "nasm/5.6"
    assert srv.cmd_docs_page("nasm/8.1")["title"] == "8.1 BITS: Target Processor Mode"
    assert srv.cmd_docs_lookup("bits")["hit"]["id"] == "nasm/8.1"
    with pytest.raises(ValueError):
        srv.cmd_docs_page("nasm/99")


def test_cli_docs(monkeypatch, tmp_path, mini_pages, capsys):
    from asmdbg.cli import main

    assert main(["docs", "search", "bits", "--dir", str(tmp_path)]) == 2
    docs_index.write(tmp_path / "docs.sqlite", list(mini_pages.values()), {"sources": {}})
    assert main(["docs", "search", "bits", "--dir", str(tmp_path)]) == 0
    assert "nasm/8.1" in capsys.readouterr().out
    assert main(["docs", "page", "nasm/8.1", "--dir", str(tmp_path)]) == 0
    assert "Bits." in capsys.readouterr().out
    assert main(["docs", "build", "--only", "nada", "--dir", str(tmp_path)]) == 2
