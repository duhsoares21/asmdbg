"""Configure e build CMake feitos pelo asmdbg com as proprias ferramentas.

Pasta de build: cmake-build-debug. Se ela ja existe configurada com outro compilador (ex.: por
outra IDE), o asmdbg nao mexe nela e usa cmake-build-asmdbg; assim um nao reconfigura a pasta do
outro.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

from asmdbg.toolchain.toolset import Toolset

PRIMARY = "cmake-build-debug"
OWN = "cmake-build-asmdbg"
BUILD_TYPES = ("Debug", "Release")


def dir_names(build_type: str = "Debug") -> tuple[str, str]:
    """(pasta padrao, pasta propria do asmdbg se a padrao for de outro compilador) para a configuracao:
    Debug mantem os nomes antigos."""
    if build_type == "Debug":
        return PRIMARY, OWN
    low = build_type.lower()
    return f"cmake-build-{low}", f"cmake-build-asmdbg-{low}"


def read_cache(build_dir: Path) -> dict[str, str]:
    out: dict[str, str] = {}
    try:
        text = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return out
    for line in text.splitlines():
        if not line or line.startswith(("#", "//")) or "=" not in line or ":" not in line.split("=", 1)[0]:
            continue
        key, value = line.split("=", 1)
        out[key.split(":", 1)[0]] = value
    return out


def _same(a: str | None, b: str | None) -> bool:
    if not a or not b:
        return False
    try:
        return os.path.samefile(a, b)
    except OSError:
        return os.path.normcase(os.path.abspath(a)) == os.path.normcase(os.path.abspath(b))


def matches(build_dir: Path, ts: Toolset, build_type: str | None = None) -> bool:
    """A pasta foi configurada com estas ferramentas (gcc, ninja e nasm iguais) e esta configuracao?"""
    c = read_cache(build_dir)
    if not c:
        return False
    if build_type and c.get("CMAKE_BUILD_TYPE", build_type).lower() != build_type.lower():
        return False
    if not _same(c.get("CMAKE_C_COMPILER"), ts.get("gcc")) or not _same(c.get("CMAKE_MAKE_PROGRAM"), ts.get("ninja")):
        return False
    nasm = c.get("CMAKE_ASM_NASM_COMPILER")
    if nasm is not None and not _same(nasm, ts.get("nasm")):
        return False
    rc, windres = c.get("CMAKE_RC_COMPILER"), _sibling(ts.get("gcc"), "windres")
    if rc is None or windres is None:
        return True
    return _same(rc, windres) and c.get("CMAKE_USER_MAKE_RULES_OVERRIDE", "").endswith(RULES_FILE)


def _sibling(tool: str | None, name: str) -> str | None:
    """Outra ferramenta na mesma pasta (windres e g++ ao lado do gcc do toolchain)."""
    if not tool:
        return None
    p = Path(tool).with_name(name + Path(tool).suffix)
    return str(p) if p.is_file() else None


RCWRAP = Path(__file__).with_name("rcwrap.py")
RULES_FILE = "asmdbg-rules.cmake"


def _cm(path: str | Path) -> str:
    return str(path).replace("\\", "/")


def extra_defines(root: Path, ts: Toolset, build_dir: Path) -> list[str]:
    """-D a mais para o configure com as ferramentas do asmdbg.

    - g++ e windres do proprio toolchain (o CMakeLists pode fixar os de outra IDE), e os recursos .rc
      compilados pelo rcwrap.py: o windres quebra caminhos de include com espaco.
    - SDL_ttf com as fontes do FreeType em external/ (vendored): o toolchain do asmdbg nao tem FreeType
      instalado, entao o configure usa as que vieram com o projeto.
    """
    out = []
    gxx = _sibling(ts.get("gcc"), "g++")
    if gxx:
        out.append(f"-DCMAKE_CXX_COMPILER={gxx}")
    windres = _sibling(ts.get("gcc"), "windres")
    if windres:
        out.append(f"-DCMAKE_RC_COMPILER={windres}")
        # a regra de .rc so pode ser trocada num arquivo de override (o modulo de plataforma a redefine)
        rules = build_dir / RULES_FILE
        rules.parent.mkdir(parents=True, exist_ok=True)
        rules.write_text("# gerado pelo asmdbg: recursos .rc compilados pelo rcwrap.py (caminhos com espaco)\n"
                         f'set(CMAKE_RC_COMPILE_OBJECT "\\"{_cm(sys.executable)}\\" \\"{_cm(RCWRAP)}\\" '
                         '<CMAKE_RC_COMPILER> -O coff <DEFINES> <INCLUDES> <FLAGS> <SOURCE> <OBJECT>")\n',
                         encoding="utf-8")
        out.append(f"-DCMAKE_USER_MAKE_RULES_OVERRIDE={rules}")
    if vendored_sdl_ttf(root):
        out.append("-DSDLTTF_VENDORED=ON")
    return out


def vendored_sdl_ttf(root: Path) -> bool:
    """O projeto traz o SDL_ttf com o FreeType em external/ (ate 3 niveis abaixo da raiz)?"""
    pats = ("SDL_ttf/external/freetype/CMakeLists.txt", "*/SDL_ttf/external/freetype/CMakeLists.txt",
            "*/*/SDL_ttf/external/freetype/CMakeLists.txt",
            "SDL3_ttf/external/freetype/CMakeLists.txt", "*/SDL3_ttf/external/freetype/CMakeLists.txt",
            "*/*/SDL3_ttf/external/freetype/CMakeLists.txt")
    return any(next(root.glob(p), None) for p in pats)


def build_dir_for(root: Path, ts: Toolset, build_type: str = "Debug") -> tuple[Path, bool]:
    """(pasta de build, ja configurada com estas ferramentas e esta configuracao?)."""
    p, o = dir_names(build_type)
    primary, own = root / p, root / o
    for d in (primary, own):
        if matches(d, ts, build_type):
            return d, True
    if not (primary / "CMakeCache.txt").exists():
        return primary, False
    return own, False


def has_cmake(root: Path) -> bool:
    return (root / "CMakeLists.txt").is_file()


def _run(cmd: list[str], ts: Toolset, cwd: Path, out) -> int:
    out("> " + " ".join(f'"{c}"' if " " in c else c for c in cmd))
    proc = subprocess.Popen(cmd, cwd=str(cwd), env=ts.env(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0)
    assert proc.stdout is not None
    for raw in iter(proc.stdout.readline, b""):
        out(raw.decode("utf-8", errors="replace").rstrip("\r\n"))
    return proc.wait()


def configure(root: Path, ts: Toolset, out=print, build_type: str = "Debug") -> Path:
    if build_type not in BUILD_TYPES:
        raise ValueError(f"configuracao desconhecida: {build_type} (use Debug ou Release)")
    if not ts.ready:
        raise RuntimeError("faltam ferramentas: " + ", ".join(ts.missing) + " (rode 'asmdbg tools install')")
    if not has_cmake(root):
        raise RuntimeError(f"{root} nao tem CMakeLists.txt")
    bd, ok = build_dir_for(root, ts, build_type)
    if not ok and bd.name == dir_names(build_type)[1] and bd.exists():
        # pasta do asmdbg configurada com outras ferramentas (troca de provedor): recomeca do zero
        (bd / "CMakeCache.txt").unlink(missing_ok=True)
        shutil.rmtree(bd / "CMakeFiles", ignore_errors=True)
    cmd = [ts.get("cmake"), "-S", str(root), "-B", str(bd), "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={build_type}",
           f"-DCMAKE_MAKE_PROGRAM={ts.get('ninja')}", f"-DCMAKE_C_COMPILER={ts.get('gcc')}",
           f"-DCMAKE_ASM_NASM_COMPILER={ts.get('nasm')}", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"]
    cmd += extra_defines(root, ts, bd)
    cmd = [c.replace("\\", "/") if c.startswith("-D") else c for c in cmd]
    if _run(cmd, ts, root, out) != 0:
        raise RuntimeError("o configure do CMake falhou (veja a saida acima)")
    return bd


def build(root: Path, ts: Toolset, out=print, clean: bool = False, build_type: str = "Debug") -> Path:
    """Configura se preciso e compila; devolve a pasta de build."""
    bd, ok = build_dir_for(root, ts, build_type)
    if not ok:
        bd = configure(root, ts, out, build_type)
    cmd = [ts.get("cmake"), "--build", str(bd)] + (["--clean-first"] if clean else [])
    if _run(cmd, ts, root, out) != 0:
        raise RuntimeError("o build falhou (veja a saida acima)")
    return bd


def newest_exe(build_dir: Path) -> Path | None:
    exes = sorted(build_dir.glob("*.exe"), key=lambda p: p.stat().st_mtime, reverse=True)
    return exes[0] if exes else None
