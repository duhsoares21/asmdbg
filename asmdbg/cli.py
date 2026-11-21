"""CLI: asmdbg check | run | ui."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from asmdbg import __version__, api
from asmdbg.config import ProjectConfig


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="asmdbg")
    parser.add_argument("--version", action="version", version=f"asmdbg {__version__}")
    sub = parser.add_subparsers(dest="command", required=True)

    p_check = sub.add_parser("check", help="analise estatica")
    p_check.add_argument("--config", type=Path, default=Path("asmdbg.toml"))

    sub.add_parser("run", help="depuracao via gdb (F5)")
    sub.add_parser("ui", help="interface web local (F7)")

    args = parser.parse_args(argv)

    if args.command == "check":
        config = ProjectConfig.load(args.config)
        try:
            findings = api.check(config)
        except NotImplementedError as exc:
            print(f"asmdbg: {exc}", file=sys.stderr)
            return 2
        for f in findings:
            print(f"{f.location.file}:{f.location.line}: {f.severity.value} {f.id}: {f.message}")
        return 1 if findings else 0

    print(f"asmdbg: comando '{args.command}' ainda nao implementado", file=sys.stderr)
    return 2
