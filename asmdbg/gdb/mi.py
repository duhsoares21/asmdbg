"""Protocolo GDB/MI (mi3): parser de registros e processo do gdb.

Registro de saida:  [token] ^done|^running|^connected|^error|^exit [,resultados]
Assincronos:        *stopped, *running (exec), =library-loaded... (notify), +... (status)
Streams:            ~"console"  @"target"  &"log"
"""

from __future__ import annotations

import os
import queue
import shutil
import subprocess
import threading
import time
from dataclasses import dataclass, field


class MIError(Exception):
    pass


@dataclass
class Record:
    kind: str  # result | exec | notify | status | console | target | log
    cls: str = ""  # done, running, error, stopped, library-loaded...
    token: int | None = None
    data: dict = field(default_factory=dict)
    text: str = ""


# ------------------------------------------------------------------ parser
def _cstring(s: str, i: int) -> tuple[str, int]:
    """String C do MI. Escape octal e um byte cru: o gdb escreve assim os bytes nao-ASCII de texto
    UTF-8 (antes cada byte virava um caractere Latin-1 e acentos chegavam trocados)."""
    assert s[i] == '"'
    out = bytearray()
    i += 1
    while i < len(s):
        ch = s[i]
        if ch == "\\" and i + 1 < len(s):
            nxt = s[i + 1]
            esc = {"n": "\n", "t": "\t", "r": "\r", '"': '"', "\\": "\\", "e": "\x1b"}.get(nxt)
            if esc is not None:
                out += esc.encode()
                i += 2
                continue
            if nxt in "01234567":
                j = i + 1
                while j < len(s) and j < i + 4 and s[j] in "01234567":
                    j += 1
                out.append(int(s[i + 1 : j], 8) & 0xFF)
                i = j
                continue
            out += nxt.encode("utf-8")
            i += 2
            continue
        if ch == '"':
            return out.decode("utf-8", errors="replace"), i + 1
        out += ch.encode("utf-8")
        i += 1
    raise MIError(f"string MI sem fim: {s!r}")


def _value(s: str, i: int):
    ch = s[i]
    if ch == '"':
        return _cstring(s, i)
    if ch == "{":
        out: dict = {}
        i += 1
        if s[i] == "}":
            return out, i + 1
        while True:
            k, i = _key(s, i)
            v, i = _value(s, i)
            out[k] = v
            if s[i] == ",":
                i += 1
                continue
            if s[i] == "}":
                return out, i + 1
            raise MIError(f"tupla MI mal formada em {i}: {s!r}")
    if ch == "[":
        lst: list = []
        i += 1
        if s[i] == "]":
            return lst, i + 1
        while True:
            if s[i] in '"{[':
                v, i = _value(s, i)
                lst.append(v)
            else:
                k, i = _key(s, i)
                v, i = _value(s, i)
                lst.append({k: v})
            if s[i] == ",":
                i += 1
                continue
            if s[i] == "]":
                return lst, i + 1
            raise MIError(f"lista MI mal formada em {i}: {s!r}")
    raise MIError(f"valor MI inesperado em {i}: {s!r}")


def _key(s: str, i: int) -> tuple[str, int]:
    j = s.index("=", i)
    return s[i:j], j + 1


def parse_results(s: str) -> dict:
    out: dict = {}
    dups: set[str] = set()
    i = 0
    while i < len(s):
        k, i = _key(s, i)
        v, i = _value(s, i)
        if k in dups:
            out[k].append(v)
        elif k in out:  # chave repetida (ex.: frame=...,frame=...) vira lista
            out[k] = [out[k], v]
            dups.add(k)
        else:
            out[k] = v
        if i < len(s) and s[i] == ",":
            i += 1
    return out


def parse_line(line: str) -> Record | None:
    line = line.rstrip("\r\n")
    if not line or line == "(gdb)" or line.startswith("(gdb)"):
        return None
    j = 0
    while j < len(line) and line[j].isdigit():
        j += 1
    token = int(line[:j]) if j else None
    rest = line[j:]
    if not rest:
        return None
    kinds = {"^": "result", "*": "exec", "=": "notify", "+": "status", "~": "console", "@": "target", "&": "log"}
    kind = kinds.get(rest[0])
    if kind is None:
        return Record("target", text=line + "\n")  # saida crua do programa
    body = rest[1:]
    if kind in ("console", "target", "log"):
        try:
            text, _ = _cstring(body, 0)
        except (MIError, AssertionError, IndexError):
            text = body
        return Record(kind, token=token, text=text)
    cls, _, res = body.partition(",")
    try:
        data = parse_results(res) if res else {}
    except (MIError, ValueError, IndexError, AssertionError):
        # registro mal formado (ex.: +download,{...}) vira texto: a excecao matava a thread de leitura
        return Record("target", text=line + "\n")
    return Record(kind, cls, token, data)


# ------------------------------------------------------------------ processo
def find_gdb(explicit: str | None = None) -> str | None:
    """gdb a usar: o pedido, ASMDBG_GDB, o das ferramentas do asmdbg, o do PATH."""
    for cand in (explicit, os.environ.get("ASMDBG_GDB")):
        if cand and (os.path.isfile(cand) or shutil.which(cand)):
            return cand
    from asmdbg.toolchain import resolve

    own = resolve().get("gdb")
    if own:
        return own
    return shutil.which("gdb")


def _gdb_env() -> dict:
    """PATH com as pastas do toolchain na frente: dlls do gdb e do programa depurado (libgcc, winpthread)."""
    from asmdbg.toolchain import resolve

    return resolve().env()


class GdbMI:
    """Processo gdb --interpreter=mi3; leitura em thread, comandos sincronos com token."""

    def __init__(self, gdb: str | None = None, cwd: str | None = None):
        path = find_gdb(gdb)
        if path is None:
            raise MIError("gdb nao encontrado (instale ou defina ASMDBG_GDB)")
        self.path = path
        self.proc = subprocess.Popen(
            [path, "-q", "-nx", "--interpreter=mi3"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=cwd, env=_gdb_env(),
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0,
        )
        self.token = 0
        self.lock = threading.Lock()
        self.results: dict[int, queue.Queue] = {}
        self.events: queue.Queue[Record] = queue.Queue()
        self.console: list[str] = []
        self.listeners: list = []
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self) -> None:
        assert self.proc.stdout is not None
        for raw in iter(self.proc.stdout.readline, b""):
            rec = parse_line(raw.decode("utf-8", errors="replace"))
            if rec is None:
                continue
            if rec.kind == "result" and rec.token is not None and rec.token in self.results:
                self.results[rec.token].put(rec)
                continue
            if rec.kind == "console":
                self.console.append(rec.text)
            for fn in list(self.listeners):
                try:
                    fn(rec)
                except Exception:  # noqa: BLE001 - ouvinte com erro nao derruba a leitura
                    pass
            self.events.put(rec)
        self.events.put(Record("exit", "gdb-exited"))

    def command(self, cmd: str, timeout: float = 30.0) -> Record:
        with self.lock:
            self.token += 1
            tok = self.token
            q: queue.Queue = queue.Queue()
            self.results[tok] = q
            assert self.proc.stdin is not None
            self.proc.stdin.write(f"{tok}{cmd}\n".encode("utf-8"))
            self.proc.stdin.flush()
        try:
            rec = q.get(timeout=timeout)
        except queue.Empty:
            raise MIError(f"gdb nao respondeu: {cmd}") from None
        finally:
            self.results.pop(tok, None)
        if rec.cls == "error":
            raise MIError(rec.data.get("msg", f"erro em {cmd}"))
        return rec

    def console_command(self, cmd: str, timeout: float = 30.0) -> str:
        """Comando de console (CLI) com a saida textual."""
        start = len(self.console)
        self.command(f'-interpreter-exec console "{_quote(cmd)}"', timeout)
        time.sleep(0.02)
        return "".join(self.console[start:])

    def wait_event(self, pred, timeout: float | None = 60.0) -> Record | None:
        """Espera um evento que satisfaca pred; timeout None = sem limite (volta tambem se o gdb sair)."""
        end = None if timeout is None else time.monotonic() + timeout
        while True:
            left = None if end is None else end - time.monotonic()
            if left is not None and left <= 0:
                return None
            try:
                rec = self.events.get(timeout=left)
            except queue.Empty:
                return None
            if pred(rec):
                return rec
            if rec.kind == "exit":
                return rec

    def close(self) -> None:
        try:
            if self.proc.poll() is None:
                try:
                    self.command("-gdb-exit", timeout=5)
                except MIError:
                    pass
        finally:
            if self.proc.poll() is None:
                self.proc.kill()


def _quote(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"')


def mi_quote(s: str) -> str:
    return '"' + _quote(s) + '"'
