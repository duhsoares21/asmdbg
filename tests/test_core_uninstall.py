"""C core, phase C8c: the uninstaller (core/uninstall.c, installed as uninstall.exe).

A fake installation in tmp_path (the UI and asmdbg.exe as empty files, a read-only file, a
subfolder) with LOCALAPPDATA, APPDATA and TEMP pointing into tmp_path too: the real
installation, settings and registry entry of this user are never touched (the registry entry
is removed only when it names the folder being uninstalled, which a tmp_path never is).

Skipped without the asmdbg toolchain.
"""
from __future__ import annotations

import ctypes
import os
import shutil
import stat
import subprocess
import time
from pathlib import Path

import pytest

from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 - builds core/

UNINSTALL = BUILD / "asmdbg-uninstall.exe"
KEY = r"HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\asmdbg"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")


def registry_entry() -> str:
    return subprocess.run(["reg", "query", KEY], capture_output=True, text=True,
                          errors="replace").stdout


def fake_install(tmp_path: Path) -> tuple[Path, dict]:
    inst = tmp_path / "Programas" / "asmdbg com espaço"
    (inst / "_internal" / "sub").mkdir(parents=True)
    for name in ("AsmdbgUI.exe", "asmdbg.exe", "asmdbg-console-host.exe", "LICENSE.md"):
        (inst / name).write_bytes(b"x")
    (inst / "_internal" / "sub" / "a.dll").write_bytes(b"x")
    shutil.copyfile(UNINSTALL, inst / "uninstall.exe")
    local, roaming, temp = tmp_path / "local", tmp_path / "roaming", tmp_path / "temp"
    data = local / "asmdbg"
    (data / "toolchain" / "nasm-3.02").mkdir(parents=True)
    readonly = data / "toolchain" / "nasm-3.02" / "nasm.exe"
    readonly.write_bytes(b"x")
    readonly.chmod(stat.S_IREAD)
    (data / "ui-settings.json").write_text("{}")
    (local / "outro").mkdir()
    menu = roaming / "Microsoft" / "Windows" / "Start Menu" / "Programs"
    menu.mkdir(parents=True)
    (menu / "asmdbg.lnk").write_bytes(b"x")
    (menu / "outro.lnk").write_bytes(b"x")
    (temp / ".net" / "AsmdbgSetup" / "abc").mkdir(parents=True)
    (temp / ".net" / "OutroApp").mkdir(parents=True)
    env = dict(os.environ, LOCALAPPDATA=str(local), APPDATA=str(roaming), TEMP=str(temp),
               TMP=str(temp))
    return inst, env


def wait_gone(path: Path, seconds: float = 20) -> bool:
    end = time.time() + seconds
    while time.time() < end:
        if not path.exists():
            return True
        time.sleep(0.2)
    return False


def test_removes_everything_it_installed(tmp_path):
    before = registry_entry()
    inst, env = fake_install(tmp_path)
    result = subprocess.run([inst / "uninstall.exe", "/S"], env=env, capture_output=True,
                            text=True, errors="replace", timeout=60)
    assert result.returncode == 0, result.stderr
    assert wait_gone(inst), list(inst.rglob("*"))
    assert not (tmp_path / "local" / "asmdbg").exists()
    assert not (tmp_path / "temp" / ".net" / "AsmdbgSetup").exists()
    menu = tmp_path / "roaming" / "Microsoft" / "Windows" / "Start Menu" / "Programs"
    assert not (menu / "asmdbg.lnk").exists()
    # what is not asmdbg's stays, the batch file deleted itself, the folder above stays
    assert (menu / "outro.lnk").exists() and (tmp_path / "local" / "outro").exists()
    assert (tmp_path / "temp" / ".net" / "OutroApp").exists()
    assert wait_gone(tmp_path / "temp" / "asmdbg-uninstall.cmd")
    assert (tmp_path / "Programas").is_dir()
    assert registry_entry() == before


def test_refuses_outside_an_installation(tmp_path):
    folder = tmp_path / "build"
    folder.mkdir()
    shutil.copyfile(UNINSTALL, folder / "uninstall.exe")
    (folder / "importante.txt").write_text("x")
    result = subprocess.run([folder / "uninstall.exe", "/S"], capture_output=True, text=True,
                            errors="replace", timeout=60,
                            env=dict(os.environ, LOCALAPPDATA=str(tmp_path / "local")))
    assert result.returncode == 2 and "nao e uma instalacao do asmdbg" in result.stderr
    time.sleep(1)
    assert (folder / "importante.txt").exists() and (folder / "uninstall.exe").exists()


def test_refuses_while_asmdbg_runs(tmp_path):
    inst, env = fake_install(tmp_path)
    # an exclusive handle stands for the running program: nobody can open the executable of
    # a running program for exclusive use either
    handle = ctypes.windll.kernel32.CreateFileW(str(inst / "AsmdbgUI.exe"), 0x80000000, 0, None,
                                                3, 0x80, None)
    try:
        result = subprocess.run([inst / "uninstall.exe", "/S"], env=env, capture_output=True,
                                text=True, errors="replace", timeout=60)
    finally:
        ctypes.windll.kernel32.CloseHandle(handle)
    assert result.returncode == 2 and "feche-o" in result.stderr
    assert (inst / "AsmdbgUI.exe").exists() and (tmp_path / "local" / "asmdbg").exists()
