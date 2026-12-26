"""Monta o pacote MSIX do asmdbg para a Microsoft Store (CM7b2).

  python tools/build_store.py --package-version 1.0.0.0     dist/asmdbg-store-1.0.0.0.msix, para enviar ao Partner Center
  python tools/build_store.py --register                    tambem instala o pacote aqui, para testar (modo de desenvolvedor)
  python tools/build_store.py --remove                      desinstala o pacote de teste e os dados dele

A identidade vem de tools/store_identity.json (Partner Center, Identidade do produto). O pacote sai sem assinatura:
a Store assina depois da certificacao. A versao do pacote nao pode comecar em 0 e termina em 0 (regra da Store); sem
--package-version vale a do produto, quando ela ja serve.

O pacote de teste nao tem licenca nenhuma: a Store so conhece quem instalou por ela, e o asmdbg abre bloqueado. Para
conferir avaliacao e compra, docs/msix/LOJA.md.

Precisa do SDK .NET 10, do Windows SDK (makeappx, makepri) e da toolchain do asmdbg.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from xml.sax.saxutils import quoteattr

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_dist  # noqa: E402

REPO = build_dist.REPO
IDENTITY = json.loads((REPO / "tools" / "store_identity.json").read_text(encoding="utf-8"))
WORK = REPO / "build" / "store"
PACKAGE = WORK / "package"
CORE_BUILD = REPO / "build" / "core-store"
CORE_FILES = {name: name for name in ("asmdbg.exe", "asmdbg-console-host.exe")}      # quem desinstala e o Windows
SDK = Path(r"C:\Program Files (x86)\Windows Kits\10\bin")


def package_version(asked: str | None) -> str:
    version = asked or build_dist.VERSION + ".0"
    if not re.fullmatch(r"[1-9]\d{0,4}\.\d{1,5}\.\d{1,5}\.0", version) or any(int(n) > 65535 for n in version.split(".")):
        raise SystemExit(f"versao {version}: a Store pede N.N.N.0, sem comecar em 0; use --package-version")
    return version


def sdk_tool(name: str) -> Path:
    found = sorted(SDK.glob(f"*/x64/{name}"), key=lambda p: [int(n) for n in p.parts[-3].split(".")])
    if not found:
        raise SystemExit(f"falta o {name} do Windows SDK")
    return found[-1]


def manifest(version: str) -> str:
    base = "http://schemas.microsoft.com/appx/manifest"

    def visual(name: str, description: str, listed: bool) -> str:
        entry = "" if listed else ' AppListEntry="none"'
        return (f'<uap:VisualElements DisplayName="{name}" Description="{description}" BackgroundColor="transparent"\n'
                f'        Square150x150Logo="Assets\\Square150x150Logo.png" Square44x44Logo="Assets\\Square44x44Logo.png"{entry}/>')

    return f"""<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="{base}/foundation/windows10" xmlns:uap="{base}/uap/windows10" xmlns:uap3="{base}/uap/windows10/3"
         xmlns:desktop="{base}/desktop/windows10" xmlns:desktop4="{base}/desktop/windows10/4"
         xmlns:rescap="{base}/foundation/windows10/restrictedcapabilities"
         IgnorableNamespaces="uap uap3 desktop desktop4 rescap">
  <Identity Name={quoteattr(IDENTITY["name"])} Publisher={quoteattr(IDENTITY["publisher"])} Version="{version}" ProcessorArchitecture="x64"/>
  <Properties>
    <DisplayName>asmdbg</DisplayName>
    <PublisherDisplayName>{IDENTITY["publisher_display_name"]}</PublisherDisplayName>
    <Logo>Assets\\StoreLogo.png</Logo>
  </Properties>
  <Dependencies>
    <TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.19041.0" MaxVersionTested="10.0.26100.0"/>
  </Dependencies>
  <Resources><Resource Language="pt-BR"/></Resources>
  <Applications>
    <Application Id="App" Executable="AsmdbgUI.exe" EntryPoint="Windows.FullTrustApplication">
      {visual("asmdbg", "Análise e depuração de programas em NASM e C", True)}
    </Application>
    <Application Id="TimeFlow" Executable="TimeFlow.exe" EntryPoint="Windows.FullTrustApplication">
      {visual("TimeFlow", "Gravações da execução feitas pelo asmdbg", False)}
      <Extensions>
        <uap3:Extension Category="windows.fileTypeAssociation">
          <uap3:FileTypeAssociation Name="tflow" Parameters="&quot;%1&quot;">
            <uap:DisplayName>Gravação do TimeFlow</uap:DisplayName>
            <uap:SupportedFileTypes><uap:FileType>.tflow</uap:FileType></uap:SupportedFileTypes>
          </uap3:FileTypeAssociation>
        </uap3:Extension>
      </Extensions>
    </Application>
    <Application Id="Core" Executable="asmdbg.exe" EntryPoint="Windows.FullTrustApplication"
        desktop4:Subsystem="console" desktop4:SupportsMultipleInstances="true">
      {visual("asmdbg (linha de comando)", "Linha de comando do asmdbg", False)}
      <Extensions>
        <uap3:Extension Category="windows.appExecutionAlias" Executable="asmdbg.exe" EntryPoint="Windows.FullTrustApplication">
          <uap3:AppExecutionAlias>
            <desktop:ExecutionAlias Alias="asmdbg.exe"/>
          </uap3:AppExecutionAlias>
        </uap3:Extension>
      </Extensions>
    </Application>
  </Applications>
  <Capabilities>
    <rescap:Capability Name="runFullTrust"/>
  </Capabilities>
</Package>
"""


def quiet(command: list) -> None:
    r = subprocess.run([str(c) for c in command], capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        raise SystemExit(f"falhou: {command[0]}\n{(r.stdout + r.stderr)[-3000:]}")


def build(version: str, out: Path) -> Path:
    if PACKAGE.exists():
        shutil.rmtree(PACKAGE)
    PACKAGE.mkdir(parents=True)
    build_dist.build_app(PACKAGE, [f"-DASMDBG_STORE_ID={IDENTITY['store_id']}"], CORE_BUILD, CORE_FILES)
    (PACKAGE / "AppxManifest.xml").write_text(manifest(version), encoding="utf-8")
    # o indice que escolhe o icone pelo tamanho e pela escala da tela: so dos icones, e num arquivo so (o padrao do
    # makepri separa escalas e idiomas para um pacote dividido, que este nao e)
    makepri, config, indexed = sdk_tool("makepri.exe"), WORK / "priconfig.xml", WORK / "indexed"
    shutil.rmtree(indexed, ignore_errors=True)
    for folder in (indexed, PACKAGE):
        shutil.copytree(REPO / "ui" / "Store" / "Assets", folder / "Assets")
    quiet([makepri, "createconfig", "/cf", config, "/dq", "pt-BR", "/o"])
    text = config.read_text(encoding="utf-8-sig")
    config.write_text(re.sub(r"<packaging>.*?</packaging>", "", text, flags=re.S), encoding="utf-8")
    quiet([makepri, "new", "/pr", indexed, "/cf", config, "/mn", PACKAGE / "AppxManifest.xml", "/of", PACKAGE / "resources.pri", "/o"])
    out.mkdir(parents=True, exist_ok=True)
    final = out / f"asmdbg-store-{version}.msix"
    quiet([sdk_tool("makeappx.exe"), "pack", "/o", "/d", PACKAGE, "/p", final])
    print(f"pacote: {final} ({final.stat().st_size // 1048576} MB)")
    return final


def powershell(script: str) -> str:
    r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command",
                        "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'; " + script],
                       capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        raise SystemExit(r.stdout + r.stderr)
    return r.stdout.strip()


def test_packages() -> str:
    """So os registrados a partir de uma pasta: nunca o que veio da Store."""
    return f"Get-AppxPackage {IDENTITY['name']} | Where-Object {{ $_.IsDevelopmentMode }}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--package-version")
    ap.add_argument("--out", type=Path, default=REPO / "dist")
    ap.add_argument("--register", action="store_true")
    ap.add_argument("--remove", action="store_true")
    args = ap.parse_args()
    if args.remove:
        powershell(test_packages() + " | Remove-AppxPackage")
        return 0
    version = package_version(args.package_version)
    if args.register:
        powershell(test_packages() + " | Remove-AppxPackage")       # a pasta dele e refeita
    build(version, args.out)
    if args.register:
        path = PACKAGE / "AppxManifest.xml"
        print(powershell(f"Add-AppxPackage -Register '{path}'; ({test_packages()}).PackageFullName"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
