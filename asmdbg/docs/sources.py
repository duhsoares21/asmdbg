"""Fontes da documentacao: versao, URL, SHA256 e licenca fixos; download com conferencia."""

from __future__ import annotations

import hashlib
import os
import sys
import urllib.request
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class Source:
    key: str            # id da biblioteca no indice
    title: str
    version: str
    url: str
    sha256: str
    filename: str
    license: str
    license_url: str
    homepage: str
    attribution: str


NASM = Source(
    key="nasm",
    title="NASM - The Netwide Assembler",
    version="3.02",
    url="https://www.nasm.us/pub/nasm/releasebuilds/3.02/nasm-3.02-xdoc.zip",
    sha256="05c16373f980e65826dbeeadd9c83ea5c3a4007ec5f3430a30ade21975f204ae",
    filename="nasm-3.02-xdoc.zip",
    license="BSD-2-Clause",
    license_url="https://www.nasm.us/",
    homepage="https://www.nasm.us/",
    attribution="NASM manual, version 3.02. Copyright 1996-2025 the NASM Authors. "
                "Distributed under the 2-clause BSD license (see section 1.1.1). "
                "Converted to a different layout; the text is unchanged.",
)

CPPREF = Source(
    key="c",
    title="cppreference.com - C reference",
    version="20250209",
    url="https://github.com/PeterFeicht/cppreference-doc/releases/download/v20250209/html-book-20250209.tar.xz",
    sha256="ac50671a1f52d7f0ab0911d14450eb35e8c2f812edd0e426b2cd1e3d9db91d6f",
    filename="html-book-20250209.tar.xz",
    license="CC-BY-SA 3.0 / GFDL 1.3",
    license_url="https://en.cppreference.com/w/Cppreference:Copyright/CC-BY-SA",
    homepage="https://en.cppreference.com/w/c",
    attribution="C reference from cppreference.com (en.cppreference.com/w/c), by the cppreference.com "
                "contributors, dual-licensed under CC-BY-SA 3.0 and GFDL 1.3. Offline html-book "
                "20250209 (the archive linked from cppreference.com's Archives page). Only the C pages "
                "are used; they were converted to a different layout (site navigation removed), the "
                "text is unchanged. Each page links to its original on cppreference.com.",
)

SOURCES: dict[str, Source] = {s.key: s for s in (NASM, CPPREF)}


class SourceError(RuntimeError):
    pass


def docs_dir() -> Path:
    env = os.environ.get("ASMDBG_DOCS_DIR")
    if env:
        return Path(env)
    if sys.platform == "win32":
        base = os.environ.get("LOCALAPPDATA") or str(Path.home() / "AppData" / "Local")
        return Path(base) / "asmdbg" / "docs"
    base = os.environ.get("XDG_DATA_HOME") or str(Path.home() / ".local" / "share")
    return Path(base) / "asmdbg" / "docs"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch(src: Source, folder: Path, offline: bool = False, progress=None) -> Path:
    """Devolve o arquivo da fonte em ``folder``, baixando se faltar.

    O arquivo so e aceito com o SHA256 fixo; um arquivo local diferente e baixado de novo
    (ou recusado em modo offline)."""
    folder.mkdir(parents=True, exist_ok=True)
    dest = folder / src.filename
    if dest.exists():
        if sha256_file(dest) == src.sha256:
            return dest
        if offline:
            raise SourceError(f"{dest}: SHA256 diferente do esperado ({src.sha256})")
    if offline:
        raise SourceError(f"{src.filename} nao foi baixado ainda (rode 'asmdbg docs build' com rede)")
    part = dest.with_name(dest.name + ".part")
    if progress:
        progress(f"baixando {src.url}")
    req = urllib.request.Request(src.url, headers={"User-Agent": "asmdbg-docs"})
    h = hashlib.sha256()
    try:
        with urllib.request.urlopen(req, timeout=60) as resp, open(part, "wb") as out:
            for chunk in iter(lambda: resp.read(1 << 16), b""):
                h.update(chunk)
                out.write(chunk)
    except OSError as e:
        part.unlink(missing_ok=True)
        raise SourceError(f"falha ao baixar {src.url}: {e}") from e
    if h.hexdigest() != src.sha256:
        part.unlink(missing_ok=True)
        raise SourceError(f"{src.url}: SHA256 {h.hexdigest()} diferente do fixado {src.sha256}")
    os.replace(part, dest)
    return dest
