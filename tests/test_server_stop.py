"""Parar/Pausar com o programa rodando sem breakpoint (o pedido 'run' fica pendente na thread de
trabalho do servidor). Antes: -exec-interrupt sem resposta (gdb sincrono), kill preso na fila e o
programa continuava vivo."""

from __future__ import annotations

import json
import os
import subprocess
import threading
import time

import pytest

from test_server import build, needs_gdb

LOOP_C = "#include <windows.h>\nint main(void){ volatile unsigned long n = 0; for (;;) { n++; Sleep(10); } }\n"


class _Out:
    def __init__(self):
        self.lines: list[str] = []
        self.lock = threading.Lock()

    def write(self, s: str) -> None:
        with self.lock:
            self.lines.append(s)

    def flush(self) -> None:
        pass

    def reply(self, rid: int, timeout: float) -> dict | None:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            with self.lock:
                for raw in self.lines:
                    for part in raw.splitlines():
                        if part.strip():
                            msg = json.loads(part)
                            if msg.get("id") == rid:
                                return msg
            time.sleep(0.05)
        return None


def _alive(pid: int) -> bool:
    out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True,
                         encoding="cp850", errors="replace").stdout
    return str(pid) in out


@pytest.fixture
def looping(tmp_path):
    src = tmp_path / "loop.c"
    src.write_text(LOOP_C)
    exe = tmp_path / "loop.exe"
    subprocess.run([build.find_gcc(), "-g", "-O0", str(src), "-o", str(exe)], check=True, capture_output=True)
    from asmdbg.ui.server import Server

    out = _Out()
    srv = Server(out=out)
    r, w = os.pipe()
    rf, wf = os.fdopen(r, "r"), os.fdopen(w, "w")
    threading.Thread(target=srv.serve, args=(rf,), daemon=True).start()

    def send(rid: int, cmd: str, args: dict | None = None) -> None:
        wf.write(json.dumps({"id": rid, "cmd": cmd, "args": args or {}}) + "\n")
        wf.flush()

    send(1, "open", {"program": str(exe)})
    assert out.reply(1, 60)["ok"]
    send(2, "run")
    deadline = time.monotonic() + 30
    while (srv.session is None or srv.session.pid is None or srv.session.state != "running") and time.monotonic() < deadline:
        time.sleep(0.1)
    assert srv.session is not None and srv.session.pid is not None, "o programa nao chegou a rodar"
    pid = srv.session.pid
    yield srv, out, send, pid
    if _alive(pid):
        subprocess.run(["taskkill", "/F", "/PID", str(pid)], capture_output=True)
    srv._close_session()


@needs_gdb
def test_pause_then_stop_running_program(looping):
    srv, out, send, pid = looping
    time.sleep(1)
    t0 = time.monotonic()
    send(3, "interrupt")
    r3 = out.reply(3, 10)
    assert r3 and r3["ok"], r3
    run = out.reply(2, 10)
    assert run and run["ok"], run
    # pausar nao e crash
    assert run["result"]["reason"] == "signal-received" and run["result"]["crashed"] is False
    assert _alive(pid)
    send(4, "kill")
    assert out.reply(4, 15)["ok"]
    assert time.monotonic() - t0 < 15
    time.sleep(0.5)
    assert not _alive(pid)


@needs_gdb
def test_stop_without_pause_running_program(looping):
    """O 'Parar' sozinho tambem tem de destravar o run pendente e encerrar o programa."""
    srv, out, send, pid = looping
    time.sleep(1)
    send(3, "kill")
    assert out.reply(2, 15) is not None, "o run pendente nao voltou"
    assert out.reply(3, 15)["ok"]
    time.sleep(0.5)
    assert not _alive(pid)
