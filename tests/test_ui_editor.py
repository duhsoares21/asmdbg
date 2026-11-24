"""Testes do editor da UI (C#): roda ui/AsmdbgUI.Tests, que dirige o CodeView pelas teclas."""

import shutil
import subprocess
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[1]
PROJECT = REPO / "ui" / "AsmdbgUI.Tests"


@pytest.mark.skipif(shutil.which("dotnet") is None, reason="SDK .NET nao instalado")
def test_editor_keys_and_search():
    r = subprocess.run(
        ["dotnet", "run", "--project", str(PROJECT), "-c", "Release"],
        cwd=REPO, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=600,
    )
    out = r.stdout + r.stderr
    assert r.returncode == 0, out[-4000:]
    assert " 0 falharam" in out, out[-4000:]
