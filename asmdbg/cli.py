"""CLI: asmdbg check | run | serve | ui | docs."""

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


def _docs(args) -> int:
    from asmdbg.docs.sources import SourceError

    try:
        if args.docs_cmd == "build":
            from asmdbg.docs.build import build

            build(folder=args.dir, only=args.only or None, offline=args.offline)
            return 0
        from asmdbg.docs.build import index_path
        from asmdbg.docs.index import DocsIndex

        idx = DocsIndex(index_path(args.dir))
        if args.docs_cmd == "search":
            for r in idx.search(" ".join(args.query), limit=args.limit, library=args.library):
                where = r["id"] + ("#" + r["anchor"] if r["anchor"] else "")
                print(f"{where:<32} {r['section'] or r['title']}")
            return 0
        page = idx.page(args.id)
        if page is None:
            print(f"asmdbg: pagina nao encontrada: {args.id}", file=sys.stderr)
            return 1
        from asmdbg.docs.model import blocks_text

        print(page["title"])
        print(blocks_text(page["blocks"][1:]))
        return 0
    except (OSError, ValueError, SourceError) as exc:
        print(f"asmdbg: {exc}", file=sys.stderr)
        return 2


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

    p_docs = sub.add_parser("docs", help="documentacao offline (NASM...)")
    docs_sub = p_docs.add_subparsers(dest="docs_cmd", required=True)
    p_db = docs_sub.add_parser("build", help="baixa as fontes (versao e SHA256 fixos) e gera o indice")
    p_db.add_argument("--only", action="append", default=[], help="so esta fonte (repetivel)")
    p_db.add_argument("--offline", action="store_true", help="nao baixa: usa so os arquivos ja baixados")
    p_ds = docs_sub.add_parser("search", help="busca no indice")
    p_ds.add_argument("query", nargs="+")
    p_ds.add_argument("--limit", type=int, default=20)
    p_ds.add_argument("--library", default=None)
    p_dp = docs_sub.add_parser("page", help="mostra uma pagina em texto")
    p_dp.add_argument("id")
    for p_ in (p_db, p_ds, p_dp):
        p_.add_argument("--dir", type=Path, default=None, help="pasta da documentacao (padrao: %%LOCALAPPDATA%%\\asmdbg\\docs)")

    args = parser.parse_args(argv)

    if args.command == "check":
        return _check(args)
    if args.command == "run":
        from asmdbg.gdb.runner import run_cli

        return run_cli(args)
    if args.command == "docs":
        return _docs(args)
    if args.command == "serve":
        from asmdbg.ui.server import serve_main

        return serve_main()
    if args.command == "ui":
        from asmdbg.ui.app import run_ui

        return run_ui(args.target, build=args.build)
    return 2
