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
import winreg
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
    for name in ("AsmdbgUI.exe", "TimeFlow.exe", "asmdbg.exe", "asmdbg-console-host.exe",
                 "LICENSE.md"):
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


REPO = Path(__file__).resolve().parents[1]
HARNESS = REPO / "ui" / "AsmdbgUI.Tests"


def key_exists(key: str) -> bool:
    try:
        winreg.CloseKey(winreg.OpenKey(winreg.HKEY_CURRENT_USER, key))
        return True
    except FileNotFoundError:
        return False


def delete_tree(key: str) -> None:
    subprocess.run(["reg", "delete", "HKCU\\" + key, "/f"], capture_output=True)


def register_like_the_installer(classes: str, inst: Path) -> None:
    """Installer.RegisterTflow itself (ui/AsmdbgSetup), through the C# harness, into a test key."""
    env = dict(os.environ, ASMDBG_TEST_CLASSES=classes, ASMDBG_TEST_INSTALL=str(inst))
    r = subprocess.run(["dotnet", "run", "--project", str(HARNESS), "-c", "Release", "--",
                        "TestSetupTflowAssociation"], cwd=REPO, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=280, env=env)
    assert r.returncode == 0 and "1 ok, 0 falharam" in r.stdout, (r.stdout + r.stderr)[-3000:]


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_removes_the_tflow_association_it_registered(tmp_path):
    """FX4c: the installer's .tflow association (in a test key, never Software\\Classes) goes
    with the installation it opens; the one of another installation stays."""
    test_root = f"Software\\asmdbg-test-uninstall-{os.getpid()}"
    try:
        for name, gone in (("Other", False), ("Ours", True)):
            classes = f"{test_root}\\{name}"
            inst, env = fake_install(tmp_path / name)
            register_like_the_installer(classes, inst if gone else tmp_path / "outra instalacao")
            assert key_exists(classes + "\\asmdbg.tflow") and key_exists(classes + "\\.tflow")
            result = subprocess.run([inst / "uninstall.exe", "/S"],
                                    env=dict(env, ASMDBG_REGISTRY_CLASSES=classes),
                                    capture_output=True, text=True, errors="replace", timeout=60)
            assert result.returncode == 0, result.stderr
            assert wait_gone(inst)
            assert key_exists(classes + "\\asmdbg.tflow") != gone, name
            assert key_exists(classes + "\\.tflow") != gone, name
    finally:
        delete_tree(test_root)
    assert not key_exists(test_root)


def test_keeps_the_extension_when_it_points_elsewhere(tmp_path):
    """Our ProgId goes, but .tflow re-pointed by the user to another program stays."""
    inst, env = fake_install(tmp_path)
    classes = f"Software\\asmdbg-test-uninstall-{os.getpid()}-ext"
    try:
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER,
                              classes + "\\asmdbg.tflow\\shell\\open\\command") as k:
            winreg.SetValue(k, "", winreg.REG_SZ, f'"{inst / "TimeFlow.exe"}" "%1"')
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, classes + "\\.tflow") as k:
            winreg.SetValue(k, "", winreg.REG_SZ, "outro.programa")
        result = subprocess.run([inst / "uninstall.exe", "/S"],
                                env=dict(env, ASMDBG_REGISTRY_CLASSES=classes),
                                capture_output=True, text=True, errors="replace", timeout=60)
        assert result.returncode == 0, result.stderr
        assert not key_exists(classes + "\\asmdbg.tflow")
        assert key_exists(classes + "\\.tflow")
    finally:
        delete_tree(classes)
