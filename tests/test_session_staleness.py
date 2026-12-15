"""Estado derivado do build preso numa sessao velha (bug "segfault ate reabrir o asmdbg", C5).

Breakpoint de linha .asm vira int3 no endereco que o mapa .asm calcula a partir do fonte. Se o mapa
nao corresponde ao executavel (sessao ociosa criada antes do build, ou fonte alterado depois do
build), o int3 cai no meio de uma instrucao e o programa quebra. Regra: tudo que deriva do build e
refeito quando o executavel muda, e um mapa que nao confere com os bytes do executavel nao arma
breakpoint.
"""

from __future__ import annotations

import io
import os
import subprocess
from pathlib import Path

import pytest

from asmdbg.ui.server import Server
from test_parser import needs_nasm
from test_server import DEMO, build, needs_gdb

WIDER = ("        mov ecx, [current]", "        mov rcx, [current]")  # mesma linha, 1 byte a mais (REX)


def _fixed_source() -> str:
    return ((DEMO / "game.asm").read_text(encoding="utf-8")
            .replace("    sub rsp, 32                         ; bug: devia ser 40 (entra com e = 8)", "    sub rsp, 40")
            .replace("    call Render                         ; RSP desalinhado aqui\n    add rsp, 32",
                     "    call Render\n    add rsp, 40"))


class _Project:
    def __init__(self, root: Path):
        from asmdbg.toolchain import resolve

        self.root = root
        self.asm = root / "game.asm"
        (root / "main.c").write_text((DEMO / "main.c").read_text(encoding="utf-8"), encoding="utf-8")
        (root / "asmdbg.toml").write_text('sources = ["game.asm"]\nentry_points = ["main"]\ndefault_abi = "win64"\n'
                                          'internal_abi = "win64"\nc_sources = ["main.c"]\nprogram = "demo.exe"\n')
        self.gcc = build.find_gcc()
        self.nasm = resolve().get("nasm") or "nasm"
        self.env = dict(os.environ, PATH=str(Path(self.gcc).parent) + os.pathsep + os.environ.get("PATH", ""))

    def write(self, text: str) -> None:
        self.asm.write_text(text, encoding="utf-8")

    def build(self) -> subprocess.CompletedProcess:
        subprocess.run([self.nasm, "-f", "win64", "-o", str(self.root / "game.obj"), str(self.asm)], check=True)
        return subprocess.run([self.gcc, "-O2", "-g", "-o", str(self.root / "demo.exe"), str(self.root / "main.c"),
                               str(self.root / "game.obj")], env=self.env, capture_output=True)


@pytest.fixture
def project(tmp_path):
    p = _Project(tmp_path)
    p.write(_fixed_source())
    assert p.build().returncode == 0
    srv = Server(out=io.StringIO())
    srv.cmd_open(config=str(tmp_path / "asmdbg.toml"))
    srv.cmd_break_set(file=str(p.asm), line=23)          # call Step
    yield p, srv
    srv._close_session()


@needs_nasm
@needs_gdb
def test_idle_session_is_replaced_after_rebuild(project):
    """Memoria/console/watch criam a sessao sem rodar; o Executar depois do build reaproveitava essa
    sessao, com o gdb e o mapa .asm do executavel antigo (antes: erro do gdb ou int3 no meio do call)."""
    p, srv = project
    assert srv.cmd_evaluate(expr="1")["value"] == "1"      # sessao ociosa, mapa do build 1
    p.write(_fixed_source().replace(*WIDER))
    assert p.build().returncode == 0
    st = srv.cmd_run()
    assert st["reason"] == "breakpoint-hit" and st["state"]["location"]["line"] == 23


@needs_nasm
@needs_gdb
def test_breakpoints_refused_when_exe_does_not_match_source(project):
    """Fonte salvo depois do build (o build falhou, ou o executavel e de outra versao): o mapa .asm sai do
    fonte novo e nao confere com o executavel. O breakpoint nao e armado e o programa roda inteiro."""
    p, srv = project
    p.write(_fixed_source().replace(*WIDER))                # sem compilar
    st = srv.cmd_run()
    assert st["exited"] and st["exit_code"] == 0 and not st["crashed"]
    logs = [ln for ln in srv.out.getvalue().splitlines() if "nao corresponde ao fonte" in ln]
    assert logs, srv.out.getvalue()[-2000:]
