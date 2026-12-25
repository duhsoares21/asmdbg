"""CM7a: plugin do pytest que troca o asmdbg.exe e os testes da UI pelos do pacote registrado (package.py).

  PYTHONPATH=docs/msix/spike python -m pytest -p in_package tests/test_server_stop.py ...
"""

import os
import subprocess
from pathlib import Path

ALIASES = Path(os.environ["LOCALAPPDATA"]) / "Microsoft" / "WindowsApps"
calls = {"core": 0, "ui": 0}


def packaged(command):
    if not isinstance(command, (list, tuple)) or not command:
        return command
    program = str(command[0]).replace("\\", "/")
    if program.endswith(("core-debug/asmdbg.exe", "core-release/asmdbg.exe")):
        calls["core"] += 1
        return [str(ALIASES / "asmdbg-cm7a.exe"), *command[1:]]
    if Path(program).stem == "dotnet" and "run" in command and "AsmdbgUI.Tests" in " ".join(map(str, command)):
        calls["ui"] += 1
        extra = command[command.index("--") + 1:] if "--" in command else []
        return [str(ALIASES / "asmdbg-cm7a-tests.exe"), *extra]
    return command


class PackagedPopen(subprocess.Popen):
    def __init__(self, args, *rest, **options):
        super().__init__(packaged(args), *rest, **options)


subprocess.Popen = PackagedPopen


def pytest_terminal_summary(terminalreporter):
    terminalreporter.write_line(f"no pacote: {calls['core']} vezes o asmdbg.exe, {calls['ui']} vezes a UI")
