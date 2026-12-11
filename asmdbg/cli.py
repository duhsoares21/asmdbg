"""CLI: asmdbg check | run | serve | ui | docs | tools | new."""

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


def _tools(args) -> int:
    import json

    from asmdbg import toolchain
    from asmdbg.toolchain import cmakebuild
    from asmdbg.toolchain.packages import human, print_progress

    try:
        if args.tools_cmd == "status":
            ts = toolchain.resolve()
            d = ts.as_dict()
            if args.json:
                print(json.dumps(d, indent=1, ensure_ascii=False))
                return 0 if ts.ready else 1
            print(f"ferramentas do asmdbg em {d['toolchain_dir']}")
            for row in d["tools"]:
                where = row["path"] or f"falta (pacote {row['package']})"
                print(f"  {row['tool']:<6} {where}")
            if not ts.ready:
                print(f"faltam {', '.join(ts.missing)}: 'asmdbg tools install' baixa {human(d['download_size'])}")
            return 0 if ts.ready else 1
        if args.tools_cmd == "install":
            ts = toolchain.resolve()
            keys = args.only or ts.missing_packages
            if not keys:
                print("nada a instalar: todas as ferramentas estao presentes")
                return 0
            done = toolchain.install(keys, progress=print_progress())
            print("instalado: " + (", ".join(done) or "nada (ja estava)"))
            return 0
        ts = toolchain.resolve()
        root = args.root.resolve()
        bt = "Release" if args.release else "Debug"
        com = _com_config(root)
        if com is not None:                  # DOS .COM/.EXE: so o NASM (sem CMake); configure nao tem o que fazer
            if args.tools_cmd == "configure":
                print("projeto DOS: nao ha configure (o build so roda o nasm e, no .EXE, o linker do asmdbg)")
                return 0
            from asmdbg.toolchain.combuild import build_dos

            nasm = ts.get("nasm")
            if nasm is None:
                print("asmdbg: falta o NASM: rode 'asmdbg tools install --only nasm'", file=sys.stderr)
                return 2
            code, _ = build_dos(com, nasm, clean=args.clean, out=lambda line: print(line, flush=True))
            return 0 if code == 0 else 1
        if args.tools_cmd == "configure":
            bd = cmakebuild.configure(root, ts, out=lambda line: print(line, flush=True), build_type=bt)
        else:
            bd = cmakebuild.build(root, ts, out=lambda line: print(line, flush=True), clean=args.clean, build_type=bt)
        print(f"pasta de build: {bd}")
        return 0
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"asmdbg: {exc}", file=sys.stderr)
        return 2


def _com_config(root: Path):
    """ProjectConfig do asmdbg.toml da pasta quando ele marca um projeto DOS (.COM ou .EXE); senao None."""
    from asmdbg.config import ProjectConfig

    toml = root / "asmdbg.toml"
    if not toml.is_file():
        return None
    cfg = ProjectConfig.load(toml)
    return cfg if cfg.is_dos else None


def _new(args) -> int:
    from asmdbg.newproject import NewProjectOptions, create

    plats = ("windows", "linux") if args.platform == "both" else (args.platform,)
    o = NewProjectOptions(name=args.name, location=args.dir.resolve(), platforms=plats, main_lang=args.main,
                          wrapper=args.wrapper, sample=not args.no_sample, platform_inc=args.platform_inc, git=args.git, toml=not args.no_toml,
                          kind="com" if args.com else "exe" if args.exe else "gui" if args.gui else "cli")
    try:
        info = create(o)
    except (OSError, ValueError) as exc:
        print(f"asmdbg: {exc}", file=sys.stderr)
        return 2
    print(f"projeto criado em {info['root']}")
    for f in info["files"]:
        print("  " + f)
    for n in info["notes"]:
        print(n)
    return 0


def _link(args) -> int:
    """asmdbg link: o mesmo linker do build de projeto .EXE, direto na linha de comando."""
    from asmdbg.dos.omf import OmfError, describe_mz, describe_obj, link_files, read_obj

    try:
        if args.info:
            for k, f in enumerate(args.objs):
                data = f.read_bytes()
                if k:
                    print()
                print(f"== {f}")
                print(describe_mz(data) if data[:2] in (b"MZ", b"ZM") else describe_obj(read_obj(data, str(f))))
            return 0
        out = args.output or args.objs[0].with_suffix(".exe")
        map_file = None if args.no_map else (args.map or out.with_suffix(".map"))
        res = link_files(args.objs, out, map_file)
    except (OmfError, OSError) as e:
        print(f"erro de link: {e}", file=sys.stderr)
        return 1
    for w in res.warnings:
        print(f"aviso: {w}", file=sys.stderr)
    print(f"{out} ({len(res.exe)} bytes; entrada {res.entry[0]:04X}:{res.entry[1]:04X}, "
          f"pilha {res.stack[0]:04X}:{res.stack[1]:04X}, {len(res.relocs)} relocacoes)"
          + (f"; mapa em {map_file}" if map_file else ""))
    return 0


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

    p_tools = sub.add_parser("tools", help="ferramentas de build/depuracao (baixadas pelo asmdbg)")
    tools_sub = p_tools.add_subparsers(dest="tools_cmd", required=True)
    p_ts = tools_sub.add_parser("status", help="o que foi achado e o que falta")
    p_ts.add_argument("--json", action="store_true")
    p_ti = tools_sub.add_parser("install", help="baixa (versao e SHA256 fixos) o que falta")
    p_ti.add_argument("--only", action="append", default=[], choices=["mingw", "cmake", "ninja", "nasm"])
    p_tc = tools_sub.add_parser("configure", help="cmake -G Ninja com as ferramentas do asmdbg")
    p_tc.add_argument("root", type=Path, nargs="?", default=Path("."))
    p_tb = tools_sub.add_parser("build", help="configura se preciso e compila")
    p_tb.add_argument("root", type=Path, nargs="?", default=Path("."))
    p_tb.add_argument("--clean", action="store_true")
    for p_ in (p_tc, p_tb):
        p_.add_argument("--release", action="store_true", help="configuracao Release (padrao: Debug)")

    p_link = sub.add_parser("link", help="linker OMF do asmdbg: objetos do nasm -f obj -> programa DOS .EXE (MZ)")
    p_link.add_argument("objs", type=Path, nargs="+", help="objetos .obj, na ordem de ligacao (ou o arquivo do --info)")
    p_link.add_argument("-o", "--output", type=Path, default=None, help="programa .exe (padrao: nome do 1o objeto)")
    p_link.add_argument("--map", type=Path, default=None, help="grava o mapa (padrao: .map ao lado do .exe)")
    p_link.add_argument("--no-map", action="store_true", help="nao grava o mapa")
    p_link.add_argument("--info", action="store_true", help="so mostra o conteudo de .obj e/ou .exe, sem ligar")

    p_new = sub.add_parser("new", help="novo projeto NASM + C com CMake (Windows e/ou Linux)")
    p_new.add_argument("name")
    p_new.add_argument("--dir", type=Path, default=Path("."), help="pasta mae (o projeto fica em DIR/NOME)")
    p_new.add_argument("--platform", choices=["windows", "linux", "both"], default="both")
    p_new.add_argument("--main", choices=["asm", "c"], default="asm", help="linguagem do main")
    p_new.add_argument("--wrapper", action="store_true", help="asm em SysV com wrappers C no Windows")
    p_new.add_argument("--com", action="store_true",
                       help="programa DOS .COM de 16 bits: so compila (nasm -f bin); sem CMake, C, plataforma ou wrapper")
    p_new.add_argument("--exe", action="store_true",
                       help="programa DOS .EXE de 16 bits (nasm -f obj + linker do asmdbg); sem CMake, C, plataforma ou wrapper")
    p_new.add_argument("--gui", action="store_true", help="projeto GUI com SDL3 (janela em branco no sample)")
    p_new.add_argument("--no-sample", action="store_true",
                       help="projeto em branco: so a configuracao de build e fontes vazios, sem codigo")
    p_new.add_argument("--platform-inc", action="store_true",
                       help="gera includes/platform.inc (o que muda entre Windows e Linux); o sample sempre traz")
    p_new.add_argument("--git", action="store_true", help="git init")
    p_new.add_argument("--no-toml", action="store_true", help="sem asmdbg.toml (a UI detecta sozinha)")

    args = parser.parse_args(argv)

    if args.command == "check":
        return _check(args)
    if args.command == "run":
        from asmdbg.gdb.runner import run_cli

        return run_cli(args)
    if args.command == "docs":
        return _docs(args)
    if args.command == "tools":
        return _tools(args)
    if args.command == "new":
        return _new(args)
    if args.command == "link":
        return _link(args)
    if args.command == "serve":
        from asmdbg.ui.server import serve_main

        return serve_main()
    if args.command == "ui":
        from asmdbg.ui.app import run_ui

        return run_ui(args.target, build=args.build)
    return 2
