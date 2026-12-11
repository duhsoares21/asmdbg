"""Build de programa DOS (target = "com" ou "exe" no asmdbg.toml): so o NASM, sem CMake.

.COM: ``nasm -f bin -o <output> <sources[0]>`` com os -I/-D do projeto. O .COM e a imagem crua que o DOS
carrega em CS:0100h, por isso o fonte comeca com ``org 100h``.

.EXE (X7): cada fonte de ``sources`` vira um objeto OMF (``nasm -f obj`` em build/obj/) e o linker do
asmdbg (``asmdbg/dos/omf.py``) liga os objetos, na ordem de ``sources``, no programa MZ, com um .map ao
lado. Os dois rodam e depuram no emulador 8086 do asmdbg.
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
    args = [nasm, "-f", "bin", *_flags(cfg)]
    args += ["-o", str(out), str(cfg.sources[0])]
    return args


def com_output(cfg: ProjectConfig) -> Path:
    """Programa gerado pelo build (.com ou .exe)."""
    return cfg.output or (cfg.root / "build" / (cfg.sources[0].stem + (".exe" if cfg.is_exe else ".com")))


def _flags(cfg: ProjectConfig) -> list[str]:
    args = []
    for d in cfg.defines:
        args.append("-D" + d)
    for inc in cfg.include_dirs:
        args.append("-I" + str(inc).replace("\\", "/").rstrip("/") + "/")
    return args


def obj_path(cfg: ProjectConfig, src: Path) -> Path:
    return com_output(cfg).parent / "obj" / (Path(src).stem + ".obj")


def build_exe(cfg: ProjectConfig, nasm: str, clean: bool = False, out=print) -> tuple[int, Path]:
    """Monta cada fonte com -f obj e liga com o linker OMF do asmdbg; devolve (codigo, programa)."""
    from asmdbg.dos.omf import OmfError, link_files

    if not cfg.sources:
        raise ValueError("asmdbg.toml sem 'sources': liste os .asm do programa (o de ..start primeiro)")
    target = com_output(cfg)
    target.parent.mkdir(parents=True, exist_ok=True)
    if clean and target.exists():
        target.unlink()
    objs = []
    for src in cfg.sources:
        obj = obj_path(cfg, src)
        obj.parent.mkdir(parents=True, exist_ok=True)
        args = [nasm, "-f", "obj", *_flags(cfg), "-o", str(obj), str(src)]
        out("nasm " + " ".join(args[1:]))
        r = subprocess.run(args, cwd=str(cfg.root), capture_output=True, text=True, errors="replace")
        for line in (r.stdout + r.stderr).splitlines():
            if line.strip():
                out(line)
        if r.returncode != 0:
            obj.unlink(missing_ok=True)
            target.unlink(missing_ok=True)
            return r.returncode, target
        objs.append(obj)
    out("link " + " ".join(o.name for o in objs) + f" -> {target.name} (linker OMF do asmdbg)")
    try:
        res = link_files(objs, target, target.with_suffix(".map"))
    except OmfError as e:
        out(f"{target.name}: erro de link: {e}")
        target.unlink(missing_ok=True)
        return 1, target
    for w in res.warnings:
        out(f"{target.name}: aviso de link: {w}")
    out(f"compilado: {target} ({target.stat().st_size} bytes; entrada {res.entry[0]:04X}:{res.entry[1]:04X}, "
        f"pilha {res.stack[0]:04X}:{res.stack[1]:04X}, {len(res.relocs)} relocacoes)")
    return 0, target


def build_dos(cfg: ProjectConfig, nasm: str, clean: bool = False, out=print) -> tuple[int, Path]:
    """Build de projeto DOS (.COM ou .EXE)."""
    if cfg.is_exe:
        return build_exe(cfg, nasm, clean, out)
    return build_com(cfg, nasm, clean, out)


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
