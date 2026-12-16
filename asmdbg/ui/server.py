"""asmdbg serve: protocolo JSON por linhas (stdin/stdout) para a UI desktop.

Pedido:   {"id": 1, "cmd": "open", "args": {...}}
Resposta: {"id": 1, "ok": true, "result": {...}}  ou  {"id": 1, "ok": false, "error": "..."}
Evento:   {"event": "stopped" | "output" | "library" | "state" | "log", ...}

Comandos de execucao (run, cont, step...) rodam numa thread de trabalho; 'interrupt' e
atendido na hora. Tudo que vai para a UI passa por _send (uma linha JSON por mensagem).
"""

from __future__ import annotations

import json
import os
import queue
import sys
import threading
import traceback
from pathlib import Path

from asmdbg.config import (SUPPRESS_FILE, ProjectConfig, merge_suppress, read_local_suppress,
                           write_local_suppress)

EXEC_CMDS = {"run", "start", "cont", "step", "next", "stepi", "nexti", "finish", "align_check", "back"}
# so leitura e independentes do gdb: atendidos na hora, mesmo com o programa rodando
INLINE_CMDS = {"interrupt", "docs_status", "docs_search", "docs_page", "docs_lookup", "docs_catalog", "tools_status",
               "run_nodebug", "run_settings", "completions", "signature", "dos_key", "dos_screen",
               "dos_keyevent", "dos_speed", "dos_font"}


def _new_console() -> bool:
    """Programa em console proprio (padrao); ASMDBG_NEW_CONSOLE=0 desliga (testes sem janelas)."""
    return os.environ.get("ASMDBG_NEW_CONSOLE", "1") != "0"


def _loc(f) -> dict:
    return {"file": f.location.file, "line": f.location.line}


class Server:
    def __init__(self, out=None):
        self.out = out or sys.stdout
        self.wlock = threading.Lock()
        self.config: ProjectConfig | None = None
        self.session = None
        self.nodebug_host = None  # console_host do "Executar sem depurar" (segura o console ate uma tecla)
        self.nodebug_dos = None   # DosSession do "Executar sem depurar" de um projeto .COM
        self.program: Path | None = None
        self.args: list[str] = []
        self.breakpoints: dict[str, dict] = {}  # id -> {file, line, gdb}
        # DOS (X4): watchpoints e breakpoints de INT valem para as proximas execucoes, como os de linha
        self.dos_watches: dict[str, dict] = {}   # id -> {expr, kind, session}
        self.dos_int_breaks: dict[str, dict] = {}  # id -> {int, ah, session}
        self.dos_speed: int | None = None          # X6: velocidade do emulador (% da referencia; None = maxima)
        self.next_bp = 1
        self.prev_regs: dict[str, int] = {}
        self.findings = []
        self._opened: dict | None = None
        self._docs = None          # DocsIndex aberto sob demanda
        self._docs_mtime = 0.0
        self.jobs: queue.Queue = queue.Queue()
        self.worker = threading.Thread(target=self._work, daemon=True)
        self.worker.start()

    # ------------------------------------------------------------ transporte
    def _send(self, obj: dict) -> None:
        line = json.dumps(obj, ensure_ascii=False, default=str)
        with self.wlock:
            self.out.write(line + "\n")
            self.out.flush()

    def serve(self, inp=None) -> int:
        inp = inp or sys.stdin
        self._send({"event": "hello", "version": _version()})
        for raw in inp:
            raw = raw.strip()
            if not raw:
                continue
            try:
                req = json.loads(raw)
            except json.JSONDecodeError as e:
                self._send({"event": "log", "text": f"JSON invalido: {e}"})
                continue
            cmd = req.get("cmd", "")
            if cmd == "quit":
                done = threading.Event()
                self.jobs.put(("barrier", done))
                done.wait()
                self._reply(req, {"bye": True})
                break
            if cmd in INLINE_CMDS:
                self._handle(req)
            else:
                if cmd == "kill":
                    self._urgent_kill()
                self.jobs.put(req)
        else:  # fim da entrada: termina o que ja foi pedido
            done = threading.Event()
            self.jobs.put(("barrier", done))
            done.wait()
        self._close_session()
        return 0

    def _work(self) -> None:
        while True:
            req = self.jobs.get()
            if isinstance(req, tuple):
                req[1].set()
                continue
            self._handle(req)

    def _reply(self, req: dict, result) -> None:
        self._send({"id": req.get("id"), "ok": True, "result": result})

    def _handle(self, req: dict) -> None:
        cmd = req.get("cmd", "")
        fn = getattr(self, "cmd_" + cmd, None)
        if fn is None:
            self._send({"id": req.get("id"), "ok": False, "error": f"comando desconhecido: {cmd}"})
            return
        try:
            self._reply(req, fn(**(req.get("args") or {})))
        except Exception as e:  # noqa: BLE001 - erro vai para a UI
            self._send({"id": req.get("id"), "ok": False, "error": str(e) or type(e).__name__,
                        "trace": traceback.format_exc(limit=6)})

    # ------------------------------------------------------------ projeto
    def cmd_open(self, config: str | None = None, root: str | None = None, program: str | None = None,
                 args: list[str] | None = None, folder: str | None = None) -> dict:
        """Abre um projeto: asmdbg.toml, pasta (CMake) ou so um executavel."""
        self._close_session()
        self._opened = {"config": config, "root": root, "program": program, "folder": folder}
        info = {"notes": []}
        self.config, program = self._load_config(config, root, program, folder, info["notes"])
        self.program = Path(program).resolve() if program else None
        self.args = list(args or [])
        self.breakpoints.clear()
        self.dos_watches.clear()
        self.dos_int_breaks.clear()
        self.findings = []
        return self._project_info(info)

    @staticmethod
    def _load_config(config, root, program, folder, notes: list[str]):
        from asmdbg.ui.project import autodetect

        cfg = None
        if folder and not config:
            det = autodetect(Path(folder))
            config, root = det.get("config"), det.get("root")
            program = program or det.get("program")
            notes += det.get("notes", [])
            if det.get("cfg") is not None:
                cfg = det["cfg"]
        if config:
            cfg = ProjectConfig.load(Path(config), root=Path(root) if root else None)
        if not program and cfg is not None and cfg.program is not None:
            program = str(cfg.program)
        return cfg, program

    def cmd_reload(self) -> dict:
        """Refaz a deteccao/leitura do projeto aberto (arquivo criado, renomeado ou apagado).

        Mantem a sessao do gdb, os breakpoints e o executavel escolhido."""
        if not self._opened:
            raise ValueError("nenhum projeto aberto")
        o = self._opened
        info = {"notes": []}
        cfg, program = self._load_config(o["config"], o["root"], o["program"], o["folder"], info["notes"])
        self.config = cfg
        if self.program is None and program:
            self.program = Path(program).resolve()
        return self._project_info(info)

    def cmd_set_program(self, program: str) -> dict:
        """Troca so o executavel (ex.: criado pelo build depois de abrir o projeto); breakpoints ficam."""
        self._close_session()
        self.program = Path(program).resolve()
        return {"program": str(self.program)}

    def _project_info(self, info: dict) -> dict:
        files: list[str] = []
        functions = []
        if self.config is not None and self.config.is_dos:
            from asmdbg.toolchain.combuild import com_output

            info["target"] = self.config.target
            info["output"] = str(com_output(self.config)) if self.config.sources else None
            # DOS .COM: roda no emulador do asmdbg (asmdbg/dos); o programa e a saida do build
            self.program = com_output(self.config) if self.config.sources else None
        if self.config is not None:
            from asmdbg.analysis.program import Program
            from asmdbg.frontend.symbols import load_unit
            from asmdbg.frontend.units import load_units

            try:
                tables = [load_unit(u) for u in load_units(self.config)]
            except FileNotFoundError as e:
                # sem NASM (ferramentas ainda nao baixadas): o projeto abre com a lista de fontes, sem funcoes
                info["notes"].append(str(e))
                info.update({"root": str(self.config.root), "program": str(self.program) if self.program else None,
                             "files": [str(p) for p in [*self.config.sources, *self.config.c_sources]],
                             "functions": []})
                return info
            seen = set()
            for t in tables:
                for f in t.parsed.pp.scan.files:
                    p = str(Path(f).resolve())
                    if p not in seen:
                        seen.add(p)
                        files.append(p)
            for c in self.config.c_sources:
                if str(c) not in seen:
                    files.append(str(c))
            prog = Program(self.config, tables)
            for fn in sorted(prog.functions.values(), key=lambda f: (str(f.site.file), f.site.line)):
                functions.append({"name": fn.name, "file": str(fn.site.file), "line": fn.site.line})
        info.update({
            "root": str(self.config.root) if self.config else None,
            "program": str(self.program) if self.program else None,
            "files": files,
            "functions": functions,
        })
        return info

    # ------------------------------------------------------------ navegacao (E4)
    def _nav_index(self):
        """Indice de navegacao, refeito quando algum arquivo do projeto muda (mtime) ou some."""
        from asmdbg.frontend.symbols import load_unit
        from asmdbg.frontend.units import load_units
        from asmdbg.navigate import build_index

        if self.config is None:
            raise ValueError("abra um projeto para navegar")
        cache = getattr(self, "_nav_cache", None)
        if cache is not None:
            stamp, index = cache
            try:
                if all(os.stat(f).st_mtime == m for f, m in stamp) and self._nav_sources_same(index):
                    return index
            except OSError:
                pass
        tables = [load_unit(u) for u in load_units(self.config)]
        index = build_index(self.config, tables)
        index.sources_key = self._nav_sources_key()
        self._nav_cache = ([(f, os.stat(f).st_mtime) for f in index.files], index)
        return index

    def _nav_sources_key(self) -> tuple:
        c = self.config
        return (tuple(map(str, c.sources)), tuple(map(str, c.c_sources))) if c is not None else ()

    def _nav_sources_same(self, index) -> bool:
        return getattr(index, "sources_key", None) == self._nav_sources_key()

    def cmd_definition(self, file: str, line: int, word: str) -> dict:
        from asmdbg.navigate import definition

        return definition(self._nav_index(), file, int(line), word)

    def cmd_references(self, file: str, line: int, word: str) -> dict:
        from asmdbg.navigate import references

        return references(self._nav_index(), file, int(line), word)

    # ------------------------------------------------------------ autocompletar (E5)
    def _completion_env(self):
        from asmdbg.complete import LibCatalog, _project_text

        index = self._nav_index()
        if getattr(self, "_catalog", None) is None:
            try:
                docs = self._docs_index()
            except (FileNotFoundError, OSError):
                docs = None
            self._catalog = LibCatalog(docs)
        if getattr(index, "libs", None) is None:
            index.libs = self._catalog.libraries_for(_project_text(index, self.config.root if self.config else None))
        return index, self._catalog

    def cmd_completions(self, file: str, line: int, text: str, col: int) -> dict:
        from asmdbg.complete import completions

        index, catalog = self._completion_env()
        res = completions(index, catalog, index.libs, file, int(line), text, int(col))
        res["libraries"] = index.libs
        return res

    def cmd_signature(self, file: str, name: str) -> dict:
        from asmdbg.complete import signature

        index, catalog = self._completion_env()
        return signature(index, catalog, self.config, name, file) or {}

    # ------------------------------------------------------------ ferramentas (P1)
    def cmd_tools_status(self, root: str | None = None, build_type: str | None = None) -> dict:
        """Ferramentas do provedor atual e, para o projeto, a pasta de build e se ja foi configurada."""
        from asmdbg.toolchain import resolve
        from asmdbg.toolchain.cmakebuild import build_dir_for, has_cmake

        ts = resolve()
        out = ts.as_dict()
        out["path_prefix"] = os.pathsep.join(str(d) for d in ts.bin_dirs)
        out["cmake"] = ts.get("cmake")
        base = Path(root) if root else (self.config.root if self.config is not None else None)
        if base is not None:
            proj = {"root": str(base), "has_cmake": has_cmake(base)}
            bt = build_type or (self.config.build_type if self.config is not None else "Debug")
            proj["build_type"] = bt
            if proj["has_cmake"] and ts.ready:
                bd, ok = build_dir_for(base, ts, bt)
                proj.update(build_dir=str(bd), configured=ok)
            out["project"] = proj
        return out

    def cmd_new_project(self, name: str, location: str, platforms: list[str], main_lang: str = "asm",
                        wrapper: bool = False, sample: bool = True, git: bool = False, toml: bool = True,
                        kind: str = "cli", platform_inc: bool = False) -> dict:
        """P2: cria o projeto (nao abre: a UI chama open com a pasta devolvida)."""
        from asmdbg.newproject import NewProjectOptions, create

        return create(NewProjectOptions(name=name, location=Path(location), platforms=tuple(platforms),
                                        main_lang=main_lang, wrapper=wrapper, sample=sample, git=git, toml=toml,
                                        kind=kind, platform_inc=platform_inc))

    def cmd_check(self, texts: dict | None = None) -> dict:
        """Analisa o projeto. texts = {caminho: texto do editor ainda nao salvo} (analise ao digitar)."""
        from asmdbg import api
        from asmdbg.frontend import overlay
        from asmdbg.report.formats import to_dict

        if self.config is None:
            raise ValueError("abra um projeto (asmdbg.toml ou pasta) para analisar")
        with overlay.use(texts or {}):
            everything = api.check(self.config, keep_suppressed=True)
        self.findings = [f for f in everything if f.suppressed is None]
        out = []
        for f in everything:
            d = to_dict(f)
            d["path"] = str((self.config.root / f.location.file).resolve())
            d["suppressed"] = f.suppressed
            # so a supressao do arquivo da UI pode ser removida pela UI; a do asmdbg.toml e editada la
            d["suppressed_local"] = f.suppressed is not None and f.id in api._ids(
                self.config.suppress_local.get(f.suppressed, ""))
            out.append(d)
        return {"findings": out, "suppress_file": str(self.config.root / SUPPRESS_FILE)}

    def cmd_suppress(self, key: str, rule: str, remove: bool = False) -> dict:
        """Acrescenta (ou remove) 'rule' na chave 'key' do .asmdbg/suppress.toml e reanalisa."""
        from asmdbg import api
        from asmdbg.catalog import RULES

        if self.config is None:
            raise ValueError("abra um projeto para suprimir achados")
        if ":" not in key:
            raise ValueError(f"chave de supressao invalida {key!r}: use \"arquivo:alvo\"")
        if rule not in RULES:
            raise ValueError(f"ID desconhecido: {rule}")
        local = {k: list(api._ids(v)) for k, v in read_local_suppress(self.config.root).items()}
        ids = local.setdefault(key, [])
        if remove:
            if rule not in ids:
                if rule in api._ids(self.config.suppress_config.get(key, "")):
                    raise ValueError(f"a supressao {key} = {rule} esta no asmdbg.toml; remova-a editando esse arquivo")
                raise ValueError(f"nao ha supressao {key} = {rule}")
            ids.remove(rule)
        elif rule not in ids:
            ids.append(rule)
        table = {k: ",".join(v) for k, v in local.items() if v}
        write_local_suppress(self.config.root, table)
        self.config.suppress_local = table
        self.config.suppress = merge_suppress(self.config.suppress_config, table)
        return self.cmd_check()

    def cmd_source(self, path: str) -> dict:
        p = Path(path)
        text = p.read_text(encoding="utf-8", errors="replace")
        code_lines: list[int] = []
        s = self.session
        if s is not None and s.srcmap is not None:
            code_lines = sorted(s.srcmap.lines_of(p))
        elif self.config is not None:
            code_lines = sorted(self._static_code_lines(p))
        return {"path": str(p.resolve()), "text": text, "code_lines": code_lines}

    def _static_code_lines(self, p: Path) -> set[int]:
        from asmdbg.frontend.parser import Instruction
        from asmdbg.frontend.symbols import load_unit
        from asmdbg.frontend.units import load_units

        assert self.config is not None
        f = p.resolve()
        out = set()
        for u in load_units(self.config):
            t = load_unit(u)
            for st in t.statements:
                if isinstance(st.op, Instruction) and st.site.file == f:
                    out.add(st.site.line)
        return out

    # ------------------------------------------------------------ sessao
    def _is_com(self) -> bool:
        return self.config is not None and self.config.is_dos

    def _dos(self):
        """Sessao DOS ativa (None se a sessao for do gdb)."""
        s = self.session
        return s if getattr(s, "kind", "") == "dos" else None

    def _ensure_session(self):
        from asmdbg.gdb.session import Session

        if self.session is not None and getattr(self.session, "kind", "") != "dos" and self.session.program_changed():
            # executavel regravado pelo build: gdb, mapa .asm e enderecos da sessao sao do build antigo
            # (uma sessao ociosa criada por memoria/console/watch era reaproveitada no Executar)
            self._close_session()
        if self.session is None and self._is_com():
            from asmdbg.dos.session import DosSession

            if self.program is None:
                raise ValueError("projeto .COM sem 'sources' no asmdbg.toml")
            self.session = DosSession(self.program, self._run_args(), cwd=self._run_cwd(), config=self.config)
            self.session.on_event = self._send
            self.session.speed = self.dos_speed
            for w in self.dos_watches.values():
                w["session"] = self._dos_add(lambda w=w: self.session.watch(w["expr"], w["kind"]), w["expr"])
            for b in self.dos_int_breaks.values():
                b["session"] = self._dos_add(lambda b=b: self.session.int_break(b["int"], b["ah"]), f"INT {b['int']:02X}h")
        if self.session is None:
            if self.program is None:
                raise ValueError("escolha o executavel (Abrir executavel)")
            self.session = Session(self.program, self._run_args(), cwd=self._run_cwd(), config=self.config,
                                   new_console=_new_console())
            self.session.on_event = self._on_gdb_event
        return self.session

    # ------------------------------------------------------------ execucao do programa (E3)
    def _refuse_dos(self, what: str) -> None:
        if self._is_com():
            raise ValueError(f"{what} nao existe na depuracao de DOS (.COM)")

    def _run_nodebug_dos(self) -> dict:
        """'Executar sem depurar' de um .COM: o emulador roda numa thread, sem breakpoints."""
        from asmdbg.dos.session import DosSession

        if self.program is None:
            raise ValueError("projeto .COM sem 'sources' no asmdbg.toml")
        old = self.nodebug_dos
        if old is not None:
            old.close()
        s = DosSession(self.program, self._run_args(), cwd=self._run_cwd())
        s.on_event = self._send
        s.speed = self.dos_speed
        s.start()
        self.nodebug_dos = s
        self._send({"event": "program_started", "pid": 0, "program": str(self.program), "dos": True})

        def run() -> None:
            st = s.cont()
            ev = {"event": "program_exited", "pid": 0, "dos": True}
            if st.exited:
                code = st.exit_code or 0
                ev.update({"code": code, "hex": f"0x{code:02X}"})
            else:
                fault = s.last_fault
                ev.update({"code": None, "hex": "", "reason": st.reason, "signal": st.signal,
                           "message": (fault.message if fault else st.meaning) or ""})
                if st.signal != "SIGINT":
                    try:
                        ev["explanation"] = s.explain()["text"]
                    except Exception:  # noqa: BLE001
                        pass
            self._send(ev)

        threading.Thread(target=run, daemon=True).start()
        return {"pid": 0, "cwd": str(s.cwd), "args": self._run_args(), "dos": True}

    def _dos_target(self):
        """Maquina que recebe teclado/tela: a sessao de depuracao DOS ou a do 'sem depurar'."""
        s = self._dos()
        if s is not None and s.machine is not None:
            return s
        s = self.nodebug_dos
        if s is not None and s.machine is not None:
            return s
        raise ValueError("nenhum programa DOS em execucao")

    def cmd_dos_key(self, text: str = "", key: str | None = None) -> dict:
        """Teclado do programa DOS: texto (Enter = \\n) e/ou uma tecla especial (up, f1, esc...)."""
        self._dos_target().feed_keys(text, key)
        return {}

    def cmd_dos_keyevent(self, scan: int, down: bool = True, extended: bool = False) -> dict:
        """Tecla de hardware (X6): scancode do conjunto 1 apertado (down) ou solto; vai pela porta 60h/INT 9."""
        if not 0 < int(scan) < 0x80:
            raise ValueError(f"scancode invalido: {scan}")
        self._dos_target().key_event(int(scan), bool(down), bool(extended))
        return {}

    def cmd_dos_speed(self, speed: int | None = None) -> dict:
        """Velocidade do emulador em % de um 8086 de 4,77 MHz (None = maxima); vale na hora e nas proximas."""
        if speed is not None and not 1 <= int(speed) <= 1000:
            raise ValueError("velocidade entre 1% e 1000% (ou maxima)")
        self.dos_speed = None if speed is None else int(speed)
        for s in (self._dos(), self.nodebug_dos):
            if s is not None:
                s.set_speed(self.dos_speed)
        return {"speed": self.dos_speed}

    def cmd_dos_font(self) -> dict:
        """Fonte 8x16 da pagina 437 para a Tela DOS (None se o sistema nao tem as fontes OEM)."""
        import base64

        from asmdbg.dos.romfont import font8x16

        f = font8x16()
        return {"width": 8, "height": 16, "font": base64.b64encode(f).decode("ascii") if f else None}

    def cmd_dos_screen(self, pixels: bool = False) -> dict:
        """Tela do programa DOS: texto (caracteres e atributos) ou, no modo 13h, os pixels e a paleta."""
        import base64

        m = self._dos_target().machine
        row, col = m.cursor()
        res = {"mode": m.video_mode, "cursor": [row, col], "waiting_input": m.waiting_input,
               "speaker": m.speaker_freq(), "speed": m.speed}
        if m.video_mode == 0x13:
            res.update({"width": 320, "height": 200})
            if pixels:
                res["pixels"] = base64.b64encode(m.read(0xA0000, 64000)).decode("ascii")
                res["palette"] = [list(c) for c in m.dac]
        else:
            cols, rows = m.columns, m.rows
            raw = m.read(0xB8000, cols * rows * 2)
            res.update({"cols": cols, "rows": rows, "text": m.screen_text(),
                        "cells": base64.b64encode(raw).decode("ascii")})
        return res

    def _run_args(self) -> list[str]:
        if self.args:
            return list(self.args)
        return list(self.config.args) if self.config is not None else []

    def _run_cwd(self) -> Path | None:
        if self.config is not None and self.config.workdir is not None:
            return self.config.workdir
        return None   # pasta do executavel

    def cmd_run_settings(self, args: list[str] | None = None, workdir: str | None = None, save: bool = False) -> dict:
        """Le (sem save) ou grava em .asmdbg/run.toml os argumentos e a pasta de trabalho do programa."""
        from asmdbg.config import RUN_FILE, write_local_run

        if save:
            if self.config is None:
                raise ValueError("abra um projeto (pasta ou asmdbg.toml) para salvar argumentos")
            root = self.config.root
            wd = (workdir or "").strip()
            if wd:
                p = Path(wd) if Path(wd).is_absolute() else root / wd
                if not p.is_dir():
                    raise ValueError(f"pasta de trabalho nao existe: {p}")
                wd = os.path.relpath(p, root) if p.drive.lower() == root.drive.lower() else str(p)
            write_local_run(root, list(args or []), wd or None, self.config.build_type)
            self.config.args = list(args or [])
            self.config.workdir = (root / wd).resolve() if wd else None
            self.args = []
            if self.session is not None and self.session.state != "running":
                self._close_session()         # proxima execucao ja usa os valores novos
        cwd = self._run_cwd() or (self.program.parent if self.program else None)
        return {"args": self._run_args(), "workdir": str(self._run_cwd()) if self._run_cwd() else "",
                "effective_cwd": str(cwd) if cwd else "", "file": RUN_FILE}

    def cmd_build_type(self, build_type: str) -> dict:
        """Troca Debug/Release do projeto (gravado em .asmdbg/run.toml junto de args/workdir)."""
        from asmdbg.config import read_local_run, write_local_run

        if build_type not in ("Debug", "Release"):
            raise ValueError("use Debug ou Release")
        if self.config is None:
            raise ValueError("abra um projeto")
        cur = read_local_run(self.config.root)
        write_local_run(self.config.root, cur.get("args", list(self.config.args)), cur.get("workdir"), build_type)
        self.config.build_type = build_type
        return self.cmd_tools_status()

    def cmd_run_nodebug(self) -> dict:
        """Executa sem o gdb, com console proprio; o codigo de saida chega no evento program_exited."""
        import subprocess

        from asmdbg.toolchain import resolve

        if self._is_com():
            return self._run_nodebug_dos()
        if self.program is None:
            raise ValueError("escolha o executavel (Abrir executavel)")
        cwd = self._run_cwd() or self.program.parent
        argv = [str(self.program), *self._run_args()]
        if not (_new_console() and os.name == "nt"):
            proc = subprocess.Popen(argv, cwd=str(cwd), env=resolve().env())
            pid, lines = proc.pid, None
        else:
            # o console_host e o dono do console: roda o programa nele e, quando ele sai, mostra o codigo
            # e espera uma tecla (sem isso a janela de um programa curto so piscava)
            host = Path(__file__).resolve().parents[1] / "console_host.py"
            py = getattr(sys, "_base_executable", None) or sys.executable   # sem o redirecionador do venv
            proc = subprocess.Popen([py, str(host), "run", *argv], cwd=str(cwd), env=resolve().env(),
                                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                    text=True, creationflags=subprocess.CREATE_NEW_CONSOLE)
            first = (proc.stdout.readline() if proc.stdout else "").split()
            if first[:1] != ["pid"]:
                proc.wait()
                raise ValueError("nao consegui iniciar o programa: " + " ".join(first[1:]))
            pid, lines = int(first[1]), proc.stdout
            self.nodebug_host = proc
        self._send({"event": "program_started", "pid": pid, "program": str(self.program)})

        def wait() -> None:
            code = None
            if lines is not None:
                for line in lines:              # "exit N" chega quando o programa sai (antes da tecla)
                    if line.startswith("exit "):
                        code = int(line.split()[1])
                        break
            if code is None:
                code = proc.wait()
            self._send({"event": "program_exited", "pid": pid, "code": code,
                        "hex": f"0x{code & 0xFFFFFFFF:08X}"})

        threading.Thread(target=wait, daemon=True).start()
        return {"pid": pid, "cwd": str(cwd), "args": self._run_args()}

    def _insert(self, file: str, line: int) -> str | None:
        s = self.session
        if s is None:
            return None
        try:
            return s.break_insert(f"{file}:{line}")
        except Exception as e:  # noqa: BLE001
            self._send({"event": "log", "text": f"breakpoint {Path(file).name}:{line}: {e}"})
            return None

    def _on_gdb_event(self, rec) -> None:
        if rec.kind == "target":
            self._send({"event": "output", "text": rec.text})
        elif rec.kind == "notify" and rec.cls == "library-loaded":
            self._send({"event": "library", "path": rec.data.get("target-name") or rec.data.get("id")})
        elif rec.kind == "exec" and rec.cls == "running":
            self._send({"event": "running"})

    def _close_session(self) -> None:
        if self.nodebug_dos is not None:
            self.nodebug_dos.close()
            self.nodebug_dos = None
        if self.session is not None:
            try:
                self.session.close()
            except Exception:  # noqa: BLE001
                pass
            self.session = None
        self.prev_regs = {}

    def cmd_break_set(self, file: str, line: int) -> dict:
        file = str(Path(file).resolve())
        bid = str(self.next_bp)
        self.next_bp += 1
        live = self.session is not None and self.session.state not in ("idle", "exited")
        gdb_id = self._insert(file, line) if live else None
        self.breakpoints[bid] = {"id": bid, "file": file, "line": line, "gdb": gdb_id}
        return self.breakpoints[bid]

    def cmd_break_del(self, id: str) -> dict:  # noqa: A002
        bp = self.breakpoints.pop(id, None)
        if bp and bp.get("gdb") and self.session is not None and self.session.state != "exited":
            try:
                self.session.break_delete(bp["gdb"])
            except Exception:  # noqa: BLE001
                pass
        return {"deleted": id}

    def cmd_break_list(self) -> dict:
        return {"breakpoints": list(self.breakpoints.values())}

    def _after_stop(self, st) -> dict:
        res = {"reason": st.reason, "signal": st.signal, "meaning": st.meaning, "exited": st.exited,
               "crashed": st.crashed, "exit_code": st.exit_code}
        for k in ("watch", "intbreak", "reverse"):
            if st.raw.get(k):
                res[k] = st.raw[k]
        if not st.exited and st.reason not in ("timeout", "gdb-exited"):
            res["state"] = self.cmd_state()
            if st.crashed:
                res["explanation"] = self.cmd_explain()
        self._send({"event": "stopped", **{k: v for k, v in res.items() if k != "state"}})
        return res

    def _exec(self, what: str):
        s = self._ensure_session()
        if s.state == "idle":
            st = s.start()
            if not (st.exited or st.crashed):
                for bp in self.breakpoints.values():
                    bp["gdb"] = self._insert(bp["file"], bp["line"])
            if what == "start" or st.exited or st.crashed:
                return self._after_stop(st)
            if what in ("step", "next", "stepi", "nexti"):
                return self._after_stop(st)
            hit = s.breakpoint_stop(st)
            if hit is not None:
                return self._after_stop(hit)
            what = "cont"
        if s.state == "exited":
            raise ValueError("o programa terminou; use Executar para reiniciar")
        # continuar nao tem limite de tempo: um jogo pode rodar por horas ate o breakpoint ou o Parar
        fn = {"cont": lambda: s.cont(None), "run": lambda: s.cont(None), "step": lambda: s.step_line(True), "next": lambda: s.step_line(False),
              "stepi": s.stepi, "nexti": s.nexti, "finish": s.finish_asm}[what]
        return self._after_stop(fn())

    def cmd_run(self) -> dict:
        if self.session is not None and self.session.state != "idle":
            self._close_session()
        return self._exec("run")

    def cmd_start(self) -> dict:
        if self.session is not None and self.session.state != "idle":
            self._close_session()
        return self._exec("start")

    def cmd_cont(self) -> dict:
        return self._exec("cont")

    def cmd_step(self) -> dict:
        return self._exec("step")

    def cmd_next(self) -> dict:
        return self._exec("next")

    def cmd_stepi(self) -> dict:
        return self._exec("stepi")

    def cmd_nexti(self) -> dict:
        return self._exec("nexti")

    def cmd_finish(self) -> dict:
        return self._exec("finish")

    def cmd_interrupt(self) -> dict:
        if self.session is not None:
            self.session.interrupt()
        return {}

    def _urgent_kill(self) -> None:
        """'Parar' com o programa rodando: a thread de trabalho pode estar presa esperando a parada.
        Pede a interrupcao e, se o gdb nao parar o alvo logo, encerra o processo do programa;
        assim o comando em curso volta e o kill da fila fecha a sessao."""
        s = self.session
        if s is None or s.state != "running":
            return
        try:
            s.interrupt()
        except Exception:  # noqa: BLE001 - gdb sem modo assincrono ou ocupado
            pass
        for _ in range(20):
            if s.state != "running":
                return
            threading.Event().wait(0.05)
        s.terminate_inferior()

    def cmd_kill(self) -> dict:
        self._close_session()
        self._send({"event": "stopped", "reason": "killed", "exited": True})
        return {}

    def cmd_align_check(self) -> dict:
        from asmdbg.gdb.aligncheck import AlignmentChecker

        self._refuse_dos("a checagem de alinhamento")
        self._close_session()
        s = self._ensure_session()
        checker = AlignmentChecker(s)
        st = checker.run()
        res = self._after_stop(st)
        res["violations"] = [{"kind": v.kind, "file": v.file, "line": v.line, "func": v.func,
                              "rsp_mod16": v.rsp % 16, "target": v.target, "chain": v.chain,
                              "path": str((self.config.root / v.file).resolve()) if self.config else v.file}
                             for v in checker.violations]
        res["report"] = checker.report()
        return res

    def cmd_attach(self, pid: int) -> dict:
        self._refuse_dos("anexar a um processo")
        s = self._ensure_session()
        s.mi.command(f"-target-attach {int(pid)}")
        st = s.wait_stop(30)
        s.state = "stopped"
        if s.srcmap is not None:
            s._resolve_map()
        return self._after_stop(st)

    # ------------------------------------------------------------ estado
    def cmd_state(self) -> dict:
        s = self.session
        if s is None or s.state in ("idle", "exited"):
            return {"running": False}
        if getattr(s, "kind", "") == "dos":
            return self._dos_state(s)
        regs = s.registers()
        names = ["rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "r8", "r9", "r10", "r11", "r12", "r13",
                 "r14", "r15", "rip", "eflags"]
        reg_list = [{"name": n, "value": regs[n], "changed": n in self.prev_regs and self.prev_regs[n] != regs[n]}
                    for n in names if n in regs]
        self.prev_regs = regs
        xmm = []
        for k in range(8):
            v = s.xmm(k)
            if v is not None:
                xmm.append({"name": f"xmm{k}", "floats": v})
        pc = regs.get("rip")
        loc = None
        cl = s.asm_line(pc) if pc is not None else None
        if cl is not None:
            loc = {"file": str(cl.site.file), "line": cl.site.line, "text": cl.text, "asm": True}
        frames = []
        for f in s.full_backtrace(32):
            fr = {"level": f.level, "addr": f.addr, "func": f.func, "where": f.where()}
            if f.asm is not None:
                fr.update({"file": str(f.asm.site.file), "line": f.asm.site.line})
            elif f.file:
                fr.update({"file": f.file, "line": f.line})
            frames.append(fr)
        if loc is None and frames and frames[0].get("file"):
            loc = {"file": frames[0]["file"], "line": frames[0]["line"], "asm": False}
        disasm = []
        if pc is not None:
            try:
                for a, txt in s.disassemble(max(pc - 32, 0), pc + 48):
                    al = s.asm_line(a)
                    disasm.append({"addr": a, "text": txt, "current": a == pc,
                                   "src": f"{al.site.file.name}:{al.site.line}" if al else ""})
            except Exception:  # noqa: BLE001
                pass
        rsp = regs.get("rsp")
        misaligned = False
        if s.last_stop is not None and s.last_stop.crashed:
            try:
                from asmdbg.gdb.explain import ALIGNED16, effective_address

                ins = s.instruction_at(pc) if pc is not None else None
                ea = effective_address(ins or "", regs)
                misaligned = bool(ins and ins.split()[0].lower() in ALIGNED16 and ea is not None and ea % 16)
            except Exception:  # noqa: BLE001
                pass
        return {"running": True, "misaligned": misaligned, "registers": reg_list, "xmm": xmm, "pc": pc, "location": loc, "frames": frames,
                "disassembly": disasm, "rsp": rsp, "rsp_mod16": (rsp % 16) if rsp is not None else None,
                "stack": self.stack_view(rsp, frames) if rsp is not None else []}

    def _dos_state(self, s) -> dict:
        """Estado de um .COM parado: registradores de 16 bits, pilha SS:SP em words, CS:IP."""
        regs = s.registers()
        reg_list = [{"name": n, "value": regs[n], "changed": n in self.prev_regs and self.prev_regs[n] != regs[n]}
                    for n in s.register_names()]
        self.prev_regs = regs
        pc = s.pc()
        loc = None
        cl = s.asm_line(pc)
        if cl is not None:
            loc = {"file": str(cl.site.file), "line": cl.site.line, "text": cl.text, "asm": True}
        frames = []
        for f in s.full_backtrace(32):
            fr = {"level": f.level, "addr": f.addr, "func": f.func, "where": f.where()}
            if f.asm is not None:
                fr.update({"file": str(f.asm.site.file), "line": f.asm.site.line})
            frames.append(fr)
        disasm = []
        for a, txt in s.disassemble(max(pc - 32, 0), pc + 48):
            al = s.asm_line(a)
            disasm.append({"addr": a, "text": txt, "current": a == pc,
                           "src": f"{al.site.file.name}:{al.site.line}" if al else ""})
        sp = regs["sp"]
        return {"running": True, "arch": "x86-16", "misaligned": False, "registers": reg_list, "xmm": [], "pc": pc,
                "cs_ip": f"{regs['cs']:04X}:{regs['ip']:04X}", "location": loc, "frames": frames,
                "disassembly": disasm, "rsp": None, "rsp_mod16": None, "sp": sp,
                "stack": [w | {"frame": "", "aligned16": False} for w in s.stack_words()]}

    def stack_view(self, rsp: int, frames: list[dict], qwords: int = 24) -> list[dict]:
        """Pilha visual: qwords a partir de RSP, com alinhamento e enderecos de retorno."""
        s = self.session
        assert s is not None
        raw = s.read_memory(rsp, qwords * 8) or b""
        rets = {f["addr"]: f for f in frames[1:]}
        out = []
        cur = frames[0] if frames else {"level": 0, "func": "?"}
        for k in range(len(raw) // 8):
            a = rsp + 8 * k
            v = int.from_bytes(raw[8 * k: 8 * k + 8], "little")
            note = ""
            owner = f"#{cur.get('level')} {cur.get('func') or '?'}"
            if v in rets:
                note = f"retorno para {rets[v].get('func') or '?'} ({rets[v].get('where')})"
                cur = rets[v]
            else:
                cl = s.asm_line(v)
                if cl is not None:
                    note = f"aponta para codigo {cl.site.file.name}:{cl.site.line}"
            out.append({"addr": a, "value": v, "aligned16": a % 16 == 0, "note": note, "frame": owner})
        return out

    def cmd_explain(self) -> dict:
        from asmdbg.gdb.explain import explain

        s = self.session
        if s is None or s.last_stop is None:
            raise ValueError("nada para explicar")
        if getattr(s, "kind", "") == "dos":
            return s.explain()
        ex = explain(s, s.last_stop)
        return {"text": ex.text(), "cause": ex.cause, "address": ex.address, "instruction": ex.instruction,
                "findings": [_loc(f) | {"id": f.id} for f in ex.related_findings]}

    def cmd_memory(self, addr: str | int, size: int = 256) -> dict:
        s = self._ensure_session()
        a = int(addr, 0) if isinstance(addr, str) else int(addr)
        data = s.read_memory(a, size) or b""
        return {"addr": a, "hex": data.hex()}

    def cmd_symbol(self, name: str, struc: str = "") -> dict:
        """Memoria tipada de um simbolo de dados: tamanho, itens (db/dd/float) e campos de struc."""
        s = self._ensure_session()
        a = s.symbol_address(name)
        if a is None:
            raise ValueError(f"simbolo {name} nao encontrado")
        size, unit, kind = 8, 8, "int"
        if s.tables:
            for t in s.tables:
                sym = t.symbols.get(name)
                if sym is not None and sym.kind == "label":
                    size = sym.size or 8
                    unit = sym.unit or 1
                    op = t.statements[sym.index].op
                    if any(getattr(i, "kind", "") == "float" for i in getattr(op, "items", ())):
                        kind = "float"
                    break
        data = s.read_memory(a, min(size, 4096)) or b""
        import struct

        items = []
        layout = None
        if struc and s.tables:
            layout = next((t.strucs[struc] for t in s.tables if struc in t.strucs), None)
            if layout is None:
                raise ValueError(f"struc {struc} nao encontrado")
        if layout is not None:
            for base in range(0, len(data) - layout.size + 1, layout.size):
                for fname, f in sorted(layout.fields.items(), key=lambda kv: kv[1].offset):
                    chunk = data[base + f.offset: base + f.offset + f.size]
                    v: object = int.from_bytes(chunk, "little")
                    items.append({"offset": base + f.offset, "label": f"[{base // layout.size}].{fname}", "value": v,
                                  "float": struct.unpack("<f", chunk)[0] if f.size == 4 else None})
            for it in items:
                if it.get("float") is not None and abs(it["float"]) < 1e7 and it["value"] > 0x00800000:
                    it["value"] = f"{it['value']} ({it['float']:.6g} se float)"
            return {"name": name, "addr": a, "size": size, "unit": layout.size, "kind": f"struc {struc}",
                    "hex": data.hex(), "items": items[:1024]}
        for k in range(0, len(data) - unit + 1, unit):
            chunk = data[k:k + unit]
            v: object = int.from_bytes(chunk, "little")
            if kind == "float" and unit in (4, 8):
                v = struct.unpack("<f" if unit == 4 else "<d", chunk)[0]
            items.append({"offset": k, "value": v})
        return {"name": name, "addr": a, "size": size, "unit": unit, "kind": kind, "hex": data.hex(), "items": items[:512]}

    def cmd_evaluate(self, expr: str) -> dict:
        s = self._ensure_session()
        return {"value": s.evaluate(expr)}

    def cmd_console(self, command: str) -> dict:
        self._refuse_dos("o console do gdb")
        s = self._ensure_session()
        return {"text": s.mi.console_command(command)}

    def cmd_libraries(self) -> dict:
        s = self.session
        libs = s.libraries if s else []
        return {"libraries": [{"path": lib.path, "ranges": lib.ranges} for lib in libs]}

    def _dos_session_or_none(self):
        """A sessao DOS, ou None quando o .COM ainda nao foi compilado (o pedido fica guardado)."""
        from asmdbg.dos.session import DosError

        try:
            return self._ensure_session()
        except DosError:
            if self.program is not None and not self.program.exists():
                return None
            raise

    def _dos_add(self, fn, what: str) -> str | None:
        try:
            return fn()
        except Exception as e:  # noqa: BLE001
            self._send({"event": "log", "text": f"{what}: {e}"})
            return None

    def cmd_watch(self, symbol: str, field: str | None = None, kind: str = "write") -> dict:
        from asmdbg.gdb.aligncheck import watch_symbol

        if self._is_com():
            # DOS: symbol = local[,tamanho] (simbolo, 0xB8000 ou SSSS:OOOO); field = tamanho
            expr = symbol if not field else f"{symbol}:{field}"
            if field and field.strip().isdigit() and ":" not in symbol:
                expr = f"{symbol},{field.strip()}"
            s = self._dos_session_or_none()
            wid = str(self.next_bp)
            if s is None:                            # ainda nao compilado: vale a partir do Executar
                self.next_bp += 1
                self.dos_watches[wid] = {"id": wid, "expr": expr, "kind": kind, "session": None}
                return {"number": wid, "expr": f"{expr} ({kind}; confere ao executar)"}
            sid = s.watch(expr, kind)               # valida antes de guardar
            self.next_bp += 1
            w = next(x for x in s.watch_list() if str(x["id"]) == sid)
            self.dos_watches[wid] = {"id": wid, "expr": expr, "kind": kind, "session": sid}
            return {"number": wid, "expr": f"{w['expr']} ({w['seg_off']}, {w['size']} bytes, {kind})"}
        s = self._ensure_session()
        num, expr = watch_symbol(s, symbol, field, kind)
        return {"number": num, "expr": expr}

    def cmd_watch_del(self, id: str) -> dict:  # noqa: A002
        w = self.dos_watches.pop(id, None)
        if w and w.get("session") and self.session is not None and getattr(self.session, "kind", "") == "dos":
            self.session.watch_delete(w["session"])
        return {"deleted": id}

    def cmd_int_break(self, int: int, ah: int | None = None) -> dict:  # noqa: A002
        if not self._is_com():
            raise ValueError("breakpoint de interrupcao so existe na depuracao de DOS (.COM)")
        s = self._dos_session_or_none()
        sid = s.int_break(int, ah) if s is not None else None
        bid = str(self.next_bp)
        self.next_bp += 1
        self.dos_int_breaks[bid] = {"id": bid, "int": int, "ah": ah, "session": sid}
        return self.dos_int_breaks[bid]

    def cmd_int_break_del(self, id: str) -> dict:  # noqa: A002
        b = self.dos_int_breaks.pop(id, None)
        if b and b.get("session") and self.session is not None and getattr(self.session, "kind", "") == "dos":
            self.session.int_break_delete(b["session"])
        return {"deleted": id}

    def cmd_dos_debug_list(self) -> dict:
        """Watchpoints e breakpoints de INT do projeto DOS (para a aba da UI)."""
        sess = self.session if self.session is not None and getattr(self.session, "kind", "") == "dos" else None
        info = {str(w["id"]): w for w in sess.watch_list()} if sess else {}
        watches = []
        for w in self.dos_watches.values():
            x = info.get(str(w.get("session")))
            watches.append({"id": w["id"], "expr": w["expr"], "kind": w["kind"],
                            "where": f"{x['seg_off']}, {x['size']} bytes" if x else ""})
        return {"watches": watches, "int_breaks": [{"id": b["id"], "int": b["int"], "ah": b["ah"]}
                                                    for b in self.dos_int_breaks.values()]}

    def cmd_back(self, what: str = "line") -> dict:
        """Voltar no tempo (DOS): stepi | line | cont."""
        s = self.session
        if s is None or getattr(s, "kind", "") != "dos" or s.state in ("idle", "exited"):
            raise ValueError("voltar no tempo so existe com um programa DOS parado na depuracao")
        fn = {"stepi": s.reverse_stepi, "line": s.reverse_step_line, "cont": s.reverse_continue}.get(what)
        if fn is None:
            raise ValueError(f"voltar: use stepi, line ou cont (veio {what})")
        return self._after_stop(fn())

    def cmd_history(self, limit: int = 200) -> dict:
        s = self.session
        if s is None or getattr(s, "kind", "") != "dos" or s.state in ("idle", "exited"):
            return {"items": [], "size": 0, "capacity": 0}
        return s.history_list(limit)

    # ------------------------------------------------------------ documentacao offline
    def _docs_index(self):
        from asmdbg.docs.build import index_path
        from asmdbg.docs.index import DocsIndex

        path = index_path()
        mtime = path.stat().st_mtime if path.exists() else 0.0
        if self._docs is not None and mtime != self._docs_mtime:
            self._docs.close()
            self._docs = None
        if self._docs is None:
            self._docs = DocsIndex(path)   # FileNotFoundError com a dica do 'docs build'
            self._docs_mtime = mtime
        return self._docs

    def cmd_docs_status(self) -> dict:
        from asmdbg.docs.build import index_path

        path = index_path()
        if not path.exists():
            return {"installed": False, "path": str(path), "hint": "rode: asmdbg docs build"}
        from asmdbg.docs.sources import SOURCES

        idx = self._docs_index()
        meta = idx.meta()
        have = set((meta.get("sources") or {}).keys()) if isinstance(meta, dict) else set()
        # fontes novas desta versao que o indice instalado ainda nao tem: a UI oferece atualizar
        missing = [{"key": k, "title": s.title} for k, s in SOURCES.items() if k not in have]
        return {"installed": True, "path": str(path), "libraries": idx.libraries(), "meta": meta,
                "missing_sources": missing}

    def cmd_docs_search(self, query: str, limit: int = 50, library: str | None = None) -> dict:
        return {"results": self._docs_index().search(query, limit=limit, library=library)}

    def cmd_docs_page(self, id: str) -> dict:  # noqa: A002 - nome do protocolo
        page = self._docs_index().page(id)
        if page is None:
            raise ValueError(f"pagina nao encontrada: {id}")
        return page

    def cmd_docs_catalog(self) -> dict:
        """Ponte do servidor em C (C6): as paginas que o autocompletar le (LibCatalog), ate a C7."""
        try:
            docs = self._docs_index()
        except (FileNotFoundError, OSError):
            return {"rows": None}
        rows = docs.con.execute("SELECT library, title, kind, signature FROM pages WHERE kind IN "
                                "('function', 'macro', 'datatype', 'struct', 'enum', 'enumerator', 'symbol')").fetchall()
        return {"rows": [list(r) for r in rows]}

    def cmd_docs_convert(self) -> dict:
        """Ponte do servidor em C (C7b): grava o docs.index de um docs.sqlite instalado antes dele."""
        from asmdbg.docs.build import index_path
        from asmdbg.docs.index import export_plain, plain_path

        path = index_path()
        if not path.exists():
            return {"converted": False}
        export_plain(path, plain_path(path))
        return {"converted": True}

    def cmd_docs_lookup(self, word: str, library: str | None = None) -> dict:
        """F1 no editor: melhor pagina para a palavra (None se nao houver termo exato)."""
        return {"hit": self._docs_index().lookup(word, library=library)}


def _version() -> str:
    from asmdbg import __version__

    return __version__


def serve_main() -> int:
    sys.stdout.reconfigure(encoding="utf-8")  # type: ignore[attr-defined]
    sys.stdin.reconfigure(encoding="utf-8")  # type: ignore[attr-defined]
    os.environ.setdefault("PYTHONUNBUFFERED", "1")
    return Server().serve()
