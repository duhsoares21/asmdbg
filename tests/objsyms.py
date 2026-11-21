"""Leitura da tabela de simbolos de objetos do NASM (COFF win64 e ELF64), so para testes.

O objeto e a referencia final do montador: secao e valor de todo label (inclusive locais
.x, '..@' e constantes equ/struc, que o NASM exporta como simbolos locais) e o tamanho de
cada secao. Serve para conferir a tabela de simbolos do front-end.
"""

from __future__ import annotations

import struct
import subprocess
from dataclasses import dataclass, field
from pathlib import Path

ABS = "*abs*"
UND = "*und*"


@dataclass
class ObjSymbols:
    symbols: dict[str, tuple[str, int]] = field(default_factory=dict)  # nome -> (secao|ABS|UND, valor)
    sections: dict[str, int] = field(default_factory=dict)  # nome -> tamanho
    globals: set[str] = field(default_factory=set)


def read_coff(data: bytes) -> ObjSymbols:
    out = ObjSymbols()
    _machine, nsec, _ts, symptr, nsyms, opt, _ch = struct.unpack_from("<HHIIIHH", data, 0)
    strtab = symptr + nsyms * 18

    def name_at(raw: bytes) -> str:
        if raw[:4] == b"\0\0\0\0":
            off = struct.unpack_from("<I", raw, 4)[0]
            end = data.index(b"\0", strtab + off)
            return data[strtab + off : end].decode()
        return raw.rstrip(b"\0").decode()

    names = []
    for k in range(nsec):
        h = 20 + opt + 40 * k
        raw = data[h : h + 8]
        name = raw.rstrip(b"\0").decode()
        if name.startswith("/"):
            off = int(name[1:])
            name = data[strtab + off : data.index(b"\0", strtab + off)].decode()
        size = struct.unpack_from("<I", data, h + 16)[0]
        names.append(name)
        out.sections[name] = size
    k = 0
    while k < nsyms:
        e = symptr + 18 * k
        raw = data[e : e + 8]
        value, secnum, _type, scl, naux = struct.unpack_from("<IhHBB", data, e + 8)
        name = name_at(raw)
        k += 1 + naux
        if scl == 103 or (scl == 3 and naux and secnum > 0 and name == names[secnum - 1]) or name == ".absolut":
            continue
        if secnum == 0:
            sec = UND
        elif secnum == -1:
            sec = ABS
        elif secnum > 0:
            sec = names[secnum - 1]
        else:
            continue
        out.symbols[name] = (sec, value)
        if scl == 2 and secnum > 0:
            out.globals.add(name)
    return out


def read_elf64(data: bytes) -> ObjSymbols:
    out = ObjSymbols()
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    shdrs = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]
    shstr = shdrs[shstrndx]

    def sname(off: int, tab) -> str:
        start = tab[4] + off
        return data[start : data.index(b"\0", start)].decode()

    names = [sname(h[0], shstr) for h in shdrs]
    for h, n in zip(shdrs, names):
        if h[1] in (1, 8) and n:  # PROGBITS, NOBITS
            out.sections[n] = h[5]
    for h in shdrs:
        if h[1] != 2:  # SYMTAB
            continue
        strtab = shdrs[h[6]]
        for k in range(1, h[5] // 24):
            st_name, info, _other, shndx, value, _size = struct.unpack_from("<IBBHQQ", data, h[4] + 24 * k)
            typ, bind = info & 0xF, info >> 4
            if typ in (3, 4):  # SECTION, FILE
                continue
            name = sname(st_name, strtab)
            if shndx == 0:
                sec = UND
            elif shndx == 0xFFF1:
                sec = ABS
            elif shndx < 0xFF00:
                sec = names[shndx]
            else:
                continue
            out.symbols[name] = (sec, value)
            if bind == 1 and shndx != 0:
                out.globals.add(name)
    return out


def assemble_symbols(unit, out_dir: Path) -> tuple[ObjSymbols, str]:
    """Monta a unidade com as mesmas flags (objeto em out_dir) e le os simbolos."""
    obj = Path(out_dir) / (unit.source.stem + "." + unit.format + ".o")
    cmd = [unit.nasm, *unit.nasm_args(), "-o", str(obj), str(unit.source)]
    r = subprocess.run(cmd, cwd=unit.cwd, capture_output=True)
    stderr = r.stderr.decode("utf-8", errors="replace")
    if r.returncode != 0:
        raise RuntimeError(f"nasm falhou: {stderr}")
    data = obj.read_bytes()
    if data[:4] == b"\x7fELF":
        return read_elf64(data), stderr
    return read_coff(data), stderr
