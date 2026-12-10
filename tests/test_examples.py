"""Segundo projeto (examples/crashdemo): Win64 direto, sem wrappers; analise + execucao real."""

from __future__ import annotations

import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.config import ProjectConfig
from test_parser import needs_nasm

DEMO = Path(__file__).resolve().parents[1] / "examples" / "crashdemo"


def _build_module():
    spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
    mod = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(mod)
    return mod


build = _build_module()
needs_gcc = pytest.mark.skipif(build.find_gcc() is None or sys.platform != "win32", reason="precisa de gcc MinGW no Windows")


@needs_nasm
def test_crashdemo_check():
    findings = api.check(ProjectConfig.load(DEMO / "asmdbg.toml"))
    assert [(f.id, f.location.file, f.location.line) for f in findings] == [("STK001", "game.asm", 36)]
    assert findings[0].chain == ["GameLoop", "Step", "Render"]


@needs_nasm
def test_crashdemo_fixed_is_clean(tmp_path):
    src = (DEMO / "game.asm").read_text(encoding="utf-8")
    fixed = src.replace("sub rsp, 32                         ; bug", "sub rsp, 40                         ; ok").replace(
        "; RSP desalinhado aqui\n    add rsp, 32", "\n    add rsp, 40")
    (tmp_path / "game.asm").write_text(fixed, encoding="utf-8")
    (tmp_path / "asmdbg.toml").write_text((DEMO / "asmdbg.toml").read_text(encoding="utf-8").replace(
        'c_sources = ["main.c"]', f'c_sources = ["{(DEMO / "main.c").as_posix()}"]'), encoding="utf-8")
    assert api.check(ProjectConfig.load(tmp_path / "asmdbg.toml")) == []


@needs_nasm
@needs_gcc
def test_crashdemo_really_crashes(tmp_path):
    exe = build.build(tmp_path / "bad")
    r = subprocess.run([str(exe)], capture_output=True, timeout=30)
    assert r.returncode == 0xC0000005 or r.returncode == -1073741819  # STATUS_ACCESS_VIOLATION
    ok = build.build(tmp_path / "ok", fixed=True)
    r = subprocess.run([str(ok)], capture_output=True, timeout=30)
    assert r.returncode == 0 and b"fim" in r.stdout
