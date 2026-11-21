"""asmdbg ui: abre a interface desktop (C#/WinForms em ui/AsmdbgUI), que conversa com
'python -m asmdbg serve'."""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
PROJECT = REPO / "ui" / "AsmdbgUI"


def find_exe() -> Path | None:
    env = os.environ.get("ASMDBG_UI")
    if env and Path(env).is_file():
        return Path(env)
    for cfg in ("Release", "Debug"):
        for p in sorted((PROJECT / "bin" / cfg).glob("*/AsmdbgUI.exe")):
            return p
    return None


def run_ui(target: str | None) -> int:
    exe = find_exe()
    env = dict(os.environ)
    env["ASMDBG_PYTHON"] = sys.executable
    args = [target] if target else []
    if exe is None:
        if not (PROJECT / "AsmdbgUI.csproj").is_file():
            print("asmdbg: UI nao encontrada (ui/AsmdbgUI)", file=sys.stderr)
            return 2
        cmd = ["dotnet", "run", "-c", "Release", "--project", str(PROJECT), "--", *args]
    else:
        cmd = [str(exe), *args]
    subprocess.Popen(cmd, env=env)
    return 0
