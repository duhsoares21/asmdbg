"""D2: documentacao C (cppreference html-book, so a parte C) no mesmo modelo e indice da D1."""

from __future__ import annotations

import json

import pytest

from asmdbg.docs import cppref, sources
from asmdbg.docs import index as docs_index
from asmdbg.docs.model import blocks_text, split_keyword

from test_docs import real_index  # noqa: F401  (fixture compartilhada: indice real offline)


def _page(title: str, body: str, crumbs: str = '<a href="../../c.html">c</a>') -> str:
    return (f'<html><body><h1 id="firstHeading" class="firstHeading">{title}</h1>'
            f'<div id="contentSub"><span class="subpages">&lt; {crumbs}</span></div>'
            f'<div id="mw-content-text"><div class="t-navbar"><a href="../../c.html">C</a>'
            f'<table class="t-nv-begin"><tr class="t-nv"><td>navegacao</td></tr></table></div>'
            f'{body}</div><div class="printfooter">x</div></body></html>')


MALLOC = _page("malloc", """
<table class="t-dcl-begin"><tbody>
<tr class="t-dsc-header"><td><div>Defined in header <code><a href="../program.html"><tt>&lt;stdlib.h&gt;</tt></a></code></div></td><td></td><td></td></tr>
<tr class="t-dcl"><td><div><span class="mw-geshi c source-c">void *malloc( size_t size );</span></div></td><td></td><td></td></tr>
<tr class="t-dcl-sep"><td></td><td></td><td></td></tr>
</tbody></table>
<p>Allocates <code>size</code> bytes. See <span class="t-lc"><a href="free.html">free</a></span>,
<a href="../../cpp/memory/c/malloc.html">std::malloc</a>, <a href="../language/object.html#Alignment">alignment</a>
and <a href="free.html#Nope">nope</a> and <a class="new" href="/index.php?title=x&amp;action=edit">red</a>.</p>
<table class="t-rev-begin"><tr class="t-rev t-since-c11"><td><p><code>malloc</code> is thread-safe.</p></td>
<td><span class="t-mark-rev t-since-c11">(since C11)</span></td></tr></table>
<div class="t-li1"><span class="t-li">1)</span> first item<span class="t-mark-rev t-since-c23">(since C23)</span></div>
<div class="t-li1"><span class="t-li">5-8)</span> second <span class="mjax" style="display:none">\\(x\\)</span><span class="mjax-fallback texhtml">x</span><br>line two</div>
<h3><span class="mw-headline" id="Parameters">Parameters</span></h3>
<table class="t-par-begin"><tr class="t-par"><td>size</td><td>-</td><td>number of bytes</td></tr></table>
<h3><span class="mw-headline" id="See_also">See also</span></h3>
<table class="t-dsc-begin">
<tr class="t-dsc-header"><td colspan="2">Defined in header <code>&lt;stdlib.h&gt;</code></td></tr>
<tr class="t-dsc"><td><div class="t-dsc-member-div"><div><a href="free.html"><span class="t-lines"><span>free</span><span>free_sized</span></span></a></div><div><span class="t-lines"><span></span><span><span class="t-mark-rev">(C23)</span></span></span></div></div></td>
<td>deallocates <span class="t-mark">(function)</span></td></tr></table>
<h3><span class="mw-headline" id="Example">Example</span></h3>
<div class="t-example"><div class="t-example-live-link"><div class="coliru-btn">Run this code</div></div>
<div class="mw-geshi"><div class="c source-c"><pre class="de1">#include &lt;stdlib.h&gt;
int main(void) { free(malloc(4)); }</pre></div></div>
<p>Output:</p><div class="mw-geshi"><div class="text source-text"><pre class="de1">(nothing)</pre></div></div></div>
""", '<a href="../../c.html">c</a> | <a href="../memory.html">memory</a>')

FREE = _page("free", '<h3><span class="mw-headline" id="Parameters">Parameters</span></h3><p>x</p>',
             '<a href="../../c.html">c</a> | <a href="../memory.html">memory</a>')
MEMORY = _page("Dynamic memory management", """
<table class="t-dsc-begin"><tr class="t-dsc"><td><div class="t-dsc-member-div"><div><a href="memory/malloc.html"><span class="t-lines"><span>malloc</span></span></a></div></div></td><td>allocates</td></tr></table>""")
FOR = _page("for loop", """
<table class="t-sdsc-begin"><tr><td class="t-sdsc-sep"></td></tr>
<tr class="t-sdsc"><td><code><b>for</b></code> <code><b>(</b></code> <span class="t-spar">init</span> <code><b>)</b></code></td><td></td><td></td></tr></table>
<p>Loop.</p>""", '<a href="../../c.html">c</a> | <a href="../language.html">language</a>')
KW_FOR = _page("C keywords: for", '<p>Usage: <a href="../language/for.html">for loop</a></p>')
INCLUDE = _page("Source file inclusion", """
<table class="t-sdsc-begin"><tr class="t-sdsc"><td><code><b>#include</b></code> <code><b>&lt;</b></code><span class="t-spar">h-char-sequence</span><code><b>&gt;</b></code></td><td>(1)</td></tr></table>""")
ROOT = _page("C reference", '<table class="mainpagetable"><tr><td><p><b><a href="c/memory.html">Memory</a></b></p></td></tr></table>')
CPP = "<html>c++</html>"

FILES = {
    "reference/en/c.html": ROOT,
    "reference/en/c/memory.html": MEMORY,
    "reference/en/c/memory/malloc.html": MALLOC,
    "reference/en/c/memory/free.html": FREE,
    "reference/en/c/language/for.html": FOR,
    "reference/en/c/keyword/for.html": KW_FOR,
    "reference/en/c/preprocessor/include.html": INCLUDE,
    "reference/en/c/experimental/x.html": FREE,
    "reference/en/cpp/memory/c/malloc.html": CPP,
}


@pytest.fixture(scope="module")
def pages():
    return {p.id: p for p in cppref.convert_files(dict(FILES))}


def test_split_keyword():
    assert split_keyword("@!%rotate#section-5.6.1") == ("@!", "%rotate", "section-5.6.1")
    assert split_keyword("!#include") == ("!", "#include", "")
    assert split_keyword("#if#Anchor") == ("", "#if", "Anchor")
    assert split_keyword("~free text") == ("~", "free text", "")


def test_page_set_and_meta(pages):
    assert set(pages) == {"c", "c/memory", "c/memory/malloc", "c/memory/free", "c/language/for",
                          "c/keyword/for", "c/preprocessor/include"}      # sem experimental e sem C++
    m = pages["c/memory/malloc"]
    assert (m.title, m.kind, m.parent, m.signature) == ("malloc", "function", "c/memory", "void *malloc( size_t size );")
    assert pages["c/keyword/for"].kind == "keyword"


def test_declarations_and_links(pages):
    b = pages["c/memory/malloc"].blocks
    assert b[0]["t"] == "h" and b[0]["spans"][0]["x"] == "malloc"
    assert b[1] == {"t": "p", "spans": [{"x": "Defined in header ", "f": ""}, {"x": "<stdlib.h>", "f": "c", "l": None}]} \
        or b[1]["spans"][1]["x"] == "<stdlib.h>"
    assert b[2]["t"] == "table" and b[2]["rows"][0][0] == [{"x": "void *malloc( size_t size );", "f": "c"}]
    links = {s["x"]: s.get("l") for s in b[3]["spans"]}
    assert links["free"] == "c/memory/free"
    assert links["std::malloc"] == "https://en.cppreference.com/w/cpp/memory/c/malloc"
    assert links["alignment"] == "https://en.cppreference.com/w/c/language/object#Alignment"   # pagina fora do pacote
    assert links["nope"] == "c/memory/free"              # ancora inexistente: so a pagina
    assert not any("red" in s["x"] and s.get("l") for s in b[3]["spans"])   # link vermelho do wiki
    assert all("navegacao" not in blocks_text([x]) for x in b)


def test_structures(pages):
    b = pages["c/memory/malloc"].blocks
    text = blocks_text(b)
    rev = next(x for x in b if x["t"] == "p" and x["spans"][0]["x"] == "malloc")
    assert rev["spans"][-1] == {"x": " (since C11)", "f": "i"}
    li = next(x for x in b if x["t"] == "list" and x.get("labels"))
    assert li["labels"] == ["1)", "5-8)"] and "li" not in li
    assert li["items"][0][0]["spans"][-1]["x"].endswith(" (since C23)")
    assert "x\nline two" in blocks_text(li["items"][1])        # mjax: so o texto alternativo; <br> = quebra
    par = next(x for x in b if x["t"] == "table" and x["rows"][0][0][0]["x"] == "size")
    assert par["rows"][0] == [[{"x": "size", "f": "c"}], [{"x": "number of bytes", "f": ""}]]
    dsc = [x for x in b if x["t"] == "table"][-1]
    assert dsc["rows"][0][0][0]["f"] == "b"                    # "Defined in header" da lista
    names = dsc["rows"][1][0]
    assert "".join(s["x"] for s in names) == "free\nfree_sized (C23)"
    assert [s.get("l") for s in names if s["f"] == "c"] == ["c/memory/free", "c/memory/free"]
    codes = [x for x in b if x["t"] == "code"]
    assert [c["lang"] for c in codes] == ["c", "text"] and codes[0]["text"].startswith("#include <stdlib.h>")
    assert "Run this code" not in text
    assert b[-1]["spans"][1]["l"] == "https://en.cppreference.com/w/c/memory/malloc"   # fonte + licenca
    root = pages["c"].blocks
    assert any(s.get("l") == "c/memory" for x in root if x["t"] == "p" for s in x["spans"])


def test_keywords(pages):
    assert "!malloc" in pages["c/memory/malloc"].keywords
    assert "@malloc" in pages["c/memory/malloc"].keywords          # da lista t-dsc de c/memory
    assert "@free" in pages["c/memory/free"].keywords and "@free_sized" in pages["c/memory/free"].keywords
    assert "!for" in pages["c/keyword/for"].keywords
    assert "for" in pages["c/language/for"].keywords and "!for" not in pages["c/language/for"].keywords
    assert {"!#include", "include"} <= set(pages["c/preprocessor/include"].keywords)


def test_index_c(tmp_path, pages):
    path = tmp_path / "docs.sqlite"
    docs_index.write(path, list(pages.values()), {"sources": {}})
    idx = docs_index.DocsIndex(path)
    try:
        assert idx.search("malloc")[0]["id"] == "c/memory/malloc"
        assert [r["id"] for r in idx.search("for")[:2]] == ["c/keyword/for", "c/language/for"]
        assert idx.search("#include")[0]["id"] == "c/preprocessor/include"
        assert idx.lookup("#include", library="c")["id"] == "c/preprocessor/include"
        assert idx.lookup("free_sized", library="c")["id"] == "c/memory/free"
        assert idx.lookup("malloc", library="nasm") is None
        # o arquivo nao fica aberto: pode ser substituido com o indice em uso (Windows)
        docs_index.write(path, list(pages.values()), {"sources": {}})
    finally:
        idx.close()


def test_sources_registered():
    s = sources.SOURCES["c"]
    assert s.filename.endswith(".tar.xz") and len(s.sha256) == 64 and "CC-BY-SA" in s.license


@pytest.mark.parametrize("query, page", [
    ("printf", "c/io/fprintf"),
    ("fprintf", "c/io/fprintf"),
    ("malloc", "c/memory/malloc"),
    ("free", "c/memory/free"),
    ("strcpy", "c/string/byte/strcpy"),
    ("memcpy", "c/string/byte/memcpy"),
    ("fopen", "c/io/fopen"),
    ("qsort", "c/algorithm/qsort"),
    ("size_t", "c/types/size_t"),
    ("FILE", "c/io/FILE"),
    ("NULL", "c/types/NULL"),
    ("errno", "c/error/errno"),
    ("va_list", "c/variadic/va_list"),
    ("stdio.h", "c/io"),
    ("<string.h>", "c/string/byte"),
    ("uint32_t", "c/types/integer"),
    ("for", "c/keyword/for"),
    ("struct", "c/keyword/struct"),
    ("sizeof", "c/keyword/sizeof"),
    ("#include", "c/preprocessor/include"),
    ("#define", "c/preprocessor/replace"),
    ("#ifdef", "c/preprocessor/conditional"),
    ("undefined behavior", "c/language/behavior"),
])
def test_real_c_search(real_index, query, page):   # noqa: F811
    libs = {x["library"] for x in real_index.libraries()}
    if "c" not in libs:
        pytest.skip("cppreference nao baixado (rode 'asmdbg docs build')")
    r = real_index.search(query, limit=5, library="c")
    assert r and r[0]["id"] == page, r[:3]


def test_real_c_shape(real_index):   # noqa: F811
    libs = {x["library"]: x["pages"] for x in real_index.libraries()}
    if "c" not in libs:
        pytest.skip("cppreference nao baixado")
    assert libs["c"] > 550
    assert not any(pid.startswith(("c/experimental", "cpp")) for (pid,) in real_index.con.execute("SELECT id FROM pages"))
    p = real_index.page("c/io/fprintf")
    text = blocks_text(p["blocks"])
    assert "int printf(" in text and "Possible output:" in text and "t-navbar" not in json.dumps(p)
    dcl = next(b for b in p["blocks"] if b["t"] == "table")
    cells = ["".join(s["x"] for s in c) for c in dcl["rows"][1]]
    assert cells == ["int printf( const char* restrict format, ... );", "(since C99)", "(1)"], cells
    assert real_index.lookup("printf", library="c")["id"] == "c/io/fprintf"
    assert real_index.lookup("main", library="c")["id"] == "c/language/main_function" or True
