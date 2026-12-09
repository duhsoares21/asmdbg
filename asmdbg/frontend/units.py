"""Unidades de compilacao NASM: de onde vem cada fonte e com quais flags.

Fonte preferida: compile_commands.json (mesmos -D/-I/-f do build real). Fontes e
defines/include_dirs do asmdbg.toml sao somados por cima.
"""

from __future__ import annotations

import json
import os
import shlex
import shutil
import sys
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.config import ProjectConfig

ASM_SUFFIXES = (".asm", ".nasm")


@dataclass
class NasmUnit:
    source: Path
    cwd: Path
    format: str = "win64"
    defines: list[str] = field(default_factory=list)  # "NOME" ou "NOME=VALOR"
    include_dirs: list[str] = field(default_factory=list)  # como no -I (prefixo literal)
    nasm: str = "nasm"
    origin: str = "config"  # "compile_commands" ou "config"
    # Flags que so mudam a montagem (debug -g/-F, otimizacao -O), nao o pre-processamento.
    build_flags: list[str] = field(default_factory=list)

    def include_prefixes(self) -> list[str]:
        """Prefixos do -I. O NASM concatena o prefixo ao nome; garantimos o separador."""
        return [p if p.endswith(("/", "\\")) else p + "/" for p in self.include_dirs]

    def nasm_args(self) -> list[str]:
        args = ["-f", self.format]
        args += [f"-D{d}" for d in self.defines]
        args += [f"-I{p}" for p in self.include_prefixes()]
        return args

    def build_args(self) -> list[str]:
        """Argumentos da montagem real (nasm_args + flags de debug/otimizacao do build)."""
        return self.nasm_args() + self.build_flags


class CompileCommandsError(Exception):
    pass


def split_command(command: str, windows: bool | None = None) -> list[str]:
    """Divide a linha de comando como o processo filho a veria (regras do CommandLineToArgvW no Windows)."""
    if windows is None:
        windows = sys.platform == "win32"
    if not windows:
        return shlex.split(command)
    args: list[str] = []
    cur: list[str] = []
    in_arg = in_quote = False
    i, n = 0, len(command)
    while i < n:
        ch = command[i]
        if ch == "\\":
            j = i
            while j < n and command[j] == "\\":
                j += 1
            count = j - i
            if j < n and command[j] == '"':
                cur.append("\\" * (count // 2))
                if count % 2:
                    cur.append('"')
                    i = j + 1
                else:
                    i = j
            else:
                cur.append("\\" * count)
                i = j
            in_arg = True
            continue
        if ch == '"':
            in_quote = not in_quote
            in_arg = True
        elif ch in " \t" and not in_quote:
            if in_arg:
                args.append("".join(cur))
                cur, in_arg = [], False
        else:
            cur.append(ch)
            in_arg = True
        i += 1
    if in_arg:
        args.append("".join(cur))
    return args


def parse_nasm_args(argv: list[str]) -> dict:
    """Extrai -f, -D, -I (-i), flags de montagem (-g, -F, -O) e o executavel de um argv do NASM."""
    out: dict = {"nasm": argv[0] if argv else "nasm", "format": None, "defines": [], "include_dirs": [],
                 "build_flags": []}
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "-g" or (a.startswith("-O") and len(a) > 2):
            out["build_flags"].append(a)
            i += 1
            continue
        if a.startswith("-F"):
            value = a[2:] or (argv[i + 1] if i + 1 < len(argv) else "")
            out["build_flags"].append("-F" + value)
            i += 1 if a[2:] else 2
            continue
        for flag, key in (("-D", "defines"), ("-d", "defines"), ("-I", "include_dirs"), ("-i", "include_dirs")):
            if a.startswith(flag):
                value = a[len(flag):] or (argv[i + 1] if i + 1 < len(argv) else "")
                if not a[len(flag):]:
                    i += 1
                out[key].append(value)
                break
        else:
            if a == "-f" and i + 1 < len(argv):
                out["format"] = argv[i + 1]
                i += 1
            elif a.startswith("-f") and len(a) > 2:
                out["format"] = a[2:]
        i += 1
    return out


def read_compile_commands(build_dir: Path) -> list[NasmUnit]:
    path = Path(build_dir) / "compile_commands.json"
    if not path.is_file():
        raise CompileCommandsError(f"nao encontrado: {path}")
    entries = json.loads(path.read_text(encoding="utf-8"))
    units = []
    for e in entries:
        directory = Path(e.get("directory", build_dir))
        src = Path(e["file"])
        if not src.is_absolute():
            src = directory / src
        if src.suffix.lower() not in ASM_SUFFIXES:
            continue
        argv = e["arguments"] if "arguments" in e else split_command(e["command"])
        flags = parse_nasm_args(argv)
        units.append(
            NasmUnit(
                source=src.resolve(),
                cwd=directory,
                format=flags["format"] or "win64",
                defines=flags["defines"],
                include_dirs=flags["include_dirs"],
                nasm=flags["nasm"],
                origin="compile_commands",
                build_flags=flags["build_flags"],
            )
        )
    return units


def _nasm_executable(candidate: str | None) -> str:
    if candidate and (Path(candidate).is_file() or shutil.which(candidate)):
        return candidate
    from asmdbg.toolchain import resolve

    found = resolve().get("nasm") or shutil.which("nasm")
    if not found:
        raise FileNotFoundError("NASM nao encontrado: baixe as ferramentas (aba Ferramentas da UI ou 'asmdbg tools install')")
    return found


def load_units(cfg: ProjectConfig) -> list[NasmUnit]:
    """Unidades do projeto: compile_commands (se build_dir) + sources do toml."""
    units: list[NasmUnit] = []
    if cfg.build_dir is not None:
        units = read_compile_commands(cfg.build_dir)
    extra_inc = [str(p) for p in cfg.include_dirs]
    for u in units:
        u.defines += [d for d in cfg.defines if d not in u.defines]
        u.include_dirs += [p for p in extra_inc if p not in u.include_dirs]
        u.build_flags += [f for f in cfg.nasm_flags if f not in u.build_flags]
        u.nasm = _nasm_executable(cfg.nasm or u.nasm)
    known = {os.path.normcase(str(u.source)) for u in units}
    for src in cfg.sources:
        if os.path.normcase(str(src)) in known:
            continue
        units.append(
            NasmUnit(
                source=Path(src).resolve(),
                cwd=cfg.cwd or cfg.root,
                format=cfg.nasm_format,
                defines=list(cfg.defines),
                include_dirs=list(extra_inc),
                nasm=_nasm_executable(cfg.nasm),
                build_flags=list(cfg.nasm_flags),
            )
        )
    if not units:
        # Sem fontes o check diria "0 achados" para um caminho errado: tem de ser erro.
        raise ValueError(f"nenhum fonte .asm encontrado (sources/build_dir) a partir de {cfg.root}")
    return units
