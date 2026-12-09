"""Pacotes do toolchain proprio: URL, versao e SHA256 fixos, download com conferencia e extracao.

So biblioteca padrao (urllib + zipfile). Cada pacote vai para <toolchain>/<key>-<versao>/; a
extracao acontece numa pasta .part e so vira a definitiva no fim, com um marcador
(.asmdbg-package.json) que guarda o SHA256 do arquivo de origem. O zip baixado e apagado depois.
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import sys
import time
import urllib.request
import zipfile
from dataclasses import dataclass, field
from pathlib import Path

MARKER = ".asmdbg-package.json"


class ToolchainError(RuntimeError):
    pass


@dataclass(frozen=True)
class Package:
    key: str
    title: str
    version: str
    url: str
    sha256: str
    size: int                     # bytes do arquivo baixado (para o progresso e para a tela)
    strip: str                    # prefixo removido dos caminhos do zip ("" = nenhum)
    tools: dict[str, str]         # ferramenta -> caminho relativo dentro do pacote
    bin_dirs: tuple[str, ...]     # pastas que entram no PATH (dlls e ferramentas auxiliares)
    license: str
    license_url: str
    source_url: str               # fonte (obrigatorio para as versoes GPL)
    components: tuple[str, ...] = ()
    exclude: tuple[str, ...] = () # prefixos (depois do strip) que nao sao extraidos
    license_files: tuple[str, ...] = field(default=())   # arquivos de licenca copiados para licenses/

    @property
    def filename(self) -> str:
        return self.url.rsplit("/", 1)[1]


MINGW = Package(
    key="mingw",
    title="MinGW-w64 GCC + binutils + GDB (WinLibs, UCRT)",
    version="16.2.0-r3",
    url="https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-23.1.3-14.0.0-ucrt-r3/"
        "winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip",
    sha256="3c69305081e4a647144339a936244fcf7d3d9e558319e1ad7be2cd2886d4b6a1",
    size=276414382,
    strip="mingw64/",
    tools={"gcc": "bin/gcc.exe", "gdb": "bin/gdb.exe"},
    bin_dirs=("bin",),
    license="GPL-3.0-or-later (GCC with the GCC Runtime Library Exception); mingw-w64: ZPL 2.1 and public domain",
    license_url="https://www.gnu.org/licenses/gpl-3.0.html",
    source_url="https://github.com/brechtsanders/winlibs_mingw/releases/tag/16.2.0posix-23.1.3-14.0.0-ucrt-r3",
    components=("GCC 16.2.0 - https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/",
                "GNU binutils 2.47 (snapshot 20260726) - https://sourceware.org/git/binutils-gdb.git",
                "GDB 18.1 - https://ftp.gnu.org/gnu/gdb/",
                "mingw-w64 14.0.0 - https://sourceforge.net/projects/mingw-w64/files/",
                "Build scripts and the full component list (with versions and sources): "
                "https://github.com/brechtsanders/winlibs_mingw"),
    # ferramentas que o asmdbg baixa nos pacotes oficiais (cmake, ninja, nasm) ou nao usa
    exclude=("bin/cmake.exe", "bin/cmake-gui.exe", "bin/ctest.exe", "bin/cpack.exe", "bin/cmcldeps.exe", "share/cmake-",
             "bin/ninja.exe", "bin/nasm.exe", "bin/ndisasm.exe", "bin/doxygen.exe", "bin/cppcheck.exe", "share/Cppcheck/",
             "bin/lto-dump.exe", "bin/premake5.exe", "bin/jwasm.exe", "bin/vsyasm.exe", "bin/yasm.exe", "bin/ytasm.exe",
             "share/info/", "share/man/", "share/doc/"),
)

CMAKE = Package(
    key="cmake",
    title="CMake",
    version="4.5.1",
    url="https://github.com/Kitware/CMake/releases/download/v4.5.1/cmake-4.5.1-windows-x86_64.zip",
    sha256="bfe6eadb245dc8213e0d3feea316b520cb2aae92f5667ffd76059ba6b05c430c",
    size=56581138,
    strip="cmake-4.5.1-windows-x86_64/",
    tools={"cmake": "bin/cmake.exe"},
    bin_dirs=("bin",),
    license="BSD-3-Clause",
    license_url="https://cmake.org/licensing/",
    source_url="https://github.com/Kitware/CMake/tree/v4.5.1",
    exclude=("doc/cmake/html/", "doc/cmake/CMake.qch", "bin/cmake-gui.exe", "man/"),
    license_files=("doc/cmake/LICENSE.rst",),
)

NINJA = Package(
    key="ninja",
    title="Ninja",
    version="1.13.2",
    url="https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip",
    sha256="07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65",
    size=291570,
    strip="",
    tools={"ninja": "ninja.exe"},
    bin_dirs=(".",),
    license="Apache-2.0",
    license_url="https://github.com/ninja-build/ninja/blob/v1.13.2/COPYING",
    source_url="https://github.com/ninja-build/ninja/tree/v1.13.2",
)

NASM = Package(
    key="nasm",
    title="NASM",
    version="3.02",
    url="https://www.nasm.us/pub/nasm/releasebuilds/3.02/win64/nasm-3.02-win64.zip",
    sha256="161d0bfaff53c2f9e9f3e69fd0672323ebabafd1268976a5cec11be92a19aee7",
    size=641314,
    strip="nasm-3.02/",
    tools={"nasm": "nasm.exe"},
    bin_dirs=(".",),
    license="BSD-2-Clause",
    license_url="https://github.com/netwide-assembler/nasm/blob/nasm-3.02/LICENSE",
    source_url="https://www.nasm.us/pub/nasm/releasebuilds/3.02/",
)

PACKAGES: dict[str, Package] = {p.key: p for p in (MINGW, CMAKE, NINJA, NASM)}


def toolchain_dir() -> Path:
    env = os.environ.get("ASMDBG_TOOLCHAIN_DIR")
    if env:
        return Path(env)
    base = os.environ.get("LOCALAPPDATA")
    if base:
        return Path(base) / "asmdbg" / "toolchain"
    return Path.home() / ".local" / "share" / "asmdbg" / "toolchain"


def package_dir(pkg: Package, root: Path | None = None) -> Path:
    return (root or toolchain_dir()) / f"{pkg.key}-{pkg.version}"


def is_installed(pkg: Package, root: Path | None = None) -> bool:
    d = package_dir(pkg, root)
    try:
        meta = json.loads((d / MARKER).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    return meta.get("sha256") == pkg.sha256 and all((d / rel).is_file() for rel in pkg.tools.values())


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _emit(progress, **kw) -> None:
    if progress:
        progress(kw)


def download(pkg: Package, folder: Path, progress=None) -> Path:
    """Baixa para folder/<arquivo> (reaproveita se ja estiver la com o SHA256 certo)."""
    folder.mkdir(parents=True, exist_ok=True)
    dest = folder / pkg.filename
    if dest.is_file() and sha256_file(dest) == pkg.sha256:
        return dest
    part = dest.with_name(dest.name + ".part")
    req = urllib.request.Request(pkg.url, headers={"User-Agent": "asmdbg-toolchain"})
    h = hashlib.sha256()
    done = 0
    last = 0.0
    try:
        with urllib.request.urlopen(req, timeout=120) as resp, open(part, "wb") as f:
            total = int(resp.headers.get("Content-Length") or pkg.size)
            while True:
                chunk = resp.read(1 << 20)
                if not chunk:
                    break
                f.write(chunk)
                h.update(chunk)
                done += len(chunk)
                now = time.monotonic()
                if now - last > 0.25:
                    last = now
                    _emit(progress, pkg=pkg.key, phase="download", done=done, total=total)
    except OSError as e:
        part.unlink(missing_ok=True)
        raise ToolchainError(f"falha ao baixar {pkg.url}: {e}") from e
    got = h.hexdigest()
    if got != pkg.sha256:
        part.unlink(missing_ok=True)
        raise ToolchainError(f"{pkg.filename}: SHA256 {got} diferente do fixado {pkg.sha256}")
    _emit(progress, pkg=pkg.key, phase="download", done=done, total=done)
    os.replace(part, dest)
    return dest


def extract(pkg: Package, archive: Path, dest: Path, progress=None) -> None:
    part = dest.with_name(dest.name + ".part")
    if part.exists():
        shutil.rmtree(part)
    with zipfile.ZipFile(archive) as zf:
        items = [i for i in zf.infolist() if i.filename.startswith(pkg.strip)
                 and not i.filename[len(pkg.strip):].startswith(pkg.exclude)]
        total = sum(i.file_size for i in items)
        done = 0
        last = 0.0
        for info in items:
            rel = info.filename[len(pkg.strip):]
            if not rel:
                continue
            target = (part / rel).resolve()
            if part.resolve() not in target.parents and target != part.resolve():
                raise ToolchainError(f"{archive.name}: caminho fora da pasta: {info.filename}")
            if info.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out, 1 << 20)
            done += info.file_size
            now = time.monotonic()
            if now - last > 0.25:
                last = now
                _emit(progress, pkg=pkg.key, phase="extract", done=done, total=total)
    missing = [rel for rel in pkg.tools.values() if not (part / rel).is_file()]
    if missing:
        shutil.rmtree(part, ignore_errors=True)
        raise ToolchainError(f"{archive.name}: faltam {', '.join(missing)} no pacote")
    (part / MARKER).write_text(json.dumps({"key": pkg.key, "version": pkg.version, "sha256": pkg.sha256,
                                           "url": pkg.url}, indent=1), encoding="utf-8")
    if dest.exists():
        shutil.rmtree(dest)
    os.replace(part, dest)
    _emit(progress, pkg=pkg.key, phase="extract", done=total, total=total)


def write_licenses(root: Path | None = None) -> Path:
    """licenses/README.txt com licenca e fonte de cada pacote (+ arquivos de licenca que vieram nele)."""
    root = root or toolchain_dir()
    lic = root / "licenses"
    lic.mkdir(parents=True, exist_ok=True)
    lines = ["Tools downloaded by asmdbg (each archive pinned by SHA256). They are separate programs that",
             "asmdbg runs; they are not part of asmdbg's code.", ""]
    for pkg in PACKAGES.values():
        lines += [f"{pkg.title} {pkg.version}", f"  archive: {pkg.url}", f"  sha256:  {pkg.sha256}",
                  f"  license: {pkg.license} ({pkg.license_url})", f"  source:  {pkg.source_url}"]
        lines += [f"  - {c}" for c in pkg.components]
        for rel in pkg.license_files:
            src = package_dir(pkg, root) / rel
            if src.is_file():
                dst = lic / f"{pkg.key}-{Path(rel).name}"
                shutil.copyfile(src, dst)
                lines.append(f"  license text: {dst.name}")
        lines.append("")
    readme = lic / "README.txt"
    readme.write_text("\n".join(lines), encoding="utf-8")
    return readme


def install(keys=None, progress=None, root: Path | None = None) -> list[str]:
    """Instala os pacotes pedidos (todos por padrao) que ainda nao estao instalados; devolve os instalados agora."""
    root = root or toolchain_dir()
    wanted = [PACKAGES[k] for k in (keys or PACKAGES)]
    done: list[str] = []
    for pkg in wanted:
        if is_installed(pkg, root):
            continue
        archive = download(pkg, root / "downloads", progress)
        extract(pkg, archive, package_dir(pkg, root), progress)
        archive.unlink(missing_ok=True)
        _emit(progress, pkg=pkg.key, phase="done", done=1, total=1)
        done.append(pkg.key)
    write_licenses(root)
    return done


def human(n: int) -> str:
    return f"{n / 1048576:.0f} MB" if n >= 1048576 else f"{n / 1024:.0f} KB"


def print_progress(stream=None):
    """Callback de progresso para a CLI: uma linha por pacote/fase a cada ~10%."""
    stream = stream or sys.stdout
    state: dict = {}

    def cb(ev: dict) -> None:
        key = (ev["pkg"], ev["phase"])
        total = max(1, ev.get("total") or 1)
        pct = int(100 * ev.get("done", 0) / total)
        if ev["phase"] == "done":
            print(f"[{ev['pkg']}] instalado", file=stream, flush=True)
            return
        prev = state.get(key, -1)
        if pct == prev or (pct // 10 == prev // 10 and pct < 100):
            return
        state[key] = pct
        verb = "baixando" if ev["phase"] == "download" else "extraindo"
        print(f"[{ev['pkg']}] {verb} {pct}% ({human(ev.get('done', 0))} de {human(total)})", file=stream, flush=True)

    return cb
