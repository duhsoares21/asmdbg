"""Compila um .rc com o windres mesmo quando algum caminho tem espaco.

O windres chama o pre-processador por um shell sem aspas: um -I "C:/Meus Projetos/x/include"
vira dois argumentos e o build falha ("preprocessing failed"). O configure do asmdbg usa este
script como regra de compilacao de recursos do CMake (CMAKE_RC_COMPILE_OBJECT):

    python rcwrap.py WINDRES [opcoes do windres] FONTE.rc SAIDA.obj

Sem espacos, so repassa ao windres. Com espacos, pre-processa com o gcc ao lado do windres
(argumentos passados sem shell) e entrega ao windres o arquivo ja pre-processado, rodando na
pasta do .rc (icones e bitmaps com caminho relativo continuam sendo achados).
Nao importa nada do asmdbg: roda com qualquer Python.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from pathlib import Path

_WITH_VALUE = {"-I": "inc", "--include-dir": "inc", "-D": "def", "--define": "def", "-U": "undef", "--undefine": "undef"}
_OTHER_WITH_VALUE = {"-O", "--output-format", "-F", "--target", "-c", "--codepage", "-l", "--language",
                     "-J", "--input-format", "--preprocessor", "--preprocessor-arg"}


def parse(args: list[str]) -> tuple[list[tuple[str, str]], list[str], list[str]]:
    """(opcoes do pre-processador como (tipo, valor), outras opcoes, posicionais)."""
    cpp: list[tuple[str, str]] = []
    other: list[str] = []
    pos: list[str] = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in _WITH_VALUE and i + 1 < len(args):
            cpp.append((_WITH_VALUE[a], args[i + 1]))
            i += 2
            continue
        if a.startswith("--") and "=" in a and a.split("=", 1)[0] in _WITH_VALUE:
            k, v = a.split("=", 1)
            cpp.append((_WITH_VALUE[k], v))
        elif a[:2] in ("-I", "-D", "-U") and len(a) > 2:
            cpp.append((_WITH_VALUE[a[:2]], a[2:]))
        elif a in _OTHER_WITH_VALUE and i + 1 < len(args):
            other += [a, args[i + 1]]
            i += 2
            continue
        elif a.startswith("-") and len(a) > 1:
            other.append(a)
        else:
            pos.append(a)
        i += 1
    return cpp, other, pos


def _short(path: str) -> str | None:
    """Nome curto (8.3) do Windows, se existir e nao tiver espaco."""
    if os.name != "nt":
        return None
    import ctypes
    buf = ctypes.create_unicode_buffer(32768)
    n = ctypes.windll.kernel32.GetShortPathNameW(str(path), buf, len(buf))
    s = buf.value if 0 < n < len(buf) else ""
    return s if s and " " not in s else None


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print("uso: rcwrap.py WINDRES [opcoes] FONTE.rc SAIDA", file=sys.stderr)
        return 2
    windres, args = argv[1], argv[2:]
    cpp, other, pos = parse(args)
    spaces = any(" " in v for _, v in cpp) or any(" " in p for p in pos)
    if not spaces or len(pos) != 2:
        return subprocess.call([windres] + args)
    src, out = pos
    gcc = str(Path(windres).with_name("gcc.exe" if os.name == "nt" else "gcc"))
    flag = {"inc": "-I", "def": "-D", "undef": "-U"}
    with tempfile.TemporaryDirectory(prefix="asmdbg-rc-") as tmp:
        pre = str(Path(tmp) / "pre.rc")
        cmd = [gcc, "-E", "-xc", "-DRC_INVOKED"] + [flag[k] + v for k, v in cpp] + [src, "-o", pre]
        rc = subprocess.call(cmd)
        if rc != 0:
            return rc
        pre_arg = pre if " " not in pre else (_short(pre) or pre)
        incs = []
        for k, v in cpp:
            if k == "inc":
                v2 = v if " " not in v else _short(v)
                if v2:
                    incs += ["-I", v2]
        cwd = str(Path(src).resolve().parent)
        return subprocess.call([windres] + other + incs + [pre_arg, str(Path(out).resolve())], cwd=cwd)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
