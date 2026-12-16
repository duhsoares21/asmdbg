"""P5: monta o instalador do asmdbg (dist/asmdbg-setup-<versao>.exe).

Conteudo instalado (por usuario, em %LOCALAPPDATA%\\Programs\\asmdbg):
  AsmdbgUI.exe + runtime .NET (dotnet publish self-contained)
  asmdbg-core.exe, asmdbg-console-host.exe  o nucleo em C (servidor da UI desde a C6)
  python\\        Python embutido oficial (versao e SHA256 fixos) com o pacote asmdbg dentro
  uninstall.exe  o proprio instalador (desinstala com /uninstall)
Nenhum pre-requisito alem do Windows: compilador, depurador, CMake, Ninja e NASM sao baixados pelo
asmdbg na primeira compilacao (P1); a documentacao, pelo botao da aba Docs.

Uso (precisa do SDK .NET 10 so para montar): python tools/build_dist.py [--out dist]
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
VERSION = "0.4.1"
PY_VERSION = "3.14.11"
PY_URL = f"https://www.python.org/ftp/python/{PY_VERSION}/python-{PY_VERSION}-embed-amd64.zip"
PY_SHA256 = "52b9775fe08eb7344068fb2ea161482cd78fdccbbe921603271cd60aaaec5964"


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch_python(cache: Path) -> Path:
    cache.mkdir(parents=True, exist_ok=True)
    dest = cache / PY_URL.rsplit("/", 1)[1]
    if not dest.is_file() or sha256(dest) != PY_SHA256:
        print(f"baixando {PY_URL}")
        req = urllib.request.Request(PY_URL, headers={"User-Agent": "asmdbg-dist"})
        with urllib.request.urlopen(req, timeout=120) as r:
            dest.write_bytes(r.read())
        got = sha256(dest)
        if got != PY_SHA256:
            dest.unlink()
            raise SystemExit(f"SHA256 do Python embutido diferente: {got}")
    return dest


def run(cmd: list[str]) -> None:
    print("> " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, cwd=REPO)
    if r.returncode != 0:
        raise SystemExit(f"falhou ({r.returncode}): {' '.join(cmd)}")


def copy_package(dst: Path) -> None:
    src = REPO / "asmdbg"
    for p in src.rglob("*"):
        if "__pycache__" in p.parts or p.suffix == ".pyc" or p.is_dir():
            continue
        t = dst / p.relative_to(src)
        t.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(p, t)


def build_core(app: Path) -> None:
    """C6: o servidor em C (asmdbg-core serve) e o console do programa, ao lado do AsmdbgUI.exe."""
    cmake = Path(os.environ.get("LOCALAPPDATA", "")) / "asmdbg" / "toolchain" / "cmake-4.5.1" / "bin" / "cmake.exe"
    if not cmake.is_file():
        raise SystemExit("falta o CMake do toolchain do asmdbg (asmdbg tools install) para compilar o nucleo em C")
    for args in (["--preset", "release"], ["--build", "--preset", "release"]):
        subprocess.run([str(cmake), *args], cwd=REPO / "core", check=True)
    for name in ("asmdbg-core.exe", "asmdbg-console-host.exe"):
        shutil.copyfile(REPO / "build" / "core-release" / name, app / name)


def build(out: Path) -> Path:
    if shutil.which("dotnet") is None:
        raise SystemExit("SDK .NET 10 nao encontrado (so e preciso para montar o instalador)")
    work = REPO / "build" / "dist"
    if work.exists():
        shutil.rmtree(work)
    app = work / "app"
    run(["dotnet", "publish", str(REPO / "ui" / "AsmdbgUI"), "-c", "Release", "-r", "win-x64", "--self-contained", "true",
         "-p:DebugType=none", "-o", str(app)])
    py = app / "python"
    with zipfile.ZipFile(fetch_python(REPO / "build" / "dist-cache")) as z:
        z.extractall(py)
    copy_package(py / "asmdbg")
    build_core(app)
    for name in ("LICENSE.md", "TRADEMARK.md"):    # licenca do asmdbg e politica do nome
        shutil.copyfile(REPO / name, app / name)
    (app / "THIRD-PARTY.txt").write_text(
        "Componentes de terceiros distribuidos com o asmdbg (programas separados, nao bibliotecas do codigo):\n"
        f"- Python {PY_VERSION} embutido (python.org), licenca PSF: python\\LICENSE.txt\n"
        "- Runtime do .NET 10 e Windows Forms (Microsoft), licenca MIT: https://github.com/dotnet/runtime/blob/main/LICENSE.TXT\n"
        "- Fontes Orbitron e JetBrains Mono (OFL): arquivos *OFL* nesta pasta\n"
        "Baixados depois, na primeira vez que forem usados (ver %LOCALAPPDATA%\\asmdbg\\toolchain\\licenses e a pagina\n"
        "Licencas da aba Docs): MinGW-w64/GCC/GDB (GPL, fonte linkado), CMake, Ninja, NASM e a documentacao offline.\n",
        encoding="utf-8")
    payload = work / "payload.zip"
    with zipfile.ZipFile(payload, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for p in sorted(app.rglob("*")):
            if p.is_file():
                z.write(p, p.relative_to(app).as_posix())
    print(f"pacote: {payload} ({payload.stat().st_size // 1048576} MB)")
    setup_out = work / "setup"
    run(["dotnet", "publish", str(REPO / "ui" / "AsmdbgSetup"), "-c", "Release", "-r", "win-x64", "--self-contained", "true",
         "-p:PublishSingleFile=true", "-p:IncludeNativeLibrariesForSelfExtract=true", "-p:EnableCompressionInSingleFile=true",
         "-p:DebugType=none", f"-p:PayloadZip={payload}", "-o", str(setup_out)])
    out.mkdir(parents=True, exist_ok=True)
    final = out / f"asmdbg-setup-{VERSION}.exe"
    shutil.copy2(setup_out / "AsmdbgSetup.exe", final)
    print(f"instalador: {final} ({final.stat().st_size // 1048576} MB)")
    return final


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path, default=REPO / "dist")
    build(ap.parse_args().out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
