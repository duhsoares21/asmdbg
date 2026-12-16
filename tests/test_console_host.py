"""Console do programa que fica aberto ao terminar (asmdbg/console_host.py): o host segura o
console, mostra o codigo de saida e so sai com uma tecla. Consoles criados escondidos (SW_HIDE)."""

from __future__ import annotations

import subprocess
import sys
import time
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(sys.platform != "win32", reason="so Windows")

HOST = Path(__file__).resolve().parents[1] / "asmdbg" / "console_host.py"
# o python.exe do venv e um redirecionador que roda o Python de verdade como filho: o pid dele nao e o
# do processo que fez o AttachConsole. O host so usa a biblioteca padrao, entao roda no Python base.
PY = getattr(sys, "_base_executable", sys.executable)
# a versao C (core/console_host.c), quando o nucleo foi compilado
CORE_HOST = Path(__file__).resolve().parents[1] / "build" / "core-debug" / "asmdbg-console-host.exe"
HOSTS = ["python", pytest.param("c", marks=pytest.mark.skipif(not CORE_HOST.exists(), reason="nucleo C nao compilado"))]


def _host(kind: str, base: str = sys.executable) -> list[str]:
    return [base, str(HOST)] if kind == "python" else [str(CORE_HOST)]

# liga-se ao console de PID, imprime o texto da tela e, com "key", injeta uma tecla na entrada
PROBE = r"""
import ctypes, sys
from ctypes import wintypes
k = ctypes.WinDLL("kernel32", use_last_error=True)
k.FreeConsole()
if not k.AttachConsole(int(sys.argv[1])):
    print("noattach", ctypes.get_last_error()); sys.exit(1)
GENERIC_RW, SHARE, OPEN = 0xC0000000, 3, 3
k.CreateFileW.restype = wintypes.HANDLE
out = k.CreateFileW("CONOUT$", GENERIC_RW, SHARE, None, OPEN, 0, None)
class COORD(ctypes.Structure): _fields_ = [("X", ctypes.c_short), ("Y", ctypes.c_short)]
class CSBI(ctypes.Structure):
    _fields_ = [("size", COORD), ("cur", COORD), ("attr", wintypes.WORD), ("win", ctypes.c_short * 4), ("max", COORD)]
info = CSBI()
k.GetConsoleScreenBufferInfo(wintypes.HANDLE(out), ctypes.byref(info))
n = info.size.X * (info.cur.Y + 1)
buf = ctypes.create_unicode_buffer(n + 1)
got = wintypes.DWORD()
k.ReadConsoleOutputCharacterW(wintypes.HANDLE(out), buf, n, COORD(0, 0), ctypes.byref(got))
sys.stdout.buffer.write((" ".join(buf.value.split()) + "\n").encode("utf-8"))
if len(sys.argv) > 2:
    inp = k.CreateFileW("CONIN$", GENERIC_RW, SHARE, None, OPEN, 0, None)
    class KEY(ctypes.Structure):
        _fields_ = [("down", wintypes.BOOL), ("rep", wintypes.WORD), ("vk", wintypes.WORD), ("sc", wintypes.WORD),
                    ("ch", wintypes.WCHAR), ("state", wintypes.DWORD)]
    class REC(ctypes.Structure): _fields_ = [("type", wintypes.WORD), ("key", KEY)]
    recs = (REC * 2)(REC(1, KEY(True, 1, 0x0D, 0x1C, "\r", 0)), REC(1, KEY(False, 1, 0x0D, 0x1C, "\r", 0)))
    k.WriteConsoleInputW(wintypes.HANDLE(inp), recs, 2, ctypes.byref(got))
"""


def _hidden() -> dict:
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 0
    return {"startupinfo": si, "creationflags": subprocess.CREATE_NEW_CONSOLE}


def _probe(pid: int, key: bool = False) -> str:
    r = subprocess.run([sys.executable, "-c", PROBE, str(pid)] + (["key"] if key else []), capture_output=True,
                       timeout=20, creationflags=subprocess.DETACHED_PROCESS)
    return r.stdout.decode("utf-8", "replace")


def _wait(p: subprocess.Popen, t: float = 10.0):
    try:
        return p.wait(t)
    except subprocess.TimeoutExpired:
        return None


@pytest.mark.parametrize("kind", HOSTS)
def test_run_mode_reports_exit_keeps_console_and_closes_on_key(kind):
    prog = [sys.executable, "-c", "import sys; print('ola do programa'); sys.exit(3)"]
    host = subprocess.Popen([*_host(kind), "run", *prog], stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, **_hidden())
    try:
        assert host.stdout.readline().startswith("pid ")
        assert host.stdout.readline().strip() == "exit 3"       # chega antes da tecla
        time.sleep(0.5)
        assert host.poll() is None                               # console segurado esperando a tecla
        screen = _probe(host.pid, key=True)
        assert "ola do programa" in screen and "terminou com código 3 (0x00000003)" in screen, screen
        assert _wait(host) == 3                                  # a tecla fecha
    finally:
        host.kill()


@pytest.mark.parametrize("kind", HOSTS)
def test_attach_mode_holds_console_of_program_after_exit(kind):
    prog = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(1.5); print('fim'); raise SystemExit(-1)"],
                            **_hidden())
    host = subprocess.Popen([*_host(kind, PY), "attach", str(prog.pid)], stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                            creationflags=subprocess.DETACHED_PROCESS)
    try:
        assert host.stdout.readline().strip() == "ready"
        assert _wait(prog) is not None
        time.sleep(0.5)
        assert host.poll() is None                               # o programa saiu, o console ficou
        screen = _probe(host.pid, key=True)
        assert "fim" in screen and "terminou com código -1 (0xFFFFFFFF)" in screen, screen
        assert _wait(host) == 0
    finally:
        prog.kill()
        host.kill()


@pytest.mark.parametrize("kind", HOSTS)
def test_attach_fails_cleanly_for_dead_pid(kind):
    p = subprocess.Popen([sys.executable, "-c", "pass"])
    p.wait()
    host = subprocess.run([*_host(kind), "attach", str(p.pid)], capture_output=True, text=True, timeout=20,
                          creationflags=subprocess.DETACHED_PROCESS)
    assert host.stdout.startswith("fail") and host.returncode == 1
