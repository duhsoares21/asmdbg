"""Sessao de depuracao sobre o gdb/MI: execucao, breakpoints (inclusive em linhas .asm),
registradores, memoria, pilha de chamadas, disassembly e DLLs carregadas."""

from __future__ import annotations

import os
import re
import signal
import threading
from dataclasses import dataclass, field
from pathlib import Path

from asmdbg.config import ProjectConfig
from asmdbg.gdb.mi import GdbMI, MIError, Record, mi_quote
from asmdbg.gdb.srcmap import CodeLine, SourceMap


@dataclass
class Library:
    path: str
    ranges: list[tuple[int, int]]

    def contains(self, addr: int) -> bool:
        return any(a <= addr < b for a, b in self.ranges)


@dataclass
class Frame:
    level: int
    addr: int
    func: str | None
    file: str | None
    line: int | None
    asm: CodeLine | None = None  # linha .asm (via SourceMap) quando o gdb nao tem

    def where(self) -> str:
        if self.asm is not None:
            return f"{self.asm.site.file.name}:{self.asm.site.line}"
        if self.file:
            return f"{Path(self.file).name}:{self.line}"
        return f"{self.addr:#x}"


@dataclass
class Stop:
    reason: str  # breakpoint-hit, end-stepping-range, signal-received, exited-normally, exited, ...
    signal: str | None = None
    meaning: str | None = None
    addr: int | None = None
    func: str | None = None
    exit_code: int | None = None
    bkpt: str | None = None
    raw: dict = field(default_factory=dict)

    @property
    def exited(self) -> bool:
        return self.reason.startswith("exited")

    @property
    def crashed(self) -> bool:
        return self.reason == "signal-received" and self.signal in ("SIGSEGV", "SIGILL", "SIGFPE", "SIGBUS", "SIGABRT")


def _exit_code(v) -> int | None:
    """exit-code do MI vem em octal ("011" = 9; sem o zero inicial, como "1", tambem e octal)."""
    try:
        return int(str(v), 8)
    except ValueError:
        return _int(v)


def _int(v) -> int | None:
    if v is None:
        return None
    try:
        return int(str(v), 0)
    except ValueError:
        m = re.match(r"(0x[0-9a-fA-F]+)", str(v))
        return int(m.group(1), 16) if m else None


def _stamp(path: Path) -> tuple[int, int] | None:
    """Identidade do executavel no disco (mtime, tamanho): muda a cada build que o regrava."""
    try:
        st = path.stat()
    except OSError:
        return None
    return st.st_mtime_ns, st.st_size


class Session:
    def __init__(self, program: Path, args: list[str] | None = None, cwd: Path | None = None,
                 gdb: str | None = None, config: ProjectConfig | None = None, new_console: bool = False):
        self.program = Path(program).resolve()
        self.program_stamp = _stamp(self.program)
        self.cwd = Path(cwd).resolve() if cwd else self.program.parent
        self.mi = GdbMI(gdb, str(self.cwd))
        self.libraries: list[Library] = []
        self.stdout: list[str] = []
        self.state = "idle"
        self.last_stop: Stop | None = None
        self.pid: int | None = None  # processo do programa (para encerrar mesmo com o gdb ocupado)
        self.on_event = None  # callback(Record) para a UI
        self._lock = threading.Lock()
        self.mi.listeners.append(self._listen)
        # mi-async: com o alvo rodando o gdb continua lendo comandos (-exec-interrupt, kill);
        # sem isso o "Parar"/"Pausar" da UI ficava sem efeito ate o programa parar sozinho
        for c in ("-gdb-set mi-async on", "-gdb-set disassembly-flavor intel", "-gdb-set print pretty off", "-gdb-set confirm off",
                  "-gdb-set pagination off", "-gdb-set width 0"):
            try:
                self.mi.command(c)
            except MIError:
                pass
        self.new_console = new_console and os.name == "nt"
        self.console_holder = None  # console_host attach: segura o console depois que o programa sai
        if new_console and os.name == "nt":
            # console proprio para o programa: stdin/stdout dele nao sao os pipes do gdb (sem isso um
            # scanf lia os comandos MI e a saida se misturava com a do gdb)
            self.mi.command("-gdb-set new-console on")
        self.mi.command("-file-exec-and-symbols " + mi_quote(str(self.program)))
        self.mi.command("-environment-cd " + mi_quote(str(self.cwd)))
        if args:
            self.mi.command("-exec-arguments " + " ".join(mi_quote(a) for a in args))
        self.config = config
        self.tables = None
        self.srcmap: SourceMap | None = None
        if config is not None:
            from asmdbg.frontend.symbols import load_unit
            from asmdbg.frontend.units import load_units

            self.tables = [load_unit(u) for u in load_units(config)]
            self.srcmap = SourceMap(self.tables)
        self.pending_asm_breaks: list[tuple[Path, int]] = []
        self.reg_names: list[str] | None = None
        self._analysis = None

    def program_changed(self) -> bool:
        """O executavel foi regravado (ou apagado) depois que a sessao abriu: o gdb, o mapa .asm e os
        enderecos resolvidos sao do build antigo e a sessao tem de ser trocada."""
        return _stamp(self.program) != self.program_stamp

    # ------------------------------------------------------------ eventos
    def _listen(self, rec: Record) -> None:
        if rec.kind == "notify" and rec.cls == "library-loaded":
            ranges = []
            for r in rec.data.get("ranges", []) or []:
                a, b = _int(r.get("from")), _int(r.get("to"))
                if a is not None and b is not None:
                    ranges.append((a, b))
            self.libraries.append(Library(rec.data.get("target-name") or rec.data.get("id", "?"), ranges))
        elif rec.kind == "target":
            self.stdout.append(rec.text)
        elif rec.kind == "exec" and rec.cls == "running":
            self.state = "running"
        elif rec.kind == "notify" and rec.cls == "thread-group-started":
            self.pid = _int(rec.data.get("pid"))
        cb = self.on_event
        if cb is not None:
            cb(rec)

    def _stop_from(self, rec: Record | None) -> Stop:
        if rec is None:
            return Stop("timeout")
        if rec.kind == "exit":
            self.state = "exited"
            return Stop("gdb-exited")
        d = rec.data
        frame = d.get("frame", {}) or {}
        st = Stop(d.get("reason", "unknown"), d.get("signal-name"), d.get("signal-meaning"), _int(frame.get("addr")),
                  frame.get("func"), _exit_code(d.get("exit-code", "0")) if str(d.get("reason", "")).startswith("exited") else None,
                  d.get("bkptno"), d)
        self.state = "exited" if st.exited else "stopped"
        self.last_stop = st
        return st

    def wait_stop(self, timeout: float | None = 60.0) -> Stop:
        rec = self.mi.wait_event(lambda r: r.kind == "exec" and r.cls == "stopped", timeout)
        return self._stop_from(rec)

    # ------------------------------------------------------------ execucao
    def start(self, timeout: float = 60.0) -> Stop:
        """Executa ate main (ou primeira instrucao), resolve o mapa .asm e arma breakpoints pendentes."""
        try:
            self.mi.command("-exec-run --start")
        except MIError:
            self.mi.command("-interpreter-exec console starti")
        st = self.wait_stop(timeout)
        if st.exited:
            return st
        self._hold_console()
        self._resolve_map()
        for f, n in self.pending_asm_breaks:
            self._asm_break(f, n)
        self.pending_asm_breaks.clear()
        return st

    def run(self, timeout: float = 120.0) -> Stop:
        st = self.start(timeout)
        if st.exited or st.crashed:
            return st
        return self.breakpoint_stop(st) or self.cont(timeout)

    def breakpoint_stop(self, st: Stop) -> Stop | None:
        """Depois do start: se ha breakpoint do usuario no pc onde parou, a parada conta como nele.

        Ao continuar, o gdb passa por cima do breakpoint no pc atual, entao um breakpoint na 1a
        instrucao de um main em asm (onde o start para) seria perdido."""
        num = self._breakpoint_at(st.addr)
        if num is None:
            return None
        data = {**st.raw, "reason": "breakpoint-hit", "bkptno": num}
        hit = Stop("breakpoint-hit", None, None, st.addr, st.func, None, num, data)
        self.last_stop = hit
        return hit

    def _breakpoint_at(self, addr: int | None) -> str | None:
        """Numero de um breakpoint do usuario (nao temporario, habilitado) exatamente em addr."""
        if addr is None:
            return None
        rec = self.mi.command("-break-list")
        body = (rec.data.get("BreakpointTable") or {}).get("body") or []
        for item in body:
            b = item.get("bkpt", item) if isinstance(item, dict) else item[1] if isinstance(item, (list, tuple)) else {}
            if not isinstance(b, dict) or b.get("disp") == "del" or b.get("enabled") == "n":
                continue
            locs = [b] + [x for x in (b.get("locations") or []) if isinstance(x, dict)]
            if any(_int(x.get("addr")) == addr for x in locs):
                return str(b.get("number"))
        return None

    def _exec(self, cmd: str, timeout: float | None) -> Stop:
        self.mi.command(cmd)
        return self.wait_stop(timeout)

    def cont(self, timeout: float | None = 120.0) -> Stop:
        return self._exec("-exec-continue", timeout)

    def step(self, timeout: float = 30.0) -> Stop:
        return self._exec("-exec-step", timeout)

    def next(self, timeout: float = 30.0) -> Stop:
        return self._exec("-exec-next", timeout)

    def stepi(self, timeout: float = 30.0) -> Stop:
        return self._exec("-exec-step-instruction", timeout)

    def nexti(self, timeout: float = 30.0) -> Stop:
        return self._exec("-exec-next-instruction", timeout)

    def finish(self, timeout: float = 60.0) -> Stop:
        return self._exec("-exec-finish", timeout)

    def interrupt(self) -> None:
        self.mi.command("-exec-interrupt")

    def terminate_inferior(self) -> bool:
        """Encerra o processo do programa pelo sistema (sem passar pelo gdb, que pode estar ocupado)."""
        if self.pid is None:
            return False
        try:
            os.kill(self.pid, signal.SIGTERM)  # no Windows: TerminateProcess
            return True
        except OSError:
            return False

    def kill(self) -> None:
        try:
            self.mi.command("-interpreter-exec console kill")
        except MIError:
            pass
        self.state = "exited"

    def _hold_console(self) -> None:
        """Parado no main: liga o console_host ao console do programa antes de ele rodar. Assim o
        console nao fecha quando o programa sai: mostra o codigo de saida e espera uma tecla."""
        if not self.new_console or self.pid is None or self.console_holder is not None:
            return
        import subprocess
        import sys

        host = Path(__file__).resolve().parents[1] / "console_host.py"
        try:
            # Python base (no venv o python.exe e um redirecionador que roda o de verdade como filho)
            py = getattr(sys, "_base_executable", None) or sys.executable
            p = subprocess.Popen([py, str(host), "attach", str(self.pid)], stdin=subprocess.DEVNULL,
                                 stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                                 creationflags=getattr(subprocess, "DETACHED_PROCESS", 0))
        except OSError:
            return
        if (p.stdout.readline() if p.stdout else "").strip() == "ready":
            self.console_holder = p
        else:
            p.kill()

    def close(self) -> None:
        h, self.console_holder = self.console_holder, None
        if h is not None and h.poll() is None:
            h.kill()                        # Parar/Reiniciar: o console antigo fecha junto
        self.mi.close()

    # ------------------------------------------------------------ simbolos e mapa
    def symbol_address(self, name: str) -> int | None:
        try:
            rec = self.mi.command("-data-evaluate-expression " + mi_quote(f"(unsigned long long)&'{name}'"), timeout=10)
        except MIError:
            return None
        return _int(rec.data.get("value"))

    def _resolve_map(self) -> None:
        if self.srcmap is not None:
            self.srcmap.resolve(self.symbol_address)
            self.srcmap.verify(self.read_memory)

    def asm_line(self, addr: int) -> CodeLine | None:
        return self.srcmap.lookup(addr) if self.srcmap is not None else None

    # ------------------------------------------------------------ breakpoints
    def break_insert(self, location: str, temporary: bool = False, condition: str | None = None) -> str:
        """location: funcao, arquivo:linha (C ou .asm), *endereco. Devolve o numero."""
        m = re.match(r"^(.*\.(?:asm|nasm|inc|s)):(\d+)$", location, re.I)
        if m and self.srcmap is not None:
            f, n = Path(m.group(1)), int(m.group(2))
            if not f.is_absolute() and self.config is not None:
                f = self.config.root / f
            if self.state == "idle":
                self.pending_asm_breaks.append((f, n))
                return "pendente"
            return self._asm_break(f, n, temporary, condition)
        opts = ("-t " if temporary else "") + (f"-c {mi_quote(condition)} " if condition else "")
        rec = self.mi.command(f"-break-insert {opts}{mi_quote(location)}")
        return str(rec.data.get("bkpt", {}).get("number", "?"))

    def _asm_break(self, f: Path, n: int, temporary: bool = False, condition: str | None = None) -> str:
        assert self.srcmap is not None
        addrs = self.srcmap.addresses_for(f, n)
        if not addrs:
            if self.srcmap.mismatched_line(f, n):
                raise MIError(f"{f.name}:{n}: o executavel nao corresponde ao fonte (alterado depois do build?); "
                              "recompile para usar breakpoints neste trecho")
            raise MIError(f"nenhuma instrucao em {f.name}:{n}")
        nums = []
        for a in addrs:
            opts = ("-t " if temporary else "") + (f"-c {mi_quote(condition)} " if condition else "")
            rec = self.mi.command(f"-break-insert {opts}*{a:#x}")
            nums.append(str(rec.data.get("bkpt", {}).get("number", "?")))
        return ",".join(nums)

    def break_delete(self, number: str) -> None:
        self.mi.command(f"-break-delete {number.replace(',', ' ')}")

    def watch(self, expr: str, kind: str = "write") -> str:
        flag = {"write": "", "read": "-r ", "access": "-a "}[kind]
        rec = self.mi.command(f"-break-watch {flag}{mi_quote(expr)}")
        wp = rec.data.get("wpt") or rec.data.get("hw-rwpt") or rec.data.get("hw-awpt") or {}
        return str(wp.get("number", "?"))

    # ------------------------------------------------------------ estado
    def registers(self) -> dict[str, int]:
        if self.reg_names is None:
            rec = self.mi.command("-data-list-register-names")
            self.reg_names = list(rec.data.get("register-names", []))
        rec = self.mi.command("-data-list-register-values --skip-unavailable x")
        out: dict[str, int] = {}
        for item in rec.data.get("register-values", []):
            k = int(item["number"])
            if k < len(self.reg_names) and self.reg_names[k]:
                v = _int(item.get("value"))
                if v is not None:
                    out[self.reg_names[k]] = v
        return out

    def xmm(self, n: int) -> list[float] | None:
        try:
            rec = self.mi.command("-data-evaluate-expression " + mi_quote(f"$xmm{n}.v4_float"))
        except MIError:
            return None
        nums = re.findall(r"-?[\d.]+(?:e[-+]?\d+)?|nan|inf", rec.data.get("value", ""))
        try:
            return [float(x) for x in nums][:4]
        except ValueError:
            return None

    def read_memory(self, addr: int, size: int) -> bytes | None:
        try:
            rec = self.mi.command(f"-data-read-memory-bytes {addr:#x} {size}")
        except MIError:
            return None
        mem = rec.data.get("memory", [])
        if not mem:
            return None
        blob = mem[0]
        return bytes.fromhex(blob.get("contents", ""))

    def evaluate(self, expr: str) -> str:
        return self.mi.command("-data-evaluate-expression " + mi_quote(expr)).data.get("value", "")

    def backtrace(self, limit: int = 64) -> list[Frame]:
        rec = self.mi.command(f"-stack-list-frames 0 {limit - 1}")
        frames = []
        stack = rec.data.get("stack", [])
        for item in stack:
            fr = item.get("frame", item) if isinstance(item, dict) else {}
            addr = _int(fr.get("addr")) or 0
            f = Frame(int(fr.get("level", len(frames))), addr, fr.get("func"), fr.get("fullname") or fr.get("file"),
                      _int(fr.get("line")))
            # para frames acima do 0 o endereco e o de retorno; a linha e a do call
            f.asm = self.asm_line(addr if f.level == 0 else addr - 1)
            frames.append(f)
        return frames

    def disassemble(self, start: int, end: int) -> list[tuple[int, str]]:
        rec = self.mi.command(f"-data-disassemble -s {start:#x} -e {end:#x} -- 0")
        out = []
        for ins in rec.data.get("asm_insns", []):
            out.append((_int(ins.get("address")) or 0, ins.get("inst", "")))
        return out

    def instruction_at(self, addr: int) -> str | None:
        insns = self.disassemble(addr, addr + 16)
        return insns[0][1] if insns else None

    def library_of(self, addr: int) -> Library | None:
        for lib in self.libraries:
            if lib.contains(addr):
                return lib
        return None

    # ------------------------------------------------------------ analise estatica junto
    def analysis(self):
        """(Program, StackAnalysis, achados) do projeto, calculados uma vez."""
        if self._analysis is None and self.tables is not None and self.config is not None:
            from asmdbg import api
            from asmdbg.analysis.program import Program
            from asmdbg.analysis.stack import stack_model

            prog = Program(self.config, self.tables)
            sm = stack_model(prog)
            try:
                findings = api.check(self.config)
            except Exception:  # noqa: BLE001 - depurar continua mesmo se a analise falhar
                findings = []
            self._analysis = (prog, sm, findings)
        return self._analysis

    def symbol_at(self, addr: int) -> tuple[str | None, str | None, int | None]:
        """(funcao, arquivo, linha) de um endereco segundo o gdb."""
        func = file = None
        line = None
        try:
            out = self.mi.console_command(f"info symbol {addr:#x}")
            m = re.match(r"\s*(\S+)(?: \+ \d+)? in section", out)
            if m:
                func = m.group(1)
            out = self.mi.console_command(f"info line *{addr:#x}")
            m = re.search(r'Line (\d+) of "([^"]+)"', out)
            if m:
                line, file = int(m.group(1)), m.group(2)
        except MIError:
            pass
        return func, file, line

    def full_backtrace(self, limit: int = 64) -> list[Frame]:
        """Backtrace que atravessa funcoes asm sem informacao de unwind: a profundidade de
        pilha de cada instrucao (analise da F2) diz onde esta o endereco de retorno."""
        frames = self.backtrace(limit)
        an = self.analysis()
        if an is None:
            return frames
        prog, sm, _ = an
        k = next((i for i, f in enumerate(frames) if f.asm is not None), None)
        if k is None:
            return frames
        out = frames[: k + 1]
        try:
            self.mi.command(f"-stack-select-frame {k}")
            sp = _int(self.evaluate("$sp"))
        except MIError:
            sp = None
        finally:
            try:
                self.mi.command("-stack-select-frame 0")
            except MIError:
                pass
        cur = out[-1]
        if cur.asm is not None:
            owner = prog.owner(cur.asm.unit, cur.asm.stmt)
            if owner is not None:
                cur.func = owner.name
        while sp is not None and cur.asm is not None and len(out) < limit:
            d = sm.depth.get((cur.asm.unit, cur.asm.stmt))
            if d is None:
                break
            raw = self.read_memory(sp + d, 8)
            if not raw or len(raw) < 8:
                break
            ret = int.from_bytes(raw, "little")
            sp = sp + d + 8
            asm = self.asm_line(ret - 1)
            if asm is not None:
                owner = prog.owner(asm.unit, asm.stmt)
                fr = Frame(len(out), ret, owner.name if owner else None, None, None, asm)
            else:
                func, file, line = self.symbol_at(ret)
                fr = Frame(len(out), ret, func, file, line, None)
            out.append(fr)
            cur = fr
        return out

    # ------------------------------------------------------------ passos por linha .asm
    def _pc(self) -> int | None:
        try:
            return _int(self.evaluate("$pc"))
        except MIError:
            return None

    def step_line(self, into: bool, max_steps: int = 20000, timeout: float = 60.0) -> Stop:
        """step/next em linhas .asm (sem informacao de linha no gdb): instrucao a instrucao
        ate a linha do fonte mudar. Fora do mapa .asm usa o step/next do gdb."""
        pc = self._pc()
        cur = self.asm_line(pc) if pc is not None else None
        if cur is None:
            return self.step(timeout) if into else self.next(timeout)
        site = cur.site
        st = Stop("end-stepping-range")
        for _ in range(max_steps):
            st = self.stepi(timeout) if into else self.nexti(timeout)
            if st.reason not in ("end-stepping-range",):
                return st
            pc = st.addr if st.addr is not None else self._pc()
            line = self.asm_line(pc) if pc is not None else None
            if line is None:
                if into:
                    return st  # entrou em codigo sem mapa (C, biblioteca): para aqui
                continue
            if line.site != site:
                return st
        return st

    def finish_asm(self, timeout: float = 120.0) -> Stop:
        """'Sair da funcao' em asm: o endereco de retorno sai da profundidade de pilha (F2)."""
        pc = self._pc()
        cur = self.asm_line(pc) if pc is not None else None
        an = self.analysis()
        if cur is None or an is None:
            return self.finish(timeout)
        _prog, sm, _ = an
        d = sm.depth.get((cur.unit, cur.stmt))
        sp = _int(self.evaluate("$sp"))
        if d is None or sp is None:
            return self.finish(timeout)
        raw = self.read_memory(sp + d, 8)
        if not raw:
            return self.finish(timeout)
        ret = int.from_bytes(raw, "little")
        self.mi.command(f"-break-insert -t *{ret:#x}")
        return self.cont(timeout)
