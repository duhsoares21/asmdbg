"""P5: monta o instalador do asmdbg (dist/asmdbg-setup-<versao>.exe).

Conteudo instalado (por usuario, em %LOCALAPPDATA%\\Programs\\asmdbg):
  AsmdbgUI.exe + runtime .NET (dotnet publish self-contained)
  TimeFlow.exe   a janela das gravacoes (FX4c), publicada na mesma pasta (mesmo runtime, mesmo AsmdbgUI.dll);
                 o instalador associa os arquivos .tflow a ele
  asmdbg.exe, asmdbg-console-host.exe  o nucleo em C (servidor da UI e linha de comando)
  uninstall.exe  o desinstalador (core/uninstall.c): apaga a pasta, %LOCALAPPDATA%\\asmdbg, o atalho
                 e a entrada em Aplicativos
Desde a C8c nao ha Python no pacote.
Nenhum pre-requisito alem do Windows: compilador, depurador, CMake, Ninja e NASM sao baixados pelo
asmdbg na primeira compilacao (P1); a documentacao, pelo botao da aba Docs.

Licenca (CM7b1): com tools/license_channel.json ({"server": "https://...", "public_key": "128 digitos hex"}) o
instalador pede licenca; sem o arquivo ele sai sem licenca nenhuma, e o script avisa. A chave PRIVADA nunca
fica neste repositorio: ela so existe no servidor (docs/licenca/API.md).

Atualizacao (CM7c): com "update_public_key" no mesmo arquivo, o programa procura versoes novas nesse servidor
(tools/release_update.py, docs/licenca/ATUALIZACAO.md). Sem ela, nao procura.

Uso (precisa do SDK .NET 10 so para montar): python tools/build_dist.py [--out dist]
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
VERSION = "1.0.0"
# o que o build do nucleo em C poe no pacote: nome no build -> nome instalado
CORE_FILES = {"asmdbg.exe": "asmdbg.exe", "asmdbg-console-host.exe": "asmdbg-console-host.exe",
              "asmdbg-uninstall.exe": "uninstall.exe"}
# as janelas .NET publicadas na pasta do programa (a primeira e a principal)
UI_PROJECTS = ("AsmdbgUI", "TimeFlow")
LICENSE_CHANNEL = REPO / "tools" / "license_channel.json"
# separada da core-release, que e a do desenvolvimento e nunca pede licenca
CORE_BUILD = REPO / "build" / "core-dist"


def read_channel(channel: Path = LICENSE_CHANNEL) -> dict[str, str]:
    values = {"server": "", "public_key": "", "update_public_key": ""}
    if channel.is_file():
        values |= json.loads(channel.read_text(encoding="utf-8"))
        if not (values["server"] and values["public_key"]):
            raise SystemExit(f"{channel.name}: faltam server e public_key")
    return values


def license_options(channel: Path = LICENSE_CHANNEL) -> list[str]:
    """As opcoes do CMake do canal do site; sempre todas, para nao valer a de um build anterior."""
    values = read_channel(channel)
    return [f"-DASMDBG_LICENSE_SERVER={values['server']}", f"-DASMDBG_LICENSE_PUBLIC_KEY={values['public_key']}",
            f"-DASMDBG_UPDATE_PUBLIC_KEY={values['update_public_key']}"]


def product_versions() -> dict[str, str]:
    """A versao em cada arquivo que a repete: num programa que se atualiza, todas tem de ser a mesma."""
    places = {"core/CMakeLists.txt": r"project\(asmdbg_core VERSION ([\d.]+)", "ui/AsmdbgSetup/Installer.cs": r'Version = "([\d.]+)"',
              **{f"ui/{p}/{p}.csproj": r"<Version>([\d.]+)</Version>" for p in (*UI_PROJECTS, "AsmdbgSetup")}}
    found = {name: re.search(pattern, (REPO / name).read_text(encoding="utf-8")).group(1) for name, pattern in places.items()}
    return {"tools/build_dist.py": VERSION, **found}


def check_versions(is_updated: bool) -> None:
    versions = product_versions()
    if len(set(versions.values())) > 1:
        text = "versoes diferentes: " + ", ".join(f"{name} {version}" for name, version in versions.items())
        if is_updated:
            raise SystemExit(text + ". O asmdbg instalaria a mesma atualizacao para sempre")
        print("AVISO: " + text, flush=True)


def run(cmd: list[str]) -> None:
    print("> " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, cwd=REPO)
    if r.returncode != 0:
        raise SystemExit(f"falhou ({r.returncode}): {' '.join(cmd)}")


def build_core(app: Path, options: list[str], build_folder: Path, files: dict[str, str]) -> None:
    """O nucleo em C (asmdbg.exe), o console do programa e o desinstalador, ao lado do AsmdbgUI.exe."""
    cmake = Path(os.environ.get("LOCALAPPDATA", "")) / "asmdbg" / "toolchain" / "cmake-4.5.1" / "bin" / "cmake.exe"
    if not cmake.is_file():
        raise SystemExit("falta o CMake do toolchain do asmdbg (asmdbg tools install) para compilar o nucleo")
    for args in (["--preset", "release", "-B", str(build_folder), *options], ["--build", str(build_folder)]):
        subprocess.run([str(cmake), *args], cwd=REPO / "core", check=True)
    for built, installed in files.items():
        shutil.copyfile(build_folder / built, app / installed)


def build_app(app: Path, core_options: list[str], core_build: Path, core_files: dict[str, str]) -> None:
    """A pasta do programa pronto, igual nos dois canais: UI, TimeFlow, nucleo e textos."""
    for project in UI_PROJECTS:
        run(["dotnet", "publish", str(REPO / "ui" / project), "-c", "Release", "-r", "win-x64", "--self-contained", "true",
             "-p:DebugType=none", "-o", str(app)])
        if not (app / f"{project}.exe").is_file():
            raise SystemExit(f"o publish nao gerou {project}.exe")
    build_core(app, core_options, core_build, core_files)
    for name in ("LICENSE.md", "TRADEMARK.md"):    # EULA e politica do nome
        shutil.copyfile(REPO / name, app / name)
    (app / "THIRD-PARTY.txt").write_text(
        "Componentes de terceiros distribuidos com o asmdbg (programas separados, nao bibliotecas do codigo):\n"
        "- Runtime do .NET 10 e Windows Forms (Microsoft), licenca MIT: https://github.com/dotnet/runtime/blob/main/LICENSE.TXT\n"
        "- Fontes Orbitron e JetBrains Mono (OFL): arquivos *OFL* nesta pasta\n"
        "Baixados depois, na primeira vez que forem usados (ver %LOCALAPPDATA%\\asmdbg\\toolchain\\licenses e a pagina\n"
        "Licencas da aba Docs): MinGW-w64/GCC/GDB (GPL, fonte linkado), CMake, Ninja, NASM e a documentacao offline.\n",
        encoding="utf-8")


def build(out: Path) -> Path:
    if shutil.which("dotnet") is None:
        raise SystemExit("SDK .NET 10 nao encontrado (so e preciso para montar o instalador)")
    work = REPO / "build" / "dist"
    if work.exists():
        shutil.rmtree(work)
    app = work / "app"
    options = license_options()
    print("licenca: " + (options[0].split("=", 1)[1] or "NENHUMA (falta tools/license_channel.json): este instalador nao pede licenca"),
          flush=True)
    is_updated = bool(read_channel()["update_public_key"])
    print("atualizacao: " + ("no mesmo servidor" if is_updated else "NENHUMA (falta update_public_key): este instalador nao procura versoes novas"),
          flush=True)
    check_versions(is_updated)
    build_app(app, options, CORE_BUILD, CORE_FILES)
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
