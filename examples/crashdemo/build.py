"""Monta e linka o crashdemo: python build.py <pasta de saida> [--fixed].

Precisa de nasm e gcc (MinGW, ex.: o do CLion) no PATH ou em ASMDBG_GCC.
--fixed troca o 'sub rsp, 32' de Step por 40 (versao sem o bug).
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CLION_GCC = Path("C:/Program Files/JetBrains/CLion 2026.2.3.1/bin/mingw/bin/gcc.exe")


def find_gcc() -> str | None:
    env = os.environ.get("ASMDBG_GCC")
    if env:
        return env
    if shutil.which("gcc"):
        return shutil.which("gcc")
    return str(CLION_GCC) if CLION_GCC.is_file() else None


def build(out: Path, fixed: bool = False) -> Path:
    out.mkdir(parents=True, exist_ok=True)
    gcc = find_gcc()
    if gcc is None:
        raise RuntimeError("gcc nao encontrado (defina ASMDBG_GCC)")
    src = (HERE / "game.asm").read_text(encoding="utf-8")
    if fixed:
        src = src.replace("    sub rsp, 32                         ; bug: devia ser 40 (entra com e = 8)",
                          "    sub rsp, 40                         ; corrigido")
        src = src.replace("    call Render                         ; RSP desalinhado aqui\n    add rsp, 32",
                          "    call Render\n    add rsp, 40")
    asm = out / "game.asm"
    asm.write_text(src, encoding="utf-8")
    env = dict(os.environ)
    env["PATH"] = str(Path(gcc).parent) + os.pathsep + env.get("PATH", "")
    subprocess.run(["nasm", "-f", "win64", "-g", "-F", "cv8", "-o", str(out / "game.obj"), str(asm)], check=True)
    exe = out / "crashdemo.exe"
    subprocess.run([gcc, "-O2", "-g", "-o", str(exe), str(HERE / "main.c"), str(out / "game.obj")], check=True, env=env)
    return exe


if __name__ == "__main__":
    print(build(Path(sys.argv[1]), "--fixed" in sys.argv))
