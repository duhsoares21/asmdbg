"""P5/C8c: montagem do instalador (tools/build_dist.py) e instalar/desinstalar em silencio.

O teste de instalacao mexe no registro do usuario (entrada em Aplicativos): so roda com
ASMDBG_TEST_INSTALLER=1 e com dist/asmdbg-setup-*.exe ja montado. Nunca rodar numa maquina com o
asmdbg instalado: a entrada em Aplicativos e o atalho passariam a apontar para a copia de teste.
"""

from __future__ import annotations

import importlib.util
import os
import subprocess
import sys
import time
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[1]
_spec = importlib.util.spec_from_file_location("build_dist", REPO / "tools" / "build_dist.py")
build_dist = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(build_dist)  # type: ignore[union-attr]
sys.path.insert(0, str(REPO / "tools"))
import build_store  # noqa: E402

KEY = r"HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\asmdbg"


def test_package_is_the_c_core_without_python():
    assert build_dist.CORE_FILES == {"asmdbg.exe": "asmdbg.exe",
                                     "asmdbg-console-host.exe": "asmdbg-console-host.exe",
                                     "asmdbg-uninstall.exe": "uninstall.exe"}
    assert build_dist.UI_PROJECTS == ("AsmdbgUI", "TimeFlow")      # FX4c: TimeFlow.exe no pacote
    assert "python" not in (REPO / "tools" / "build_dist.py").read_text(encoding="utf-8").split(
        "def build(", 1)[1].lower()


def test_store_package_identity_and_version():
    import xml.etree.ElementTree as ET
    ns = {"a": "http://schemas.microsoft.com/appx/manifest/foundation/windows10"}
    root = ET.fromstring(build_store.manifest("1.2.3.0").encode("utf-8"))
    identity = root.find("a:Identity", ns)
    assert identity.get("Name") == "50178PladooInteractive.asmdbg" and identity.get("Version") == "1.2.3.0"
    assert identity.get("Publisher") == "CN=CB543CEC-6B5E-42CC-B846-86B11DF2BFAE"
    assert {a.get("Executable") for a in root.iter("{%s}Application" % ns["a"])} == {"AsmdbgUI.exe", "TimeFlow.exe", "asmdbg.exe"}
    assert build_store.package_version("1.0.0.0") == "1.0.0.0"
    for wrong in ("0.8.0.0", "1.0.0.1", "1.0.0", "1.0.70000.0", "x"):
        with pytest.raises(SystemExit):
            build_store.package_version(wrong)
    assert (REPO / "ui" / "Store" / "Assets" / "Square44x44Logo.targetsize-24_altform-unplated.png").is_file()


def test_license_channel_of_the_installer(tmp_path):
    channel = tmp_path / "license_channel.json"
    assert build_dist.license_options(channel) == ["-DASMDBG_LICENSE_SERVER=", "-DASMDBG_LICENSE_PUBLIC_KEY=",
                                                   "-DASMDBG_UPDATE_PUBLIC_KEY="]
    channel.write_text('{"server": "https://x.com/api", "public_key": "ab"}', encoding="utf-8")
    assert build_dist.license_options(channel) == ["-DASMDBG_LICENSE_SERVER=https://x.com/api",
                                                   "-DASMDBG_LICENSE_PUBLIC_KEY=ab", "-DASMDBG_UPDATE_PUBLIC_KEY="]
    channel.write_text('{"server": "https://x.com/api", "public_key": "ab", "update_public_key": "cd"}', encoding="utf-8")
    assert build_dist.license_options(channel)[2] == "-DASMDBG_UPDATE_PUBLIC_KEY=cd"
    channel.write_text('{"server": "https://x.com/api", "public_key": ""}', encoding="utf-8")
    with pytest.raises(SystemExit):
        build_dist.license_options(channel)


@pytest.mark.skipif(os.environ.get("ASMDBG_TEST_INSTALLER") != "1" or sys.platform != "win32",
                    reason="opt-in: ASMDBG_TEST_INSTALLER=1 (mexe no registro do usuario)")
def test_silent_install_run_uninstall(tmp_path):
    setups = sorted((REPO / "dist").glob("asmdbg-setup-*.exe"))
    if not setups:
        pytest.skip("rode tools/build_dist.py antes")
    inst = tmp_path / "inst"
    assert subprocess.run([str(setups[-1]), "/S", f"/D={inst}", "/noshortcut"], timeout=600).returncode == 0
    assert (inst / "AsmdbgUI.exe").is_file() and (inst / "asmdbg.exe").is_file()
    assert (inst / "TimeFlow.exe").is_file()
    assert (inst / "uninstall.exe").stat().st_size < 1_000_000 and not (inst / "python").exists()
    r = subprocess.run([str(inst / "asmdbg.exe"), "--version"], capture_output=True, text=True)
    assert r.returncode == 0 and r.stdout.strip() == f"asmdbg {build_dist.VERSION}"
    assert str(inst) in subprocess.run(["reg", "query", KEY], capture_output=True, text=True,
                                       errors="replace").stdout
    # os dados do usuario ficam numa pasta de rascunho: o desinstalador apaga LOCALAPPDATA\asmdbg
    env = dict(os.environ, LOCALAPPDATA=str(tmp_path / "local"), APPDATA=str(tmp_path / "roaming"))
    assert subprocess.run([str(inst / "uninstall.exe"), "/S"], env=env, timeout=120).returncode == 0
    for _ in range(100):
        if not inst.exists():
            break
        time.sleep(0.2)
    assert not inst.exists()
    assert subprocess.run(["reg", "query", KEY], capture_output=True).returncode != 0
