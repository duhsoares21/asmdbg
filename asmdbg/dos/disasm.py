"""Disassembler 8086/80186 e 386 em modo real (X8: 66h/67h, FS/GS, mapa 0Fh), sintaxe Intel no estilo
do NASM, numeros em 0x....

``decode(read, ip)`` le os bytes com ``read(offset)`` (offset de 16 bits dentro do CS) e devolve
``Insn(tamanho, texto, tipo)``. ``tipo``: "call", "int", "ret", "jmp", "jcc", "loop", "string"
(com prefixo rep) ou "" — o depurador usa para o "passar por cima" (nexti).
"""

from __future__ import annotations

from dataclasses import dataclass

R16 = ("ax", "cx", "dx", "bx", "sp", "bp", "si", "di")
R32 = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
R8 = ("al", "cl", "dl", "bl", "ah", "ch", "dh", "bh")
SR = ("es", "cs", "ss", "ds", "fs", "gs", "?", "?")
ALU = ("add", "or", "adc", "sbb", "and", "sub", "xor", "cmp")
SHIFT = ("rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar")
GRP3 = ("test", "test", "not", "neg", "mul", "imul", "div", "idiv")
JCC = ("jo", "jno", "jb", "jae", "jz", "jnz", "jbe", "ja", "js", "jns", "jpe", "jpo", "jl", "jge", "jle", "jg")
EA = ("bx+si", "bx+di", "bp+si", "bp+di", "si", "di", "bp", "bx")
STR = {0xA4: "movsb", 0xA5: "movsw", 0xA6: "cmpsb", 0xA7: "cmpsw", 0xAA: "stosb", 0xAB: "stosw", 0xAC: "lodsb",
       0xAD: "lodsw", 0xAE: "scasb", 0xAF: "scasw", 0x6C: "insb", 0x6D: "insw", 0x6E: "outsb", 0x6F: "outsw"}
SIMPLE = {0x27: "daa", 0x2F: "das", 0x37: "aaa", 0x3F: "aas", 0x60: "pusha", 0x61: "popa", 0x90: "nop", 0x98: "cbw",
          0x99: "cwd", 0x9B: "wait", 0x9C: "pushf", 0x9D: "popf", 0x9E: "sahf", 0x9F: "lahf", 0xC9: "leave",
          0xCC: "int3", 0xCE: "into", 0xCF: "iret", 0xD6: "salc", 0xD7: "xlatb", 0xF4: "hlt", 0xF5: "cmc",
          0xF8: "clc", 0xF9: "stc", 0xFA: "cli", 0xFB: "sti", 0xFC: "cld", 0xFD: "std", 0xC3: "ret",
          0xCB: "retf"}


@dataclass(frozen=True)
class Insn:
    size: int
    text: str
    kind: str = ""


def _h(v: int) -> str:
    return f"0x{v:x}" if v > 9 else str(v)


class _Reader:
    def __init__(self, read, ip: int):
        self.read = read
        self.start = ip
        self.ip = ip
        self.osz = False
        self.asz = False

    def d(self) -> int:
        lo = self.w()
        return lo | self.w() << 16

    def v(self) -> int:
        """Imediato do tamanho do operando (16 ou 32 bits)."""
        return self.d() if self.osz else self.w()

    @property
    def R(self) -> tuple:
        return R32 if self.osz else R16

    @property
    def wsz(self) -> int:
        return 2 if self.osz else 1

    def b(self) -> int:
        v = self.read(self.ip & 0xFFFF)
        self.ip += 1
        return v

    def w(self) -> int:
        lo = self.b()
        return lo | self.b() << 8

    def sb(self) -> int:
        v = self.b()
        return v - 256 if v > 127 else v


def decode(read, ip: int) -> Insn:
    r = _Reader(read, ip)
    seg = None
    rep = ""
    lock = ""
    while True:
        op = r.b()
        if op in (0x26, 0x2E, 0x36, 0x3E):
            seg = SR[(op >> 3) & 3]
        elif op in (0x64, 0x65):
            seg = SR[op - 0x60]
        elif op == 0x66:
            r.osz = True
        elif op == 0x67:
            r.asz = True
        elif op in (0xF2, 0xF3):
            rep = "repne " if op == 0xF2 else "rep "
        elif op == 0xF0:
            lock = "lock "
        else:
            break
        if r.ip - r.start > 14:
            break
    text, kind = _body(r, op, seg, rep)
    if rep and op not in STR:
        text = rep + text            # prefixo sem efeito: mostra como esta nos bytes
    return Insn(r.ip - r.start, lock + text, kind)


def _modrm(r: _Reader, seg: str | None):
    """(mod, reg, rm, texto da memoria ou None)."""
    b = r.b()
    mod, reg, rm = b >> 6, (b >> 3) & 7, b & 7
    if mod == 3:
        return mod, reg, rm, None
    if r.asz:
        return mod, reg, rm, f"[{seg + ':' if seg else ''}{_ea32(r, mod, rm)}]"
    if mod == 0 and rm == 6:
        inner = _h(r.w())
    else:
        inner = EA[rm]
        if mod == 1:
            d = r.sb()
            inner += f"-{_h(-d)}" if d < 0 else f"+{_h(d)}"
        elif mod == 2:
            d = r.w()
            inner += f"+{_h(d)}"
    return mod, reg, rm, f"[{seg + ':' if seg else ''}{inner}]"


def _ea32(r: _Reader, mod: int, rm: int) -> str:
    parts = []
    if rm == 4:
        sib = r.b()
        scale, idx, base = sib >> 6, (sib >> 3) & 7, sib & 7
        if base == 5 and mod == 0:
            disp = r.d()
            if idx != 4:
                parts.append(R32[idx] + (f"*{1 << scale}" if scale else ""))
            parts.append(_h(disp))
            return "+".join(parts)
        parts.append(R32[base])
        if idx != 4:
            parts.append(R32[idx] + (f"*{1 << scale}" if scale else ""))
    elif rm == 5 and mod == 0:
        return _h(r.d())
    else:
        parts.append(R32[rm])
    inner = "+".join(parts)
    if mod == 1:
        d = r.sb()
        inner += f"-{_h(-d)}" if d < 0 else f"+{_h(d)}"
    elif mod == 2:
        d = r.d()
        d = d - (1 << 32) if d >> 31 else d
        inner += f"-{_h(-d)}" if d < 0 else f"+{_h(d)}"
    return inner


def _rm(mem, rm: int, w: int, sized: bool) -> str:
    if mem is None:
        return (R8, R16, R32)[w][rm]
    return (("dword ", "word ", "byte ")[(2, 1, 0).index(w)] + mem) if sized else mem


def _w(r: _Reader, op: int) -> int:
    """Tamanho pelo bit 0 do opcode: 0 = byte; 1 = word ou dword (66h)."""
    return r.wsz if op & 1 else 0


_SIMPLE32 = {0x60: "pushad", 0x61: "popad", 0x98: "cwde", 0x99: "cdq", 0x9C: "pushfd", 0x9D: "popfd", 0xCF: "iretd"}


def _body(r: _Reader, op: int, seg, rep: str) -> tuple[str, str]:
    R = r.R
    if op in SIMPLE:
        k = {0xC3: "ret", 0xCB: "ret", 0xCF: "ret", 0xCC: "int"}.get(op, "")
        return (_SIMPLE32.get(op, SIMPLE[op]) if r.osz else SIMPLE[op]), k
    if op < 0x40 and (op & 7) < 6:
        name = ALU[op >> 3]
        k = op & 7
        if k < 4:
            _m, reg, rm, mem = _modrm(r, seg)
            w = _w(r, k)
            a, b = _rm(mem, rm, w, False), (R8, R16, R32)[w][reg]
            return (f"{name} {a}, {b}" if k < 2 else f"{name} {b}, {a}"), ""
        return (f"{name} al, {_h(r.b())}" if k == 4 else f"{name} {R[0]}, {_h(r.v())}"), ""
    if op in (0x06, 0x0E, 0x16, 0x1E):
        return f"push {SR[op >> 3]}", ""
    if op in (0x07, 0x17, 0x1F):
        return f"pop {SR[op >> 3]}", ""
    if 0x40 <= op < 0x60:
        return f"{('inc', 'dec', 'push', 'pop')[(op - 0x40) >> 3]} {R[op & 7]}", ""
    if op == 0x62:
        _m, reg, rm, mem = _modrm(r, seg)
        return f"bound {R16[reg]}, {mem or R16[rm]}", ""
    if op == 0x68:
        return f"push {'dword' if r.osz else 'word'} {_h(r.v())}", ""
    if op == 0x6A:
        return f"push byte {r.sb()}", ""
    if op in (0x69, 0x6B):
        _m, reg, rm, mem = _modrm(r, seg)
        imm = r.sb() if op == 0x6B else r.v()
        return f"imul {R[reg]}, {_rm(mem, rm, r.wsz, False)}, {imm if op == 0x6B else _h(imm)}", ""
    if op in STR:
        s = STR[op]
        if r.osz and s.endswith("w"):
            s = s[:-1] + "d"
        if seg and op in (0xA4, 0xA5, 0xA6, 0xA7, 0xAC, 0xAD, 0x6E, 0x6F):
            s = f"{seg} {s}"
        return rep + s, ("string" if rep else "")
    if 0x70 <= op < 0x80:
        d = r.sb()
        return f"{JCC[op & 15]} {_h((r.ip + d) & 0xFFFF)}", "jcc"
    if 0x80 <= op <= 0x83:
        _m, sub, rm, mem = _modrm(r, seg)
        w = _w(r, op)
        imm = r.sb() if op == 0x83 else (r.v() if op == 0x81 else r.b())
        imm_t = (f"-{_h(-imm)}" if imm < 0 else _h(imm)) if op == 0x83 else _h(imm)
        return f"{ALU[sub]} {_rm(mem, rm, w, True)}, {imm_t}", ""
    if op in (0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x8B):
        _m, reg, rm, mem = _modrm(r, seg)
        w = _w(r, op)
        a, b = _rm(mem, rm, w, False), (R8, R16, R32)[w][reg]
        name = {0x84: "test", 0x85: "test", 0x86: "xchg", 0x87: "xchg"}.get(op, "mov")
        return (f"{name} {b}, {a}" if op in (0x8A, 0x8B) else f"{name} {a}, {b}"), ""
    if op == 0x8C:
        _m, reg, rm, mem = _modrm(r, seg)
        return f"mov {mem or R[rm]}, {SR[reg]}", ""
    if op == 0x8D:
        _m, reg, rm, mem = _modrm(r, seg)
        return f"lea {R[reg]}, {mem or R[rm]}", ""
    if op == 0x8E:
        _m, reg, rm, mem = _modrm(r, seg)
        return f"mov {SR[reg]}, {mem or R16[rm]}", ""
    if op == 0x8F:
        _m, _reg, rm, mem = _modrm(r, seg)
        return f"pop {_rm(mem, rm, r.wsz, True)}", ""
    if 0x91 <= op <= 0x97:
        return f"xchg {R[0]}, {R[op & 7]}", ""
    if op in (0x9A, 0xEA):
        off = r.v()
        sg = r.w()
        return f"{'call' if op == 0x9A else 'jmp'} {sg:#06x}:{off:#06x}", ("call" if op == 0x9A else "jmp")
    if 0xA0 <= op <= 0xA3:
        mem = f"[{seg + ':' if seg else ''}{_h(r.d() if r.asz else r.w())}]"
        reg = R[0] if op & 1 else "al"
        return (f"mov {reg}, {mem}" if op < 0xA2 else f"mov {mem}, {reg}"), ""
    if op == 0xA8:
        return f"test al, {_h(r.b())}", ""
    if op == 0xA9:
        return f"test {R[0]}, {_h(r.v())}", ""
    if 0xB0 <= op < 0xB8:
        return f"mov {R8[op & 7]}, {_h(r.b())}", ""
    if 0xB8 <= op < 0xC0:
        return f"mov {R[op & 7]}, {_h(r.v())}", ""
    if op in (0xC0, 0xC1, 0xD0, 0xD1, 0xD2, 0xD3):
        _m, sub, rm, mem = _modrm(r, seg)
        cnt = _h(r.b()) if op in (0xC0, 0xC1) else ("1" if op in (0xD0, 0xD1) else "cl")
        return f"{SHIFT[sub]} {_rm(mem, rm, _w(r, op), True)}, {cnt}", ""
    if op in (0xC2, 0xCA):
        return f"{'ret' if op == 0xC2 else 'retf'} {_h(r.w())}", "ret"
    if op in (0xC4, 0xC5):
        _m, reg, rm, mem = _modrm(r, seg)
        return f"{'les' if op == 0xC4 else 'lds'} {R[reg]}, {mem or R[rm]}", ""
    if op in (0xC6, 0xC7):
        _m, _sub, rm, mem = _modrm(r, seg)
        imm = r.v() if op & 1 else r.b()
        return f"mov {_rm(mem, rm, _w(r, op), True)}, {_h(imm)}", ""
    if op == 0xC8:
        size = r.w()
        return f"enter {_h(size)}, {r.b()}", ""
    if op == 0xCD:
        return f"int {r.b():#04x}", "int"
    if op in (0xD4, 0xD5):
        base = r.b()
        name = "aam" if op == 0xD4 else "aad"
        return (name if base == 10 else f"{name} {_h(base)}"), ""
    if 0xD8 <= op <= 0xDF:
        _m, _reg, rm, mem = _modrm(r, seg)
        return f"esc {op - 0xD8}, {mem or R16[rm]}", ""
    if 0xE0 <= op <= 0xE3:
        d = r.sb()
        names = ('loopne', 'loope', 'loop', 'jecxz' if r.asz else 'jcxz')
        return f"{names[op - 0xE0]} {_h((r.ip + d) & 0xFFFF)}", "loop"
    acc = R[0] if op & 1 else "al"
    if op in (0xE4, 0xE5):
        return f"in {acc}, {_h(r.b())}", ""
    if op in (0xE6, 0xE7):
        return f"out {_h(r.b())}, {acc}", ""
    if op in (0xEC, 0xED):
        return f"in {acc}, dx", ""
    if op in (0xEE, 0xEF):
        return f"out dx, {acc}", ""
    if op == 0xE8:
        d = r.v()
        return f"call {_h((r.ip + d) & 0xFFFF)}", "call"
    if op == 0xE9:
        d = r.v()
        return f"jmp {_h((r.ip + d) & 0xFFFF)}", "jmp"
    if op == 0xEB:
        d = r.sb()
        return f"jmp short {_h((r.ip + d) & 0xFFFF)}", "jmp"
    if op in (0xF6, 0xF7):
        _m, sub, rm, mem = _modrm(r, seg)
        w = _w(r, op)
        if sub < 2:
            imm = r.v() if w else r.b()
            return f"test {_rm(mem, rm, w, True)}, {_h(imm)}", ""
        return f"{GRP3[sub]} {_rm(mem, rm, w, True)}", ""
    if op == 0xFE:
        _m, sub, rm, mem = _modrm(r, seg)
        if sub > 1:
            return "(invalida)", ""
        return f"{('inc', 'dec')[sub]} {_rm(mem, rm, 0, True)}", ""
    if op == 0xFF:
        _m, sub, rm, mem = _modrm(r, seg)
        if sub < 2:
            return f"{('inc', 'dec')[sub]} {_rm(mem, rm, r.wsz, True)}", ""
        if sub in (2, 4):
            return f"{'call' if sub == 2 else 'jmp'} {_rm(mem, rm, r.wsz, False)}", ("call" if sub == 2 else "jmp")
        if sub in (3, 5):
            return f"{'call' if sub == 3 else 'jmp'} far {mem or R[rm]}", ("call" if sub == 3 else "jmp")
        if sub == 6:
            return f"push {_rm(mem, rm, r.wsz, True)}", ""
        return "(invalida)", ""
    if op == 0x0F:
        return _body0f(r, r.b(), seg)
    return f"db {op:#04x}", ""


SETCC = tuple("set" + j[1:] for j in JCC)
BT = {0xA3: "bt", 0xAB: "bts", 0xB3: "btr", 0xBB: "btc"}


def _body0f(r: _Reader, b: int, seg) -> tuple[str, str]:
    R = r.R
    if 0x80 <= b <= 0x8F:
        d = r.v()
        return f"{JCC[b & 15]} near {_h((r.ip + d) & 0xFFFF)}", "jcc"
    if 0x90 <= b <= 0x9F:
        _m, _reg, rm, mem = _modrm(r, seg)
        return f"{SETCC[b & 15]} {_rm(mem, rm, 0, True)}", ""
    if b in (0xA0, 0xA1, 0xA8, 0xA9):
        return f"{'push' if b in (0xA0, 0xA8) else 'pop'} {'fs' if b < 0xA8 else 'gs'}", ""
    if b in BT:
        _m, reg, rm, mem = _modrm(r, seg)
        return f"{BT[b]} {_rm(mem, rm, r.wsz, False)}, {R[reg]}", ""
    if b == 0xBA:
        _m, sub, rm, mem = _modrm(r, seg)
        name = ("?", "?", "?", "?", "bt", "bts", "btr", "btc")[sub]
        return f"{name} {_rm(mem, rm, r.wsz, True)}, {_h(r.b())}", ""
    if b in (0xA4, 0xA5, 0xAC, 0xAD):
        _m, reg, rm, mem = _modrm(r, seg)
        cnt = _h(r.b()) if b in (0xA4, 0xAC) else "cl"
        return f"{'shld' if b < 0xAC else 'shrd'} {_rm(mem, rm, r.wsz, False)}, {R[reg]}, {cnt}", ""
    if b == 0xAF:
        _m, reg, rm, mem = _modrm(r, seg)
        return f"imul {R[reg]}, {_rm(mem, rm, r.wsz, False)}", ""
    if b in (0xB2, 0xB4, 0xB5):
        _m, reg, rm, mem = _modrm(r, seg)
        return f"{ {0xB2: 'lss', 0xB4: 'lfs', 0xB5: 'lgs'}[b]} {R[reg]}, {mem or R[rm]}", ""
    if b in (0xB6, 0xB7, 0xBE, 0xBF):
        _m, reg, rm, mem = _modrm(r, seg)
        return f"{'movzx' if b < 0xBE else 'movsx'} {R[reg]}, {_rm(mem, rm, 1 if b & 1 else 0, True)}", ""
    if b in (0xBC, 0xBD):
        _m, reg, rm, mem = _modrm(r, seg)
        return f"{'bsf' if b == 0xBC else 'bsr'} {R[reg]}, {_rm(mem, rm, r.wsz, False)}", ""
    return f"(0x0f {b:#04x})", ""
