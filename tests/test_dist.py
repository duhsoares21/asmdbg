"""P5: montagem do instalador (tools/build_dist.py) e instalar/desinstalar em silencio.

O teste de instalacao mexe no registro do usuario (entrada em Aplicativos): so roda com
ASMDBG_TEST_INSTALLER=1 e com dist/asmdbg-setup-*.exe ja montado.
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


def test_copy_package_skips_caches(tmp_path):
    build_dist.copy_package(tmp_path / "asmdbg")
    files = {p.relative_to(tmp_path / "asmdbg").as_posix() for p in (tmp_path / "asmdbg").rglob("*") if p.is_file()}
    assert "__init__.py" in files and "docs/nasm_reserved.txt" in files and "toolchain/packages.py" in files
    assert not any("__pycache__" in f or f.endswith(".pyc") for f in files)


def test_pinned_python():
    assert build_dist.PY_URL.startswith("https://www.python.org/ftp/python/") and len(build_dist.PY_SHA256) == 64
    assert build_dist.PY_VERSION in build_dist.PY_URL


@pytest.mark.skipif(os.environ.get("ASMDBG_TEST_INSTALLER") != "1" or sys.platform != "win32",
                    reason="opt-in: ASMDBG_TEST_INSTALLER=1 (mexe no registro do usuario)")
def test_silent_install_run_uninstall(tmp_path):
    setups = sorted((REPO / "dist").glob("asmdbg-setup-*.exe"))
    if not setups:
        pytest.skip("rode tools/build_dist.py antes")
    inst = tmp_path / "inst"
    assert subprocess.run([str(setups[-1]), "/S", f"/D={inst}", "/noshortcut"], timeout=600).returncode == 0
    assert (inst / "AsmdbgUI.exe").is_file() and (inst / "python" / "python.exe").is_file()
    assert (inst / "uninstall.exe").is_file() and (inst / "python" / "asmdbg" / "__init__.py").is_file()
    # o Python embutido roda o asmdbg sem nada no PATH
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("PYTHON", "VIRTUAL_ENV"))}
    env["PATH"] = r"C:\Windows\System32;C:\Windows"
    r = subprocess.run([str(inst / "python" / "python.exe"), "-m", "asmdbg", "--version"], capture_output=True, text=True,
                       env=env, cwd=inst / "python")
    assert r.returncode == 0 and "asmdbg" in r.stdout
    reg = subprocess.run(["reg", "query", r"HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\asmdbg"],
                         capture_output=True, text=True, errors="replace")
    assert str(inst) in reg.stdout
    assert subprocess.run([str(inst / "uninstall.exe"), "/uninstall", "/S", f"/D={inst}"], timeout=120).returncode == 0
    for _ in range(50):
        if not inst.exists():
            break
        time.sleep(0.2)
    assert not inst.exists()
    reg = subprocess.run(["reg", "query", r"HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\asmdbg"],
                         capture_output=True, text=True, errors="replace")
    assert reg.returncode != 0
