"""Sessao de depuracao de um .COM ou .EXE no emulador, com a interface que o servidor usa da sessao do gdb.

Enderecos sao lineares (CS*16 + IP), os mesmos do mapa .asm e dos breakpoints. As paradas usam
o ``Stop`` do gdb com os mesmos motivos (breakpoint-hit, end-stepping-range, exited*,
signal-received), para o servidor e a UI tratarem igual:

    falta de CPU/DOS  -> signal-received SIGFPE (divisao) ou SIGILL (o resto), crashed
    int3              -> signal-received SIGTRAP
    Pausar            -> signal-received SIGINT
    watchpoint        -> watchpoint-trigger (raw["watch"]: o que mudou e quem escreveu)
    breakpoint em INT -> breakpoint-hit (raw["intbreak"])

X4: o historico (diario de desfazer da maquina) fica ligado durante a depuracao: voltar uma
instrucao, uma linha ou ate o breakpoint/escritor anterior.
"""

from __future__ import annotations

import re
import threading
from pathlib import Path

from asmdbg.config import ProjectConfig
from asmdbg.dos.cpu import CS, SP, SS
from asmdbg.dos.disasm import Insn, decode
from asmdbg.dos.machine import PSP_SEG, Machine, RunStop
from asmdbg.gdb.session import Frame, Stop

REGISTERS = ("ax", "bx", "cx", "dx", "si", "di", "bp", "sp", "cs", "ds", "es", "ss", "ip", "flags")
# X8: depois que o programa usa 32 bits (66h/67h) ou FS/GS, o painel mostra os registradores do 386
REGISTERS32 = ("eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp", "cs", "ds", "es", "ss", "fs", "gs", "ip", "flags")
_FPE = {"divide", "overflow"}


class DosError(ValueError):
    pass


class DosSession:
    kind = "dos"

    def __init__(self, program: Path, args: list[str] | None = None, cwd: Path | None = None,
                 config: ProjectConfig | None = None, timer: bool = True):
        self.program = Path(program).resolve()
        if not self.program.is_file():
            raise DosError(f"{self.program.name} nao existe: compile o projeto primeiro")
        self.cwd = Path(cwd).resolve() if cwd else self.program.parent
        self.args = " ".join(args or [])
        self.config = config
        self.timer = timer
        self.speed: int | None = None     # X6: % da velocidade de referencia (None = maxima)
        self.machine: Machine | None = None
        self.state = "idle"
        self.last_stop: Stop | None = None
        self.last_fault: RunStop | None = None
        self.pid: int | None = None
        self.libraries: list = []
        self.stdout: list[str] = []
        self.on_event = None          # fn(dict) -> evento para a UI (output, running, input)
        self.srcmap = None
        self.tables = None
        if config is not None:
            from asmdbg.dos.srcmap import dos_source_map

            self.srcmap, self.tables = dos_source_map(config)
        self._bps: dict[str, list[int]] = {}
        self._watches: dict[int, dict] = {}       # id -> {start, size, kind, expr}
        self._int_breaks: dict[int, tuple[int, int | None]] = {}
        self._next_watch = 1
        self._pending: list[tuple[str, Path, int]] = []
        self._next_bp = 1
        self._out: list[str] = []
        self._out_lock = threading.Lock()
        self._flusher: threading.Thread | None = None

    # ------------------------------------------------------------ eventos e saida
    def _event(self, ev: dict) -> None:
        cb = self.on_event
        if cb is not None:
            cb(ev)

    def _on_output(self, ch: str) -> None:
        with self._out_lock:
            self._out.append(ch)
            n = len(self._out)
        if ch == "\n" or n >= 512:
            self.flush_output()

    def flush_output(self) -> None:
        with self._out_lock:
            text = "".join(self._out)
            self._out.clear()
        if text:
            self.stdout.append(text)
            self._event({"event": "output", "text": text})

    def _on_wait_input(self, waiting: bool) -> None:
        self.flush_output()
        self._event({"event": "dos_input", "waiting": waiting})

    def _flush_loop(self) -> None:
        while self.state == "running":
            threading.Event().wait(0.1)
            self.flush_output()

    # ------------------------------------------------------------ execucao
    def start(self, timeout: float | None = None) -> Stop:
        m = Machine(self.cwd, timer=self.timer, blocking_input=True)
        m.load_program_file(self.program, self.args)
        m.on_output = self._on_output
        m.on_wait_input = self._on_wait_input
        m.on_speaker = lambda f: self._event({"event": "dos_speaker", "freq": f})
        m.set_speed(self.speed)
        self.machine = m
        m.enable_history()
        self._sync_watches()
        self.state = "stopped"
        for bid, f, n in self._pending:
            self._bps[bid] = self._addresses(f, n)
        self._pending.clear()
        self._sync_bps()
        st = Stop("breakpoint-hit", None, None, m.pc(), "start", None, None, {"reason": "breakpoint-hit"})
        self.last_stop = st
        return st

    def _run(self, **kw) -> Stop:
        m = self._machine()
        if self.state == "exited":
            raise DosError("o programa terminou; use Executar para reiniciar")
        self.state = "running"
        self._event({"event": "running"})
        self._flusher = threading.Thread(target=self._flush_loop, daemon=True)
        self._flusher.start()
        if m.speaker_freq():
            self._event({"event": "dos_speaker", "freq": m.speaker_freq()})
        try:
            rs = m.run(**kw)
        finally:
            self.state = "stopped"
            self.flush_output()
            if m.speaker_freq():
                self._event({"event": "dos_speaker", "freq": 0})    # parado: o alto-falante fica mudo
        return self._stop_from(rs)

    def _stop_from(self, rs: RunStop) -> Stop:
        m = self._machine()
        pc = m.pc()
        func = self.srcmap.symbol_at(pc) if self.srcmap is not None else None
        self.last_fault = None
        if rs.reason == "exited":
            self.state = "exited"
            st = Stop("exited-normally" if not rs.code else "exited", None, rs.message, None, None, rs.code, None,
                      {"reason": "exited"})
        elif rs.reason == "breakpoint":
            st = Stop("breakpoint-hit", None, None, pc, func, None, self._bp_at(pc), {"reason": "breakpoint-hit"})
        elif rs.reason == "step":
            st = Stop("end-stepping-range", None, None, pc, func)
        elif rs.reason == "fault":
            self.last_fault = rs
            sig = "SIGFPE" if rs.kind in _FPE else "SIGILL"
            st = Stop("signal-received", sig, rs.message, pc, func, None, None, {"dos_fault": rs.kind})
        elif rs.reason == "watch":
            info = self._watch_info(m.watch_hit)
            st = Stop("watchpoint-trigger", None, info["text"], pc, func, None, None,
                      {"reason": "watchpoint-trigger", "watch": info})
        elif rs.reason == "intbreak":
            n, ah = m.int_hit
            what = f"INT {n:02X}h" + (f" com AH={ah:02X}h" if ah is not None else f" (AH={m.cpu.r[0] >> 8:02X}h)")
            st = Stop("breakpoint-hit", None, what, pc, func, None, None,
                      {"reason": "breakpoint-hit", "intbreak": {"int": n, "ah": ah, "text": what}})
        elif rs.reason == "int3":
            st = Stop("signal-received", "SIGTRAP", "int3 (ponto de parada no codigo)", pc, func)
        else:                                   # interrupted / input
            st = Stop("signal-received", "SIGINT", "pausado", pc, func)
        self.last_stop = st
        return st

    def cont(self, timeout: float | None = None) -> Stop:
        return self._run()

    def stepi(self, timeout: float | None = None) -> Stop:
        return self._run(limit=1)

    def nexti(self, timeout: float | None = None) -> Stop:
        """Um passo; call/int/loop de string executam inteiros (volta na instrucao seguinte)."""
        m = self._machine()
        ins = self.insn_at(m.pc())
        if ins.kind not in ("call", "int"):
            return self.stepi()
        cpu = m.cpu
        cs, nxt = cpu.s[CS], (cpu.ip + ins.size) & 0xFFFF
        sp0 = cpu.r[SP]
        return self._run(until=lambda: cpu.ip == nxt and cpu.s[CS] == cs and cpu.r[SP] >= sp0)

    def finish(self, timeout: float | None = None) -> Stop:
        return self.finish_asm(timeout)

    def finish_asm(self, timeout: float | None = None) -> Stop:
        """Sair da funcao: roda ate um ret/retf/iret que deixe o SP acima do de agora."""
        cpu = self._machine().cpu
        sp0 = cpu.r[SP]
        rets = (0xC3, 0xC2, 0xCB, 0xCA, 0xCF)
        return self._run(until=lambda: cpu.last_op in rets and cpu.r[SP] > sp0)

    def step(self, timeout: float | None = None) -> Stop:
        return self.stepi()

    def next(self, timeout: float | None = None) -> Stop:
        return self.nexti()

    def step_line(self, into: bool, max_steps: int = 20000, timeout: float | None = None) -> Stop:
        """step/next por linha do .asm: instrucao a instrucao ate a linha mudar."""
        m = self._machine()
        cur = self.asm_line(m.pc())
        if cur is None:
            return self.stepi() if into else self.nexti()
        site = cur.site
        st = Stop("end-stepping-range")
        for _ in range(max_steps):
            st = self.stepi() if into else self.nexti()
            if st.reason != "end-stepping-range":
                return st
            line = self.asm_line(m.pc())
            if line is None or line.site != site:
                return st
        return st

    def breakpoint_stop(self, st: Stop) -> Stop | None:
        bid = self._bp_at(st.addr)
        if bid is None:
            return None
        hit = Stop("breakpoint-hit", None, None, st.addr, st.func, None, bid, {"reason": "breakpoint-hit"})
        self.last_stop = hit
        return hit

    def interrupt(self) -> None:
        if self.machine is not None:
            self.machine.interrupt()

    def terminate_inferior(self) -> bool:
        self.interrupt()
        return True

    def kill(self) -> None:
        self.interrupt()
        self.state = "exited"

    def close(self) -> None:
        self.interrupt()
        if self.machine is not None:
            self.machine._close_files()
        self.state = "exited"

    def feed_keys(self, text: str = "", key: str | None = None) -> None:
        from asmdbg.dos.machine import SPECIAL_KEYS

        m = self._machine()
        if key:
            k = SPECIAL_KEYS.get(key.lower())
            if k is None:
                raise DosError(f"tecla desconhecida: {key}")
            m.feed_key(*k)
        if text:
            m.feed_text(text)

    def key_event(self, scan: int, down: bool, extended: bool = False) -> None:
        """Tecla de hardware (X6): porta 60h + INT 9 (make ao apertar, break ao soltar)."""
        self._machine().key_event(scan, down, extended)

    def set_speed(self, pct: int | None) -> None:
        self.speed = None if pct is None else int(pct)
        if self.machine is not None:
            self.machine.set_speed(self.speed)

    # ------------------------------------------------------------ breakpoints
    def _addresses(self, f: Path, n: int) -> list[int]:
        if self.srcmap is None:
            raise DosError("sem mapa do fonte")
        addrs = self.srcmap.addresses_for(f, n)
        if not addrs:
            raise DosError(f"nenhuma instrucao em {f.name}:{n}")
        return addrs

    def _sync_bps(self) -> None:
        if self.machine is not None:
            self.machine.breakpoints = {a for addrs in self._bps.values() for a in addrs}

    def break_insert(self, location: str, temporary: bool = False, condition: str | None = None) -> str:
        m = re.match(r"^(.*):(\d+)$", location)
        if m:
            f, n = Path(m.group(1)), int(m.group(2))
            if not f.is_absolute() and self.config is not None:
                f = self.config.root / f
            addrs = self._addresses(f.resolve(), n)
        elif location.startswith("*"):
            addrs = [int(location[1:], 0)]
        else:
            a = self.symbol_address(location)
            if a is None:
                raise DosError(f"simbolo {location} nao encontrado")
            addrs = [a]
        bid = str(self._next_bp)
        self._next_bp += 1
        self._bps[bid] = addrs
        self._sync_bps()
        return bid

    def break_delete(self, number: str) -> None:
        for n in number.split(","):
            self._bps.pop(n.strip(), None)
        self._sync_bps()

    def _bp_at(self, addr: int | None) -> str | None:
        for bid, addrs in self._bps.items():
            if addr in addrs:
                return bid
        return None

    # ------------------------------------------------------------ watchpoints e breakpoints de INT (X4)
    def _parse_location(self, text: str) -> int:
        """Simbolo, numero (endereco linear) ou SSSS:OOOO em hexa."""
        t = text.strip()
        m = re.fullmatch(r"([0-9a-fA-F]{1,4})h?:([0-9a-fA-F]{1,4})h?", t)
        if m:
            return ((int(m.group(1), 16) << 4) + int(m.group(2), 16)) & 0xFFFFF
        a = self.symbol_address(t)
        if a is not None:
            return a
        try:
            return int(t[:-1], 16) if t.lower().endswith("h") else int(t, 0)
        except ValueError:
            raise DosError(f"{text}: use um simbolo, um endereco (0xB8000) ou SSSS:OOOO") from None

    def _symbol_size(self, name: str) -> int | None:
        for t in self.tables or []:
            sym = t.symbols.get(name.strip())
            if sym is not None and getattr(sym, "size", None):
                return int(sym.size)
        return None

    def watch(self, expr: str, kind: str = "write") -> str:
        """Watchpoint: ``expr`` = local[,tamanho]; kind write | read | access. Devolve o numero."""
        loc, _, size_txt = expr.partition(",")
        start = self._parse_location(loc)
        if size_txt.strip():
            try:
                size = int(size_txt.strip(), 0)
            except ValueError:
                raise DosError(f"tamanho invalido: {size_txt}") from None
        else:
            size = self._symbol_size(loc) or 2
        if not 1 <= size <= 0x10000:
            raise DosError("o tamanho do watchpoint vai de 1 a 65536 bytes")
        flag = {"write": "w", "read": "r", "access": "rw", "rw": "rw"}.get(kind)
        if flag is None:
            raise DosError(f"tipo de watchpoint desconhecido: {kind}")
        wid = self._next_watch
        self._next_watch += 1
        self._watches[wid] = {"id": wid, "start": start, "size": size, "kind": kind, "expr": loc.strip()}
        self._sync_watches()
        return str(wid)

    def watch_delete(self, wid: str | int) -> None:
        self._watches.pop(int(wid), None)
        self._sync_watches()

    def watch_list(self) -> list[dict]:
        return [w | {"seg_off": self._seg_off(w["start"])} for w in self._watches.values()]

    def _sync_watches(self) -> None:
        if self.machine is not None:
            self.machine.set_watches({w["id"]: (w["start"], w["size"], {"write": "w", "read": "r"}.get(w["kind"], "rw"))
                                      for w in self._watches.values()})
            self.machine.int_breaks = list(self._int_breaks.values())

    def int_break(self, n: int, ah: int | None = None) -> str:
        if not 0 <= n <= 0xFF or (ah is not None and not 0 <= ah <= 0xFF):
            raise DosError("INT e AH vao de 00h a FFh")
        bid = self._next_watch
        self._next_watch += 1
        self._int_breaks[bid] = (n, ah)
        self._sync_watches()
        return str(bid)

    def int_break_delete(self, bid: str | int) -> None:
        self._int_breaks.pop(int(bid), None)
        self._sync_watches()

    def int_break_list(self) -> list[dict]:
        return [{"id": b, "int": n, "ah": ah} for b, (n, ah) in self._int_breaks.items()]

    def _seg_off(self, lin: int) -> str:
        if self.machine is not None:
            cs = self.machine.cpu.s[CS]
            if 0 <= lin - (cs << 4) < 0x10000:
                return f"{cs:04X}:{lin - (cs << 4):04X}"
        return f"{lin >> 4:04X}:{lin & 0xF:04X}"

    def _where(self, cs: int, ip: int) -> str:
        cl = self.asm_line(((cs << 4) + ip) & 0xFFFFF)
        return f"{cl.site.file.name}:{cl.site.line}" if cl else f"{cs:04X}:{ip:04X}"

    def _watch_info(self, hit: dict) -> dict:
        m = self._machine()
        w = self._watches.get(hit["id"], {"expr": "?", "start": hit["addr"], "size": len(hit["old"]), "kind": "write"})
        new = m.read(w["start"], w["size"])
        old = hit["old"]
        writer = m.recent(1)
        by = self._where(*writer[-1]) if writer else "?"
        ins = ""
        if writer:
            cs, ip = writer[-1]
            lin = ((cs << 4) + ip) & 0xFFFFF
            cl = self.asm_line(lin)
            if cl is not None:
                ins = cl.text.split(";")[0].strip()      # o texto do fonte, com os nomes
            else:
                try:
                    ins = self.insn_at(lin).text
                except Exception:  # noqa: BLE001
                    ins = ""

        def fmt(b: bytes) -> str:
            if len(b) in (1, 2, 4):
                return f"{int.from_bytes(b, 'little'):0{len(b) * 2}X}h"
            return b[:16].hex(" ") + (" ..." if len(b) > 16 else "")

        verb = "leu" if hit["access"] == "r" else "escreveu"
        text = f"{w['expr']} ({self._seg_off(w['start'])}, {w['size']} bytes): "
        text += f"{fmt(old)} -> {fmt(new)}" if hit["access"] != "r" else f"valor {fmt(new)}"
        text += f"; {verb}: {by}" + (f" ({ins})" if ins else "")
        return {"id": hit["id"], "expr": w["expr"], "addr": hit["addr"], "access": hit["access"],
                "old": old.hex(), "new": new.hex(), "by": by, "instruction": ins, "text": text}

    # ------------------------------------------------------------ voltar no tempo (X4)
    def _back_stop(self, reason: str, meaning: str | None = None, raw: dict | None = None) -> Stop:
        m = self._machine()
        pc = m.pc()
        func = self.srcmap.symbol_at(pc) if self.srcmap is not None else None
        self.last_fault = None
        st = Stop(reason, None, meaning, pc, func, None, self._bp_at(pc) if reason == "breakpoint-hit" else None,
                  {"reason": reason, "reverse": True} | (raw or {}))
        self.last_stop = st
        return st

    def _undo(self) -> None:
        m = self._machine()
        if self.state == "exited":
            raise DosError("o programa terminou; o historico so vale enquanto ele esta parado")
        why = m.undo()
        if why is not None:
            raise DosError(why)

    def reverse_stepi(self) -> Stop:
        self._undo()
        return self._back_stop("end-stepping-range", "voltou uma instrucao")

    def reverse_step_line(self) -> Stop:
        """Volta ao comeco da linha .asm executada antes da atual (como o reverse-step do gdb)."""
        m = self._machine()
        cur = self.asm_line(m.pc())
        site = cur.site if cur else None
        self._undo()
        steps = 1
        while True:
            line = self.asm_line(m.pc())
            if line is not None and line.site != site:
                break
            if m.undo() is not None:
                return self._back_stop("end-stepping-range", f"voltou {steps} instrucoes (fim do historico)")
            steps += 1
        target = line.site
        while m.history:
            cs, ip = m.history[-1][1], m.history[-1][2]
            prev = self.asm_line(((cs << 4) + ip) & 0xFFFFF)
            if prev is None or prev.site != target or m.undo() is not None:
                break
            steps += 1
        return self._back_stop("end-stepping-range", f"voltou {steps} instruc{'ao' if steps == 1 else 'oes'}")

    def reverse_continue(self) -> Stop:
        """Volta ate um breakpoint, ou ate a instrucao que mexeu por ultimo num endereco vigiado
        (parando antes dela executar)."""
        m = self._machine()
        if self.state == "exited":
            raise DosError("o programa terminou; o historico so vale enquanto ele esta parado")
        steps = 0
        while True:
            if not m.history:
                if steps == 0:
                    raise DosError("o historico acabou: nao ha instrucao anterior guardada")
                return self._back_stop("end-stepping-range", f"voltou {steps} instrucoes (inicio do historico)")
            prev = m.history[-1]
            wid = self._watch_hit_by(m.history_writes(1))
            why = m.undo()
            if why is not None:
                if steps == 0:
                    raise DosError(why)
                return self._back_stop("end-stepping-range",
                                       f"voltou {steps} instrucoes (antes disso houve efeito no disco, que nao volta)")
            steps += 1
            if wid is not None:
                w = self._watches.get(wid, {"expr": "?"})
                where = self._where(prev[1], prev[2])
                return self._back_stop("watchpoint-trigger",
                                       f"{w['expr']}: a ultima escrita foi aqui ({where}), antes de executar",
                                       {"watch": {"id": wid, "expr": w["expr"], "by": where, "reverse": True}})
            if m.pc() in m.breakpoints:
                return self._back_stop("breakpoint-hit", f"voltou {steps} instrucoes ate o breakpoint")

    def _watch_hit_by(self, writes: list[tuple[int, object]]) -> int | None:
        """Watchpoint de escrita atingido por uma lista de escritas (linear, valor antigo)."""
        watched = self._machine().watches
        if not watched:
            return None
        for a, old in writes:
            for k in range(1 if isinstance(old, int) else len(old)):
                w = watched.get(a + k)
                if w is not None and "w" in w[1]:
                    return w[0]
        return None

    def history_list(self, limit: int = 200) -> dict:
        m = self._machine()
        items = []
        for cs, ip in m.recent(limit):
            lin = ((cs << 4) + ip) & 0xFFFFF
            try:
                text = self.insn_at(lin).text
            except Exception:  # noqa: BLE001
                text = "?"
            cl = self.asm_line(lin)
            items.append({"addr": lin, "seg_off": f"{cs:04X}:{ip:04X}", "text": text,
                          "file": str(cl.site.file) if cl else None, "line": cl.site.line if cl else None,
                          "src": f"{cl.site.file.name}:{cl.site.line}" if cl else ""})
        h = m.history
        return {"items": items, "size": len(h) if h else 0, "capacity": h.maxlen if h is not None else 0}

    # ------------------------------------------------------------ estado
    def _machine(self) -> Machine:
        if self.machine is None:
            raise DosError("o programa nao esta em execucao")
        return self.machine

    def pc(self) -> int:
        return self._machine().pc()

    def registers(self) -> dict[str, int]:
        return self._machine().registers()

    def register_names(self) -> tuple[str, ...]:
        m = self.machine
        return REGISTERS32 if m is not None and m.cpu.used32 else REGISTERS

    def xmm(self, n: int) -> None:
        return None

    def read_memory(self, addr: int, size: int) -> bytes | None:
        if self.machine is None:
            return None
        return self.machine.read(addr, size)

    def symbol_address(self, name: str) -> int | None:
        return self.srcmap.symbol_address(name) if self.srcmap is not None else None

    def _resolve_map(self) -> None:
        pass

    def asm_line(self, addr: int):
        return self.srcmap.lookup(addr) if self.srcmap is not None else None

    def insn_at(self, addr: int) -> Insn:
        m = self._machine()
        seg = m.cpu.s[CS] if addr >> 4 >= m.cpu.s[CS] and addr - (m.cpu.s[CS] << 4) < 0x10000 else addr >> 4
        base = seg << 4
        return decode(lambda off: m.mem[(base + off) & 0xFFFFF], addr - base)

    def instruction_at(self, addr: int) -> str | None:
        try:
            return self.insn_at(addr).text
        except DosError:
            return None

    def disassemble(self, start: int, end: int) -> list[tuple[int, str]]:
        """Instrucoes de start a end; comeca na primeira linha de codigo conhecida do intervalo
        (decodificar a partir de um endereco qualquer pode cair no meio de uma instrucao)."""
        m = self._machine()
        pc = m.pc()
        a = start
        if self.srcmap is not None:
            starts = [x for x in self.srcmap._addrs if start <= x <= pc]
            if starts:
                a = starts[0]
        out = []
        while a < end and len(out) < 256:
            ins = self.insn_at(a)
            if a < pc < a + ins.size:          # desalinhou: recomeca no pc
                a = pc
                continue
            out.append((a, ins.text))
            a += ins.size
        return out

    def evaluate(self, expr: str) -> str:
        e = expr.strip().lower().lstrip("$")
        regs = self.registers()
        if e in regs:
            return f"{regs[e]:#06x}"
        r8 = {"al": ("ax", 0), "ah": ("ax", 8), "bl": ("bx", 0), "bh": ("bx", 8), "cl": ("cx", 0), "ch": ("cx", 8),
              "dl": ("dx", 0), "dh": ("dx", 8)}
        if e in r8:
            name, sh = r8[e]
            return f"{(regs[name] >> sh) & 0xFF:#04x}"
        if e == "pc":
            return f"{self.pc():#x}"
        a = self.symbol_address(expr.strip())
        if a is not None:
            return f"{a:#x}"
        try:
            return str(int(e, 0))
        except ValueError:
            raise DosError(f"expressao nao suportada na depuracao de DOS: {expr}") from None

    def library_of(self, addr: int):
        return None

    def analysis(self):
        return None

    def full_backtrace(self, limit: int = 64) -> list[Frame]:
        """Pilha de chamadas: frame 0 no pc; os demais sao palavras da pilha que sao endereco de
        retorno de um call do programa (a instrucao antes delas e um call mapeado no .asm)."""
        m = self._machine()
        cpu = m.cpu
        pc = m.pc()
        frames = [self._frame(0, pc, self.asm_line(pc))]
        ss, sp = cpu.s[SS], cpu.r[SP]
        cs_base = cpu.s[CS] << 4
        top = m.stack_top[1] if ss == m.stack_top[0] and m.stack_top[1] else 0x10000
        off = sp
        while off <= top - 2 and off <= 0xFFFC and len(frames) < limit:
            w = cpu.rw(ss, off)
            off += 2
            # call near: so o IP; call far (.EXE com varios segmentos de codigo): IP e CS
            for ret in (cs_base + w, ((cpu.rw(ss, off) << 4) + w) & 0xFFFFF):
                cl = self.asm_line(ret - 1)
                if cl is None or not cl.text.lower().startswith("call") or cl == self.asm_line(ret):
                    continue
                frames.append(self._frame(len(frames), ret, cl))
                if ret != cs_base + w:
                    off += 2
                break
        if off >= 0xFFFE and ss == PSP_SEG and len(frames) < limit and cpu.rw(ss, 0xFFFE) == 0:
            frames.append(Frame(len(frames), PSP_SEG << 4, "DOS (RET volta ao PSP:0000 = INT 20h)", None, None))
        return frames

    def _frame(self, level: int, addr: int, cl) -> Frame:
        func = self.srcmap.symbol_at(addr if level == 0 else addr - 1) if self.srcmap is not None else None
        return Frame(level, addr, func, None, None, cl)

    def backtrace(self, limit: int = 64) -> list[Frame]:
        return self.full_backtrace(limit)

    def stack_words(self, count: int = 24) -> list[dict]:
        """Palavras a partir de SS:SP, com o papel de cada uma (retorno de call, codigo)."""
        m = self._machine()
        cpu = m.cpu
        ss, sp = cpu.s[SS], cpu.r[SP]
        cs_base = cpu.s[CS] << 4
        out = []
        top = m.stack_top[1] if ss == m.stack_top[0] and m.stack_top[1] else 0x10000
        for k in range(count):
            off = sp + 2 * k
            if off > 0xFFFE or off >= top:
                break
            v = cpu.rw(ss, off)
            note = ""
            cl = self.asm_line(cs_base + v - 1)
            if cl is not None and cl.text.lower().startswith("call") and self.asm_line(cs_base + v) != cl:
                note = f"retorno para {cl.site.file.name}:{cl.site.line} ({cl.text})"
            elif ss == PSP_SEG and off == 0xFFFE and v == 0:
                note = "retorno ao DOS (PSP:0000, INT 20h)"
            out.append({"addr": (ss << 4) + off, "seg_off": f"{ss:04X}:{off:04X}", "value": v, "note": note})
        return out

    def explain(self) -> dict:
        st = self.last_stop
        if st is None:
            raise DosError("nada para explicar")
        m = self._machine()
        pc = m.pc()
        cl = self.asm_line(pc)
        where = f"{cl.site.file.name}:{cl.site.line}" if cl else f"{m.cpu.s[CS]:04X}:{m.cpu.ip:04X}"
        ins = self.instruction_at(pc)
        f = self.last_fault
        lines = []
        if f is not None:
            lines.append(f"O programa parou em {where} ({m.cpu.s[CS]:04X}:{m.cpu.ip:04X}): {ins}")
            lines.append(f.message or "")
            hint = _HINTS.get(f.kind)
            if hint:
                lines.append(hint)
            cause = f.kind
        else:
            lines.append(f"Parado em {where}: {ins} ({st.reason}{' ' + st.signal if st.signal else ''})")
            cause = st.reason
        return {"text": "\n".join(x for x in lines if x), "cause": cause, "address": pc, "instruction": ins,
                "findings": []}


_HINTS = {
    "divide": "Antes de DIV/IDIV confira o divisor (zero?) e a parte alta do dividendo: DX (16 bits) ou AH "
              "(8 bits) precisa estar zerada (ou com o sinal estendido por CWD/CBW no IDIV); se o quociente "
              "nao cabe em AX/AL o 8086 tambem gera o INT 0.",
    "invalid": "O processador encontrou bytes que nao formam instrucao: costuma ser um salto/call/ret para "
               "um lugar errado (pilha desequilibrada antes do RET, dados no meio do codigo sem um jmp "
               "por cima, ou o programa caiu no fim do codigo sem terminar com INT 21h/4Ch).",
    "unsupported": "O emulador do asmdbg cobre o 8086/80186. Para instrucoes de 386+ use as equivalentes de "
                   "16 bits.",
    "dos": "A funcao do DOS usada nao e implementada pelo emulador do asmdbg.",
    "bound": "BOUND achou o indice fora dos limites declarados.",
    "overflow": "INTO executado com OF=1.",
}
