"""asmdbg run: executa o programa sob o gdb e explica o crash, se houver."""

from __future__ import annotations

import sys
from pathlib import Path

from asmdbg.config import ProjectConfig
from asmdbg.gdb.explain import explain
from asmdbg.gdb.mi import MIError
from asmdbg.gdb.session import Session

CRASH_EXIT = 3


def run_cli(args) -> int:
    config = None
    cfg_path = args.config
    if cfg_path is None and Path("asmdbg.toml").is_file():
        cfg_path = Path("asmdbg.toml")
    try:
        if cfg_path is not None:
            config = ProjectConfig.load(cfg_path, root=args.root)
        s = Session(args.program, list(args.args or []), gdb=args.gdb, config=config)
    except (OSError, ValueError, MIError) as exc:
        print(f"asmdbg: {exc}", file=sys.stderr)
        return 2
    try:
        if getattr(args, "check_alignment", False):
            from asmdbg.gdb.aligncheck import AlignmentChecker

            checker = AlignmentChecker(s)
            stop = checker.run()
            sys.stdout.write(checker.report())
        else:
            stop = s.run()
        sys.stdout.write("".join(s.stdout))
        if stop.crashed:
            sys.stdout.write(explain(s, stop).text())
            return CRASH_EXIT
        if stop.exited:
            print(f"programa terminou com codigo {stop.exit_code or 0}")
            return 0
        print(f"programa parou: {stop.reason}")
        return 0
    finally:
        s.close()
