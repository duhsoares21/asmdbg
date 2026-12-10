"""Build de programa DOS .COM (target = "com" no asmdbg.toml): so o NASM, sem CMake nem linker.

``nasm -f bin -o <output> <sources[0]>`` com os -I/-D do projeto. O .COM e a imagem crua que o DOS
carrega em CS:0100h, por isso o fonte comeca com ``org 100h``. O asmdbg nao executa nem depura o
resultado (fica com o dev, num emulador de DOS).
"""

from __future__ import annotations

import subprocess
from pathlib import Path

from asmdbg.config import ProjectConfig


def com_command(cfg: ProjectConfig, nasm: str) -> list[str]:
    if not cfg.is_com:
        raise ValueError("o projeto nao e DOS .COM (target = \"com\" no asmdbg.toml)")
    if not cfg.sources:
        raise ValueError("asmdbg.toml sem 'sources': o primeiro fonte e o programa .COM")
    out = com_output(cfg)
    args = [nasm, "-f", "bin"]
    for d in cfg.defines:
        args.append("-D" + d)
    for inc in cfg.include_dirs:
        args.append("-I" + str(inc).replace("\\", "/").rstrip("/") + "/")
    args += ["-o", str(out), str(cfg.sources[0])]
    return args


def com_output(cfg: ProjectConfig) -> Path:
    return cfg.output or (cfg.root / "build" / (cfg.sources[0].stem + ".com"))


def build_com(cfg: ProjectConfig, nasm: str, clean: bool = False, out=print) -> tuple[int, Path]:
    """Monta o .COM; devolve (codigo de saida do NASM, arquivo). Saida do NASM vai para ``out``."""
    target = com_output(cfg)
    target.parent.mkdir(parents=True, exist_ok=True)
    if clean and target.exists():
        target.unlink()
    args = com_command(cfg, nasm)
    out("nasm " + " ".join(args[1:]))
    r = subprocess.run(args, cwd=str(cfg.root), capture_output=True, text=True, errors="replace")
    for line in (r.stdout + r.stderr).splitlines():
        if line.strip():
            out(line)
    if r.returncode != 0:
        target.unlink(missing_ok=True)       # o NASM pode deixar um arquivo parcial
    else:
        out(f"compilado: {target} ({target.stat().st_size} bytes)")
    return r.returncode, target
