"""asmdbg ui: abre a interface desktop (C#/WinForms em ui/AsmdbgUI), que conversa com
'python -m asmdbg serve'.

Procura o executavel em: ASMDBG_UI, %LOCALAPPDATA%/asmdbg/ui (instalado por
'asmdbg ui --build') e ui/AsmdbgUI/bin do clone do repositorio.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
PROJECT = REPO / "ui" / "AsmdbgUI"
INSTALL_DIR = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "asmdbg" / "ui"


def find_exe() -> Path | None:
    env = os.environ.get("ASMDBG_UI")
    if env and Path(env).is_file():
        return Path(env)
    if (INSTALL_DIR / "AsmdbgUI.exe").is_file():
        return INSTALL_DIR / "AsmdbgUI.exe"
    for cfg in ("Release", "Debug"):
        for p in sorted((PROJECT / "bin" / cfg).glob("*/AsmdbgUI.exe")):
            return p
    return None


def build_ui() -> int:
    """Publica a UI em %LOCALAPPDATA%/asmdbg/ui (precisa do SDK .NET 10 e do clone com ui/)."""
    if not (PROJECT / "AsmdbgUI.csproj").is_file():
        print("asmdbg: fontes da UI nao encontradas (ui/AsmdbgUI); instale a partir do clone do repositorio",
              file=sys.stderr)
        return 2
    if shutil.which("dotnet") is None:
        print("asmdbg: SDK .NET nao encontrado (https://dot.net)", file=sys.stderr)
        return 2
    r = subprocess.run(["dotnet", "publish", str(PROJECT), "-c", "Release", "-o", str(INSTALL_DIR)])
    if r.returncode == 0:
        print(f"UI instalada em {INSTALL_DIR}")
    return r.returncode


def run_ui(target: str | None, build: bool = False) -> int:
    if build:
        rc = build_ui()
        if rc != 0:
            return rc
    exe = find_exe()
    if exe is None:
        print("asmdbg: UI nao compilada; rode 'asmdbg ui --build'", file=sys.stderr)
        return 2
    env = dict(os.environ)
    env["ASMDBG_PYTHON"] = sys.executable
    subprocess.Popen([str(exe), *([target] if target else [])], env=env)
    return 0
