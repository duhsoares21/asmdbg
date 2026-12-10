"""Console do programa que continua aberto depois que ele termina (Windows).

O programa roda num console proprio; quando o ultimo processo ligado a um console sai, o Windows
fecha a janela, e um programa de console curto so piscava. Este script (so biblioteca padrao: roda
tambem no Python embutido do instalador) segura o console e, quando o programa termina, mostra o
codigo de saida e espera uma tecla, como o "Pressione qualquer tecla" do Visual Studio.

  console_host.py run PROGRAMA [ARGS...]   dono do console (criado com CREATE_NEW_CONSOLE): roda o
                                           programa nele e avisa no stdout (pipe para o servidor):
                                           "pid N" ao iniciar e "exit N" ao terminar
  console_host.py attach PID               liga-se ao console de um programa ja iniciado (o gdb parou
                                           no main) e responde "ready" ou "fail N"; iniciado sem
                                           console proprio (DETACHED_PROCESS)
"""

from __future__ import annotations

import ctypes
import os
import signal
import subprocess
import sys

SYNCHRONIZE = 0x00100000
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
INFINITE = 0xFFFFFFFF


def prompt_text(code: int) -> str:
    code &= 0xFFFFFFFF
    signed = code - (1 << 32) if code >= 1 << 31 else code
    return (f"\n\n[asmdbg] O programa terminou com código {signed} (0x{code:08X}). "
            "Pressione uma tecla para fechar esta janela...")


def _ignore_console_signals() -> None:
    # Ctrl+C/Ctrl+Break vao para todos os processos do console: o programa decide, o host fica
    for sig in (signal.SIGINT, getattr(signal, "SIGBREAK", None)):
        if sig is not None:
            signal.signal(sig, signal.SIG_IGN)


def _prompt(code: int) -> None:
    import msvcrt

    try:
        with open("CONOUT$", "w", encoding="utf-8") as con:
            con.write(prompt_text(code))
            con.flush()
        while msvcrt.kbhit():           # teclas digitadas enquanto o programa rodava nao fecham a janela
            msvcrt.getwch()
        msvcrt.getwch()
    except OSError:
        pass


def _run(argv: list[str]) -> int:
    con_in = os.open("CONIN$", os.O_RDWR)
    con_out = os.open("CONOUT$", os.O_RDWR)
    try:
        child = subprocess.Popen(argv, stdin=con_in, stdout=con_out, stderr=con_out)
    except OSError as e:
        print(f"error {e}", flush=True)
        return 2
    print(f"pid {child.pid}", flush=True)
    code = child.wait()
    print(f"exit {code}", flush=True)
    _prompt(code)
    return code & 0xFFFFFFFF


def _attach(pid: int) -> int:
    from ctypes import wintypes

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = wintypes.HANDLE
    k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    k32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    h = k32.OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    k32.FreeConsole()
    if not h or not k32.AttachConsole(pid):
        print(f"fail {ctypes.get_last_error()}", flush=True)
        return 1
    print("ready", flush=True)
    k32.WaitForSingleObject(h, INFINITE)
    code = wintypes.DWORD()
    k32.GetExitCodeProcess(h, ctypes.byref(code))
    _prompt(code.value)
    return 0


def main(argv: list[str]) -> int:
    _ignore_console_signals()
    if len(argv) >= 2 and argv[0] == "run":
        return _run(argv[1:])
    if len(argv) == 2 and argv[0] == "attach":
        return _attach(int(argv[1]))
    print("uso: console_host.py run PROGRAMA [ARGS...] | attach PID", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
