"""C core, phases C7a-C7e: the documentation's pinned sources, downloads, zip archives, the
index with its search (core/docs/index, core/docs/fulltext) against DocsIndex on SQLite, the
HTML reader and the NASM/cppreference importers (core/docs/html, html_blocks, nasm_manual,
cppreference) against html.parser, html.unescape and asmdbg/docs/nasm.py, cppref.py, the call
examples and the SDL wiki (callgen.py, sdlwiki.py), the Win32 and DOS importers (win32docs.py,
dosdocs.py) and `asmdbg-core docs build`, whose docs.index must equal the Python one byte for
byte.

The C code (core/docs, base/http, base/sha256) is compared with what the Python version
uses: asmdbg/docs/sources.py for the pinned table and the download rules, zlib for DEFLATE
and zipfile for archives, through core/tests/docs_tool. Downloads go to a local HTTP server,
so the test needs no network; the real archives already downloaded (asmdbg docs build) are
read too when present.

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import functools
import hashlib
import http.server
import io
import random
import subprocess
import threading
import zipfile
import zlib
from pathlib import Path

import pytest

from asmdbg.docs import sources
from tests.conftest import _real_archive
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 - builds core/

DOCS_TOOL = BUILD / "tests" / "docs_tool.exe"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")


def docs_tool(*args: str) -> str:
    result = subprocess.run([str(DOCS_TOOL), *args], capture_output=True)
    assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
    return result.stdout.decode("utf-8").replace("\r\n", "\n")


# ------------------------------------------------------------------ pinned sources

def test_sources_match_python():
    expected = []
    for s in sources.SOURCES.values():
        for field in ("key", "title", "version", "url", "sha256", "filename", "license",
                      "license_url", "homepage", "attribution"):
            expected.append(f"{s.key}\t{field}\t{getattr(s, field)}")
        expected += [f"{s.key}\tfile\t{base}\t{path}\t{sha}" for base, path, sha in s.files]
    assert docs_tool("sources").splitlines() == expected


# ------------------------------------------------------------------ DEFLATE

def payloads() -> dict[str, bytes]:
    rng = random.Random(715)
    text = "".join(f"line {i}: {rng.choice(['mov', 'push', 'call', 'ret'])} rax, {i * 7}\n"
                   for i in range(20000)).encode()
    return {
        "empty": b"",
        "one_byte": b"x",
        "random": rng.randbytes(200_000),
        "zeros": bytes(300_000),
        "text": text,
        "mixed": b"".join(rng.randbytes(rng.randrange(1, 300)) * rng.randrange(1, 40)
                          for _ in range(2000)),
    }


STREAMS = [(level, strategy, wbits) for level in (0, 1, 6, 9)
           for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FIXED, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE)
           for wbits in (-15, -9)]


@pytest.mark.parametrize("name", list(payloads()))
def test_inflate_matches_zlib(tmp_path: Path, name: str):
    data = payloads()[name]
    expected = hashlib.sha256(data).hexdigest()
    for level, strategy, wbits in STREAMS:
        compressor = zlib.compressobj(level, zlib.DEFLATED, wbits, 9, strategy)
        raw = tmp_path / "stream.raw"
        raw.write_bytes(compressor.compress(data) + compressor.flush())
        got = docs_tool("inflate", str(raw), str(len(data))).strip()
        assert got == expected, (level, strategy, wbits)


def test_damaged_streams_fail_cleanly(tmp_path: Path):
    data = payloads()["text"]
    compressor = zlib.compressobj(9, zlib.DEFLATED, -15)
    stream = compressor.compress(data) + compressor.flush()
    rng = random.Random(1)
    raw = tmp_path / "stream.raw"
    for cut in (1, 10, len(stream) // 2, len(stream) - 1):
        raw.write_bytes(stream[:cut])
        assert docs_tool("inflate", str(raw), str(len(data))).startswith("error: ")
    for _ in range(30):
        damaged = bytearray(stream)
        damaged[rng.randrange(len(damaged))] ^= 1 << rng.randrange(8)
        raw.write_bytes(bytes(damaged))
        out = docs_tool("inflate", str(raw), str(len(data))).strip()
        # A flipped bit may still decode to bytes of the right size; then they differ.
        assert out.startswith("error: ") or out != hashlib.sha256(data).hexdigest()


# ------------------------------------------------------------------ zip

def zipfile_listing(path: Path) -> str:
    with zipfile.ZipFile(path) as z:
        return "".join(f"{i.filename}\t{i.file_size}\t{hashlib.sha256(z.read(i)).hexdigest()}\n"
                       for i in z.infolist())


def make_archive(path: Path) -> None:
    rng = random.Random(3)
    data = payloads()
    with zipfile.ZipFile(path, "w") as z:
        z.comment = b"archive comment " * 100
        z.writestr("folder/", b"")
        for level in (0, 1, 9):
            for name, payload in data.items():
                z.writestr(f"folder/{name}-{level}.bin", payload,
                           compress_type=zipfile.ZIP_DEFLATED, compresslevel=level)
        z.writestr("stored.txt", data["text"][:5000], compress_type=zipfile.ZIP_STORED)
        z.writestr("acentuação/ü.txt", "não ASCII".encode())
    # Entries written to a stream that cannot seek carry a data descriptor (sizes after the data).
    buffer = io.BytesIO()

    class Unseekable(io.RawIOBase):
        def writable(self):
            return True

        def write(self, b):
            return buffer.write(b)

    with zipfile.ZipFile(Unseekable(), "w", zipfile.ZIP_DEFLATED) as z:
        for i in range(5):
            with z.open(f"streamed{i}.bin", "w") as f:
                f.write(rng.randbytes(1000) * (i + 1))
    path.with_suffix(".streamed.zip").write_bytes(buffer.getvalue())


def test_zip_matches_zipfile(tmp_path: Path):
    archive = tmp_path / "made.zip"
    make_archive(archive)
    for path in (archive, archive.with_suffix(".streamed.zip")):
        assert docs_tool("zip", str(path)) == zipfile_listing(path), path.name


REAL_ZIPS = [("nasm", None), ("c", None), ("sdl", None)] + [("rbil", part) for part in
                                                ("inter61a.zip", "inter61b.zip", "inter61c.zip",
                                                 "inter61d.zip")]


@pytest.mark.parametrize("key,part", REAL_ZIPS, ids=lambda v: v or "")
def test_real_archives_match_zipfile(key: str, part: str | None):
    found = _real_archive(sources.SOURCES[key])
    if found is None:
        pytest.skip(f"{key} not downloaded (asmdbg docs build)")
    path = found / part if part else found
    assert docs_tool("zip", str(path)) == zipfile_listing(path)


def test_damaged_zip_fails_cleanly(tmp_path: Path):
    archive = tmp_path / "made.zip"
    make_archive(archive)
    good = archive.read_bytes()
    damaged = tmp_path / "damaged.zip"
    damaged.write_bytes(good[: len(good) // 2])
    assert docs_tool("zip", str(damaged)).startswith("error: not a zip archive")
    changed = bytearray(good)
    changed[good.index(b"line 0:", good.index(b"stored.txt")) + 2] ^= 0x20   # stored entry
    damaged.write_bytes(bytes(changed))
    assert "error: stored.txt: CRC-32 does not match" in docs_tool("zip", str(damaged))


# ------------------------------------------------------------------ fetch

@pytest.fixture
def http_folder(tmp_path: Path):
    """A local HTTP server for the files in tmp_path/www; yields (folder, base URL)."""
    www = tmp_path / "www"
    www.mkdir()
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(www))
    http.server.SimpleHTTPRequestHandler.log_message = lambda *args: None
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    yield www, f"http://127.0.0.1:{server.server_address[1]}/"
    server.shutdown()
    server.server_close()


def python_fetch(folder: Path, name: str, url: str, sha: str, offline: bool) -> list[str]:
    lines: list[str] = []
    src = sources.Source(key="x", title="X", version="1", url=url, sha256=sha, filename=name,
                         license="", license_url="", homepage="", attribution="")
    try:
        path = sources.fetch(src, folder, offline=offline,
                             progress=lambda message: lines.append(f"progress: {message}"))
        lines.append(f"ok: {path}")
    except sources.SourceError as e:
        lines.append(f"error: {e}")
    return lines


def c_fetch(folder: Path, name: str, url: str, sha: str, offline: bool) -> list[str]:
    args = ["fetch", str(folder), name, url, sha] + (["--offline"] if offline else [])
    return docs_tool(*args).splitlines()


def test_fetch_matches_python(tmp_path: Path, http_folder):
    www, base = http_folder
    payload = random.Random(9).randbytes(300_000)
    (www / "a.zip").write_bytes(payload)
    sha = hashlib.sha256(payload).hexdigest()
    wrong = "0" * 64
    steps = [
        ("offline before downloading", sha, True),
        ("download", sha, False),
        ("already there, offline", sha, True),
        ("already there, online: no download", sha, False),
        ("pinned hash differs, offline", wrong, True),
        ("pinned hash differs, online", wrong, False),
    ]
    results = {}
    for kind, run in (("py", python_fetch), ("c", c_fetch)):
        folder = tmp_path / kind
        results[kind] = [run(folder, "a.zip", base + "a.zip", pin, offline)
                         for _, pin, offline in steps]
        assert (folder / "a.zip").read_bytes() == payload
        assert not (folder / "a.zip.part").exists()
    for (label, *_), want, got in zip(steps, results["py"], results["c"]):
        assert got == [line.replace(str(tmp_path / "py"), str(tmp_path / "c")) for line in want], label


def test_fetch_failures_match_python(tmp_path: Path, http_folder):
    _www, base = http_folder
    url = base + "missing.zip"
    want = python_fetch(tmp_path / "py", "missing.zip", url, "0" * 64, False)
    got = c_fetch(tmp_path / "c", "missing.zip", url, "0" * 64, False)
    # urllib adds the server's reason phrase; WinHTTP is asked only for the status code.
    assert want == [f"progress: baixando {url}",
                    f"error: falha ao baixar {url}: HTTP Error 404: File not found"]
    assert got == [f"progress: baixando {url}", f"error: falha ao baixar {url}: HTTP Error 404"]
    assert not (tmp_path / "c" / "missing.zip.part").exists()


def test_sha256_file(tmp_path: Path):
    path = tmp_path / "data.bin"
    data = random.Random(4).randbytes(1_000_003)
    path.write_bytes(data)
    assert docs_tool("sha256", str(path)).strip() == hashlib.sha256(data).hexdigest()


# ------------------------------------------------------------------ index and search (C7b)

def sample_pages():
    from asmdbg.docs.model import Page, span

    def para(text):
        return {"t": "p", "spans": [span(text)]}

    return [
        Page(id="nasm/3.2", library="nasm", title="3.2 Pseudo-Instructions", kind="section",
             blocks=[{"t": "h", "level": 1, "id": "", "spans": [span("Pseudo-Instructions")]},
                     {"t": "h", "level": 2, "id": "section-3.2.1", "spans": [span("DB and Friends")]},
                     para("DB, DW, DD declare initialized data. Then RESB reserves space: it is "
                          "uninitialized. Café naïve résumé words with accents."),
                     {"t": "code", "lang": "nasm", "text": "db 0x55\nresb 64"}],
             keywords=["!db#section-3.2.1", "dw#section-3.2.1", "@resb", "~pseudo instruction"]),
        Page(id="sdl3/SDL_Init", library="sdl3", title="SDL_Init", kind="function",
             signature="bool SDL_Init(SDL_InitFlags flags);",
             blocks=[para("Initialize the SDL library. SDL_Init() simply forwards to SDL_InitSubSystem(). "
                          "Call it once before the window is created."),
                     {"t": "example", "variants": [{"lang": "c", "text": "SDL_Init(SDL_INIT_VIDEO);"}],
                      "official": True}],
             keywords=["sdl_init"]),
        Page(id="sdl3/SDL_InitSubSystem", library="sdl3", title="SDL_InitSubSystem", kind="function",
             blocks=[para("Compatibility function to initialize the SDL library.")],
             keywords=["sdl_initsubsystem"]),
        Page(id="c/io/printf", library="c", title="printf, fprintf", kind="function",
             blocks=[para("Loads the data from the given locations, converts them to character "
                          "string equivalents and writes the results to stdout. " * 6)],
             keywords=["printf", "fprintf", "@printf#format"]),
        Page(id="sdl3_ttf/TTF_Init", library="sdl3_ttf", title="TTF_Init", kind="function",
             blocks=[para("Initialize SDL_ttf.")], keywords=["ttf_init"]),
    ]


def write_sample(folder: Path) -> Path:
    from asmdbg.docs import index

    path = folder / "docs.sqlite"
    index.write(path, sample_pages(), {"sources": {"nasm": {"version": "x"}}})
    return path


def compare_queries(sqlite_path: Path, requests: list[tuple]) -> None:
    import json

    from asmdbg.docs.index import DocsIndex, plain_path

    expected_index = DocsIndex(sqlite_path)
    lines = "".join("\t".join(str(x) for x in r) + "\n" for r in requests)
    result = subprocess.run([str(DOCS_TOOL), "query", str(plain_path(sqlite_path))],
                            input=lines.encode("utf-8"), capture_output=True)
    assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
    got = result.stdout.decode("utf-8").replace("\r\n", "\n").splitlines()
    assert len(got) == len(requests)
    for request, line in zip(requests, got):
        kind = request[0]
        if kind == "search":
            expected = expected_index.search(request[3], limit=request[1], library=request[2] or None)
        elif kind == "lookup":
            expected = expected_index.lookup(request[2], library=request[1] or None)
        elif kind == "page":
            expected = expected_index.page(request[1])
        else:
            expected = expected_index.libraries()
        assert line == json.dumps(expected, ensure_ascii=False), request
    expected_index.close()


def test_index_search_matches_sqlite(tmp_path):
    path = write_sample(tmp_path)
    queries = ["db", "DB", "d", "sdl_init", "sdl_ini", "SDL_Init()", "initialize", "initialize sdl",
               "init", "library window", "cafe", "café", "naive resume", "RESB", "resb space",
               "printf", "print", "fprintf stdout", "string equivalents", "_", "", "  ", "pseudo",
               "pseudo instruction", "Initialize SDL_ttf", "é", "zzz", "writes the results"]
    requests = []
    for q in queries:
        for library in ("", "sdl3*", "nasm,c", "SDL3"):
            requests.append(("search", 50, library, q))
            requests.append(("search", 2, library, q))
            requests.append(("lookup", library, q))
    requests += [("page", p.id) for p in sample_pages()] + [("page", "missing"), ("libraries",)]
    compare_queries(path, requests)


def test_installed_index_matches_sqlite(tmp_path):
    import os
    import shutil
    import sqlite3

    installed = Path(os.environ.get("ASMDBG_DOCS_DIR") or
                     Path(os.environ.get("LOCALAPPDATA", "")) / "asmdbg" / "docs") / "docs.sqlite"
    if not installed.exists():
        pytest.skip("documentation not installed (asmdbg docs build)")
    from asmdbg.docs.index import export_plain, plain_path

    path = tmp_path / "docs.sqlite"
    shutil.copyfile(installed, path)
    export_plain(path, plain_path(path))
    con = sqlite3.connect(path)
    titles = [r[0] for r in con.execute("SELECT title FROM pages")]
    ids = [r[0] for r in con.execute("SELECT id FROM pages")]
    con.close()
    rng = random.Random(77)
    words = sorted({w for t in titles for w in t.replace("(", " ").replace(")", " ").split()})
    queries = ["mov", "sdl_init", "printf", "create window", "int 21h", "%define", "#include", "SDL_",
               "video mode", "a", "the", "é"] + rng.sample(words, 80) + [w[:3] for w in rng.sample(words, 30)]
    queries += [" ".join(rng.sample(words, 2)) for _ in range(30)]
    requests = []
    for q in queries:
        q = q.replace("\t", " ")
        library = rng.choice(["", "nasm", "c,sdl3*", "dos*", "win32"])
        requests += [("search", rng.choice([5, 50]), library, q), ("lookup", library, q)]
    requests += [("page", pid) for pid in rng.sample(ids, 20)] + [("libraries",)]
    compare_queries(path, requests)


# ------------------------------------------------------------------ HTML reader and importers (C7c)

def output_lines(text: str) -> list[str]:
    """The lines of docs_tool's output. Not str.splitlines(): JSON keeps U+2028 as it is, and
    splitlines() would cut there."""
    return text.split("\n")[:-1]


def unescape_cases() -> list[str]:
    from html.entities import html5

    cases = ["", "no reference", "a & b", "&", "&&", "&;", "&#", "&#;", "&#x", "&#x;", "&#X41;", "&#65",
             "&#65x", "&#x41g", "&#0;", "&#13;", "&#128;", "&#129;", "&#159;", "&#127;", "&#1;", "&#11;",
             "&#xD800;", "&#xDFFF;", "&#x10FFFF;", "&#x110000;", "&#65534;", "&#xFDD0;", "&#xFFFF;",
             "&#99999999999999999999;", "&#x0000000041;", "&amp", "&amp;", "&ampx", "&ampx;", "&AMP",
             "&notit;", "&notin;", "&noti", "&copy=1", "&lt;&gt;&quot;", "&ensp;", "&nbsp;x", "&ndash;",
             "&é;", "&ampé;", "&a" + "b" * 40 + ";", "&" + "x" * 31 + ";", "&" + "x" * 33,
             "&CounterClockwiseContourIntegral;", "&NotNestedGreaterGreater;", "&acE;", "&fjlig;",
             "x&\tamp;", "&am\np;", "&#x26;amp;", "&amp;amp;", "café &eacute; &Eacute"]
    cases += [f"&{name}" for name in sorted(html5)]
    cases += [f"[&{name}x]" for name in sorted(html5)[::7]]
    rng = random.Random(1216)
    alphabet = ["&", "#", ";", "x", "X", "0", "1", "9", "a", "f", "amp", "lt", "not", "in", "é", " ", "\t", "<"]
    cases += ["".join(rng.choice(alphabet) for _ in range(rng.randrange(1, 12))) for _ in range(2000)]
    return cases


def test_unescape_matches_html_unescape(tmp_path: Path):
    import html
    import json

    cases = unescape_cases()
    path = tmp_path / "cases.txt"
    path.write_text("".join(json.dumps(c, ensure_ascii=False) + "\n" for c in cases), encoding="utf-8")
    got = output_lines(docs_tool("unescape", str(path)))
    assert len(got) == len(cases)
    for case, line in zip(cases, got):
        assert json.loads(line) == html.unescape(case), case


def python_tokens(text: str) -> list[list]:
    from html.parser import HTMLParser

    class Recorder(HTMLParser):
        def __init__(self):
            super().__init__(convert_charrefs=True)
            self.tokens: list[list] = []

        def handle_starttag(self, tag, attrs):
            self.tokens.append(["start", tag, [[k, v or ""] for k, v in attrs]])

        def handle_startendtag(self, tag, attrs):
            self.tokens.append(["empty", tag, [[k, v or ""] for k, v in attrs]])

        def handle_endtag(self, tag):
            self.tokens.append(["end", tag, []])

        def handle_data(self, data):
            self.tokens.append(["text", data, []])

    recorder = Recorder()
    recorder.feed(text)
    recorder.close()
    return recorder.tokens


HTML_CASES = {
    "attributes": '<P Class="a  b" id=x data-v=\'1\' checked href="?a=1&copy=2&amp;b&lt;c&#38;d" ID="y">t</P>',
    "unquoted": "<a href=x>y</a><a href = 'q' >z</a><b c=>d</b><img src=a.png alt='' />",
    "self_closing": "<br/><br /><hr/>x<span/>y<p/>",
    "comments": "a<!-- c -->b<!---->c<!-->d<!--->e<!-- x --!>f<!-- unterminated",
    "declarations": "<!DOCTYPE html><!doctype x>a<![CDATA[ raw <b> ]]>b<?php x ?>c<!bogus>d",
    "end_tags": "a</>b</ x>c</B >d</p\nclass=x>e</3>f",
    "lone": "a < b <3 c <> d <",
    "lone_end": "x</",
    "script": "<script>if (a<b && c>d) { s = '</scripty>' }</SCRIPT >t&amp;<style>p{}&amp;</style>",
    "title": "<title>A &amp; <b>B</b></title>x",
    "unclosed_tag": "a<b c='unclosed>d",
    "unfinished_tag": "a<div class=x",
    "references_in_text": "x &amp y &notit; z &#x41;&#65 &ampx &copy=3 &",
    "plaintext": "a<plaintext>b</plaintext><b>c",
    "spaces": "<p>a\u00a0b\u2002c\u2028d\r\ne</p>",
    "attribute_junk": '<a b="c"d e>x</a><a "q"=1>y</a><a =b>z</a>',
}


@pytest.mark.parametrize("name", list(HTML_CASES))
def test_tokens_match_htmlparser(tmp_path: Path, name: str):
    import json

    path = tmp_path / "page.html"
    path.write_bytes(HTML_CASES[name].encode("utf-8"))
    got = [json.loads(line) for line in output_lines(docs_tool("tokens", str(path)))]
    assert got == python_tokens(HTML_CASES[name])


BLOCK_CASES = {
    "paragraphs": "<p>One <b>bold</b> and <i>italic <code>code</code></i>.</p>  <p> </p>loose <em>text</em>",
    "lists": "<ul><li>a</li>loose<li>b<ol><li>c<p>d</p></li></ol></li></ul><ul><li>never closed</ul>after",
    "tables": "<table><tr><th>H1</th><th>H2</th></tr><tr><td>a<br>b</td><td><p>c</p></td></tr>"
              "<tr></tr></table><table><tr><td>x<table><tr><td>inner</td></tr></table></td></tr></table>",
    "pre": "<pre>  mov rax, 1   \r\n\r\n  ret\r\n</pre><pre>   </pre><pre><b>bold</b> &amp; x</pre>",
    "skipped": "<nav>menu<nav>inner</nav>still</nav><script>x</script><style>y</style>kept",
    "headings": '<h1 id="t">Title <code>x</code></h1><h3>Sub</h3><h6 id="z">deep</h6><p>p</p>',
    "links": '<p><a href="other.html#x">link <b>bold</b></a> <a>none</a> <a href="">empty</a></p>',
    "breaks": "<p>a <br> b<br/>c <br></p><p><br>only</p><br><p>x</p>",
    "spaces": "<p>a\u00a0\u00a0b\u2002c\t\n d</p><p><span>s</span><span>t</span></p>",
    "cells": "<table><tr><td>a<p>b</p><code>c</code></td><td></td></tr></table>",
    "nested_formats": "<p><code>a<b>b</b><i>c</i></code><span>d</span>e</p>",
}


@pytest.mark.parametrize("name", list(BLOCK_CASES))
def test_blocks_match_html_to_blocks(tmp_path: Path, name: str):
    import json

    from asmdbg.docs.model import html_to_blocks

    path = tmp_path / "page.html"
    path.write_bytes(BLOCK_CASES[name].encode("utf-8"))
    got = docs_tool("blocks", str(path)).strip()
    assert got == json.dumps(html_to_blocks(BLOCK_CASES[name]), ensure_ascii=False)


def test_real_pages_tokens_match_htmlparser(tmp_path: Path):
    """Every NASM manual page and a sample of cppreference pages, token for token."""
    import json

    pages = []
    for key, wanted in (("nasm", lambda n: n.startswith("doc/html/") and n.endswith(".html")),
                        ("c", lambda n: "reference/en/c/" in n and n.endswith(".html"))):
        found = _real_archive(sources.SOURCES[key])
        if found is None:
            continue
        with zipfile.ZipFile(found) as z:
            names = [n for n in z.namelist() if wanted(n)]
            for n in names if key == "nasm" else random.Random(5).sample(names, 40):
                pages.append(z.read(n))
    if not pages:
        pytest.skip("NASM and cppreference not downloaded (asmdbg docs build)")
    path = tmp_path / "page.html"
    for data in pages:
        path.write_bytes(data)
        got = [json.loads(line) for line in output_lines(docs_tool("tokens", str(path)))]
        assert got == python_tokens(data.decode("utf-8"))


@pytest.mark.parametrize("key", ["nasm", "c", "sdl", "win32", "msdos", "rbil"])
def test_importer_matches_python(key: str):
    """The C importer builds the same pages as asmdbg/docs/nasm.py, cppref.py, sdlwiki.py,
    win32docs.py or dosdocs.py: blocks (the JSON the viewer receives), keywords, anchor titles
    and the body text the search indexes."""
    import json

    from asmdbg.docs import cppref, dosdocs, nasm, sdlwiki, win32docs
    from asmdbg.docs.model import blocks_text

    source = sources.SOURCES[key]
    found = _real_archive(source)
    if found is None:
        pytest.skip(f"{key} not downloaded (asmdbg docs build)")
    convert = {"nasm": nasm.convert_zip, "c": cppref.convert_archive, "sdl": sdlwiki.convert_archive,
               "win32": win32docs.convert_folder, "msdos": dosdocs.convert_msdos,
               "rbil": dosdocs.convert_rbil}[key]
    expected = [json.dumps({"page": p.to_json(), "keywords": p.keywords, "anchors": p.anchors,
                            "body": blocks_text(p.blocks)}, ensure_ascii=False)
                for p in convert(found, source.version)]
    got = output_lines(docs_tool("import", key, str(found), source.version))
    assert len(got) == len(expected)
    for want, line in zip(expected, got):
        assert line == want, json.loads(want)["page"]["id"]


# ------------------------------------------------------------------ C7d: call examples, SDL wiki


def python_calls(prototype, db) -> dict:
    from asmdbg.docs import callgen

    def call(generate):
        try:
            return generate(prototype, db)
        except callgen.GenError as error:
            return {"error": str(error)}

    item = {"name": prototype.name, "return": prototype.ret,
            "parameters": [[p.text, p.name] for p in prototype.params],
            "variadic": prototype.variadic, "inline": prototype.inline, "c": callgen.c_call(prototype)}
    item["sysv"] = call(callgen.nasm_sysv)
    item["win64"] = call(callgen.nasm_win64)
    return item


def test_sdl_calls_match_python():
    """Prototype, C call and both NASM calls (System V and Microsoft x64) of every SDL function
    page, generated from the same types as callgen.py (the importer only uses System V; the
    Win32 pages of C7e use x64)."""
    import json
    import re

    from asmdbg.docs import callgen, sdlwiki

    found = _real_archive(sources.SOURCES["sdl"])
    if found is None:
        pytest.skip("sdl not downloaded (asmdbg docs build)")
    files = sdlwiki.read_archive(found)
    db = callgen.TypeDB(sdlwiki.EXTERNAL_TYPES)
    meta = {}
    for key, text in files.items():
        foot = re.search(r"\n----+\n(.*)\s*$", text, re.S)
        kind = sdlwiki._kind(re.findall(r"\[(Category\w+)\]", foot.group(1)) if foot else [])
        meta[key] = (kind, sdlwiki._syntax(text))
        if meta[key][1] and kind != "function":
            db.add_code(meta[key][1])
    expected = []
    for (_folder, name), _text in sorted(files.items()):
        kind, syntax = meta[(_folder, name)]
        prototype = callgen.parse_proto(syntax) if kind == "function" and syntax else None
        if prototype is not None:
            expected.append(json.dumps({**python_calls(prototype, db), "page": name}, ensure_ascii=False))
    got = output_lines(docs_tool("calls", str(found)))
    assert len(got) == len(expected)
    for want, line in zip(expected, got):
        assert line == want, json.loads(want)["name"]


CALL_TYPES = [
    """typedef struct Point { int x, y; } Point;
    typedef struct { float x; float y; } FPoint;
    typedef struct { double a; int b; } Mixed;
    typedef struct { char tag; double value; } Tagged;
    typedef struct { int a[5]; } Big;
    typedef struct { Uint8 r, g, b, a; } Color;
    typedef struct { short s; } Small2;
    typedef struct { char c[3]; } Odd3;
    typedef union { int i; float f; } IntOrFloat;""",
    """/* nested records, bit-fields, enums */
    typedef struct Outer {
        struct { int a; int b; } inner;   // anonymous struct
        union { float f; int i; } u;
        unsigned flags : 3, more : 0x2;
        char name[0x10];
    } Outer, *OuterPtr;
    typedef enum { A_ONE = 1, A_TWO } Choice;
    typedef enum Other { O_X } Other;
    typedef void (SDLCALL *Callback)(void *userdata, int value);
    typedef Uint32 WindowID;
    typedef int Matrix[4];
    typedef struct Opaque Opaque;
    struct Named { long long q; float f; };
    #define FOO 1
    #define LONG_MACRO(x) \\
        typedef int NotRead;
    typedef unsigned long int ULI;
    typedef signed short SS;
    typedef WindowID AliasOfAlias;
    typedef struct Point Point;""",
]

CALL_PROTOTYPES = [
    "extern SDL_DECLSPEC Point SDLCALL make_point(int x, int y);",
    "FPoint fpoint(FPoint a, FPoint b);",
    "Mixed mixed(Mixed m, Tagged t);",
    "Big big(Big b, int n);",
    "void many(int a, int b, int c, int d, int e, int f, int g, short h, double i, float j);",
    "void floats(float a, double b, float c, double d, float e, double f, float g, double h, float i, double j);",
    "int printf_like(const char *fmt, ...);",
    "double vfloat(double a, int b, ...);",
    "Color color(Color c, Small2 s, Odd3 o, IntOrFloat u);",
    "Outer outer(Outer o, struct Named n, OuterPtr p);",
    "Choice pick(Choice c, enum Other e, WindowID id, ULI big, SS small, AliasOfAlias again);",
    "void callback(Callback cb, void (*inline_cb)(int), const char names[], int grid[2][3]);",
    "Opaque *opaque(Opaque *o, Opaque value);",
    "SDL_FORCE_INLINE int inline_fn(int a) { return a; }",
    "int reserved_names(int mov, int result, int rax, int section, int Result_);",
    "unsigned char uc(unsigned short us, signed char sc, bool b, long long ll, unsigned u, long int li);",
    "void SDL_ACQUIRE(lock) locked(SDL_Mutex *mutex, Matrix m) SDL_ALLOC_SIZE(1);",
    "int noname(int, const char *, unsigned);",
    "#define X 1\nint after_define(int a); /* comment */ // trailing",
    "not a prototype",
    "int five_structs(Mixed a, Mixed b, Mixed c, Mixed d);",
    "Tagged tagged(int a, int b, int c, int d, int e, Tagged t);",
    "void six_then_struct(int a, int b, int c, int d, int e, int f, Point p, Color c2);",
    "Big hidden_and_many(int a, int b, int c, int d, Big e, float f, Color g, Odd3 h);",
    "static inline void *SDL_memcpy4(void *dst, const void *src, size_t dwords)",
    "const char * SDLCALL SDL_GetError(void);",
    "int SDL_vsnprintf(char *text, size_t maxlen, const char *fmt, va_list ap) SDL_PRINTF_VARARG_FUNCV(3);",
]


def test_calls_match_python_on_edge_cases(tmp_path: Path):
    """Declaration shapes the real pages barely use: nested and anonymous records, bit-fields,
    arrays, function pointers, integer spellings, struct classes for both ABIs, stack arguments,
    variadic calls, names NASM reserves, attribute macros and text that is not a prototype."""
    import json

    from asmdbg.docs import callgen

    db = callgen.TypeDB()
    for code in CALL_TYPES:
        db.add_code(code)
    expected = []
    for code in CALL_PROTOTYPES:
        prototype = callgen.parse_proto(code)
        expected.append(json.dumps(python_calls(prototype, db) if prototype else {"parsed": False},
                                   ensure_ascii=False))
    path = tmp_path / "calls.json"
    path.write_text(json.dumps({"types": CALL_TYPES, "prototypes": CALL_PROTOTYPES}), encoding="utf-8")
    got = output_lines(docs_tool("calls-from", str(path)))
    assert got == expected


MARKDOWN_CASES = {
    "inline": "a `code` b ``x ` y`` c `unclosed and ``` run\n"
              "[link `]` text](http://x) and [a](b \"title\") [x] (y) [](z) [no close\n"
              "**bold *it* x** __b__ _i_ snake_case_name *a*b* <https://x.y> <http://> \n"
              "x <br> y <br/> z<br />w line\\*esc\\x a*b*c *not *x* end * lone\n"
              "[nested **bold [in](inner)**](outer) [`a`b`c`](d) [a`b](c)`]",
    "headings": "# Title\n## C#\n### Three ###\n#### Four ####x\n###### Six *note* [l](t)\n"
                "####### seven\n#nospace\n# \u00e9t\u00e9 *x* (y) [z]\n## \u0628\u0627\u0644\u0644\u063a\u0629 SDL3",
    "code": "```c\nint x;   \n\n```\ntext\n~~~\nplain\n~~~\n```\n   \n```\n``` cpp\nfoo\n```\n"
            "```sh\n$ ls\n```\n````\n```\nnested\n````\n```\nnever closed",
    "tables": "| a | b |\n|---|:--:|\n| `x|y` | z \\| w |\n|  |  |\n\n| no | header |\n| row | two |\n\n"
              "|  |  |\n|--|--|\n| only | body |\n\n|x|\n|-|\n|y|",
    "lists": "- one\n- two\n  continued\n  - nested\n  - nested two\n\n  after blank\n- three\n1. num\n"
             "2) paren\n\n10. ten\n\ntext after\n\n* star\n+ plus\n\n- a\n\n- b\n\n   - deep\nend",
    "quotes": "> quoted\n> more\n>\n> # head\n\n>   \n\n> - item\nnot quote\n---\n***\n___\n--\npara\nline two",
    "mixed": "para *one*\n- list right after\n| table | right |\n> quote right\n# heading right\n```\ncode\n```",
}


@pytest.mark.parametrize("name", list(MARKDOWN_CASES))
def test_markdown_matches_python(tmp_path: Path, name: str):
    """The Markdown reader against sdlwiki._Md on inputs made for the edges of its regular
    expressions and line rules (links kept as written)."""
    import json

    from asmdbg.docs import sdlwiki

    text = MARKDOWN_CASES[name]
    path = tmp_path / "page.md"
    path.write_bytes(text.encode("utf-8"))
    expected = sdlwiki._Md(lambda href: href).blocks(text.split("\n"))
    assert json.loads(docs_tool("markdown", str(path))) == expected


# ------------------------------------------------------------------ C7e: Win32, DOS, docs build

WIN32_INLINE = [
    "", "plain", "`code`", "``a`b``", "`unclosed", "``", "```x", "a ` b", "`a` `b", "a`", "`",
    "<b>x</b> and <br/>", "< not a tag", "<>", "x <y", "<y `z`",
    "[label](target)", "[l](t \"title\")", "[l](t 'x')", "[l](t \"x\" )", "[](x)", "[a](b c)",
    "[a]( b)", "[a [b] c](d)", "[**b**](u)", "**[a](b)**", "<a href=\"x\">*i*</a>",
    "**bold** and **x**y**", "****", "** a **", "*it* x*y* *z*w *a b* *\u00a0x* \u2013*q*\u2013 **",
    "a*b*", "_*x*_", "*a**b*", "*a*b", "x *a* y", "*a `b* c`", "caf\u00e9*x*", "*x*caf\u00e9",
    "\\*not\\* \\\\ \\q \\` \\|", "a & b < c > d \"e\" 'f'", "`<&>`",
]

WIN32_PAGES = [
    "---\ntitle: x\n---\n# T\n\npara\nline two\n\n## -description\n\ntext *i*",
    "---\nno end\n# X",
    "```c\nint a < b;\n```\n```  CPP\nx\n```\n```text\ny\n```\n``` \nz",
    "```\nunterminated",
    "## Heading <b>bold</b> \\ x\n### -param hWnd [in]\n### -field cbSize\n#### -returns\n"
    "## -see-also\n####### seven\n#nospace\n##### five",
    "| a | b |\n|---|:-:|\n| `x|y` | *z* |\n\n| only | row |\n\n| h |\n| x |\n\n|  |  |\n| a | b |\n| | |",
    "> [!NOTE]\n> Be careful.\n> More.\n\n> plain quote\n>> nested\n\n> [!warning] \n> x",
    "- one\n- two\n  continued\n* three\n\n1. first\n2. second\n3.bad\n\n  - indented\n<li>tag</li>\n- after",
    "text\n<table>\n<tr><td>x</td></tr>\n</table>\nmore text\n<p>para</p>\n<Pre>\nx",
    "line\n\n\n\nline2   \n   indented",
    "## Name (x)\n\n- `a`\n- b\n\n<dl>\n<dt>A</dt>\n<dd>B</dd>\n</dl>",
    "\r\nwindows\r\nlines\r\n", "--- not front matter at start? \nx",
    "1) not a list\n+ plus item\n-no space\n10. ten",
]


def win32_cases(seed: int) -> tuple[list[str], list[str]]:
    """The hand-made cases plus random text made of the tokens the expressions look at."""
    rng = random.Random(seed)
    tokens = ["*", "**", "`", "``", "<b>", "</b>", "<", ">", "[", "]", "(", ")", "\"", "\\", "\\*",
              "a", "bc", " ", "  ", "\t", "_", "#", "|", "-", "1.", "> ", "\n", "\u00a0", "\u2013",
              "\u00e9", "x\n", "## ", "### -param ", "```c\n", "```\n", "[!NOTE]", "---\n", "&", "'",
              ":", "- ", "* ", "+ "]

    def text(size: int) -> str:
        return "".join(rng.choice(tokens) for _ in range(rng.randrange(size)))

    inline = WIN32_INLINE + [text(25).replace("\n", " ") for _ in range(2000)]
    pages = WIN32_PAGES + [text(60) for _ in range(1500)]
    return inline, pages


def converted_lines(tmp_path: Path, mode: str, items: list[str]) -> list[str]:
    import json

    path = tmp_path / "cases.txt"
    path.write_text("".join(json.dumps(item) + "\n" for item in items), encoding="utf-8")
    return [json.loads(line) for line in output_lines(docs_tool(mode, str(path)))]


def test_win32_markdown_matches_python(tmp_path: Path):
    """Learn's Markdown into HTML (core/docs/win32_markdown) against win32docs.md_to_html and
    _inline_md: cases made for the edges of their expressions, random text, and the real files
    when downloaded."""
    from asmdbg.docs import win32docs

    inline, pages = win32_cases(715)
    found = _real_archive(sources.SOURCES["win32"])
    if found is not None:
        pages += [p.read_text(encoding="utf-8") for p in sorted(found.rglob("*.md"))]
    assert converted_lines(tmp_path, "win32-inline", inline) == [win32docs._inline_md(x) for x in inline]
    assert converted_lines(tmp_path, "win32-html", pages) == [win32docs.md_to_html(x) for x in pages]


CORE_EXE = BUILD / "asmdbg-core.exe"


def test_docs_build_matches_python(real_index):
    """`asmdbg-core docs build --offline` over the same downloads writes the same docs.index as
    the Python build, byte for byte (pages, terms and weights, keywords, body, compact JSON)."""
    folder = real_index.path.parent
    index = folder / "docs.index"
    expected = index.read_bytes()
    keys = list(real_index.meta()["sources"])
    try:
        result = subprocess.run([str(CORE_EXE), "docs", "build", "--offline", "--dir", str(folder),
                                 *keys], capture_output=True)
        assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
        pages = sum(library["pages"] for library in real_index.libraries())
        last = result.stdout.decode("utf-8").replace("\r\n", "\n").splitlines()[-1]
        assert last == f"indice: {index} ({pages} paginas)"
        got = index.read_bytes()
        assert len(got) == len(expected)
        assert got == expected
    finally:
        index.write_bytes(expected)


def test_docs_build_failures(tmp_path: Path):
    """An unknown source is a usage error (2); a source missing offline fails (1) with the
    download's message and leaves no index behind."""
    unknown = subprocess.run([str(CORE_EXE), "docs", "build", "--offline", "--dir", str(tmp_path),
                              "nope"], capture_output=True)
    assert unknown.returncode == 2
    assert b"fonte desconhecida: nope" in unknown.stderr
    missing = subprocess.run([str(CORE_EXE), "docs", "build", "--offline", "--dir", str(tmp_path),
                              "nasm"], capture_output=True)
    assert missing.returncode == 1
    assert b"rode 'asmdbg docs build' com rede" in missing.stderr
    assert not (tmp_path / "docs.index").exists()
