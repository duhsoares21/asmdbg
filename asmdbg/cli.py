"""CLI: asmdbg check | run | ui."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from asmdbg import __version__, api
from asmdbg.config import ProjectConfig


def _check(args) -> int:
    from asmdbg.frontend.preprocess import PreprocessError
    from asmdbg.frontend.units import CompileCommandsError
    from asmdbg.report.formats import FORMATS

    try:
        config = ProjectConfig.load(args.config, root=args.root)
        findings = api.check(config)
    except (OSError, ValueError, PreprocessError, CompileCommandsError) as exc:
        print(f"asmdbg: {exc}", file=sys.stderr)
        return 2
    text = FORMATS[args.format](findings)
    if args.output:
        Path(args.output).write_text(text, encoding="utf-8")
        print(FORMATS["text"](findings).splitlines()[-1])
    else:
        sys.stdout.write(text)
    return 1 if findings else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="asmdbg")
    parser.add_argument("--version", action="version", version=f"asmdbg {__version__}")
    sub = parser.add_subparsers(dest="command", required=True)

    p_check = sub.add_parser("check", help="analise estatica")
    p_check.add_argument("--config", type=Path, default=Path("asmdbg.toml"))
    p_check.add_argument("--root", type=Path, default=None, help="raiz do projeto (padrao: pasta do asmdbg.toml)")
    p_check.add_argument("--format", choices=["text", "json", "sarif"], default="text")
    p_check.add_argument("--output", "-o", type=Path, default=None)

    p_run = sub.add_parser("run", help="depuracao via gdb")
    p_run.add_argument("--config", type=Path, default=None)
    p_run.add_argument("--root", type=Path, default=None)
    p_run.add_argument("--gdb", default=None, help="executavel do gdb")
    p_run.add_argument("--check-alignment", action="store_true", help="verificador de alinhamento em runtime")
    p_run.add_argument("program", type=Path)
    p_run.add_argument("args", nargs=argparse.REMAINDER)

    sub.add_parser("serve", help="protocolo JSON (stdin/stdout) usado pela UI desktop")

    p_ui = sub.add_parser("ui", help="interface desktop")
    p_ui.add_argument("target", nargs="?", default=None, help="pasta do projeto, asmdbg.toml ou executavel")
    p_ui.add_argument("--build", action="store_true", help="compila/instala a UI (SDK .NET 10) antes de abrir")

    args = parser.parse_args(argv)

    if args.command == "check":
        return _check(args)
    if args.command == "run":
        from asmdbg.gdb.runner import run_cli

        return run_cli(args)
    if args.command == "serve":
        from asmdbg.ui.server import serve_main

        return serve_main()
    if args.command == "ui":
        from asmdbg.ui.app import run_ui

        return run_ui(args.target, build=args.build)
    return 2
