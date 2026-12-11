"""Fontes de mapa de bits da pagina de codigo 437 (X6) para a ROM do VGA emulado e a Tela DOS.

O asmdbg nao traz glifos proprios: le as fontes OEM de mapa de bits que acompanham o Windows
(``%WINDIR%\\Fonts``), no formato .FON (executavel NE com recursos FNT 2.0/3.0):

- 8x8: ``cga80woa.fon`` (a fonte do CGA em 80 colunas, pagina 437);
- 8x16: ``vgaoem.fon`` (8x12, a do console OEM), centrada em 16 linhas como no VGA. Os caracteres de
  moldura e de bloco (B0h-DFh) repetem a primeira/ultima linha para continuar ligados na celula de 16.

Sem as fontes (outro sistema, pasta diferente) as funcoes devolvem None: o INT 10h segue sem desenhar
texto no modo 13h e a Tela DOS desenha com a fonte de tela da interface.
"""

from __future__ import annotations

import functools
import os
import struct
from pathlib import Path


def _fonts_dir() -> Path:
    return Path(os.environ.get("WINDIR", r"C:\Windows")) / "Fonts"


def read_fon(path: Path, height: int, width: int = 8) -> dict[int, bytes] | None:
    """Glifos (codigo -> linhas, 1 byte por linha) da fonte de 'height' linhas do .FON; None se nao ha."""
    try:
        d = Path(path).read_bytes()
        ne = struct.unpack_from("<I", d, 0x3C)[0]
        if d[ne:ne + 2] != b"NE":
            return None
        rt = ne + struct.unpack_from("<H", d, ne + 0x24)[0]
        shift = struct.unpack_from("<H", d, rt)[0]
        p = rt + 2
        while True:
            tid = struct.unpack_from("<H", d, p)[0]
            if tid == 0:
                return None
            cnt = struct.unpack_from("<H", d, p + 2)[0]
            p += 8
            for _ in range(cnt):
                off = struct.unpack_from("<H", d, p)[0]
                p += 12
                if tid != 0x8008:
                    continue
                o = off << shift
                ver = struct.unpack_from("<H", d, o)[0]
                h = struct.unpack_from("<H", d, o + 0x58)[0]
                w = struct.unpack_from("<H", d, o + 0x56)[0]
                if h != height or w not in (0, width):
                    continue
                first, last = d[o + 0x5F], d[o + 0x60]
                table = o + (0x76 if ver == 0x200 else 0x94)
                glyphs: dict[int, bytes] = {}
                for c in range(first, last + 1):
                    if ver == 0x200:
                        gw, go = struct.unpack_from("<HH", d, table + 4 * (c - first))
                    else:
                        gw, go = struct.unpack_from("<HI", d, table + 6 * (c - first))
                    if gw != width:
                        continue
                    glyphs[c] = bytes(d[o + go:o + go + height])
                return glyphs
    except (OSError, struct.error, IndexError):
        return None


def _table(glyphs: dict[int, bytes] | None, height: int) -> bytes | None:
    if not glyphs or not any(glyphs.get(c) for c in range(0x41, 0x5B)):
        return None
    out = bytearray(256 * height)
    for c, rows in glyphs.items():
        out[c * height:c * height + len(rows)] = rows[:height]
    return bytes(out)


@functools.lru_cache(maxsize=1)
def font8x8() -> bytes | None:
    """256 glifos de 8x8 (2048 bytes) ou None."""
    return _table(read_fon(_fonts_dir() / "cga80woa.fon", 8), 8)


@functools.lru_cache(maxsize=1)
def font8x16() -> bytes | None:
    """256 glifos de 8x16 (4096 bytes) ou None."""
    g12 = read_fon(_fonts_dir() / "vgaoem.fon", 12)
    if not g12:
        return None
    out = bytearray(256 * 16)
    for c, rows in g12.items():
        rows = rows[:12].ljust(12, b"\0")
        if 0xB0 <= c <= 0xDF:               # moldura e blocos: ligados de uma celula para a outra
            top, bottom = rows[:1] * 2, rows[-1:] * 2
        else:
            top = bottom = b"\0\0"
        out[c * 16:c * 16 + 16] = top + rows + bottom
    return _table({c: bytes(out[c * 16:c * 16 + 16]) for c in range(256)}, 16)
