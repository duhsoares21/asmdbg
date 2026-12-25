"""CM7a: monta e registra o asmdbg como pacote MSIX de teste (sem assinatura, modo de desenvolvedor).

  python docs/msix/spike/package.py layout              publica tudo em build/cm7a/package
  python docs/msix/spike/package.py register VARIANTE   default | excluded | unvirtualized
  python docs/msix/spike/package.py pack                build/cm7a/asmdbg.msix (makeappx, sem assinar)
  python docs/msix/spike/package.py remove              desinstala o pacote de teste e os dados dele

Os nomes de execucao asmdbg-cm7a*.exe (App Execution Alias) iniciam cada programa com a identidade do
pacote, com entrada e saida herdadas: servem para rodar os testes do repositorio dentro do pacote.
"""

from __future__ import annotations

import glob
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
WORK = REPO / "build" / "cm7a"
PACKAGE = WORK / "package"
NAME = "asmdbg.Medicao"
TOOLS = Path(os.environ["LOCALAPPDATA"]) / "asmdbg" / "toolchain"
RELEASE = REPO / "build" / "core-release"

VIRTUALIZATION = {
    "default": "",
    # so a pasta do asmdbg fica fora da virtualizacao (Windows 11)
    "excluded": """
    <virtualization:FileSystemWriteVirtualization>
      <virtualization:ExcludedDirectories>
        <virtualization:ExcludedDirectory>$(KnownFolder:LocalAppData)\\asmdbg-cm7a</virtualization:ExcludedDirectory>
      </virtualization:ExcludedDirectories>
    </virtualization:FileSystemWriteVirtualization>""",
    # nada e virtualizado (Windows 10 2004 em diante)
    "unvirtualized": """
    <desktop6:FileSystemWriteVirtualization>disabled</desktop6:FileSystemWriteVirtualization>
    <desktop6:RegistryWriteVirtualization>disabled</desktop6:RegistryWriteVirtualization>""",
}

ALIASES = {"Core": ("asmdbg.exe", "asmdbg-cm7a.exe"), "Probe": ("probe.exe", "asmdbg-cm7a-probe.exe"),
           "Tests": ("tests\\AsmdbgUI.Tests.exe", "asmdbg-cm7a-tests.exe")}


def run(*command, cwd=REPO) -> None:
    result = subprocess.run([str(c) for c in command], cwd=cwd, capture_output=True, text=True, errors="replace")
    if result.returncode != 0:
        raise SystemExit(f"falhou ({result.returncode}): {command}\n{result.stdout[-3000:]}\n{result.stderr[-3000:]}")


def visual(name: str, listed: bool) -> str:
    entry = "" if listed else ' AppListEntry="none"'
    return (f'<uap:VisualElements DisplayName="{name}" Description="{name}" BackgroundColor="transparent"\n'
            f'        Square150x150Logo="Assets\\logo.png" Square44x44Logo="Assets\\logo.png"{entry}/>')


def manifest(variant: str) -> str:
    applications = [f"""
    <Application Id="App" Executable="AsmdbgUI.exe" EntryPoint="Windows.FullTrustApplication">
      {visual("asmdbg CM7a", True)}
    </Application>
    <Application Id="TimeFlow" Executable="TimeFlow.exe" EntryPoint="Windows.FullTrustApplication">
      {visual("TimeFlow CM7a", True)}
      <Extensions>
        <uap3:Extension Category="windows.fileTypeAssociation">
          <uap3:FileTypeAssociation Name="tflow" Parameters="&quot;%1&quot;">
            <uap:SupportedFileTypes><uap:FileType>.tflow</uap:FileType></uap:SupportedFileTypes>
          </uap3:FileTypeAssociation>
        </uap3:Extension>
      </Extensions>
    </Application>"""]
    for identifier, (executable, alias) in ALIASES.items():
        applications.append(f"""
    <Application Id="{identifier}" Executable="{executable}" EntryPoint="Windows.FullTrustApplication"
        desktop4:Subsystem="console" desktop4:SupportsMultipleInstances="true">
      {visual(identifier, False)}
      <Extensions>
        <uap3:Extension Category="windows.appExecutionAlias" Executable="{executable}" EntryPoint="Windows.FullTrustApplication">
          <uap3:AppExecutionAlias>
            <desktop:ExecutionAlias Alias="{alias}"/>
          </uap3:AppExecutionAlias>
        </uap3:Extension>
      </Extensions>
    </Application>""")
    capability = "" if variant == "default" else '\n    <rescap:Capability Name="unvirtualizedResources"/>'
    base = "http://schemas.microsoft.com/appx/manifest"
    return f"""<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="{base}/foundation/windows10" xmlns:uap="{base}/uap/windows10" xmlns:uap3="{base}/uap/windows10/3"
         xmlns:desktop="{base}/desktop/windows10" xmlns:desktop4="{base}/desktop/windows10/4"
         xmlns:desktop6="{base}/desktop/windows10/6" xmlns:virtualization="{base}/virtualization/windows10"
         xmlns:rescap="{base}/foundation/windows10/restrictedcapabilities"
         IgnorableNamespaces="uap uap3 desktop desktop4 desktop6 virtualization rescap">
  <Identity Name="{NAME}" Publisher="CN=asmdbg-medicao" Version="0.8.0.0" ProcessorArchitecture="x64"/>
  <Properties>
    <DisplayName>asmdbg CM7a</DisplayName>
    <PublisherDisplayName>asmdbg</PublisherDisplayName>
    <Logo>Assets\\logo.png</Logo>{VIRTUALIZATION[variant]}
  </Properties>
  <Dependencies>
    <TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.19041.0" MaxVersionTested="10.0.26100.0"/>
  </Dependencies>
  <Resources><Resource Language="pt-BR"/></Resources>
  <Applications>{"".join(applications)}
  </Applications>
  <Capabilities>
    <rescap:Capability Name="runFullTrust"/>{capability}
  </Capabilities>
</Package>
"""


def largest_png(icon: Path) -> bytes:
    """A maior imagem PNG guardada no .ico."""
    data = icon.read_bytes()
    images = []
    for index in range(struct.unpack_from("<H", data, 4)[0]):
        size, offset = struct.unpack_from("<II", data, 6 + 16 * index + 8)
        images.append(data[offset:offset + size])
    pngs = [image for image in images if image.startswith(b"\x89PNG")]
    if not pngs:
        raise SystemExit("o asmdbg.ico nao tem imagem PNG")
    return max(pngs, key=len)


def layout() -> None:
    if PACKAGE.exists():
        shutil.rmtree(PACKAGE)
    PACKAGE.mkdir(parents=True)
    cmake = TOOLS / "cmake-4.5.1" / "bin" / "cmake.exe"
    run(cmake, "--preset", "release", cwd=REPO / "core")
    run(cmake, "--build", "--preset", "release", "--", "-j4", cwd=REPO / "core")
    for project in ("AsmdbgUI", "TimeFlow"):
        run("dotnet", "publish", REPO / "ui" / project, "-c", "Release", "-r", "win-x64", "--self-contained", "true",
            "-p:DebugType=none", "-o", PACKAGE)
    run("dotnet", "build", REPO / "ui" / "AsmdbgUI.Tests", "-c", "Release", "-o", PACKAGE / "tests")
    for name in ("asmdbg.exe", "asmdbg-console-host.exe"):
        shutil.copyfile(RELEASE / name, PACKAGE / name)
    for name in ("LICENSE.md", "TRADEMARK.md"):
        shutil.copyfile(REPO / name, PACKAGE / name)
    run(TOOLS / "mingw-16.2.0-r3" / "bin" / "gcc.exe", "-O1", "-Wall", "-municode", "-static", "-o",
        PACKAGE / "probe.exe", Path(__file__).with_name("probe.c"))
    (PACKAGE / "Assets").mkdir()
    (PACKAGE / "Assets" / "logo.png").write_bytes(largest_png(REPO / "ui" / "AsmdbgUI" / "asmdbg.ico"))


def powershell(script: str) -> str:
    result = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command",
                             "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'; " + script],
                            capture_output=True, text=True, errors="replace")
    if result.returncode != 0:
        raise SystemExit(result.stdout + result.stderr)
    return result.stdout


def write_manifest(variant: str) -> Path:
    path = PACKAGE / "AppxManifest.xml"
    path.write_text(manifest(variant), encoding="utf-8")
    return path


def remove() -> None:
    powershell(f"Get-AppxPackage {NAME} | Remove-AppxPackage")


def main() -> None:
    action = sys.argv[1] if len(sys.argv) > 1 else ""
    if action == "layout":
        layout()
    elif action == "register" and sys.argv[2:] and sys.argv[2] in VIRTUALIZATION:
        remove()
        path = write_manifest(sys.argv[2])
        print(powershell(f"Add-AppxPackage -Register '{path}'; (Get-AppxPackage {NAME}).PackageFullName"))
    elif action == "pack":
        write_manifest("default")
        makeappx = sorted(glob.glob(r"C:\Program Files (x86)\Windows Kits\10\bin\*\x64\makeappx.exe"))[-1]
        run(makeappx, "pack", "/o", "/d", PACKAGE, "/p", WORK / "asmdbg.msix")
    elif action == "remove":
        remove()
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
