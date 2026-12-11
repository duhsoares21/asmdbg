"""Emulador de DOS (asmdbg/dos): CPU 8086/186, BIOS/DOS, carga do .COM e mapa .asm <-> endereco.

A ULA, os shifts/rotates e mul/div sao comparados com a CPU real do host (tests/dos_oracle.c,
compilado com o gcc do asmdbg): as operacoes de 8 e 16 bits existem iguais no x86-64. So os
flags que a Intel define para cada operacao entram na comparacao.
"""

from __future__ import annotations

import random
import subprocess
from pathlib import Path

import pytest

from asmdbg.dos.cpu import AF, AX, BX, CF, CS, CX, DI, DS, DX, ES, OF, PF, SF, SI, SP, SS, ZF, Cpu
from asmdbg.dos.machine import PSP_SEG, Machine, run_com
from asmdbg.toolchain import resolve

HERE = Path(__file__).resolve().parent
ALL = CF | PF | AF | ZF | SF | OF


def _tool(name: str) -> str | None:
    try:
        return resolve().get(name)
    except Exception:  # noqa: BLE001
        return None


NASM = _tool("nasm")
GCC = _tool("gcc")
needs_nasm = pytest.mark.skipif(NASM is None, reason="precisa do nasm do asmdbg")


@pytest.fixture(scope="module")
def oracle(tmp_path_factory):
    if GCC is None:
        pytest.skip("precisa do gcc do asmdbg")
    exe = tmp_path_factory.mktemp("oracle") / "dos_oracle.exe"
    r = subprocess.run([GCC, "-O1", "-o", str(exe), str(HERE / "dos_oracle.c")], capture_output=True, text=True,
                       env=resolve().env())
    assert r.returncode == 0, r.stderr
    return exe


def _ask(exe: Path, cases: list[tuple]) -> list[tuple[int, int, int]]:
    inp = "".join(f"{op} {w} {a} {b} {cf}\n" for op, w, a, b, cf in cases)
    r = subprocess.run([str(exe)], input=inp, capture_output=True, text=True, check=True)
    out = []
    for line in r.stdout.splitlines():
        x, y, f = line.split()
        out.append((int(x), int(y), int(f)))
    assert len(out) == len(cases)
    return out


def _values(w: int, rng: random.Random, n: int) -> list[int]:
    m = 0xFFFF if w == 16 else 0xFF
    edge = [0, 1, 2, 0x0F, 0x10, 0x7F, 0x80, 0x81, 0xFE, 0xFF] + ([0x7FFF, 0x8000, 0x8001, 0xFFFE, 0xFFFF, 0x100]
                                                                   if w == 16 else [])
    return edge + [rng.randint(0, m) for _ in range(n)]


ALU = {"add": 0, "or": 1, "adc": 2, "sbb": 3, "and": 4, "sub": 5, "xor": 6, "cmp": 7}
SHIFTS = {"rol": 0, "ror": 1, "rcl": 2, "rcr": 3, "shl": 4, "shr": 5, "sar": 7}


_CPU = Cpu(bytearray(0x100000))


def _emulate(op: str, w: int, a: int, b: int, cf: int) -> tuple[int, int, int]:
    cpu = _CPU
    cpu.flags = 0x202 | cf
    ww = 1 if w == 16 else 0
    if op in ALU:
        r = cpu.alu(ALU[op], a, b, ww)
        return (a if op == "cmp" else r), 0, cpu.flags
    if op in ("inc", "dec"):
        return cpu.incdec(a, op == "dec", ww), 0, cpu.flags
    if op == "neg":
        return cpu.alu(5, 0, a, ww), 0, cpu.flags
    if op in SHIFTS:
        return cpu.shift(SHIFTS[op], a, b, ww), 0, cpu.flags
    # mul/imul/div/idiv pela decodificacao de verdade: F6/F7 com r/m = BL/BX
    sub = {"mul": 4, "imul": 5, "div": 6, "idiv": 7}[op]
    cpu.mem[0x500:0x502] = bytes((0xF7 if ww else 0xF6, 0xC0 | sub << 3 | 3))
    cpu.s[CS], cpu.ip = 0, 0x500
    cpu.r[AX] = a & 0xFFFF
    cpu.r[DX] = a >> 16
    cpu.r[BX] = b
    cpu.step()
    if ww:
        return cpu.r[AX], cpu.r[DX], cpu.flags
    return cpu.r[AX], 0, cpu.flags


def _mask(op: str, w: int, b: int) -> int:
    """Flags definidos pela Intel para a operacao (os demais sao indefinidos)."""
    if op in ("and", "or", "xor"):
        return ALL & ~AF
    if op in ("mul", "imul"):
        return CF | OF
    if op in ("div", "idiv"):
        return 0
    if op in SHIFTS:
        cnt = b & 0x1F
        if cnt == 0:
            return ALL
        if op in ("rol", "ror", "rcl", "rcr"):
            return CF | (OF if cnt == 1 else 0)
        m = ALL & ~AF
        if cnt != 1:
            m &= ~OF
        if op in ("shl", "shr") and cnt >= w:
            m &= ~CF
        return m
    return ALL


def _div_ok(op: str, w: int, a: int, b: int) -> bool:
    if b == 0:
        return False
    if op == "div":
        return a // b <= (0xFFFF if w == 16 else 0xFF)
    sa = a - (1 << 2 * w) if a >> (2 * w - 1) else a
    sb = b - (1 << w) if b >> (w - 1) else b
    q = abs(sa) // abs(sb)
    q = -q if (sa < 0) != (sb < 0) else q
    lim = 1 << (w - 1)
    return -lim <= q < lim


@pytest.mark.parametrize("w", [8, 16])
def test_alu_and_shifts_match_real_cpu(oracle, w):
    rng = random.Random(8086 + w)
    cases = []
    vals = _values(w, rng, 120)
    for op in list(ALU) + ["inc", "dec", "neg"]:
        for a in vals:
            for b in rng.sample(vals, 12):
                cases.append((op, w, a, b, rng.randint(0, 1)))
    counts = [0, 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 255]
    for op in SHIFTS:
        for a in vals:
            for b in rng.sample(counts, 6):
                cases.append((op, w, a, b, rng.randint(0, 1)))
    m = 0xFFFF if w == 16 else 0xFF
    for op in ("mul", "imul"):
        for a in vals:
            for b in rng.sample(vals, 8):
                cases.append((op, w, a, b, 0))
    for op in ("div", "idiv"):
        while sum(1 for c in cases if c[0] == op) < 600:
            a = rng.choice([rng.randint(0, (m << w) | m), rng.randint(0, m), rng.randint(0, 0x7F)])
            b = rng.choice(vals)
            if _div_ok(op, w, a, b):
                cases.append((op, w, a, b, 0))
    real = _ask(oracle, cases)
    bad = []
    for case, (r1, r2, rf) in zip(cases, real):
        op, _w, a, b, cf = case
        e1, e2, ef = _emulate(op, w, a, b, cf)
        mk = _mask(op, w, b)
        if (e1, e2) != (r1, r2) or (ef & mk) != (rf & mk):
            bad.append(f"{op}{w} a={a:#x} b={b:#x} cf={cf}: emulador {e1:#x},{e2:#x} f={ef & mk:#05x}; "
                       f"cpu {r1:#x},{r2:#x} f={rf & mk:#05x}")
    assert not bad, f"{len(bad)} de {len(cases)} diferentes:\n" + "\n".join(bad[:30])


def test_conditions_match_comparisons():
    rng = random.Random(1)
    cpu = Cpu(bytearray(0x100000))
    names = ["o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g"]
    vals = _values(16, rng, 60)
    for a in vals:
        for b in rng.sample(vals, 10):
            r = cpu.alu(7, a, b, 1)
            sa, sb = (a - 0x10000 if a & 0x8000 else a), (b - 0x10000 if b & 0x8000 else b)
            expect = {"b": a < b, "ae": a >= b, "e": a == b, "ne": a != b, "be": a <= b, "a": a > b,
                      "l": sa < sb, "ge": sa >= sb, "le": sa <= sb, "g": sa > sb,
                      "s": bool(r & 0x8000), "ns": not r & 0x8000, "o": not -0x8000 <= sa - sb <= 0x7FFF,
                      "no": -0x8000 <= sa - sb <= 0x7FFF, "p": bin(r & 0xFF).count("1") % 2 == 0,
                      "np": bin(r & 0xFF).count("1") % 2 == 1}
            for c, n in enumerate(names):
                assert cpu.cond(c) == expect[n], (n, hex(a), hex(b))


def test_bcd_adjust():
    cpu = Cpu(bytearray(0x100000))

    def run(code: bytes, ax: int, flags: int = 0x202) -> Cpu:
        cpu.mem[0x500:0x500 + len(code)] = code
        cpu.s[CS], cpu.ip, cpu.r[AX], cpu.flags = 0, 0x500, ax, flags
        while cpu.ip < 0x500 + len(code):
            cpu.step()
        return cpu

    # 79h + 35h = AEh; DAA -> 14h com CF (79 + 35 = 114 em BCD)
    run(bytes((0x04, 0x35, 0x27)), 0x79)
    assert cpu.r[AX] & 0xFF == 0x14 and cpu.flags & CF
    # 35h - 47h = EEh; DAS -> 88h com CF (35 - 47 = -12 -> 88 com emprestimo)
    run(bytes((0x2C, 0x47, 0x2F)), 0x35)
    assert cpu.r[AX] & 0xFF == 0x88 and cpu.flags & CF
    # 9 + 8: AAA -> AX = 0107h, CF
    run(bytes((0x04, 0x08, 0x37)), 0x0009)
    assert cpu.r[AX] == 0x0107 and cpu.flags & CF
    # 3 - 5: AAS -> AH-1, AL = 8
    run(bytes((0x2C, 0x05, 0x3F)), 0x0103)
    assert cpu.r[AX] == 0x0008 and cpu.flags & CF
    run(bytes((0xD4, 0x0A)), 0x003F)          # AAM: 63 -> 06 03
    assert cpu.r[AX] == 0x0603
    run(bytes((0xD5, 0x0A)), 0x0603)          # AAD: 06 03 -> 63
    assert cpu.r[AX] == 0x003F


# ------------------------------------------------------------ programas montados com o NASM
def _build(tmp_path: Path, body: str, name: str = "t") -> Path:
    src = tmp_path / f"{name}.asm"
    src.write_text("bits 16\norg 100h\n" + body, encoding="utf-8")
    out = tmp_path / f"{name}.com"
    r = subprocess.run([NASM, "-f", "bin", "-o", str(out), str(src)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return out


def _run(tmp_path: Path, body: str, keys: str = "", limit: int = 2_000_000):
    return run_com(_build(tmp_path, body), keys=keys, limit=limit)


@needs_nasm
def test_hello_exit_code_and_screen(tmp_path):
    m, st = _run(tmp_path, """
    mov ah, 9
    mov dx, msg
    int 21h
    mov ax, 4C2Ah
    int 21h
msg db 'Ola, DOS!', 13, 10, 'linha 2$'
""")
    assert st.reason == "exited" and st.code == 0x2A
    assert m.output_text() == "Ola, DOS!\r\nlinha 2"
    assert m.screen_text()[:2] == ["Ola, DOS!", "linha 2"]
    assert m.cursor() == (1, 7)


@needs_nasm
def test_ret_to_psp_terminates(tmp_path):
    m, st = _run(tmp_path, "mov dl, 'x'\nmov ah, 2\nint 21h\nret\n")
    assert st.reason == "exited" and st.code == 0 and m.output_text() == "x"


@needs_nasm
def test_initial_state_like_dos(tmp_path):
    m = Machine(tmp_path, timer=False, blocking_input=False)
    m.load_com_file(_build(tmp_path, "nop\n"), "  abc")
    c = m.cpu
    assert [c.s[k] for k in (CS, DS, ES, SS)] == [PSP_SEG] * 4
    assert c.ip == 0x100 and c.r[SP] == 0xFFFE and c.rw(PSP_SEG, 0xFFFE) == 0
    assert c.rb(PSP_SEG, 0) == 0xCD and c.rb(PSP_SEG, 1) == 0x20
    tail = bytes(c.rb(PSP_SEG, 0x81 + k) for k in range(c.rb(PSP_SEG, 0x80) + 1))
    assert tail == b"  abc\r"


@needs_nasm
def test_keyboard_input_functions(tmp_path):
    m, st = _run(tmp_path, """
    mov ah, 1          ; le com eco
    int 21h
    mov [c1], al
    mov ah, 8          ; sem eco
    int 21h
    mov [c2], al
    mov ah, 0Ah
    mov dx, buf
    int 21h
    mov ah, 0          ; INT 16h: tecla com scancode
    int 16h
    mov [key], ax
    mov ax, 4C00h
    int 21h
c1 db 0
c2 db 0
key dw 0
buf db 6, 0
    times 8 db 0
""", keys="ab" + "xy\bz123456\n" + "q")
    assert st.reason == "exited"
    base = PSP_SEG << 4
    out = m.output_text()
    assert out == "axy\b \bz123\x07\x07\x07\r"   # eco do 1, nada do 8; linha cheia apita
    data = m.read(base + 0x100, 0x200)
    i = data.index(bytes((6,)))                # buf
    assert data[i + 1] == 5 and data[i + 2:i + 8] == b"xz123\r"
    assert ord("a") in data and ord("b") in data
    k = data.index(b"q\x10")                   # 'q' = scancode 10h
    assert k > 0


@needs_nasm
def test_waiting_for_input_rewinds_and_resumes(tmp_path):
    com = _build(tmp_path, "mov ah, 0Ah\nmov dx, buf\nint 21h\nmov ax, 4C00h\nint 21h\nbuf db 10, 0\ntimes 12 db 0\n")
    m = Machine(tmp_path, timer=False, blocking_input=False)
    m.load_com_file(com)
    m.feed_text("ab")
    st = m.run()
    assert st.reason == "input" and m.cpu.ip == 0x105    # parado no INT 21h, a espera da linha
    assert m.output_text() == "ab"
    m.feed_text("c\n")
    st = m.run()
    assert st.reason == "exited" and m.output_text() == "abc\r"


@needs_nasm
def test_blocking_input_and_interrupt_from_other_thread(tmp_path):
    import threading

    com = _build(tmp_path, "mov ah, 0\nint 16h\nmov ah, 4Ch\nint 21h\n")
    m = Machine(tmp_path, timer=False)
    m.load_com_file(com)
    res = {}
    t = threading.Thread(target=lambda: res.setdefault("st", m.run()))
    t.start()
    for _ in range(100):
        if m.waiting_input:
            break
        threading.Event().wait(0.01)
    assert m.waiting_input
    m.feed_key(0x41)
    t.join(5)
    assert res["st"].reason == "exited" and res["st"].code == 0x41
    # Parar enquanto espera tecla
    m2 = Machine(tmp_path, timer=False)
    m2.load_com_file(com)
    t = threading.Thread(target=lambda: res.__setitem__("st2", m2.run()))
    t.start()
    threading.Event().wait(0.1)
    m2.interrupt()
    t.join(5)
    assert res["st2"].reason == "interrupted" and m2.cpu.ip == 0x102


@needs_nasm
def test_divide_by_zero_stops_on_the_div(tmp_path):
    m, st = _run(tmp_path, "mov ax, 10\nxor bl, bl\nd: div bl\nret\n")
    assert st.reason == "fault" and st.kind == "divide"
    assert m.cpu.ip == 0x105 and "divisao por zero" in st.message


@needs_nasm
def test_divide_overflow_and_user_handler(tmp_path):
    m, st = _run(tmp_path, "mov ax, 1000\nmov bl, 2\ndiv bl\nret\n")      # 500 nao cabe em AL
    assert st.reason == "fault" and st.kind == "divide"
    # tratador proprio do INT 0 (via INT 21h/25h): ajusta e pula a divisao
    m, st = _run(tmp_path, """
    mov ax, 2500h
    mov dx, handler
    int 21h
    mov ax, 10
    xor bl, bl
    div bl
    mov ax, 4C07h
    int 21h
handler:
    push bp
    mov bp, sp
    add word [bp+2], 2      ; IP de retorno: pula o div bl (2 bytes)
    pop bp
    iret
""")
    assert st.reason == "exited" and st.code == 7


@needs_nasm
def test_unsupported_instructions_explain(tmp_path):
    # X8: 386 em modo real roda; o que fica de fora e 486+ e instrucao de sistema
    m, st = _run(tmp_path, "cpu 486\nbswap eax\nret\n")
    assert st.reason == "fault" and st.kind == "unsupported" and "486" in st.message and m.cpu.ip == 0x100
    m, st = _run(tmp_path, "cpu 386\nlgdt [0]\nret\n")
    assert st.reason == "fault" and st.kind == "unsupported" and "modo real" in st.message
    m, st = _run(tmp_path, "fld1\nret\n")
    assert st.reason == "fault" and "x87" in st.message
    m, st = _run(tmp_path, "mov ah, 4Bh\nint 21h\nret\n")
    assert st.reason == "fault" and st.kind == "dos" and "4Bh" in st.message and m.cpu.ip == 0x102


@needs_nasm
def test_strings_stack_and_addressing(tmp_path):
    m, st = _run(tmp_path, """
    cld
    mov si, src
    mov di, dst
    mov cx, 5
    rep movsb               ; copia "hello"
    mov di, src
    mov al, 0
    mov cx, 0FFFFh
    repne scasb             ; strlen("hello") = 5
    not cx
    dec cx
    mov [len], cx
    mov ax, 0B800h
    mov es, ax
    xor di, di
    mov ax, 1E41h           ; 'A' amarelo no azul direto na tela
    stosw
    push ds
    pop es
    mov bx, tbl
    mov si, 2
    mov ax, [bx+si+2]       ; tbl[4] = 30
    mov [v1], ax
    mov bp, sp
    push word 1234h         ; 186
    mov dx, [bp-2]          ; SS por padrao com BP
    mov [v2], dx
    pop dx
    pusha
    mov ax, 0
    popa
    enter 4, 0
    mov word [bp-2], 77h
    mov cx, [bp-2]
    leave
    mov [v3], cx
    imul ax, [tbl+2], 3     ; 186: 20*3
    mov [v4], ax
    shl word [v4], 2        ; 240
    ret
src db 'hello', 0
dst db 0,0,0,0,0
len dw 0
tbl dw 10, 20, 30, 40
v1 dw 0
v2 dw 0
v3 dw 0
v4 dw 0
""")
    assert st.reason == "exited"
    data = m.read((PSP_SEG << 4) + 0x100, 0x100)
    i = data.index(b"hello\x00hello")
    after = data[i + 11:]
    words = [int.from_bytes(after[k:k + 2], "little") for k in range(0, 24, 2)]
    assert words[0] == 5                          # len
    assert words[5:9] == [30, 0x1234, 0x77, 240]  # v1..v4
    assert m.screen_text()[0].startswith("A") and m.read(0xB8001, 1) == b"\x1e"


@needs_nasm
def test_int21_hook_chaining_to_original(tmp_path):
    """O programa instala um INT 21h proprio que conta as chamadas e encadeia no original."""
    m, st = _run(tmp_path, """
    mov ax, 3521h
    int 21h
    mov [old], bx
    mov [old+2], es
    mov ax, 2521h
    mov dx, hook
    int 21h
    mov ah, 2
    mov dl, 'o'
    int 21h
    mov dl, 'k'
    int 21h
    mov ax, 2521h           ; restaura antes de sair
    push ds
    lds dx, [old]
    int 21h
    pop ds
    mov al, [count]
    mov ah, 4Ch
    int 21h
hook:
    inc byte [cs:count]
    jmp far [cs:old]
old dw 0, 0
count db 0
""")
    assert st.reason == "exited" and m.output_text() == "ok"
    assert st.code == 3          # duas saidas + o 25h que restaurou


@needs_nasm
def test_screen_scrolls_and_bios_functions(tmp_path):
    m, st = _run(tmp_path, """
    mov ax, 0003h
    int 10h
    mov cx, 30
.l: mov ah, 0Eh
    mov al, cl
    add al, '@'
    int 10h
    mov al, 13
    int 10h
    mov al, 10
    int 10h
    loop .l
    mov ah, 2               ; cursor em (5, 10)
    xor bh, bh
    mov dx, 050Ah
    int 10h
    mov ax, 0958h           ; 'X' x3 com atributo 4Fh
    mov bx, 004Fh
    mov cx, 3
    int 10h
    mov ah, 3
    int 10h
    mov [pos], dx
    mov ax, 4C00h
    int 21h
pos dw 0
""")
    assert st.reason == "exited"
    scr = m.screen_text()
    # 30 linhas em 25: as 6 primeiras (^, ], \\, ...) rolaram para fora; a ultima linha ficou vazia
    assert scr[23] == "A" and scr[22] == "B" and scr[24] == ""
    assert scr[5][10:13] == "XXX" and m.read(0xB8000 + (5 * 80 + 10) * 2 + 1, 1) == b"\x4f"
    assert m.cursor() == (5, 10)


@needs_nasm
def test_file_io(tmp_path):
    m, st = _run(tmp_path, """
    mov ah, 3Ch
    xor cx, cx
    mov dx, name
    int 21h
    jc fail
    mov bx, ax
    mov ah, 40h
    mov cx, 5
    mov dx, text
    int 21h
    mov ah, 3Eh
    int 21h
    mov ax, 3D00h
    mov dx, name
    int 21h
    jc fail
    mov bx, ax
    mov ah, 3Fh
    mov cx, 10
    mov dx, buf
    int 21h
    mov [got], ax
    mov ah, 3Eh
    int 21h
    mov ax, 3D00h
    mov dx, nope
    int 21h
    mov [err], ax           ; 2 = arquivo nao encontrado
    mov ah, 40h             ; stdout por handle
    mov bx, 1
    mov cx, 5
    mov dx, buf
    int 21h
    mov ax, 4C00h
    int 21h
fail:
    mov ax, 4C01h
    int 21h
name db 'OUT.TXT', 0
nope db 'NAO.TXT', 0
text db 'dados'
buf times 10 db 0
got dw 0
err dw 0
""")
    assert st.reason == "exited" and st.code == 0
    assert (tmp_path / "OUT.TXT").read_bytes() == b"dados"
    assert m.output_text() == "dados"


@needs_nasm
def test_breakpoints_and_single_step(tmp_path):
    com = _build(tmp_path, "mov ax, 1\nmov bx, 2\nadd ax, bx\nmov ah, 4Ch\nint 21h\n")
    m = Machine(tmp_path, timer=False, blocking_input=False)
    m.load_com_file(com)
    base = PSP_SEG << 4
    m.breakpoints = {base + 0x106}          # add ax, bx
    st = m.run()
    assert st.reason == "breakpoint" and m.cpu.ip == 0x106 and m.cpu.r[AX] == 1 and m.cpu.r[BX] == 2
    st = m.run(limit=1)                     # passo: nao para no breakpoint onde ja esta
    assert st.reason == "step" and m.cpu.ip == 0x108 and m.cpu.r[AX] == 3
    st = m.run()
    assert st.reason == "exited" and st.code == 3
    assert m.run().reason == "exited"


@needs_nasm
def test_int3_and_timer_ticks(tmp_path):
    m, st = _run(tmp_path, "int3\nmov ah, 4Ch\nint 21h\n")
    assert st.reason == "int3" and m.cpu.ip == 0x101
    assert m.run().reason == "exited"
    # timer ligado: INT 1Ch instalado pelo programa e chamado pelo INT 8
    com = _build(tmp_path, """
    mov ax, 251Ch
    mov dx, tick
    int 21h
.w: cmp byte [n], 3
    jb .w
    xor ah, ah
    int 1Ah                  ; CX:DX = contador do BIOS
    mov al, dl
    mov ah, 4Ch
    int 21h
tick:
    inc byte [cs:n]
    iret
n db 0
""")
    m = Machine(tmp_path, timer=True, blocking_input=False)
    m.load_com_file(com)
    st = m.run(limit=50_000_000)
    assert st.reason == "exited" and st.code >= 3


@needs_nasm
def test_mode13_and_dac(tmp_path):
    m, st = _run(tmp_path, """
    mov ax, 13h
    int 10h
    mov ax, 0A000h
    mov es, ax
    mov byte [es:320*10+5], 4
    mov dx, 3C8h
    mov al, 4
    out dx, al
    inc dx
    mov al, 63
    out dx, al
    mov al, 0
    out dx, al
    out dx, al
    mov ax, 4C00h
    int 21h
""")
    assert st.reason == "exited" and m.video_mode == 0x13
    assert m.read(0xA0000 + 320 * 10 + 5, 1) == b"\x04" and m.dac[4] == (63, 0, 0)


@needs_nasm
def test_com_source_map(tmp_path):
    from asmdbg.config import ProjectConfig
    from asmdbg.dos.srcmap import com_source_map

    src = tmp_path / "main.asm"
    src.write_text("""bits 16
org 100h
%define SAIDA 4C00h
start:
    mov ah, 9
    mov dx, msg
    int 21h
    call sub1
    mov ax, SAIDA
    int 21h
sub1:
    nop
    ret
section .data
msg db 'oi$'
""", encoding="utf-8")
    cfg = ProjectConfig(root=tmp_path, sources=[src.resolve()], target="com", format="bin")
    sm, _table = com_source_map(cfg)
    base = PSP_SEG << 4
    assert sm.symbol_address("start") == base + 0x100 and sm.symbol_address("sub1") == base + 0x10F
    assert sm.symbol_address("msg") == base + 0x114              # .data alinhada em 4 depois da .text
    cl = sm.lookup(base + 0x100)
    assert cl is not None and cl.site.line == 5 and cl.site.file == src.resolve()
    assert sm.lookup(base + 0x101).site.line == 5               # meio da instrucao
    assert sm.addresses_for(src, 9) == [base + 0x10A]
    assert sorted(sm.lines_of(src)) == [5, 6, 7, 8, 9, 10, 12, 13]
    assert sm.symbol_at(base + 0x110) == "sub1"
    m = Machine(tmp_path, timer=False, blocking_input=False)
    out = tmp_path / "main.com"
    subprocess.run([NASM, "-f", "bin", "-o", str(out), str(src)], check=True)
    m.load_com_file(out)
    m.breakpoints = set(sm.addresses_for(src, 12))
    st = m.run()
    assert st.reason == "breakpoint" and sm.lookup(m.pc()).site.line == 12
    assert m.output_text() == "oi"


def test_registers_view_and_flags_after_popf():
    m = Machine(timer=False, blocking_input=False)
    m.load_com(bytes((0x68, 0xFF, 0xFF, 0x9D, 0xC3)))   # push 0FFFFh / popf / ret
    m.run(limit=2)
    regs = m.registers()
    assert regs["flags"] == 0x7FD7 and regs["ip"] == 0x104      # 386: IOPL/NT gravaveis no modo real
    assert set(regs) == {"ax", "bx", "cx", "dx", "si", "di", "bp", "sp", "cs", "ds", "es", "ss", "ip", "flags",
                         "fs", "gs", "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp"}
    assert regs["sp"] == 0xFFFE and m.cpu.s[DS] == m.cpu.s[ES] == PSP_SEG
    assert m.cpu.r[SI] == 0x100 and m.cpu.r[DI] == 0xFFFE and m.cpu.r[CX] == 0xFF and m.cpu.r[DX] == PSP_SEG
    assert m.cpu.s[SS] == PSP_SEG


def test_memory_allocation():
    m = Machine(timer=False, blocking_input=False)
    m.load_com(bytes((0xC3,)))
    c = m.cpu
    c.s[ES] = PSP_SEG
    c.r[BX] = 0x1000
    c.r[AX] = 0x4A00
    m._int21()                                            # encolhe o programa para 64 KiB
    assert not c.flags & CF
    c.r[AX], c.r[BX] = 0x4800, 0x100
    m._int21()
    seg = c.r[AX]
    assert not c.flags & CF and seg == PSP_SEG + 0x1000 + 1
    c.r[AX], c.r[BX] = 0x4800, 0xFFFF
    m._int21()
    assert c.flags & CF and c.r[AX] == 8 and 0 < c.r[BX] < 0xA000
    c.s[ES], c.r[AX] = seg, 0x4900
    m._int21()
    assert not c.flags & CF


def test_speed_is_usable():
    """Laco apertado: pelo menos ~150 mil instrucoes por segundo (programas de texto rodam na hora)."""
    import time

    m = Machine(timer=False, blocking_input=False)
    # mov cx, 0 / l: add ax, cx / dec cx / jnz l / ret
    m.load_com(bytes((0xB9, 0x00, 0x00, 0x01, 0xC8, 0x49, 0x75, 0xFB, 0xC3)))
    t = time.perf_counter()
    st = m.run()
    dt = time.perf_counter() - t
    assert st.reason == "exited" and m.cpu.count > 196_000
    assert m.cpu.count / dt > 150_000, f"{m.cpu.count / dt:.0f} instr/s"
    assert m.cpu.r[CX] == 0
