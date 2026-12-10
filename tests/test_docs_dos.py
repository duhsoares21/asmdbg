"""Documentacao do MS-DOS (Microsoft, MS-DOS 2.0, MIT) e Ralf Brown's Interrupt List (release 61)."""

from __future__ import annotations

import json
import re

import pytest

from asmdbg.docs import dosdocs, index, sources
from asmdbg.docs.model import Page

from conftest import _real_archive  # noqa: F401


@pytest.fixture(scope="module")
def msdos_pages():
    folder = _real_archive(sources.MSDOS)
    if folder is None:
        pytest.skip("documentos do MS-DOS nao baixados (rode 'asmdbg docs build')")
    return {p.id: p for p in dosdocs.convert_msdos(folder)}


@pytest.fixture(scope="module")
def rbil_pages():
    folder = _real_archive(sources.RBIL)
    if folder is None:
        pytest.skip("interrupt list nao baixada (rode 'asmdbg docs build')")
    return {p.id: p for p in dosdocs.convert_rbil(folder)}


def _spans(blocks):
    for b in blocks:
        yield from b.get("spans", [])
        if b["t"] == "table":
            for row in b["rows"]:
                for cell in row:
                    yield from cell
        if b["t"] == "list":
            for item in b["items"]:
                yield from _spans(item)


def test_sources_pinned():
    assert sources.SOURCES["msdos"].license == "MIT" and len(sources.MSDOS.files) == 9
    assert [rel for _, rel, _ in sources.RBIL.files] == list(dosdocs.RBIL_PARTS)
    assert all(re.fullmatch(r"[0-9a-f]{64}", sha) for _, _, sha in sources.MSDOS.files + sources.RBIL.files)


def test_msdos_syscalls(msdos_pages):
    calls = [p for p in msdos_pages.values() if p.kind == "syscall"]
    assert len(calls) == 36 and all(p.signature.startswith("INT 21h, AH = ") for p in calls)   # todos com numero
    alloc = msdos_pages["dos/syscall/Alloc"]
    assert alloc.title == "Alloc - allocate memory" and alloc.signature == "INT 21h, AH = 48h"
    code = next(b["text"] for b in alloc.blocks if b["t"] == "code")
    assert "MOV     AH,Alloc" in code and "error_not_enough_memory" in code      # texto original
    nums = {p.id.rsplit("/", 1)[1]: p.signature[-3:] for p in calls}
    assert (nums["Exit"], nums["Read"], nums["Exec"], nums["GetVersion"], nums["Dup"]) == ("4Ch", "3Fh", "4Bh", "30h", "45h")
    idx = msdos_pages["dos/syscall"]
    assert any(b["t"] == "list" and len(b["items"]) == 36 for b in idx.blocks)
    for doc in ("int24", "devdriv", "ansi", "config", "utility", "incomp"):
        assert msdos_pages[f"dos/{doc}"].blocks[2]["t"] == "code"


def test_rbil_core_entries(rbil_pages):
    p = rbil_pages["dosint/2109"]
    assert p.title == "INT 21h AH=09h: WRITE STRING TO STANDARD OUTPUT"
    assert p.blocks[1]["spans"][0]["x"] == "INT 21 - DOS 1+ - WRITE STRING TO STANDARD OUTPUT"
    assert "DS:DX -> '$'-terminated string" in p.blocks[2]["text"]
    see = [s for s in p.blocks[3]["spans"] if s.get("l")]
    assert [s["l"] for s in see] == ["dosint/2102", "dosint/2106"]
    assert rbil_pages["dosint/214c"].title == "INT 21h AH=4Ch: TERMINATE WITH RETURN CODE"
    assert rbil_pages["dosint/1000"].title == "INT 10h AH=00h: SET VIDEO MODE"
    assert rbil_pages["dosint/00"].title == "INT 00h: DIVIDE ERROR"
    assert rbil_pages["dosint/330000"].title == "INT 33h AX=0000h: RESET DRIVER AND READ STATUS"
    # so o nucleo: nada de programas de terceiros (ex.: a entrada 'K' do WCED no INT 21h/AX=0A00h)
    assert not any("WCED" in p.signature for p in rbil_pages.values())
    assert dosdocs.rbil_selected("21", "D") and not dosdocs.rbil_selected("21", "N") and not dosdocs.rbil_selected("2F", "V")
    groups = {pid for pid in rbil_pages if re.fullmatch(r"dosint/int[0-9a-f]{2}", pid)}
    assert {"dosint/int10", "dosint/int16", "dosint/int1a", "dosint/int20", "dosint/int21", "dosint/int33"} <= groups


def test_all_links_resolve(msdos_pages, rbil_pages):
    pages = {**msdos_pages, **rbil_pages}
    links = [s["l"] for p in pages.values() for s in _spans(p.blocks) if s.get("l")]
    assert len(links) > 3000
    broken = [l for l in links if l.split("#")[0] not in pages]
    assert broken == []


def test_index_search_and_f1(real_index):
    libs = {x["library"] for x in real_index.libraries()}
    if not {"dos", "dosint"} <= libs:
        pytest.skip("indice sem as fontes do DOS")
    hits = real_index.search("write string to standard output", library="dosint")
    assert hits and hits[0]["id"] == "dosint/2109"
    assert real_index.lookup("21h", "nasm,dos*")["id"] == "dosint/int21"
    assert real_index.lookup("alloc", "nasm,dos*")["id"] == "dos/syscall/Alloc"
    assert real_index.lookup("int 21h/ah=4ch", "dos*")["id"] == "dosint/214c"
    home = real_index.page("about/index")
    targets = {s.get("l") for s in _spans(home["blocks"])}
    assert {"dos/index", "dosint/index"} <= targets
    lic = json.dumps(real_index.page("about/licenses"))
    assert "MS-DOS 2.0" in lic and "Ralf Brown" in lic and "INTERRUP.1ST" in lic


def test_docs_status_offers_update_for_new_sources(tmp_path, monkeypatch):
    """Indice de uma versao anterior (sem as fontes do DOS): o servidor lista o que falta e a UI oferece atualizar."""
    import io

    from asmdbg.ui.server import Server

    monkeypatch.setenv("ASMDBG_DOCS_DIR", str(tmp_path))
    old = {k: {"version": s.version, "sha256": s.sha256, "license": s.license}
           for k, s in sources.SOURCES.items() if k not in ("msdos", "rbil")}
    index.write(tmp_path / "docs.sqlite", [Page(id="x", library="nasm", title="x")], {"sources": old})
    st = Server(out=io.StringIO()).cmd_docs_status()
    assert st["installed"] and [m["key"] for m in st["missing_sources"]] == ["msdos", "rbil"]
