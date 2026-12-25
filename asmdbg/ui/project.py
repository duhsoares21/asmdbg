"""Deteccao automatica de projeto a partir de uma pasta (projeto CMake)."""

from __future__ import annotations

import json
import os
import re
from pathlib import Path

from asmdbg.config import ProjectConfig

SKIP_DIRS = {".git", ".idea", "external", "build", "build-timeflow", "out", "node_modules", ".venv", "__pycache__"}


def _walk(root: Path, suffixes: tuple[str, ...]) -> list[Path]:
    out = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS and not d.startswith("cmake-build")]
        for fn in filenames:
            if fn.lower().endswith(suffixes):
                out.append(Path(dirpath) / fn)
    return sorted(out)


def cmake_nasm_flags(cmake: str, windows: bool) -> list[str]:
    """Flags de debug do NASM que o CMakeLists passa (-g + -F cv8 no Windows, -F dwarf fora dele).

    Sem compile_commands.json atualizado e a unica fonte delas; o BLD001 precisa montar com as
    mesmas flags do build, porque ha falhas que so aparecem na geracao de debug.
    """
    if "ASM_NASM" not in cmake:
        return []
    fmt = "cv8" if windows else "dwarf"
    if not re.search(rf"-F\s*{fmt}\b", cmake):
        return []
    return ["-g", f"-F{fmt}"]


# bibliotecas ligadas pelo CMakeLists -> nomes que os externs do asm podem usar (fnmatch). Sem
# asmdbg.toml e a unica fonte: as funcoes do SDL estao no .lib/.so, nao num .asm nem num .c do projeto.
CMAKE_LIB_EXTERNS = [(re.compile(r"\bSDL3(?:::SDL3|-static)?\b"), "SDL3", ["SDL_*"])]


def cmake_lib_externs(cmake: str) -> tuple[list[str], list[str]]:
    """(padroes de known_externs, nomes das bibliotecas) das bibliotecas que o CMakeLists liga."""
    pats: list[str] = []
    libs: list[str] = []
    linked = " ".join(re.findall(r"(?is)\b(?:target_link_libraries|find_package|link_libraries)\s*\(([^)]*)\)", cmake))
    for rx, lib, names in CMAKE_LIB_EXTERNS:
        if rx.search(linked):
            libs.append(lib)
            pats += [n for n in names if n not in pats]
    return pats, libs


def autodetect(folder: Path) -> dict:
    """Devolve {config, root, cfg, program, notes}. asmdbg.toml na pasta tem prioridade."""
    folder = folder.resolve()
    notes: list[str] = []
    toml = folder / "asmdbg.toml"
    builds = sorted((p for p in folder.glob("cmake-build-*") if p.is_dir()), key=lambda p: p.name != "cmake-build-debug")
    program = None
    for b in builds:
        # sem .exe: binario sem extensao (Linux). No Windows os.X_OK vale para qualquer arquivo e
        # arquivos ocultos (.ninja_log) nao tem sufixo para o pathlib, entao so conta fora do Windows.
        exes = sorted(b.glob("*.exe"), key=lambda p: p.stat().st_mtime, reverse=True) or sorted(
            (p for p in b.iterdir() if os.name != "nt" and p.is_file() and os.access(p, os.X_OK) and not p.suffix
             and not p.name.startswith(".")), key=lambda p: p.stat().st_mtime, reverse=True)
        if exes:
            program = str(exes[0])
            break
    if toml.is_file():
        notes.append(f"usando {toml.name} da pasta")
        return {"config": str(toml), "root": str(folder), "program": program, "notes": notes}
    asm = _walk(folder, (".asm", ".nasm"))
    c_src = _walk(folder, (".c",))
    inc_dirs = sorted({p.parent for p in _walk(folder, (".inc",))})
    cmake = (folder / "CMakeLists.txt").read_text(encoding="utf-8", errors="replace") if (folder / "CMakeLists.txt").is_file() else ""
    data: dict = {"entry_points": ["main"], "default_abi": "win64" if os.name == "nt" else "sysv"}
    build_dir = None
    for b in builds:
        cc = b / "compile_commands.json"
        if cc.is_file():
            try:
                listed = {Path(e["file"]).resolve() for e in json.loads(cc.read_text(encoding="utf-8"))}
            except (ValueError, KeyError, OSError):
                listed = set()
            missing = [a for a in asm if a.resolve() not in listed]
            if not missing:
                build_dir = b
            else:
                notes.append(f"{b.name}/compile_commands.json nao lista {len(missing)} .asm: usando as fontes da pasta")
            break
    if build_dir is not None:
        data["build_dir"] = str(build_dir.relative_to(folder))
    else:
        data["sources"] = [str(a.relative_to(folder)).replace("\\", "/") for a in asm]
        data["include_dirs"] = [str(d.relative_to(folder)).replace("\\", "/") for d in inc_dirs]
        if os.name == "nt" and re.search(r"-DWIN32|WIN32", cmake):
            data["defines"] = ["WIN32"]
        flags = cmake_nasm_flags(cmake, os.name == "nt")
        if flags:
            data["nasm_flags"] = flags
        if builds:
            data["cwd"] = builds[0].name
    data["c_sources"] = [str(c.relative_to(folder)).replace("\\", "/") for c in c_src]
    if any("sysv_abi" in c.read_text(encoding="utf-8", errors="replace") for c in c_src):
        data["internal_abi"] = "sysv"
        data["abi_rule"] = [{"match": "*_sysv", "abi": "sysv"}]
        from asmdbg.cprotos.cparse import load_protos

        protos = load_protos(c_src, [], set(), llp64=os.name == "nt")
        for name, fn in sorted(protos.funcs.items()):
            if fn.sysv_attr and not name.endswith("_sysv"):
                data["abi_rule"].append({"match": name, "abi": "sysv"})
        notes.append("wrappers sysv_abi encontrados: ABI interna = sysv, regra *_sysv"
                     + (f" + {len(data['abi_rule']) - 1} funcao(oes) sysv sem o sufixo" if len(data["abi_rule"]) > 1 else ""))
        if data["default_abi"] != "sysv":
            # main e chamada pela CRT na ABI da plataforma, nao na ABI interna
            data["abi_rule"].insert(0, {"match": "main", "abi": data["default_abi"]})
    else:
        data["internal_abi"] = data["default_abi"]
    data["known_externs"] = ["printf", "puts", "putchar", "sprintf", "snprintf", "malloc", "calloc", "realloc", "free",
                             "memcpy", "memmove", "memset", "strlen", "strcmp", "exit", "abort"]
    lib_pats, libs = cmake_lib_externs(cmake)
    if lib_pats:
        data["known_externs"] += lib_pats
        notes.append(f"bibliotecas do CMakeLists ({', '.join(libs)}): externs {', '.join(lib_pats)} aceitos")
    ext = folder / "external"
    if ext.is_dir():
        data["c_include_dirs"] = [str(p.relative_to(folder)).replace("\\", "/") for p in sorted(ext.glob("*/include"))]
    cfg = ProjectConfig.from_dict(data, folder)
    notes.append(f"configuracao automatica: {len(asm)} .asm, {len(c_src)} .c")
    return {"config": None, "root": str(folder), "cfg": cfg, "program": program, "notes": notes, "data": data}
