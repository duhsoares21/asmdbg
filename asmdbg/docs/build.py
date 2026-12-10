"""asmdbg docs build: baixa as fontes (versao + SHA256 fixos), converte e grava o indice."""

from __future__ import annotations

from pathlib import Path

from asmdbg.docs import cppref, dosdocs, index, nasm, sdlwiki, win32docs
from asmdbg.docs.model import Page, span
from asmdbg.docs.sources import SOURCES, Source, docs_dir, fetch

IMPORTERS = {"nasm": nasm.convert_zip, "c": cppref.convert_archive, "sdl": sdlwiki.convert_archive,
             "win32": win32docs.convert_folder, "msdos": dosdocs.convert_msdos, "rbil": dosdocs.convert_rbil}
# pagina inicial de cada biblioteca de uma fonte: (rotulo, pagina); None = titulo da fonte
ROOTS: dict[str, list[tuple[str | None, str]]] = {
    "nasm": [(None, "nasm")], "c": [(None, "c")],
    "sdl": [("SDL3", "sdl3/FrontPage"), ("SDL3_ttf", "sdl3_ttf/FrontPage"),
            ("SDL3_image", "sdl3_image/FrontPage"), ("SDL3_mixer", "sdl3_mixer/FrontPage")],
    "win32": [("Win32: windows and buttons", "win32/index")],
    "msdos": [("MS-DOS 2.0: system calls and technical documents", "dos/index")],
    "rbil": [("x86/MS-DOS interrupts (Ralf Brown's Interrupt List)", "dosint/index")],
}


def index_path(folder: Path | None = None) -> Path:
    return (folder or docs_dir()) / "docs.sqlite"


def licenses_page(sources: list[Source]) -> Page:
    blocks: list[dict] = [
        {"t": "h", "level": 1, "id": "", "spans": [span("Licenses and attribution")]},
        {"t": "p", "spans": [span("The documentation below was downloaded from the official sources listed here, "
                                  "checked against a pinned SHA256 and converted to this viewer's layout. "
                                  "The text is unchanged and remains under the license of each source.")]},
    ]
    for s in sources:
        blocks.append({"t": "h", "level": 2, "id": s.key, "spans": [span(f"{s.title} {s.version}")]})
        if s.files:
            bases = sorted({b for b, _, _ in s.files})
            rows = [[[span("License")], [span(s.license, "", s.license_url)]]]
            rows += [[[span("Source")], [span(b, "c", b)]] for b in bases]
            rows.append([[span("Files")], [span(f"{len(s.files)} files, each pinned by SHA256")]])
        else:
            rows = [[[span("License")], [span(s.license, "", s.license_url)]],
                    [[span("Source")], [span(s.url, "c", s.url)]],
                    [[span("SHA256")], [span(s.sha256, "c")]]]
        rows.append([[span("Homepage")], [span(s.homepage, "", s.homepage)]])
        blocks.append({"t": "table", "header": False, "rows": rows})
        blocks.append({"t": "p", "spans": [span(s.attribution)]})
        if s.key == "nasm":
            blocks.append({"t": "p", "spans": [span("Full license text: "),
                                               span("1.1.1 License", "", "nasm/1.1#section-1.1.1")]})
    return Page(id="about/licenses", library="about", title="Licenses and attribution", kind="index",
                blocks=blocks, keywords=["licenses", "license", "attribution"])


def home_page(sources: list[Source]) -> Page:
    items = [[{"t": "p", "spans": [span(label or f"{s.title} {s.version}", "", target)]}]
             for s in sources for label, target in ROOTS.get(s.key, [(None, s.key)])]
    items.append([{"t": "p", "spans": [span("Licenses and attribution", "", "about/licenses")]}])
    return Page(id="about/index", library="about", title="Offline documentation", kind="index", blocks=[
        {"t": "h", "level": 1, "id": "", "spans": [span("Offline documentation")]},
        {"t": "list", "ordered": False, "items": items},
    ])


def build(folder: Path | None = None, only: list[str] | None = None, offline: bool = False,
          progress=print) -> dict:
    folder = folder or docs_dir()
    keys = only or list(SOURCES)
    unknown = [k for k in keys if k not in SOURCES]
    if unknown:
        raise ValueError(f"fonte desconhecida: {', '.join(unknown)} (conhecidas: {', '.join(SOURCES)})")
    pages: list[Page] = []
    used: list[Source] = []
    for key in keys:
        src = SOURCES[key]
        archive = fetch(src, folder / "downloads", offline=offline, progress=progress)
        progress(f"convertendo {src.title} {src.version}")
        got = IMPORTERS[key](archive, src.version)
        progress(f"  {len(got)} paginas")
        pages += got
        used.append(src)
    pages.append(licenses_page(used))
    pages.append(home_page(used))
    meta = {"sources": {s.key: {"version": s.version, "sha256": s.sha256, "license": s.license} for s in used}}
    out = index_path(folder)
    index.write(out, pages, meta)
    progress(f"indice: {out} ({len(pages)} paginas)")
    return {"path": str(out), "pages": len(pages), "sources": [s.key for s in used]}
