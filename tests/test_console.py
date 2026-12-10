"""E3: programa com console proprio (scanf/fgets recebem o teclado), executar sem depurar,
argumentos e pasta de trabalho do programa (asmdbg.toml e .asmdbg/run.toml)."""

from __future__ import annotations

import io
import json
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

from asmdbg import toolchain
from asmdbg.config import ProjectConfig, read_local_run, write_local_run

ECHO_C = r"""#include <stdio.h>
#include <string.h>
#include <direct.h>
int main(int argc, char **argv)
{
    char line[256] = "";
    char cwd[512] = "";
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("digite: ");
    if (!fgets(line, sizeof line, stdin)) line[0] = 0;
    line[strcspn(line, "\r\n")] = 0;
    _getcwd(cwd, sizeof cwd);
    FILE *f = fopen("echo_result.txt", "w");
    if (f) { fprintf(f, "%s|%d|%s|%s\n", line, argc, argc > 1 ? argv[1] : "", cwd); fclose(f); }
    printf("eco: [%s]\n", line);
    return (int)strlen(line);
}
"""
AFTER_READ = 12          # linha do _getcwd (depois da leitura)

TYPE_HELPER = r"""
import ctypes, sys, time
from ctypes import wintypes
k = ctypes.WinDLL("kernel32", use_last_error=True)
pid, text = int(sys.argv[1]), sys.argv[2]
k.FreeConsole()
for _ in range(150):
    if k.AttachConsole(pid):
        break
    time.sleep(0.1)
else:
    sys.exit(2)
k.CreateFileW.restype = wintypes.HANDLE
h = k.CreateFileW("CONIN$", 0xC0000000, 3, None, 3, 0, None)
class KEY(ctypes.Structure):
    _fields_ = [("down", wintypes.BOOL), ("rep", wintypes.WORD), ("vk", wintypes.WORD), ("scan", wintypes.WORD),
                ("ch", wintypes.WCHAR), ("state", wintypes.DWORD)]
class REC(ctypes.Structure):
    _fields_ = [("type", wintypes.WORD), ("key", KEY)]
recs = []
for ch in text + "\r":
    vk = 0x0D if ch == "\r" else 0
    for down in (1, 0):
        recs.append(REC(1, KEY(down, 1, vk, 0, ch, 0)))
arr = (REC * len(recs))(*recs)
n = wintypes.DWORD()
ok = k.WriteConsoleInputW(h, arr, len(recs), ctypes.byref(n))
sys.exit(0 if ok and n.value == len(recs) else 3)
"""

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="console proprio so no Windows")


def test_run_settings_files(tmp_path):
    (tmp_path / "wd").mkdir()
    (tmp_path / "asmdbg.toml").write_text('program = "x.exe"\nargs = ["a", "b c"]\nworkdir = "wd"\n')
    cfg = ProjectConfig.load(tmp_path / "asmdbg.toml")
    assert cfg.args == ["a", "b c"] and cfg.workdir == (tmp_path / "wd").resolve()
    write_local_run(tmp_path, ['com "aspas"', "2"], None)
    assert read_local_run(tmp_path) == {"args": ['com "aspas"', "2"]}
    cfg = ProjectConfig.load(tmp_path / "asmdbg.toml")
    assert cfg.args == ['com "aspas"', "2"] and cfg.workdir == (tmp_path / "wd").resolve()   # run.toml por cima
    write_local_run(tmp_path, [], ".")
    cfg = ProjectConfig.load(tmp_path / "asmdbg.toml")
    assert cfg.args == [] and cfg.workdir == tmp_path.resolve()


@pytest.fixture
def echo_project(tmp_path):
    ts = toolchain.resolve()
    if not ts.ready:
        pytest.skip("ferramentas nao instaladas")
    (tmp_path / "echo.c").write_text(ECHO_C)
    r = subprocess.run([ts.get("gcc"), "-g", "-O0", "-o", str(tmp_path / "echo.exe"), str(tmp_path / "echo.c")],
                       capture_output=True, text=True, env=ts.env())
    assert r.returncode == 0, r.stderr
    (tmp_path / "wd").mkdir()
    (tmp_path / "nada.asm").write_text("section .text\nglobal nada\nnada:\n    ret\n")
    (tmp_path / "asmdbg.toml").write_text('program = "echo.exe"\nargs = ["primeiro arg"]\nworkdir = "wd"\n'
                                          'sources = ["nada.asm"]\ndefault_abi = "win64"\ninternal_abi = "win64"\n')
    return tmp_path


def _type(pid: int, text: str) -> None:
    r = subprocess.run([sys.executable, "-c", TYPE_HELPER, str(pid), text], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, (r.returncode, r.stderr)


def test_debugged_program_reads_keyboard_in_own_console(echo_project, monkeypatch):
    """Antes: o programa herdava os pipes do gdb e o fgets ficava preso lendo os comandos MI."""
    from asmdbg.ui.server import Server

    monkeypatch.setenv("ASMDBG_NEW_CONSOLE", "1")
    out = io.StringIO()
    srv = Server(out=out)
    srv.cmd_open(config=str(echo_project / "asmdbg.toml"))
    srv.cmd_break_set(file=str(echo_project / "echo.c"), line=AFTER_READ)
    result: dict = {}
    th = threading.Thread(target=lambda: result.update(srv.cmd_run()), daemon=True)
    th.start()
    for _ in range(150):                       # o programa sobe e para no fgets
        if srv.session is not None and srv.session.pid:
            break
        time.sleep(0.1)
    assert srv.session is not None and srv.session.pid
    time.sleep(1.0)
    _type(srv.session.pid, "ola mundo")
    th.join(60)
    assert result.get("reason") == "breakpoint-hit" and result["state"]["location"]["line"] == AFTER_READ, result
    end = srv.cmd_cont()
    assert end.get("exited") and end.get("exit_code") == len("ola mundo"), end
    line, argc, arg1, cwd = (echo_project / "wd" / "echo_result.txt").read_text().strip().split("|")
    assert (line, argc, arg1) == ("ola mundo", "2", "primeiro arg") and Path(cwd) == echo_project / "wd"
    assert "digite" not in out.getvalue()      # a saida do programa foi para o console dele
    # o console do programa continua aberto, com o codigo de saida, ate uma tecla
    from test_console_host import _probe, _wait

    holder = srv.session.console_holder
    assert holder is not None and holder.poll() is None
    screen = _probe(holder.pid)
    assert "terminou com código 9 (0x00000009)" in screen, screen
    srv._close_session()                       # Executar de novo/Parar fecha o console antigo
    assert _wait(holder, 5) is not None


def test_run_without_debugger_and_saved_settings(echo_project, monkeypatch):
    from asmdbg.ui.server import Server

    monkeypatch.setenv("ASMDBG_NEW_CONSOLE", "1")
    out = io.StringIO()
    srv = Server(out=out)
    srv.cmd_open(config=str(echo_project / "asmdbg.toml"))
    st = srv.cmd_run_settings(args=["outro", "x"], workdir=".", save=True)
    assert st["args"] == ["outro", "x"] and Path(st["workdir"]) == echo_project
    assert read_local_run(echo_project) == {"args": ["outro", "x"], "workdir": "."}
    with pytest.raises(ValueError, match="nao existe"):
        srv.cmd_run_settings(args=[], workdir="nao_tem", save=True)
    started = srv.cmd_run_nodebug()
    time.sleep(1.0)
    _type(started["pid"], "abc")
    for _ in range(100):
        evs = [json.loads(l) for l in out.getvalue().splitlines() if l.strip()]
        done = [e for e in evs if e.get("event") == "program_exited"]
        if done:
            break
        time.sleep(0.1)
    assert done and done[0]["code"] == 3 and done[0]["pid"] == started["pid"]
    from test_console_host import _probe, _wait

    host = srv.nodebug_host                    # o console espera uma tecla para fechar
    time.sleep(0.3)
    assert host.poll() is None
    screen = _probe(host.pid, key=True)
    assert "terminou com código 3 (0x00000003)" in screen, screen
    assert _wait(host) == 3
    line, argc, arg1, cwd = (echo_project / "echo_result.txt").read_text().strip().split("|")
    assert (line, argc, arg1) == ("abc", "3", "outro") and Path(cwd) == echo_project
