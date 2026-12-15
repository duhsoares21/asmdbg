"""X8: 386 em modo real no emulador de DOS.

As operacoes de 32 bits e as instrucoes novas do 386 (bt*, bsf/bsr, imul de 2 operandos, shld/shrd)
sao comparadas com a CPU real do host (tests/dos_oracle.c), passando pela decodificacao de verdade
(prefixo 66h e mapa 0Fh). So os flags que a Intel define entram na comparacao. Programas montados
pelo NASM com ``cpu 386`` exercitam enderecamento de 32 bits, FS/GS, movzx/movsx, setcc, strings de
dword, pushad/popad, lfs e o #GP de offset acima de FFFFh.
"""

from __future__ import annotations

import random
import subprocess
from pathlib import Path

import pytest

from asmdbg.dos.cpu import AF, AX, BX, CF, CS, CX, DX, OF, PF, SF, ZF, Cpu
from asmdbg.dos.disasm import decode
from asmdbg.dos.machine import run_com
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
    exe = tmp_path_factory.mktemp("oracle386") / "dos_oracle.exe"
    r = subprocess.run([GCC, "-O1", "-o", str(exe), str(HERE / "dos_oracle.c")], capture_output=True, text=True,
                       env=resolve().env())
    assert r.returncode == 0, r.stderr
    return exe


def _ask(exe: Path, cases: list[tuple]) -> list[tuple[int, int, int]]:
    inp = "".join(f"{op} {w} {a} {b} {cf} {c}\n" for op, w, a, b, cf, c in cases)
    r = subprocess.run([str(exe)], input=inp, capture_output=True, text=True, check=True)
    out = []
    for line in r.stdout.splitlines():
        x, y, f = line.split()
        out.append((int(x), int(y), int(f)))
    assert len(out) == len(cases)
    return out


ALU = {"add": 0, "or": 1, "adc": 2, "sbb": 3, "and": 4, "sub": 5, "xor": 6, "cmp": 7}
SHIFTS = {"rol": 0, "ror": 1, "rcl": 2, "rcr": 3, "shl": 4, "shr": 5, "sar": 7}
GRP3 = {"mul": 4, "imul": 5, "div": 6, "idiv": 7}
BT = {"bt": 0xA3, "bts": 0xAB, "btr": 0xB3, "btc": 0xBB}

_CPU = Cpu(bytearray(0x100000))


def _exec(code: bytes, eax: int, ebx: int, edx: int = 0, ecx: int = 0, cf: int = 0) -> Cpu:
    """Roda uma instrucao a partir de 0000:0500 com EAX/EBX/ECX/EDX dados."""
    cpu = _CPU
    cpu.mem[0x500:0x500 + len(code)] = code
    cpu.s[CS], cpu.ip = 0, 0x500
    cpu.flags = 0x202 | cf
    cpu.s32(AX, eax)
    cpu.s32(BX, ebx)
    cpu.s32(CX, ecx)
    cpu.s32(DX, edx)
    cpu.step()
    assert cpu.ip == 0x500 + len(code)
    return cpu


def _emulate(op: str, w: int, a: int, b: int, cf: int, c: int) -> tuple[int, int, int]:
    pre = b"\x66" if w == 32 else b""
    m = 0xFFFFFFFF if w == 32 else 0xFFFF
    if op in ALU:
        cpu = _exec(pre + bytes((ALU[op] << 3 | 1, 0xD8)), a, b, cf=cf)          # op eax, ebx
    elif op in ("inc", "dec"):
        cpu = _exec(pre + bytes((0x40 if op == "inc" else 0x48,)), a, 0, cf=cf)
    elif op == "neg":
        cpu = _exec(pre + b"\xF7\xD8", a, 0, cf=cf)
    elif op in SHIFTS:
        cpu = _exec(pre + bytes((0xD3, 0xC0 | SHIFTS[op] << 3)), a, 0, ecx=b, cf=cf)   # op eax, cl
    elif op in GRP3:
        cpu = _exec(pre + bytes((0xF7, 0xC0 | GRP3[op] << 3 | 3)), a & m, b, edx=a >> w, cf=cf)
        return cpu.g32(AX) & m, cpu.g32(DX) & m, cpu.flags
    elif op in BT:
        cpu = _exec(pre + bytes((0x0F, BT[op], 0xD8)), a, b, cf=cf)               # bt eax, ebx
    elif op in ("bsf", "bsr"):
        cpu = _exec(pre + bytes((0x0F, 0xBC if op == "bsf" else 0xBD, 0xC3)), a, b, cf=cf)   # bsf eax, ebx
    elif op == "imul2":
        cpu = _exec(pre + b"\x0F\xAF\xC3", a, b, cf=cf)                          # imul eax, ebx
    elif op in ("shld", "shrd"):
        cpu = _exec(pre + bytes((0x0F, 0xA5 if op == "shld" else 0xAD, 0xD8)), a, b, ecx=c, cf=cf)
    else:
        raise AssertionError(op)
    return cpu.g32(AX) & m, 0, cpu.flags


def _mask(op: str, w: int, b: int, c: int) -> int:
    if op in ("and", "or", "xor"):
        return ALL & ~AF
    if op in ("mul", "imul", "imul2"):
        return CF | OF
    if op in ("div", "idiv"):
        return 0
    if op in BT:
        return CF
    if op in ("bsf", "bsr"):
        return ZF
    if op in ("shld", "shrd"):
        cnt = c & 0x1F
        if cnt == 0:
            return ALL
        return (CF | SF | ZF | PF) | (OF if cnt == 1 else 0)
    if op in SHIFTS:
        cnt = b & 0x1F
        if cnt == 0:
            return ALL
        if op in ("rol", "ror", "rcl", "rcr"):
            return CF | (OF if cnt == 1 else 0)
        mk = ALL & ~AF
        if cnt != 1:
            mk &= ~OF
        if op in ("shl", "shr") and cnt >= w:
            mk &= ~CF
        return mk
    return ALL


def _values(w: int, rng: random.Random, n: int) -> list[int]:
    m = (1 << w) - 1
    edge = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, m, m - 1, 1 << (w - 1), (1 << (w - 1)) - 1]
    return sorted({v & m for v in edge}) + [rng.randint(0, m) for _ in range(n)]


def _div_ok(op: str, w: int, a: int, b: int) -> bool:
    if b == 0:
        return False
    if op == "div":
        return a // b < (1 << w)
    sa = a - (1 << 2 * w) if a >> (2 * w - 1) else a
    sb = b - (1 << w) if b >> (w - 1) else b
    q = abs(sa) // abs(sb)
    q = -q if (sa < 0) != (sb < 0) else q
    return -(1 << (w - 1)) <= q < (1 << (w - 1))


def test_32bit_alu_shifts_muldiv_match_real_cpu(oracle):
    rng = random.Random(386)
    w = 32
    vals = _values(w, rng, 60)
    cases = []
    for op in list(ALU) + ["inc", "dec", "neg"]:
        for a in vals:
            for b in rng.sample(vals, 6):
                cases.append((op, w, a, b, rng.randint(0, 1), 0))
    for op in SHIFTS:
        for a in vals:
            for b in rng.sample([0, 1, 2, 7, 8, 15, 16, 17, 31, 32, 33, 255], 5):
                cases.append((op, w, a, b, rng.randint(0, 1), 0))
    for op in ("mul", "imul"):
        for a in vals:
            for b in rng.sample(vals, 5):
                cases.append((op, w, a, b, 0, 0))
    for op in ("div", "idiv"):
        while sum(1 for x in cases if x[0] == op) < 300:
            a = rng.choice([rng.randint(0, (1 << 64) - 1), rng.randint(0, 0xFFFFFFFF), rng.randint(0, 0x7FFF)])
            b = rng.choice(vals)
            if _div_ok(op, w, a, b):
                cases.append((op, w, a, b, 0, 0))
    _compare(oracle, cases)


@pytest.mark.parametrize("w", [16, 32])
def test_386_instructions_match_real_cpu(oracle, w):
    rng = random.Random(1986 + w)
    vals = _values(w, rng, 50)
    cases = []
    for op in BT:
        for a in vals:
            for b in rng.sample(range(0, 2 * w), 6):
                cases.append((op, w, a, b, rng.randint(0, 1), 0))
    for op in ("bsf", "bsr"):
        for a in vals:
            for b in vals[:40]:
                if b:                                   # fonte 0: destino indefinido pela Intel
                    cases.append((op, w, a, b, 0, 0))
    for a in vals:
        for b in rng.sample(vals, 6):
            cases.append(("imul2", w, a, b, 0, 0))
    counts = [0, 1, 2, 3, 7, 8, 15, 16] + ([17, 24, 31, 32, 33] if w == 32 else [])
    for op in ("shld", "shrd"):
        for a in vals:
            for b in rng.sample(vals, 4):
                for c in rng.sample(counts, 3):
                    cases.append((op, w, a, b, rng.randint(0, 1), c))
    _compare(oracle, cases)


def _compare(oracle, cases) -> None:
    real = _ask(oracle, cases)
    bad = []
    for case, (r1, r2, rf) in zip(cases, real):
        op, w, a, b, cf, c = case
        e1, e2, ef = _emulate(op, w, a, b, cf, c)
        mk = _mask(op, w, b, c)
        if (e1, e2) != (r1, r2) or (ef & mk) != (rf & mk):
            bad.append(f"{op}{w} a={a:#x} b={b:#x} c={c} cf={cf}: emulador {e1:#x},{e2:#x} f={ef & mk:#05x}; "
                       f"cpu {r1:#x},{r2:#x} f={rf & mk:#05x}")
    assert not bad, f"{len(bad)} de {len(cases)} diferentes:\n" + "\n".join(bad[:30])


# ----------------------------------------------------------------- programas
def _run(tmp_path: Path, body: str, limit: int = 2_000_000):
    src = tmp_path / "t.asm"
    src.write_text("bits 16\ncpu 386\norg 100h\n" + body, encoding="utf-8")
    out = tmp_path / "t.com"
    r = subprocess.run([NASM, "-f", "bin", "-o", str(out), str(src)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return run_com(out, limit=limit)


@needs_nasm
def test_32bit_registers_addressing_and_extensions(tmp_path):
    m, st = _run(tmp_path, """
    mov eax, 12345678h
    mov ax, 0BEEFh              ; escrita de 16 bits preserva a metade alta
    mov [v1], eax
    xor ebx, ebx
    mov bx, tab
    mov ecx, 2
    mov edx, [ebx+ecx*4]        ; enderecamento de 32 bits com SIB
    mov [v2], edx
    lea esi, [ecx*8+ebx+3]
    mov [v3], esi
    mov al, -5
    movsx edi, al
    mov [v4], edi
    movzx ebp, byte [tab+1]
    mov [v5], ebp
    cmp eax, 0
    setnz byte [v6]
    mov eax, 7
    cdq
    mov ecx, -2
    idiv ecx                    ; 7 / -2 = -3 resto 1
    mov [v7], eax
    mov [v7+4], edx
    pushad
    xor eax, eax
    popad
    bsr eax, dword [tab+8]
    mov [v8], al
    mov eax, 4C00h
    int 21h
tab: dd 11h, 22h, 0C0000000h
v1: dd 0
v2: dd 0
v3: dd 0
v4: dd 0
v5: dd 0
v6: db 0
v7: dd 0, 0
v8: db 0
""")
    assert st.reason == "exited", st
    base = m.linear(m.cpu.s[CS], 0)
    sym = _syms(tmp_path)

    def d(name: str, off: int = 0) -> int:
        return int.from_bytes(m.read(base + sym[name] + off, 4), "little")

    assert d("v1") == 0x1234BEEF
    assert d("v2") == 0xC0000000
    assert d("v3") == sym["tab"] + 16 + 3
    assert d("v4") == 0xFFFFFFFB
    assert d("v5") == 0
    assert m.read(base + sym["v6"], 1) == b"\x01"
    assert d("v7") == 0xFFFFFFFD and d("v7", 4) == 1
    assert m.read(base + sym["v8"], 1) == bytes((31,))
    assert m.cpu.used32


def _syms(tmp_path: Path) -> dict[str, int]:
    """Offsets dos labels pelo map do NASM (sem o org)."""
    from asmdbg.dos.srcmap import parse_map

    src = tmp_path / "t.asm"
    mp = tmp_path / "t.map"
    text = src.read_text(encoding="utf-8") + f"\n[map all {mp.as_posix()}]\n"
    src2 = tmp_path / "t2.asm"
    src2.write_text(text, encoding="utf-8")
    subprocess.run([NASM, "-f", "bin", "-o", str(tmp_path / "t2.com"), str(src2)], check=True, capture_output=True)
    _sections, symbols = parse_map(mp.read_text(encoding="utf-8"))
    return symbols


@needs_nasm
def test_fs_gs_strings_loops_and_far_pointers(tmp_path):
    m, st = _run(tmp_path, """
    mov ax, 0B800h
    mov fs, ax
    mov word [fs:0], 0741h      ; 'A' na tela pelo FS
    push ds
    pop gs
    mov byte [gs:marca], 1
    cld
    mov si, src
    mov di, dst
    mov cx, 2
    rep movsd                   ; 2 dwords
    mov ecx, 3
    xor eax, eax
conta:
    inc eax
    loop conta, ecx             ; ECX como contador (67h)
    mov [voltas], eax
    lfs bx, [ptr]
    mov ax, fs
    mov [seg_lido], ax
    cmp ax, ax
    je near longe               ; jcc near (0Fh 84h)
    times 200 db 90h
longe:
    mov eax, 4C00h
    int 21h
src: dd 11223344h, 55667788h
dst: dd 0, 0
marca: db 0
voltas: dd 0
ptr: dw 1234h, 0ABCDh
seg_lido: dw 0
""")
    assert st.reason == "exited", st
    base = m.linear(m.cpu.s[CS], 0)
    sym = _syms(tmp_path)
    assert m.read(0xB8000, 2) == b"\x41\x07"
    assert m.read(base + sym["marca"], 1) == b"\x01"
    assert m.read(base + sym["dst"], 8) == bytes.fromhex("4433221188776655")
    assert int.from_bytes(m.read(base + sym["voltas"], 4), "little") == 3
    assert m.read(base + sym["seg_lido"], 2) == b"\xCD\xAB"
    assert m.cpu.r[BX] == 0x1234


@needs_nasm
def test_offset_above_64k_is_gp_and_486_stops(tmp_path):
    m, st = _run(tmp_path, "mov ebx, 10000h\nmov al, [ebx]\nret\n")
    assert st.reason == "fault" and st.kind == "gp" and "64 KiB" in st.message
    m, st = _run(tmp_path, "mov ebx, 10000h\nlea eax, [ebx+ebx]\nmov [v], eax\nret\nv: dd 0\n")
    assert st.reason == "exited" and m.cpu.g32(AX) == 0x20000           # lea nao acessa a memoria
    m, st = _run(tmp_path, "cpu 586\ncpuid\nret\n")
    assert st.reason == "fault" and st.kind == "unsupported" and "486" in st.message


def test_jmp_rel32_counts_from_the_next_instruction():
    """66 E9 rel32: o destino conta a partir do fim da instrucao, como no jmp rel16 (o jmp de 32 bits
    somava o deslocamento ao IP de antes de le-lo; achado pelo teste diferencial do nucleo em C)."""
    cpu = Cpu(bytearray(0x100000))
    cpu.mem[0x500:0x506] = bytes((0x66, 0xE9, 0x10, 0x00, 0x00, 0x00))
    cpu.s[CS], cpu.ip = 0, 0x500
    cpu.step()
    assert cpu.ip == 0x506 + 0x10


@needs_nasm
def test_cpu_detection_sees_a_386(tmp_path):
    """Deteccao classica: bits 12-15 do FLAGS presos em 1 = 8086; todos em 0 = 286; IOPL/NT gravaveis = 386."""
    m, st = _run(tmp_path, """
    pushf
    pop ax
    and ax, 0FFFh
    push ax
    popf
    pushf
    pop ax
    and ax, 0F000h
    cmp ax, 0F000h
    je e8086
    or ax, 7000h
    push ax
    popf
    pushf
    pop ax
    test ax, 7000h
    jz e286
    mov al, 3
    jmp fim
e8086:
    mov al, 0
    jmp fim
e286:
    mov al, 2
fim:
    mov ah, 4Ch
    int 21h
""")
    assert st.reason == "exited" and st.code == 3


def test_disassembler_386():
    def dis(code: bytes) -> str:
        return decode(lambda off: code[off] if off < len(code) else 0, 0).text

    assert dis(b"\x66\xB8\x78\x56\x34\x12") == "mov eax, 0x12345678"
    assert dis(b"\x66\x01\xD8") == "add eax, ebx"
    assert dis(b"\x0F\xB6\xC3") == "movzx ax, byte bl" or dis(b"\x0F\xB6\xC3") == "movzx ax, bl"
    assert dis(b"\x67\x8B\x14\x8B").startswith("mov dx, [ebx+ecx*4")
    assert dis(b"\x64\x8B\x07") == "mov ax, [fs:bx]"
    assert dis(b"\x0F\x94\xC0") == "setz al"
    assert dis(b"\x0F\xA3\xD8") == "bt ax, bx"
    assert dis(b"\x66\x0F\xA4\xD8\x04") == "shld eax, ebx, 4"
    assert dis(b"\x66\x60") == "pushad"
    assert dis(b"\x66\xA5") == "movsd"
    assert dis(b"\x0F\x84\x10\x00").startswith("jz near")
    assert dis(b"\x0F\xA0") == "push fs"


def test_register_panel_switches_to_386():
    from asmdbg.dos.machine import Machine
    from asmdbg.dos.session import REGISTERS, REGISTERS32, DosSession

    m = Machine(timer=False, blocking_input=False)
    m.load_com(bytes((0x66, 0xB8, 0x01, 0x00, 0x02, 0x00, 0xC3)))   # mov eax, 20001h / ret
    s = DosSession.__new__(DosSession)
    s.machine = m
    assert s.register_names() == REGISTERS
    m.run(limit=1)
    assert s.register_names() == REGISTERS32
    regs = m.registers()
    assert regs["eax"] == 0x20001 and regs["ax"] == 1
