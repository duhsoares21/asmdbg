"""Maquina DOS minima para programas .COM: memoria de 1 MiB, PSP, BIOS e DOS em Python.

Layout da memoria:
    0000:0000  tabela de vetores (IVT); cada vetor aponta para um stub em F000:1000+n
    0040:0000  area de dados do BIOS (modo de video, cursor, contador do timer em 0040:006C)
    07F0:0000  ambiente (COMSPEC, PATH, nome do programa)
    0800:0000  PSP do programa; o .COM em 0800:0100, SP = FFFEh com 0000h empilhado
    A000:0000  video do modo 13h (320x200, 256 cores)
    B800:0000  tela de texto 80x25 (caractere + atributo); a "saida" do programa e esta memoria
    F000:1000  stubs das interrupcoes (IRET)

Interrupcao cujo vetor ainda aponta para o stub e tratada em Python dentro da propria
instrucao INT (o passo a passo nao entra no BIOS). Se o programa instalar o proprio tratador
(INT 21h/25h ou escrevendo na IVT) a CPU desvia de verdade; se ele encadear para o vetor
antigo, a execucao chega ao stub e o tratador nativo roda ali.

Execucao: ``run(limit)`` executa ate breakpoint, fim do programa, falha, pedido de parada,
falta de tecla (com ``blocking_input`` falso) ou ``limit`` instrucoes. Pode rodar numa thread:
``interrupt()`` e ``feed_key()`` sao seguros de outra thread.
"""

from __future__ import annotations

import collections
import itertools
import datetime
import threading
import time
from dataclasses import dataclass
from pathlib import Path

from asmdbg.dos.cpu import AX, BP, BX, CF, CS, CX, DI, DS, DX, ES, IF, SI, SP, SS, ZF, Cpu, CpuFault
from asmdbg.dos.romfont import font8x8, font8x16

PSP_SEG = 0x0800
ENV_SEG = 0x07F0
MEM_TOP = 0xA000                 # primeiro paragrafo depois da memoria convencional (640 KiB)
STUB_SEG = 0xF000
STUB_OFF = 0x1000
STUB_LIN = (STUB_SEG << 4) + STUB_OFF
TEXT_SEG = 0xB800
VGA_SEG = 0xA000
BDA = 0x400
PIT_HZ = 1193182                 # entrada do 8253/8254 (PIT)
TICKS_PER_SEC = PIT_HZ / 65536   # ~18,2 Hz
REF_IPS = 400_000                # velocidade 100%: ~um 8086 de 4,77 MHz (media de ~12 ciclos por instrucao)
ROM_FONT_SEG = 0xC000            # fontes na ROM do VGA: 8x16 em C000:0000, 8x8 em C000:1000
HISTORY_DEFAULT = 50_000         # instrucoes que o passo para tras alcanca
# funcoes do INT 21h cujo efeito fora da memoria nao tem volta (disco): o historico para nelas
_IRREVERSIBLE_21 = {0x39: "criar pasta", 0x3A: "remover pasta", 0x3B: "mudar de pasta", 0x3C: "criar arquivo",
                    0x3D: "abrir arquivo", 0x3E: "fechar arquivo", 0x41: "apagar arquivo", 0x56: "renomear arquivo",
                    0x5A: "criar arquivo temporario", 0x5B: "criar arquivo novo"}
_ARITH = 0x08D5                  # CF PF AF ZF SF OF

# scancode das teclas comuns (ascii -> scan) para INT 16h
_SCAN = {0x1B: 0x01, 0x08: 0x0E, 0x09: 0x0F, 0x0D: 0x1C, 0x20: 0x39}
for _i, _c in enumerate("1234567890-="):
    _SCAN[ord(_c)] = 0x02 + _i
for _row, _base in (("qwertyuiop[]", 0x10), ("asdfghjkl;'`", 0x1E), ("zxcvbnm,./", 0x2C)):
    for _i, _c in enumerate(_row):
        _SCAN[ord(_c)] = _base + _i
        _SCAN[ord(_c.upper())] = _base + _i
for _a, _b in zip("!@#$%^&*()_+", "1234567890-="):
    _SCAN[ord(_a)] = _SCAN[ord(_b)]

# teclas especiais: nome -> (ascii, scan)
SPECIAL_KEYS = {"up": (0, 0x48), "down": (0, 0x50), "left": (0, 0x4B), "right": (0, 0x4D), "home": (0, 0x47),
                "end": (0, 0x4F), "pgup": (0, 0x49), "pgdn": (0, 0x51), "ins": (0, 0x52), "del": (0, 0x53),
                "f1": (0, 0x3B), "f2": (0, 0x3C), "f3": (0, 0x3D), "f4": (0, 0x3E), "f5": (0, 0x3F),
                "f6": (0, 0x40), "f7": (0, 0x41), "f8": (0, 0x42), "f9": (0, 0x43), "f10": (0, 0x44),
                "esc": (0x1B, 0x01), "enter": (0x0D, 0x1C), "backspace": (0x08, 0x0E), "tab": (0x09, 0x0F)}

DOS_ERRORS = {1: "funcao invalida", 2: "arquivo nao encontrado", 3: "caminho nao encontrado",
              4: "arquivos abertos demais", 5: "acesso negado", 6: "handle invalido", 8: "memoria insuficiente",
              9: "bloco de memoria invalido", 12: "modo de acesso invalido"}


@dataclass
class RunStop:
    """Por que ``run`` voltou.

    reason: breakpoint | step | exited | fault | int3 | interrupted | input | watch | intbreak
    """
    reason: str
    code: int | None = None          # exited: codigo de saida
    kind: str | None = None          # fault: divide, invalid, unsupported, dos, ...
    message: str | None = None


class _Exit(Exception):
    def __init__(self, code: int, note: str = ""):
        super().__init__(code)
        self.code = code
        self.note = note


class _NeedInput(Exception):
    def __init__(self, interrupted: bool):
        super().__init__("input")
        self.interrupted = interrupted


class _Trap(Exception):
    pass


def default_palette() -> list[tuple[int, int, int]]:
    """Paleta padrao do VGA no modo 13h (valores de 6 bits, 0..63)."""
    ega = [(0, 0, 0), (0, 0, 42), (0, 42, 0), (0, 42, 42), (42, 0, 0), (42, 0, 42), (42, 21, 0), (42, 42, 42),
           (21, 21, 21), (21, 21, 63), (21, 63, 21), (21, 63, 63), (63, 21, 21), (63, 21, 63), (63, 63, 21),
           (63, 63, 63)]
    gray = [0, 5, 8, 11, 14, 17, 20, 24, 28, 32, 36, 40, 45, 50, 56, 63]
    pal = ega + [(g, g, g) for g in gray]
    for hi, lo in ((63, 0), (63, 31), (63, 45), (28, 0), (28, 14), (28, 20), (16, 0), (16, 8), (16, 11)):
        if len(pal) >= 248:
            break
        # 24 tons por anel: azul -> magenta -> vermelho -> amarelo -> verde -> ciano -> azul
        seq = []
        steps = [lo + (hi - lo) * k // 4 for k in range(5)]
        for v in steps[:4]:
            seq.append((v, lo, hi))
        for v in reversed(steps[1:]):
            seq.append((hi, lo, v))
        for v in steps[:4]:
            seq.append((hi, v, lo))
        for v in reversed(steps[1:]):
            seq.append((v, hi, lo))
        for v in steps[:4]:
            seq.append((lo, hi, v))
        for v in reversed(steps[1:]):
            seq.append((lo, v, hi))
        pal += seq[:24]
    pal += [(0, 0, 0)] * (256 - len(pal))
    return pal[:256]

_STATEFUL_PORTS = frozenset((0x3C7, 0x3C8, 0x3C9, 0x3DA, 0x40, 0x41, 0x42, 0x43, 0x61, 0x20, 0x21, 0x60, 0x64))
# teclas de estado do BIOS (0040:0017): scancode -> bit (shift/ctrl/alt enquanto apertadas; os outros alternam)
_KBD_HOLD = {0x36: 0x01, 0x2A: 0x02, 0x1D: 0x04, 0x38: 0x08}
_KBD_TOGGLE = {0x46: 0x10, 0x45: 0x20, 0x3A: 0x40, 0x52: 0x80}


class Machine:
    def __init__(self, cwd: Path | None = None, timer: bool = True, blocking_input: bool = True):
        self.mem = bytearray(0x100000)
        self.cpu = Cpu(self.mem)
        self.cpu.int_hook = self._int_hook
        self.cpu.port_in = self._port_in
        self.cpu.port_out = self._port_out
        self.cwd = Path(cwd).resolve() if cwd else Path.cwd()
        self.timer = timer
        self.blocking_input = blocking_input
        self.breakpoints: set[int] = set()
        self.exited = False
        self.exit_code: int | None = None
        self.exit_note = ""
        self.program_size = 0
        self.is_exe = False
        self._in_stub = False
        self.load_segment = PSP_SEG
        self.stack_top = (PSP_SEG, 0x10000)
        self.output: list[str] = []          # texto que o programa escreveu pelo DOS/BIOS
        self.on_output = None                # fn(texto)
        self.on_wait_input = None            # fn(esperando: bool)
        self.waiting_input = False
        self.keys: collections.deque[tuple[int, int]] = collections.deque()
        self._cond = threading.Condition()
        self._stop = threading.Event()
        self._pending_scan: int | None = None
        self._line: list[int] | None = None  # linha sendo digitada (0Ah, 3Fh no stdin)
        self._stdin_buf = bytearray()
        self._chain: int | None = None
        self.files: dict[int, object] = {}
        self.dta = (PSP_SEG, 0x80)
        self.blocks: dict[int, int] = {}     # segmento -> paragrafos (memoria do DOS)
        self.dac = default_palette()
        self._dac_w = self._dac_r = 0
        self._dac_comp: list[int] = []
        self._dac_rcomp = 0
        self._retrace = 0
        self._pit_flip = 0
        self._pit_latch = 0
        self.last_scan = 0
        self.port61 = 0
        self._ticks = 0                      # IRQ0 entregues desde a ultima programacao do canal 0
        # X6: relogio virtual (para enquanto o programa esta parado; anda mais devagar com velocidade < 100%)
        self.speed: int | None = None        # % da velocidade de referencia (REF_IPS); None = maxima
        self._vbase = 0.0
        self._wall: float | None = None
        self._ips_wall = 0.0
        self._ips_count = 0
        # PIT (8253): recarga, modo e acesso por canal; leitura/escrita em dois bytes; contador travado
        self.pit_reload = [0x10000, 0x10000, 0x10000]
        self.pit_mode = [3, 3, 3]
        self.pit_access = [3, 3, 3]
        self._pit_wlo: list[int | None] = [None, None, None]
        self._pit_rflip = [0, 0, 0]
        self._pit_latched: list[int | None] = [None, None, None]
        self._pit_t0 = [0.0, 0.0, 0.0]
        self._irq0_t0 = 0.0
        # PIC (8259): mascara (porta 21h) e IRQs em atendimento (ate o EOI na porta 20h)
        self.pic_mask = 0
        self._isr = 0
        # teclado de hardware: bytes (make/break, prefixo E0h) esperando o IRQ1; porta 60h com dado novo
        self.hw_keys: collections.deque[int] = collections.deque()
        self._p60_full = False
        self._kbd_e0 = False
        self.on_speaker = None               # fn(frequencia em Hz; 0 = mudo)
        self._speaker = 0
        # depuracao (X4): historico para voltar no tempo, watchpoints e breakpoints de interrupcao
        self.history: collections.deque | None = None
        # historico: entradas (escritas, CS, IP, FLAGS, registradores+segmentos, contador); a lista de
        # escritas tem (linear, antigo), (-1, tecla consumida), (-2, estado do BIOS/DOS), (-3, barreira)
        self._je: list | None = None        # lista de escritas da instrucao em execucao
        self._soft_for: list | None = None
        self.watches: dict[int, tuple[int, str]] = {}          # linear -> (id, "w" | "r" | "rw")
        self.watch_ranges: dict[int, tuple[int, int]] = {}     # id -> (inicio linear, tamanho)
        self.watch_hit: dict | None = None
        self.int_breaks: list[tuple[int, int | None]] = []     # (INT n, AH ou None)
        self.int_hit: tuple[int, int | None] | None = None
        self._init_bios()

    # ------------------------------------------------------------ BIOS
    def _init_bios(self) -> None:
        m = self.mem
        for n in range(256):
            self.cpu.ww(0, n * 4, STUB_OFF + n)
            self.cpu.ww(0, n * 4 + 2, STUB_SEG)
            m[STUB_LIN + n] = 0xCF          # IRET (so para quem ler a memoria do stub)
        f16, f8 = font8x16(), font8x8()
        if f16:
            m[ROM_FONT_SEG << 4:(ROM_FONT_SEG << 4) + len(f16)] = f16
        if f8:
            base = (ROM_FONT_SEG << 4) + 0x1000
            m[base:base + len(f8)] = f8
            self.cpu.ww(0, 0x43 * 4, 0x1000)      # INT 43h: fonte 8x8 (caracteres 00h-7Fh)
            self.cpu.ww(0, 0x43 * 4 + 2, ROM_FONT_SEG)
            self.cpu.ww(0, 0x1F * 4, 0x1400)      # INT 1Fh: fonte 8x8 dos caracteres 80h-FFh
            self.cpu.ww(0, 0x1F * 4 + 2, ROM_FONT_SEG)
        self._wbda16(0x10, 0x0021)         # equipamento: video 80x25 cor, 1 disquete
        self._wbda16(0x13, 640)            # memoria convencional em KiB
        self._set_text_mode(3)

    def _wbda(self, off: int, v: int) -> None:
        self._poke(BDA + off, v & 0xFF)

    def _wbda16(self, off: int, v: int) -> None:
        self._poke(BDA + off, v & 0xFF)
        self._poke(BDA + off + 1, (v >> 8) & 0xFF)

    def _rbda(self, off: int) -> int:
        return self.mem[BDA + off]

    @property
    def video_mode(self) -> int:
        return self._rbda(0x49)

    @property
    def columns(self) -> int:
        return self._rbda(0x4A)

    @property
    def rows(self) -> int:
        return self._rbda(0x84) + 1

    def cursor(self) -> tuple[int, int]:
        """(linha, coluna) do cursor da pagina 0."""
        return self._rbda(0x51), self._rbda(0x50)

    def _set_cursor(self, row: int, col: int) -> None:
        self._wbda(0x50, col)
        self._wbda(0x51, row)

    def _set_text_mode(self, mode: int, clear: bool = True) -> None:
        cols = 40 if mode in (0, 1) else 80
        self._wbda(0x49, mode)
        self._wbda16(0x4A, cols)
        self._wbda(0x84, 24)
        self._wbda16(0x4C, cols * 25 * 2)
        self._wbda(0x62, 0)
        self._wbda16(0x63, 0x3D4)
        self._wbda16(0x60, 0x0607)
        if clear:
            base = TEXT_SEG << 4
            self._poke_block(base, b"\x20\x07" * 0x4000)
        self._set_cursor(0, 0)

    def _set_mode13(self, clear: bool = True) -> None:
        self._wbda(0x49, 0x13)
        self._wbda16(0x4A, 40)
        self._wbda(0x84, 24)
        if clear:
            base = VGA_SEG << 4
            self._poke_block(base, bytes(0x10000))
        self._note_soft()
        self.dac = default_palette()
        self._set_cursor(0, 0)

    def _cell(self, row: int, col: int) -> int:
        return (TEXT_SEG << 4) + (row * self.columns + col) * 2

    def _gfx_char(self, row: int, col: int, c: int, color: int) -> None:
        """Caractere 8x8 da ROM no modo 13h (cor do primeiro plano, fundo 0), como o BIOS do VGA."""
        f = font8x8()
        if not f or row >= 25 or col >= 40:
            return
        base = (VGA_SEG << 4) + row * 8 * 320 + col * 8
        color &= 0xFF
        for y in range(8):
            bits = f[c * 8 + y]
            self._poke_block(base + y * 320, bytes(color if bits & (0x80 >> x) else 0 for x in range(8)))

    def _scroll_gfx(self, lines: int, color: int, top: int, left: int, bottom: int, right: int, up: bool) -> None:
        bottom, right = min(bottom, 24), min(right, 39)
        if top > bottom or left > right:
            return
        height = bottom - top + 1
        if lines == 0 or lines > height:
            lines = height
        base = VGA_SEG << 4
        x0, width = left * 8, (right - left + 1) * 8
        m = self.mem
        ys = range(top * 8, (bottom + 1) * 8)
        for y in (ys if up else reversed(ys)):
            src = y + lines * 8 if up else y - lines * 8
            dst = base + y * 320 + x0
            if top * 8 <= src < (bottom + 1) * 8:
                s0 = base + src * 320 + x0
                self._poke_block(dst, bytes(m[s0:s0 + width]))
            else:
                self._poke_block(dst, bytes((color & 0xFF,)) * width)

    def _scroll(self, lines: int, attr: int, top: int, left: int, bottom: int, right: int, up: bool = True) -> None:
        if self.video_mode == 0x13:
            self._scroll_gfx(lines, attr, top, left, bottom, right, up)
            return
        if self.video_mode not in (0, 1, 2, 3, 7):
            return
        cols, rows = self.columns, self.rows
        bottom, right = min(bottom, rows - 1), min(right, cols - 1)
        if top > bottom or left > right:
            return
        height = bottom - top + 1
        if lines == 0 or lines > height:
            lines = height
        m = self.mem
        width = (right - left + 1) * 2
        order = range(top, bottom + 1) if up else range(bottom, top - 1, -1)
        for row in order:
            src = row + lines if up else row - lines
            dst = self._cell(row, left)
            if top <= src <= bottom:
                s = self._cell(src, left)
                self._poke_block(dst, bytes(m[s:s + width]))
            else:
                self._poke_block(dst, bytes((0x20, attr)) * (right - left + 1))

    def _emit(self, c: int) -> None:
        ch = bytes((c,)).decode("cp437")
        self.output.append(ch)
        cb = self.on_output
        if cb is not None:
            cb(ch)

    def tty(self, c: int, attr: int | None = None) -> None:
        """Escreve um caractere como o INT 10h/0Eh (BEL, BS, LF, CR; rola a tela na ultima linha)."""
        self._emit(c)
        row, col = self.cursor()
        cols, rows = self.columns, self.rows
        text = self.video_mode in (0, 1, 2, 3, 7)
        if c == 0x07:
            return
        if c == 0x08:
            col = max(col - 1, 0)
        elif c == 0x0A:
            row += 1
        elif c == 0x0D:
            col = 0
        else:
            if text:
                a = self._cell(row, col)
                self._poke(a, c)
                if attr is not None:
                    self._poke(a + 1, attr)
            elif self.video_mode == 0x13:
                self._gfx_char(row, col, c, 0x07 if attr is None else attr)
            col += 1
            if col >= cols:
                col = 0
                row += 1
        if row >= rows:
            self._scroll(1, 0x07 if text else 0, 0, 0, rows - 1, cols - 1)
            row = rows - 1
        self._set_cursor(row, col)

    def _dos_out(self, c: int) -> None:
        if c == 0x09:                     # o console do DOS expande TAB ate a proxima coluna multipla de 8
            col = self.cursor()[1]
            for _ in range(8 - col % 8):
                self.tty(0x20)
            return
        self.tty(c)

    def screen_text(self) -> list[str]:
        """Linhas da tela de texto (vazio em modo grafico)."""
        if self.video_mode not in (0, 1, 2, 3, 7):
            return []
        out = []
        for row in range(self.rows):
            a = self._cell(row, 0)
            chars = bytes(self.mem[a:a + self.columns * 2:2])
            out.append(chars.decode("cp437").rstrip())
        return out

    def output_text(self) -> str:
        return "".join(self.output)

    # ------------------------------------------------------------ carga
    def load_com(self, data: bytes, args: str = "", name: str = "PROG.COM") -> None:
        if len(data) > 0xFF00 - 2:
            raise ValueError(f"programa .COM grande demais ({len(data)} bytes; o limite e 65278)")
        cpu = self.cpu
        psp = PSP_SEG << 4
        self._setup_psp(args, name)
        self.mem[psp + 0x100:psp + 0x100 + len(data)] = data
        self.program_size = len(data)
        self.is_exe = False
        for k in range(4):
            cpu.s[k] = PSP_SEG
        cpu.ip = 0x100
        cpu.r[:] = [0, 0x00FF, PSP_SEG, 0, 0xFFFE, 0x091C, 0x0100, 0xFFFE]   # AX CX DX BX SP BP SI DI (valores iniciais tipicos)
        cpu.ww(PSP_SEG, 0xFFFE, 0)
        cpu.flags = 0x0202
        self.stack_top = (PSP_SEG, 0x10000)     # a word 0000 em FFFEh (retorno ao PSP) faz parte da pilha
        self.exited = False
        self.exit_code = None

    def load_exe(self, data: bytes, args: str = "", name: str = "PROG.EXE") -> None:
        """Programa MZ (X7): imagem em PSP+10h, relocacoes somadas ao segmento de carga, CS:IP e SS:SP do
        cabecalho, DS = ES = PSP (o programa carrega o proprio segmento de dados)."""
        from asmdbg.dos.omf import OmfError, parse_mz

        try:
            h = parse_mz(data)
        except OmfError as e:
            raise ValueError(str(e)) from None
        image = data[h["cparhdr"] * 16:h["size"]]
        load = PSP_SEG + 0x10
        paras = (len(image) + 15) // 16 + h["minalloc"]
        if load + paras > MEM_TOP:
            raise ValueError(f"programa .EXE grande demais para a memoria convencional ({paras * 16} bytes)")
        cpu = self.cpu
        self._setup_psp(args, name)
        base = load << 4
        self.mem[base:base + len(image)] = image
        self.mem[base + len(image):base + paras * 16] = bytes(paras * 16 - len(image))
        for seg, off in h["relocs"]:
            lin = ((load + seg) << 4) + off
            w = (self.mem[lin] | self.mem[lin + 1] << 8) + load
            self.mem[lin:lin + 2] = (w & 0xFFFF).to_bytes(2, "little")
        self.program_size = len(image)
        self.is_exe = True
        self.load_segment = load
        cpu.s[ES] = cpu.s[DS] = PSP_SEG
        cpu.s[SS] = (load + h["ss"]) & 0xFFFF
        cpu.s[CS] = (load + h["cs"]) & 0xFFFF
        cpu.ip = h["ip"]
        cpu.r[:] = [0, 0x00FF, PSP_SEG, 0, h["sp"], 0x091C, 0, 0]   # AX CX DX BX SP BP SI DI
        cpu.flags = 0x0202
        self.stack_top = (cpu.s[SS], h["sp"])
        self.exited = False
        self.exit_code = None

    def load_program_file(self, path: Path, args: str = "") -> None:
        """.COM ou .EXE: o cabecalho MZ decide (como o DOS), nao a extensao."""
        p = Path(path)
        data = p.read_bytes()
        if data[:2] in (b"MZ", b"ZM"):
            self.load_exe(data, args, p.name)
        else:
            self.load_com(data, args, p.name)

    def _setup_psp(self, args: str, name: str) -> None:
        cpu = self.cpu
        cpu.rh[:] = [0] * 8
        cpu.s[4] = cpu.s[5] = 0
        cpu.used32 = False
        psp = PSP_SEG << 4
        self.mem[psp:psp + 0x100] = bytes(0x100)
        m = self.mem
        m[psp:psp + 2] = b"\xCD\x20"                            # INT 20h (RET para PSP:0000 termina)
        cpu.ww(PSP_SEG, 0x02, MEM_TOP)
        m[psp + 0x50:psp + 0x53] = b"\xCD\x21\xCB"              # INT 21h / RETF
        cpu.ww(PSP_SEG, 0x2C, ENV_SEG)
        m[psp + 0x5C:psp + 0x68] = b"\x00" + b" " * 11
        m[psp + 0x6C:psp + 0x78] = b"\x00" + b" " * 11
        tail = (" " + args if args and not args.startswith(" ") else args).encode("cp437", "replace")[:126]
        m[psp + 0x80] = len(tail)
        m[psp + 0x81:psp + 0x81 + len(tail)] = tail
        m[psp + 0x81 + len(tail)] = 0x0D
        env = b"COMSPEC=C:\\COMMAND.COM\0PATH=C:\\\0\0\x01\0C:\\" + name.upper().encode("ascii", "replace") + b"\0"
        m[(ENV_SEG << 4):(ENV_SEG << 4) + len(env)] = env
        self.blocks = {PSP_SEG: MEM_TOP - PSP_SEG}

    def load_com_file(self, path: Path, args: str = "") -> None:
        p = Path(path)
        self.load_com(p.read_bytes(), args, p.name)

    # ------------------------------------------------------------ teclado
    def feed_key(self, ascii_code: int, scan: int | None = None) -> None:
        if scan is None:
            scan = _SCAN.get(ascii_code, 0)
        with self._cond:
            self.keys.append((ascii_code & 0xFF, scan & 0xFF))
            self.last_scan = scan & 0xFF
            self._cond.notify_all()

    def key_event(self, scan: int, down: bool, extended: bool = False) -> None:
        """Tecla de hardware (X6): o byte make/break (com E0h antes nas teclas estendidas) chega ao programa
        pela porta 60h e pelo IRQ1 (INT 9). O buffer do BIOS (INT 16h/INT 21h) continua sendo
        alimentado pelo texto (``feed_key``/``feed_text``), por isso este caminho nao duplica as teclas."""
        with self._cond:
            if extended:
                self.hw_keys.append(0xE0)
            self.hw_keys.append((scan & 0x7F) | (0 if down else 0x80))

    def feed_text(self, text: str) -> None:
        for ch in text:
            c = 0x0D if ch == "\n" else ord(ch.encode("cp437", "replace")[:1] or b"?")
            self.feed_key(c)

    def _take_key(self, remove: bool = True) -> tuple[int, int]:
        with self._cond:
            while not self.keys:
                if not self.blocking_input:
                    raise _NeedInput(False)
                if self._stop.is_set():
                    raise _NeedInput(True)
                if not self.waiting_input:
                    self.waiting_input = True
                    if self.on_wait_input is not None:
                        self.on_wait_input(True)
                self._cond.wait(0.05)
            if self.waiting_input:
                self.waiting_input = False
                if self.on_wait_input is not None:
                    self.on_wait_input(False)
            if not remove:
                return self.keys[0]
            key = self.keys.popleft()
            if self._je is not None:
                self._je.append((-1, key))       # o passo para tras devolve a tecla para a fila
            return key

    def _read_char(self) -> int:
        """Leitura de caractere do DOS: tecla estendida vem como 0 e o scancode na leitura seguinte."""
        if self._pending_scan is not None:
            s, self._pending_scan = self._pending_scan, None
            return s
        a, s = self._take_key()
        if a == 0:
            self._pending_scan = s
        return a

    def _read_line(self, maxlen: int, echo_lf: bool) -> list[int]:
        """Linha digitada com eco e backspace (estado guardado: pode ser retomada apos interrupcao)."""
        if self._line is None:
            self._line = []
        while True:
            a, _s = self._take_key()
            if a == 0x0D:
                line, self._line = self._line, None
                self._dos_out(0x0D)
                if echo_lf:
                    self._dos_out(0x0A)
                return line
            if a == 0x08:
                if self._line:
                    self._line.pop()
                    for c in (0x08, 0x20, 0x08):
                        self.tty(c)
            elif a == 0:
                continue
            elif len(self._line) < maxlen:
                self._line.append(a)
                self._dos_out(a)
            else:
                self._emit(0x07)

    # ------------------------------------------------------------ relogio e velocidade (X6)
    def _scale(self) -> float:
        return 1.0 if self.speed is None else self.speed / 100.0

    def vtime(self) -> float:
        """Segundos do relogio do programa (parado fora do run; mais lento com velocidade < 100%)."""
        if self._wall is None:
            return self._vbase
        return self._vbase + (time.perf_counter() - self._wall) * self._scale()

    def set_speed(self, pct: int | None) -> None:
        """Velocidade em % da referencia (8086 de 4,77 MHz); None = a maxima do emulador. Vale na hora."""
        if pct is not None and not 1 <= int(pct) <= 1000:
            raise ValueError("velocidade entre 1% e 1000% (ou maxima)")
        now = time.perf_counter()
        if self._wall is not None:
            self._vbase = self.vtime()
            self._wall = now
        self.speed = None if pct is None else int(pct)
        self._ips_wall, self._ips_count = now, self.cpu.count

    def _throttle(self) -> None:
        target = REF_IPS * self._scale()
        now = time.perf_counter()
        ahead = (self.cpu.count - self._ips_count) / target - (now - self._ips_wall)
        if ahead > 0.002:
            time.sleep(min(ahead, 0.05))
        elif ahead < -0.25:                   # ficou para tras (espera de tecla, maquina lenta): sem rajada
            self._ips_wall, self._ips_count = now, self.cpu.count

    def _irq0_rate(self) -> float:
        return PIT_HZ / self.pit_reload[0]

    # ------------------------------------------------------------ execucao
    def interrupt(self) -> None:
        """Pede para o run em andamento parar (thread-safe)."""
        self._stop.set()
        with self._cond:
            self._cond.notify_all()

    def run(self, limit: int | None = None, skip_breakpoint: bool = True, until=None) -> RunStop:
        """Executa a partir de CS:IP. ``skip_breakpoint``: nao para num breakpoint no CS:IP inicial.
        ``until()``: conferido depois de cada instrucao; verdadeiro para com "step"."""
        if self.exited:
            return RunStop("exited", code=self.exit_code)
        cpu = self.cpu
        s = cpu.s
        bps = self.breakpoints
        ibs = self.int_breaks
        hist = self.history
        self.watch_hit = None
        self.int_hit = None
        self._stop.clear()
        self._vbase = self._irq0_t0 + self._ticks / self._irq0_rate()
        self._wall = self._ips_wall = time.perf_counter()
        self._ips_count = cpu.count
        n = 0
        first = skip_breakpoint
        try:
            while True:
                lin = ((s[1] << 4) + cpu.ip) & 0xFFFFF
                if not first:
                    if bps and lin in bps:
                        return RunStop("breakpoint")
                    if ibs and self._int_break_at(lin):
                        return RunStop("intbreak")
                first = False
                if hist is not None:
                    jw: list = []
                    hist.append((jw, s[1], cpu.ip, cpu.flags, (*cpu.r, *cpu.rh, *s), cpu.count))
                    self._je = jw
                if STUB_LIN <= lin < STUB_LIN + 256:
                    self._stub_call(lin - STUB_LIN)
                else:
                    cpu.step()
                n += 1
                if self.watch_hit is not None:
                    return RunStop("watch")
                if limit is not None and n >= limit:
                    return RunStop("step")
                if until is not None and until():
                    return RunStop("step")
                if not n & 0xFF:
                    if self._stop.is_set():
                        return RunStop("interrupted")
                    self._irq_poll()
                    if self.speed is not None:
                        self._throttle()
        except _Exit as e:
            self.exited = True
            self.exit_code = e.code
            self.exit_note = e.note
            self._close_files()
            return RunStop("exited", code=e.code, message=e.note or None)
        except _NeedInput as e:
            self._drop_partial()
            s[CS], cpu.ip = cpu.start_cs, cpu.start_ip
            return RunStop("interrupted" if e.interrupted else "input")
        except _Trap:
            return RunStop("int3")
        except CpuFault as f:
            if f.rewind:
                self._drop_partial()
                s[CS], cpu.ip = cpu.start_cs, cpu.start_ip
            return RunStop("fault", kind=f.kind, message=f.message)
        finally:
            self._je = None
            self._vbase = self.vtime()
            self._wall = None

    # ------------------------------------------------------------ IRQs (PIC 8259)
    def _irq_ok(self, irq: int) -> bool:
        return not (self.pic_mask >> irq) & 1 and not self._isr & ((2 << irq) - 1)

    def _irq_poll(self) -> None:
        """Timer (IRQ0, na taxa do canal 0 do PIT) e teclado (IRQ1), entre instrucoes."""
        cpu = self.cpu
        if self.timer:
            due = int((self.vtime() - self._irq0_t0) * self._irq0_rate())
            if due > self._ticks and cpu.flags & IF and self._irq_ok(0):
                if self._je is not None:
                    self._note_soft()
                self._ticks = max(self._ticks + 1, due - 64)   # atrasado demais: sem rajada de IRQ0
                self._deliver(0)
                return
        if self.hw_keys:
            if cpu.flags & IF and self._irq_ok(1):
                if self._je is not None:
                    self._note_soft()
                b = self.hw_keys.popleft()
                if self._je is not None:
                    self._je.append((-4, b))
                self.last_scan, self._p60_full = b, True
                self._deliver(1)
            elif (self.pic_mask >> 1) & 1 and not self._p60_full:
                # IRQ1 mascarado: o programa le a porta 60h por consulta (bit 0 da porta 64h)
                if self._je is not None:
                    self._note_soft()
                b = self.hw_keys.popleft()
                if self._je is not None:
                    self._je.append((-4, b))
                self.last_scan, self._p60_full = b, True

    def _deliver(self, irq: int) -> None:
        cpu = self.cpu
        vec = 8 + irq
        m = self.mem
        native = (m[vec * 4] | m[vec * 4 + 1] << 8) == STUB_OFF + vec and (m[vec * 4 + 2] | m[vec * 4 + 3] << 8) == STUB_SEG
        if not native:
            self._isr |= 1 << irq            # tratador do programa: em atendimento ate o EOI
        cpu.start_cs, cpu.start_ip = cpu.s[CS], cpu.ip
        cpu.interrupt(vec)

    def _eoi(self, irq: int | None = None) -> None:
        if irq is None:
            if self._isr:
                self._isr &= self._isr - 1   # EOI nao especifico: a de maior prioridade (menor numero)
        else:
            self._isr &= ~(1 << irq)

    def _kbd_bios(self) -> None:
        """INT 9 do BIOS: le a porta 60h e atualiza as teclas de estado (0040:0017)."""
        b = self._port_in(0x60, 0)
        if b == 0xE0:
            self._kbd_e0 = True
            return
        ext, self._kbd_e0 = self._kbd_e0, False
        code, make = b & 0x7F, not b & 0x80
        flags = self._rbda(0x17)
        if code in _KBD_HOLD and not (ext and code in (0x2A, 0x36)):
            flags = flags | _KBD_HOLD[code] if make else flags & ~_KBD_HOLD[code]
        elif code in _KBD_TOGGLE and make:
            flags ^= _KBD_TOGGLE[code]
        if flags != self._rbda(0x17):
            self._wbda(0x17, flags)

    # ------------------------------------------------------------ PIT e alto-falante
    def _pit_count(self, ch: int) -> int:
        reload = self.pit_reload[ch]
        el = int((self.vtime() - self._pit_t0[ch]) * PIT_HZ)
        return (reload - el % reload) & 0xFFFF

    def _pit_set(self, ch: int, value: int) -> None:
        self.pit_reload[ch] = value or 0x10000
        now = self.vtime()
        self._pit_t0[ch] = now
        if ch == 0:
            self._irq0_t0, self._ticks = now, 0
        elif ch == 2:
            self._speaker_update()

    def speaker_freq(self) -> int:
        """Frequencia do alto-falante do PC (canal 2 do PIT com os bits 0 e 1 da porta 61h); 0 = mudo."""
        if self.port61 & 3 != 3 or self.pit_mode[2] not in (2, 3, 6, 7):
            return 0
        return round(PIT_HZ / self.pit_reload[2])

    def _speaker_update(self) -> None:
        f = self.speaker_freq()
        if f != self._speaker:
            self._speaker = f
            cb = self.on_speaker
            if cb is not None:
                cb(f)

    def _stub_call(self, n: int) -> None:
        """Execucao chegou ao stub F000:1000+n (o programa encadeou para o vetor original)."""
        cpu = self.cpu
        cpu.start_cs, cpu.start_ip = cpu.s[CS], cpu.ip
        self._chain = None
        self._in_stub = True
        try:
            self._native(n)
        finally:
            self._in_stub = False
        ip, cs, fl = cpu.pop(), cpu.pop(), cpu.pop()
        cpu.ip, cpu.s[CS] = ip, cs
        cpu.flags = (fl & ~_ARITH & 0x7FD5) | (cpu.flags & _ARITH) | 0x0002
        cpu.count += 1
        self._after_native()

    def _int_hook(self, n: int) -> bool:
        cpu = self.cpu
        if cpu.rw(0, n * 4) != STUB_OFF + n or cpu.rw(0, n * 4 + 2) != STUB_SEG:
            return False
        self._chain = None
        self._native(n)
        self._after_native()
        return True

    def _after_native(self) -> None:
        if self._chain is not None:
            n, self._chain = self._chain, None
            self.cpu.interrupt(n)

    # ------------------------------------------------------------ portas
    def _port_in(self, port: int, w: int) -> int:
        if self._je is not None and port in _STATEFUL_PORTS:
            self._note_soft()
        if port == 0x3DA:
            self._retrace ^= 1
            return 0x09 if self._retrace else 0x00
        if port == 0x3C9:
            c = self.dac[self._dac_r][self._dac_rcomp]
            self._dac_rcomp += 1
            if self._dac_rcomp == 3:
                self._dac_rcomp = 0
                self._dac_r = (self._dac_r + 1) & 0xFF
            return c
        if port == 0x60:
            self._p60_full = False
            return self.last_scan
        if port == 0x64:
            return 0x14 | (1 if self._p60_full else 0)
        if port == 0x61:
            # bit 4 alterna a cada refresh da DRAM (~15 us): laços de espera do BIOS e de jogos o consultam
            return (self.port61 & 0x0F) | (0x10 if int(self.vtime() * 66288) & 1 else 0) | \
                (0x20 if self._pit_count(2) > self.pit_reload[2] // 2 else 0)
        if port in (0x40, 0x41, 0x42):
            ch = port - 0x40
            v = self._pit_latched[ch]
            if v is None:
                v = self._pit_count(ch)
            acc = self.pit_access[ch]
            if acc == 1:
                self._pit_latched[ch] = None
                return v & 0xFF
            if acc == 2:
                self._pit_latched[ch] = None
                return (v >> 8) & 0xFF
            if self._pit_rflip[ch] == 0:
                self._pit_latched[ch] = v       # o byte alto vem do mesmo valor
                self._pit_rflip[ch] = 1
                return v & 0xFF
            self._pit_latched[ch] = None
            self._pit_rflip[ch] = 0
            return (v >> 8) & 0xFF
        if port == 0x21:
            return self.pic_mask
        if port == 0x20:
            return 0
        return 0xFFFF if w else 0xFF

    def _port_out(self, port: int, value: int, w: int) -> None:
        if self._je is not None and port in _STATEFUL_PORTS:
            self._note_soft()
        if w and port in (0x3C8, 0x3C7):
            value &= 0xFF
        if port == 0x3C8:
            self._dac_w = value & 0xFF
            self._dac_comp = []
        elif port == 0x3C7:
            self._dac_r = value & 0xFF
            self._dac_rcomp = 0
        elif port == 0x3C9:
            self._dac_comp.append(value & 0x3F)
            if len(self._dac_comp) == 3:
                self.dac[self._dac_w] = tuple(self._dac_comp)
                self._dac_comp = []
                self._dac_w = (self._dac_w + 1) & 0xFF
        elif port == 0x61:
            self.port61 = value & 0xFF
            self._speaker_update()
        elif port == 0x43:
            self._pit_flip = 0
            ch = (value >> 6) & 3
            if ch == 3:
                return                           # read-back (8254): ignorado
            acc = (value >> 4) & 3
            if acc == 0:                         # trava o contador para a proxima leitura
                self._pit_latched[ch] = self._pit_count(ch)
                self._pit_rflip[ch] = 0
                return
            self.pit_access[ch] = acc
            self.pit_mode[ch] = (value >> 1) & 7
            self._pit_wlo[ch] = None
            self._pit_rflip[ch] = 0
            self._pit_latched[ch] = None
            if ch == 2:
                self._speaker_update()
        elif port in (0x40, 0x41, 0x42):
            ch = port - 0x40
            v = value & 0xFF
            acc = self.pit_access[ch]
            if acc == 1:
                self._pit_set(ch, v)
            elif acc == 2:
                self._pit_set(ch, v << 8)
            elif self._pit_wlo[ch] is None:
                self._pit_wlo[ch] = v
            else:
                lo, self._pit_wlo[ch] = self._pit_wlo[ch], None
                self._pit_set(ch, lo | v << 8)
        elif port == 0x20:
            if value & 0xFF == 0x20:
                self._eoi()
            elif value & 0xF8 == 0x60:
                self._eoi(value & 7)
        elif port == 0x21:
            self.pic_mask = value & 0xFF

    # ------------------------------------------------------------ interrupcoes nativas
    def _native(self, n: int) -> None:
        cpu = self.cpu
        if self._je is not None:
            self._note_soft()
            if n == 0x21:
                ah = cpu.r[AX] >> 8
                what = _IRREVERSIBLE_21.get(ah)
                if what is None and ah == 0x40 and cpu.r[BX] in self.files:
                    what = "escrever em arquivo"
                if what is not None:
                    self._je.append((-3, f"INT 21h/{ah:02X}h ({what})"))
        if n == 0x21:
            self._int21()
        elif n == 0x10:
            self._int10()
        elif n == 0x16:
            self._int16()
        elif n == 0x20:
            self._check_cs_psp("INT 20h")
            raise _Exit(0)
        elif n == 0x1A:
            self._int1a()
        elif n == 0x08:
            self._ticks_bda()
            self._eoi(0)
            self._chain = 0x1C
        elif n == 0x09:
            self._kbd_bios()
            self._eoi(1)
        elif n in (0x1C, 0x28, 0x2F, 0x17, 0x1B, 0x23, 0x24):
            if n == 0x24:
                cpu.set8(0, 3)            # erro critico: falhar a chamada
        elif n == 0x29:
            self.tty(cpu.r[AX] & 0xFF)
        elif n == 0x33:
            if cpu.r[AX] == 0:
                cpu.r[AX] = 0             # sem mouse
        elif n == 0x11:
            cpu.r[AX] = self.cpu.rw(0x40, 0x10)
        elif n == 0x12:
            cpu.r[AX] = 640
        elif n == 0x15:
            ah = cpu.r[AX] >> 8
            if ah == 0x86:
                self._wait_us((cpu.r[CX] << 16) | cpu.r[DX])
                cpu.flags &= ~CF
            elif ah == 0x88:
                cpu.r[AX] = 0
                cpu.flags &= ~CF
            else:
                cpu.set8(4, 0x86)
                cpu.flags |= CF
        elif n == 0x00:
            raise CpuFault("divide", "divisao por zero, ou quociente que nao cabe no registrador de destino (INT 0)")
        elif n == 0x03:
            raise _Trap()
        elif n == 0x04:
            raise CpuFault("overflow", "INTO com OF=1: overflow aritmetico (INT 4)", rewind=False)
        elif n == 0x05:
            raise CpuFault("bound", "BOUND: indice fora dos limites (INT 5)")
        elif n == 0x06:
            raise CpuFault("invalid", "opcode invalido (INT 6)")
        else:
            raise CpuFault("unsupported", f"INT {n:02X}h sem tratador: o emulador nao implementa esta interrupcao "
                                          "e o programa nao instalou um vetor para ela")

    def _check_cs_psp(self, what: str) -> None:
        """INT 20h e INT 21h/00h acham o PSP pelo CS de quem chamou: num .EXE (CS = segmento de codigo) o DOS
        real trava ou volta para lixo. O emulador para explicando, em vez de seguir com resultado errado."""
        cpu = self.cpu
        # CS da instrucao INT; encadeado pelo stub, o CS de quem chamou esta no quadro da pilha
        cs = cpu.rw(cpu.s[SS], cpu.r[SP] + 2) if self._in_stub else cpu.start_cs
        if cs != PSP_SEG:
            raise CpuFault("dos", f"{what} com CS = {cs:04X}h, diferente do PSP ({PSP_SEG:04X}h): essa saida so funciona "
                                  "num .COM (ou com CS apontando para o PSP). Num .EXE termine com mov ax, 4C00h / int 21h")

    def _wait_us(self, us: int) -> None:
        """INT 15h/86h: espera de verdade (no relogio do programa), interrompivel pelo Pausar/Parar."""
        end = time.perf_counter() + us / 1e6 / self._scale()
        while not self._stop.is_set():
            left = end - time.perf_counter()
            if left <= 0:
                break
            time.sleep(min(left, 0.02))

    def _ticks_bda(self) -> None:
        t = (self.cpu.rw(0x40, 0x6C) | self.cpu.rw(0x40, 0x6E) << 16) + 1
        if t >= 0x1800B0:
            t = 0
            self._wbda(0x70, 1)
        self._wbda16(0x6C, t & 0xFFFF)
        self._wbda16(0x6E, t >> 16)

    def _int1a(self) -> None:
        cpu = self.cpu
        ah = cpu.r[AX] >> 8
        now = datetime.datetime.now()
        bcd = lambda v: ((v // 10) << 4) | (v % 10)  # noqa: E731
        if ah == 0x00:
            cpu.r[CX] = cpu.rw(0x40, 0x6E)
            cpu.r[DX] = cpu.rw(0x40, 0x6C)
            cpu.set8(0, self._rbda(0x70))
            self._wbda(0x70, 0)
        elif ah == 0x02:
            cpu.r[CX] = bcd(now.hour) << 8 | bcd(now.minute)
            cpu.r[DX] = bcd(now.second) << 8
            cpu.flags &= ~CF
        elif ah == 0x04:
            cpu.r[CX] = bcd(now.year // 100) << 8 | bcd(now.year % 100)
            cpu.r[DX] = bcd(now.month) << 8 | bcd(now.day)
            cpu.flags &= ~CF
        else:
            raise CpuFault("unsupported", f"INT 1Ah funcao {ah:02X}h nao suportada pelo emulador")

    def _int16(self) -> None:
        cpu = self.cpu
        ah = cpu.r[AX] >> 8
        if ah in (0x00, 0x10):
            a, s = self._take_key()
            cpu.r[AX] = s << 8 | a
        elif ah in (0x01, 0x11):
            if self.keys:
                a, s = self.keys[0]
                cpu.r[AX] = s << 8 | a
                cpu.flags &= ~ZF
            else:
                cpu.flags |= ZF
        elif ah in (0x02, 0x12):
            cpu.set8(0, self._rbda(0x17))
            if ah == 0x12:
                cpu.set8(4, 0)
        elif ah == 0x05:
            self.feed_key(cpu.r[CX] & 0xFF, cpu.r[CX] >> 8)
            cpu.set8(0, 0)
        else:
            raise CpuFault("unsupported", f"INT 16h funcao {ah:02X}h nao suportada pelo emulador")

    def _int10(self) -> None:
        cpu = self.cpu
        r = cpu.r
        ah, al = r[AX] >> 8, r[AX] & 0xFF
        bh, bl = r[BX] >> 8, r[BX] & 0xFF
        text = self.video_mode in (0, 1, 2, 3, 7)
        if ah == 0x00:
            mode, clear = al & 0x7F, not al & 0x80
            if mode in (0, 1, 2, 3, 7):
                self._set_text_mode(mode, clear)
            elif mode == 0x13:
                self._set_mode13(clear)
            else:
                raise CpuFault("unsupported", f"INT 10h: modo de video {mode:02X}h nao suportado pelo emulador "
                                              "(so texto 00h-03h e 13h)")
        elif ah == 0x01:
            self._wbda16(0x60, r[CX])
        elif ah == 0x02:
            self._set_cursor(r[DX] >> 8, r[DX] & 0xFF)
        elif ah == 0x03:
            row, col = self.cursor()
            r[DX] = row << 8 | col
            r[CX] = cpu.rw(0x40, 0x60)
        elif ah == 0x05:
            pass                           # so a pagina 0
        elif ah in (0x06, 0x07):
            self._scroll(al, bh, r[CX] >> 8, r[CX] & 0xFF, r[DX] >> 8, r[DX] & 0xFF, up=ah == 0x06)
        elif ah == 0x08:
            if text:
                row, col = self.cursor()
                a = self._cell(row, col)
                r[AX] = self.mem[a + 1] << 8 | self.mem[a]
        elif ah in (0x09, 0x0A) and self.video_mode == 0x13:
            row, col = self.cursor()
            for k in range(r[CX]):
                if col + k >= self.columns:
                    break
                self._gfx_char(row, col + k, al, bl)
        elif ah in (0x09, 0x0A):
            if text:
                row, col = self.cursor()
                a = self._cell(row, col)
                end = (TEXT_SEG << 4) + self.columns * self.rows * 2
                for _ in range(r[CX]):
                    if a >= end:
                        break
                    self._poke(a, al)
                    if ah == 0x09:
                        self._poke(a + 1, bl)
                    a += 2
        elif ah == 0x0C:
            if self.video_mode == 0x13 and r[CX] < 320 and r[DX] < 200:
                self._poke((VGA_SEG << 4) + r[DX] * 320 + r[CX], al)
        elif ah == 0x0D:
            if self.video_mode == 0x13 and r[CX] < 320 and r[DX] < 200:
                cpu.set8(0, self.mem[(VGA_SEG << 4) + r[DX] * 320 + r[CX]])
        elif ah == 0x0E:
            self.tty(al, None if text else bl)
        elif ah == 0x0F:
            r[AX] = self.columns << 8 | self.video_mode
            cpu.set8(7, 0)
        elif ah == 0x10:
            if al == 0x10:
                self.dac[bl] = ((r[DX] >> 8) & 0x3F, (r[CX] >> 8) & 0x3F, r[CX] & 0x3F)
            elif al == 0x12:
                base = r[DX]
                for k in range(r[CX]):
                    o = base + 3 * k
                    self.dac[(r[BX] + k) & 0xFF] = tuple(cpu.rb(cpu.s[ES], o + j) & 0x3F for j in range(3))
            elif al == 0x15:
                c = self.dac[bl]
                r[DX] = c[0] << 8 | (r[DX] & 0xFF)
                r[CX] = c[1] << 8 | c[2]
        elif ah == 0x11:
            if al == 0x30:
                # ponteiro para as fontes da ROM: 3/4 = 8x8 (00h-7Fh / 80h-FFh), 2/6 = 8x16; 0/1 = INT 1Fh/43h
                ptr = {0: (cpu.rw(0, 0x1F * 4 + 2), cpu.rw(0, 0x1F * 4)), 1: (cpu.rw(0, 0x43 * 4 + 2), cpu.rw(0, 0x43 * 4)),
                       2: (ROM_FONT_SEG, 0), 3: (ROM_FONT_SEG, 0x1000), 4: (ROM_FONT_SEG, 0x1400),
                       6: (ROM_FONT_SEG, 0)}.get(bh, (0, 0))
                cpu.s[ES], r[BP] = ptr
                r[CX] = 16 if text else 8
                cpu.set8(2, self.rows - 1)
        elif ah == 0x12:
            if bl == 0x10:
                r[BX] = 0x0003
                r[CX] = 0x0009
        elif ah == 0x13:
            row, col = r[DX] >> 8, r[DX] & 0xFF
            save = self.cursor()
            self._set_cursor(row, col)
            off = r[BP]
            for _ in range(r[CX]):
                c = cpu.rb(cpu.s[ES], off)
                off += 1
                attr = bl
                if al & 2:
                    attr = cpu.rb(cpu.s[ES], off)
                    off += 1
                self.tty(c, attr)
            if not al & 1:
                self._set_cursor(*save)
        elif ah == 0x1A:
            if al == 0x00:
                cpu.set8(0, 0x1A)
                r[BX] = 0x0008
        else:
            raise CpuFault("unsupported", f"INT 10h funcao {ah:02X}h nao suportada pelo emulador")

    # ------------------------------------------------------------ INT 21h
    def _asciiz(self, seg: int, off: int, limit: int = 128) -> str:
        out = bytearray()
        for k in range(limit):
            c = self.cpu.rb(seg, off + k)
            if c == 0:
                break
            out.append(c)
        return out.decode("cp437")

    def host_path(self, dos: str) -> Path:
        p = dos.strip()
        if len(p) >= 2 and p[1] == ":":
            p = p[2:]
        p = p.replace("\\", "/").lstrip("/")
        return (self.cwd / p).resolve()

    def _ok(self) -> None:
        self.cpu.flags &= ~CF

    def _err(self, code: int) -> None:
        self.cpu.r[AX] = code
        self.cpu.flags |= CF

    def _close_files(self) -> None:
        for f in self.files.values():
            try:
                f.close()
            except OSError:
                pass
        self.files.clear()

    def _new_handle(self) -> int | None:
        for h in range(5, 255):
            if h not in self.files:
                return h
        return None

    def _int21(self) -> None:
        cpu = self.cpu
        r = cpu.r
        ah, al = r[AX] >> 8, r[AX] & 0xFF
        if ah == 0x00:
            self._check_cs_psp("INT 21h/00h")
            raise _Exit(0)
        if ah == 0x4C:
            raise _Exit(al)
        if ah == 0x31:
            raise _Exit(al, "o programa terminou como residente (INT 21h/31h, TSR)")
        if ah == 0x01:
            c = self._read_char()
            if c:
                self._dos_out(c)
            cpu.set8(0, c)
        elif ah == 0x02:
            c = r[DX] & 0xFF
            self._dos_out(c)
            cpu.set8(0, c)
        elif ah == 0x06:
            dl = r[DX] & 0xFF
            if dl == 0xFF:
                if self.keys or self._pending_scan is not None:
                    cpu.set8(0, self._read_char())
                    cpu.flags &= ~ZF
                else:
                    cpu.set8(0, 0)
                    cpu.flags |= ZF
            else:
                self._dos_out(dl)
                cpu.set8(0, dl)
        elif ah in (0x07, 0x08):
            cpu.set8(0, self._read_char())
        elif ah == 0x09:
            seg, off = cpu.s[DS], r[DX]
            for k in range(0x10000):
                c = cpu.rb(seg, off + k)
                if c == 0x24:
                    break
                self._dos_out(c)
            else:
                raise CpuFault("dos", "INT 21h/09h: a string em DS:DX nao termina com '$' (64 KiB lidos)")
            cpu.set8(0, 0x24)
        elif ah == 0x0A:
            seg, off = cpu.s[DS], r[DX]
            mx = cpu.rb(seg, off)
            if mx == 0:
                return
            line = self._read_line(mx - 1, echo_lf=False)
            cpu.wb(seg, off + 1, len(line))
            for k, c in enumerate(line):
                cpu.wb(seg, off + 2 + k, c)
            cpu.wb(seg, off + 2 + len(line), 0x0D)
        elif ah == 0x0B:
            cpu.set8(0, 0xFF if self.keys or self._pending_scan is not None else 0)
        elif ah == 0x0C:
            with self._cond:
                if self._line is None:
                    self.keys.clear()
                    self._pending_scan = None
            if al in (0x01, 0x06, 0x07, 0x08, 0x0A):
                r[AX] = al << 8 | al
                self._int21()
                r[AX] = (0x0C << 8) | (r[AX] & 0xFF)
        elif ah == 0x0E:
            cpu.set8(0, 26)
        elif ah == 0x19:
            cpu.set8(0, 2)                 # C:
        elif ah == 0x1A:
            self.dta = (cpu.s[DS], r[DX])
        elif ah == 0x25:
            cpu.ww(0, al * 4, r[DX])
            cpu.ww(0, al * 4 + 2, cpu.s[DS])
        elif ah == 0x2A:
            now = datetime.date.today()
            r[CX] = now.year
            r[DX] = now.month << 8 | now.day
            cpu.set8(0, (now.weekday() + 1) % 7)
        elif ah == 0x2C:
            now = datetime.datetime.now()
            r[CX] = now.hour << 8 | now.minute
            r[DX] = now.second << 8 | (now.microsecond // 10000)
        elif ah == 0x2F:
            cpu.s[ES], r[BX] = self.dta
        elif ah == 0x30:
            r[AX] = 0x0005                 # DOS 5.0
            r[BX] = 0
            r[CX] = 0
        elif ah == 0x33:
            if al == 0:
                cpu.set8(2, 0)
        elif ah == 0x35:
            r[BX] = cpu.rw(0, al * 4)
            cpu.s[ES] = cpu.rw(0, al * 4 + 2)
        elif ah == 0x3C:
            self._open(self._asciiz(cpu.s[DS], r[DX]), "create")
        elif ah == 0x3D:
            self._open(self._asciiz(cpu.s[DS], r[DX]), ("read", "write", "rw")[al & 3] if (al & 3) < 3 else None)
        elif ah == 0x3E:
            f = self.files.pop(r[BX], None)
            if f is None:
                if r[BX] < 5:
                    self._ok()
                else:
                    self._err(6)
            else:
                f.close()
                self._ok()
        elif ah == 0x3F:
            self._read_handle(r[BX], r[CX], cpu.s[DS], r[DX])
        elif ah == 0x40:
            self._write_handle(r[BX], r[CX], cpu.s[DS], r[DX])
        elif ah == 0x41:
            p = self.host_path(self._asciiz(cpu.s[DS], r[DX]))
            try:
                p.unlink()
                self._ok()
            except FileNotFoundError:
                self._err(2)
            except OSError:
                self._err(5)
        elif ah == 0x42:
            f = self.files.get(r[BX])
            if f is None:
                self._err(6)
                return
            off = (r[CX] << 16) | r[DX]
            if al != 0 and off & 0x80000000:
                off -= 1 << 32
            try:
                pos = f.seek(off, al if al in (0, 1, 2) else 0)
            except OSError:
                self._err(1)
                return
            r[DX], r[AX] = (pos >> 16) & 0xFFFF, pos & 0xFFFF
            self._ok()
        elif ah == 0x44:
            if al == 0x00:
                r[DX] = 0x80D3 if r[BX] < 3 else 0x0002
                self._ok()
            else:
                self._err(1)
        elif ah == 0x47:
            cpu.wb(cpu.s[DS], r[SI], 0)
            self._ok()
        elif ah == 0x48:
            self._alloc(r[BX])
        elif ah == 0x49:
            if self.blocks.pop(cpu.s[ES], None) is None:
                self._err(9)
            else:
                self._ok()
        elif ah == 0x4A:
            self._resize(cpu.s[ES], r[BX])
        elif ah in (0x51, 0x62):
            r[BX] = PSP_SEG
        else:
            raise CpuFault("dos", f"INT 21h funcao {ah:02X}h nao suportada pelo emulador")

    def _open(self, name: str, mode: str | None) -> None:
        if mode is None:
            self._err(12)
            return
        h = self._new_handle()
        if h is None:
            self._err(4)
            return
        p = self.host_path(name)
        try:
            if mode == "create":
                f = open(p, "w+b")  # noqa: SIM115
            elif mode == "read":
                f = open(p, "rb")  # noqa: SIM115
            else:
                f = open(p, "r+b")  # noqa: SIM115
        except FileNotFoundError:
            self._err(2 if p.parent.is_dir() else 3)
            return
        except OSError:
            self._err(5)
            return
        self.files[h] = f
        self.cpu.r[AX] = h
        self._ok()

    def _read_handle(self, h: int, n: int, seg: int, off: int) -> None:
        cpu = self.cpu
        if h == 0 and h not in self.files:
            if not self._stdin_buf:
                line = self._read_line(126, echo_lf=True)
                self._stdin_buf.extend(line + [0x0D, 0x0A])
            data = bytes(self._stdin_buf[:n])
            del self._stdin_buf[:n]
        else:
            f = self.files.get(h)
            if f is None:
                self._err(6)
                return
            try:
                data = f.read(n)
            except OSError:
                self._err(5)
                return
        for k, c in enumerate(data):
            cpu.wb(seg, off + k, c)
        cpu.r[AX] = len(data)
        self._ok()

    def _write_handle(self, h: int, n: int, seg: int, off: int) -> None:
        cpu = self.cpu
        data = bytes(cpu.rb(seg, off + k) for k in range(n))
        if h in (1, 2) and h not in self.files:
            for c in data:
                self._dos_out(c)
        elif h in (3, 4) and h not in self.files:
            pass
        else:
            f = self.files.get(h)
            if f is None:
                self._err(6)
                return
            try:
                if n == 0:
                    f.truncate()
                else:
                    f.write(data)
            except OSError:
                self._err(5)
                return
        cpu.r[AX] = n
        self._ok()

    def _free_ranges(self, ignore: int | None = None) -> list[tuple[int, int]]:
        """Intervalos livres (inicio, fim) entre os blocos; cada bloco tem 1 paragrafo de MCB antes."""
        used = sorted((s - 1, s + size) for s, size in self.blocks.items() if s != ignore)
        out, cur = [], PSP_SEG - 1
        for a, b in used:
            if a > cur:
                out.append((cur, a))
            cur = max(cur, b)
        if cur < MEM_TOP:
            out.append((cur, MEM_TOP))
        return out

    def _alloc(self, paras: int) -> None:
        best = 0
        for a, b in self._free_ranges():
            avail = b - a - 1
            if avail >= paras:
                seg = a + 1
                self.blocks[seg] = paras
                self.cpu.r[AX] = seg
                self._ok()
                return
            best = max(best, avail)
        self.cpu.r[BX] = max(best, 0)
        self._err(8)

    def _resize(self, seg: int, paras: int) -> None:
        if seg not in self.blocks:
            self._err(9)
            return
        nxt = min((s - 1 for s in self.blocks if s > seg), default=MEM_TOP)
        avail = nxt - seg
        if paras > avail:
            self.cpu.r[BX] = avail
            self._err(8)
            return
        self.blocks[seg] = paras
        self._ok()

    # ------------------------------------------------------------ estado para o depurador
    # ------------------------------------------------------------ depuracao: historico e watchpoints
    def enable_history(self, capacity: int = HISTORY_DEFAULT) -> None:
        """Liga o historico (diario de desfazer) das ultimas ``capacity`` instrucoes; 0 desliga."""
        self.history = collections.deque(maxlen=capacity) if capacity else None
        self._je = None
        self._update_hooks()

    def set_watches(self, ranges: dict[int, tuple[int, int, str]]) -> None:
        """Watchpoints: id -> (inicio linear, tamanho, "w" | "r" | "rw")."""
        self.watches = {}
        self.watch_ranges = {}
        for wid, (start, size, kind) in ranges.items():
            self.watch_ranges[wid] = (start, size)
            for a in range(start, start + size):
                self.watches[a & 0xFFFFF] = (wid, kind)
        self._update_hooks()

    def _update_hooks(self) -> None:
        """Troca o acesso a memoria da CPU so quando preciso: sem historico nem watch, custo zero."""
        cpu = self.cpu
        for name in ("wb", "ww", "rb", "rw"):
            cpu.__dict__.pop(name, None)
        kinds = {k for _wid, k in self.watches.values()}
        if self.history is not None or any("w" in k for k in kinds):
            cpu.wb = self._t_wb
            cpu.ww = self._t_ww
        if any("r" in k for k in kinds):
            cpu.rb = self._t_rb
            cpu.rw = self._t_rw

    def _t_wb(self, seg: int, off: int, v: int) -> None:
        self._poke(((seg << 4) + (off & 0xFFFF)) & 0xFFFFF, v & 0xFF)

    def _t_ww(self, seg: int, off: int, v: int) -> None:
        base = seg << 4
        self._poke((base + (off & 0xFFFF)) & 0xFFFFF, v & 0xFF)
        self._poke((base + ((off + 1) & 0xFFFF)) & 0xFFFFF, (v >> 8) & 0xFF)

    def _t_rb(self, seg: int, off: int) -> int:
        lin = ((seg << 4) + (off & 0xFFFF)) & 0xFFFFF
        if lin in self.watches:
            self._watch_access(lin, "r")
        return self.mem[lin]

    def _t_rw(self, seg: int, off: int) -> int:
        base = seg << 4
        a = (base + (off & 0xFFFF)) & 0xFFFFF
        b = (base + ((off + 1) & 0xFFFF)) & 0xFFFFF
        w = self.watches
        if a in w or b in w:
            self._watch_access(a if a in w else b, "r")
        return self.mem[a] | self.mem[b] << 8

    def _watch_access(self, lin: int, access: str) -> None:
        wid, kind = self.watches[lin]
        if access not in kind or self.watch_hit is not None:
            return
        start, size = self.watch_ranges[wid]
        self.watch_hit = {"id": wid, "addr": lin, "access": access, "old": bytes(self.mem[start:start + size])}

    def _poke(self, lin: int, v: int) -> None:
        """Escrita de um byte que o historico desfaz e os watchpoints veem (CPU e BIOS/DOS)."""
        m = self.mem
        je = self._je
        if je is not None:
            je.append((lin, m[lin]))
        if self.watches and lin in self.watches:
            self._watch_access(lin, "w")
        m[lin] = v

    def _poke_block(self, lin: int, data: bytes) -> None:
        m = self.mem
        end = lin + len(data)
        je = self._je
        if je is not None:
            je.append((lin, bytes(m[lin:end])))
        if self.watches:
            for wid, (start, size) in self.watch_ranges.items():
                if start < end and lin < start + size:
                    self._watch_access(max(start, lin), "w")
                    break
        m[lin:end] = data

    def _note_soft(self) -> None:
        """Guarda (uma vez por instrucao) o estado do BIOS/DOS que nao mora na memoria."""
        je = self._je
        if je is not None and self._soft_for is not je:
            self._soft_for = je
            je.append((-2, (self._pending_scan, None if self._line is None else list(self._line), bytes(self._stdin_buf),
                     self.dta, dict(self.blocks), list(self.dac), self._dac_w, self._dac_r, list(self._dac_comp),
                     self._dac_rcomp, self._retrace, self._pit_flip, self._pit_latch, self.last_scan, self.port61,
                     self._ticks, len(self.output), self._chain,
                     {h: f.tell() for h, f in self.files.items() if hasattr(f, "tell")},
                     (list(self.pit_reload), list(self.pit_mode), list(self.pit_access), list(self._pit_wlo),
                      list(self._pit_rflip), list(self._pit_latched), list(self._pit_t0), self._irq0_t0,
                      self.pic_mask, self._isr, self._p60_full, self._kbd_e0))))

    def _restore_soft(self, st: tuple) -> None:
        (self._pending_scan, line, stdin, self.dta, blocks, dac, self._dac_w, self._dac_r, comp, self._dac_rcomp,
         self._retrace, self._pit_flip, self._pit_latch, self.last_scan, self.port61, self._ticks, nout, self._chain,
         pos, x6) = st
        (reload, mode, access, wlo, rflip, latched, t0, self._irq0_t0, self.pic_mask, self._isr, self._p60_full,
         self._kbd_e0) = x6
        self.pit_reload, self.pit_mode, self.pit_access = list(reload), list(mode), list(access)
        self._pit_wlo, self._pit_rflip, self._pit_latched, self._pit_t0 = list(wlo), list(rflip), list(latched), list(t0)
        self._speaker_update()
        self._line = None if line is None else list(line)
        self._stdin_buf = bytearray(stdin)
        self.blocks = dict(blocks)
        self.dac = list(dac)
        self._dac_comp = list(comp)
        del self.output[nout:]
        for h, at in pos.items():
            f = self.files.get(h)
            if f is not None:
                f.seek(at)

    def _int_break_at(self, lin: int) -> bool:
        """Breakpoint de interrupcao: para antes de um INT n (opcionalmente so com aquele AH)."""
        m = self.mem
        if m[lin] != 0xCD:
            return False
        n = m[(lin + 1) & 0xFFFFF]
        ah = self.cpu.r[AX] >> 8
        for bn, bah in self.int_breaks:
            if bn == n and (bah is None or bah == ah):
                self.int_hit = (bn, bah)
                return True
        return False

    def _drop_partial(self) -> None:
        """A instrucao nao terminou (espera de tecla, falta que volta o IP): sai do historico."""
        h = self.history
        je = self._je
        if h and je is not None and h[-1][0] is je:
            self._restore_entry(h.pop())
        self._je = None

    def undo(self) -> str | None:
        """Desfaz a ultima instrucao do historico. None se voltou; senao, por que nao da para voltar."""
        h = self.history
        if h is None:
            return "o historico esta desligado"
        if not h:
            return "o historico acabou: nao ha instrucao anterior guardada"
        barrier = next((v for k, v in h[-1][0] if k == -3), None)
        if barrier:
            return f"a instrucao anterior teve efeito no disco que nao volta: {barrier}"
        self._restore_entry(h.pop())
        return None

    def _restore_entry(self, entry: tuple) -> None:
        writes, _cs, ip, flags, regs, count = entry
        m = self.mem
        for lin, old in reversed(writes):
            if lin >= 0:
                if isinstance(old, int):
                    m[lin] = old
                else:
                    m[lin:lin + len(old)] = old
            elif lin == -1:
                with self._cond:
                    self.keys.appendleft(old)
            elif lin == -2:
                self._restore_soft(old)
            elif lin == -4:
                self.hw_keys.appendleft(old)
        cpu = self.cpu
        cpu.r[:] = regs[:8]
        cpu.rh[:] = regs[8:16]
        cpu.s[:] = regs[16:]
        cpu.ip = ip
        cpu.flags = flags
        cpu.count = count
        self.exited = False
        self.watch_hit = None

    def recent(self, limit: int) -> list[tuple[int, int]]:
        """(CS, IP) das ultimas instrucoes executadas, da mais antiga para a mais recente."""
        h = self.history
        if not h:
            return []
        k = min(limit, len(h))
        return [(e[1], e[2]) for e in list(itertools.islice(reversed(h), k))[::-1]]

    def history_writes(self, index_from_end: int) -> list[tuple[int, object]]:
        """Escritas na memoria da entrada ``index_from_end`` (1 = ultima instrucao)."""
        return [(a, v) for a, v in self.history[-index_from_end][0] if a >= 0]

    def registers(self) -> dict[str, int]:
        """Registradores de 16 bits e (X8) os de 32 bits e FS/GS do 386."""
        c = self.cpu
        r, s, h = c.r, c.s, c.rh
        out = {"ax": r[AX], "bx": r[BX], "cx": r[CX], "dx": r[DX], "si": r[SI], "di": r[DI], "bp": r[BP],
               "sp": r[SP], "cs": s[CS], "ds": s[DS], "es": s[ES], "ss": s[SS], "ip": c.ip, "flags": c.flags,
               "fs": s[4], "gs": s[5]}
        for name, k in (("eax", AX), ("ebx", BX), ("ecx", CX), ("edx", DX), ("esi", SI), ("edi", DI), ("ebp", BP),
                        ("esp", SP)):
            out[name] = h[k] << 16 | r[k]
        return out

    def linear(self, seg: int, off: int) -> int:
        return ((seg << 4) + (off & 0xFFFF)) & 0xFFFFF

    def pc(self) -> int:
        return self.linear(self.cpu.s[CS], self.cpu.ip)

    def read(self, lin: int, size: int) -> bytes:
        lin &= 0xFFFFF
        end = min(lin + size, len(self.mem))
        return bytes(self.mem[lin:end])

    def write(self, lin: int, data: bytes) -> None:
        if self.history:
            self.history.clear()        # memoria mudada por fora: o historico deixa de valer
        self.mem[lin:lin + len(data)] = data


def run_com(path: Path, keys: str = "", args: str = "", limit: int = 10_000_000) -> tuple[Machine, RunStop]:
    """Executa um .COM ate o fim (uso em testes e na linha de comando)."""
    m = Machine(Path(path).parent, timer=False, blocking_input=False)
    m.load_program_file(Path(path), args)
    if keys:
        m.feed_text(keys)
    st = m.run(limit)
    return m, st


__all__ = ["Machine", "RunStop", "run_com", "SPECIAL_KEYS", "DOS_ERRORS", "PSP_SEG", "default_palette"]
