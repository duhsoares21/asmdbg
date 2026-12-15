"""Instrucoes de 386 em modo real (X8): a tabela de opcodes com o prefixo 66h (operandos de 32 bits),
o mapa de dois bytes 0Fh e as instrucoes de string com 32 bits ou enderecamento de 32 bits.

Fica separado de ``cpu.py`` para o caminho de 16 bits continuar com os tratadores originais (sem
custo de decidir o tamanho em cada instrucao): ``Cpu.ops32`` comeca como copia de ``Cpu.ops`` e so
os opcodes que mudam com o tamanho do operando sao trocados aqui.
"""

from __future__ import annotations

from asmdbg.dos.cpu import (AX, BP, BX, CF, CS, CX, DF, DI, DS, DX, ES, FLAGS_MASK, FS, GS, OF, PARITY, PF, SF, SI, SP,
                            SS, ZF, CpuFault, _s8, _s16, _s32)

_M32 = 0xFFFFFFFF


def _ip32(cpu, v: int) -> None:
    """EIP de 32 bits no modo real: acima de FFFFh e #GP."""
    v &= _M32
    if v > 0xFFFF:
        raise CpuFault("gp", f"EIP {v:08X}h passa do limite de 64 KiB do segmento de codigo no modo real (#GP)")
    cpu.ip = v


# ----------------------------------------------------------------- tabela com 66h
def build_table32(cpu) -> None:
    t = cpu.ops32
    for row in range(8):
        for k in (1, 3, 5):
            t[row * 8 + k] = lambda op, c=cpu: _alu32(c, op)
    for opc in (0x06, 0x0E, 0x16, 0x1E):
        t[opc] = lambda op, c=cpu: c.push32(c.s[op >> 3])
    for opc in (0x07, 0x17, 0x1F):
        t[opc] = lambda op, c=cpu: _pop_sreg32(c, op >> 3)
    for k in range(8):
        t[0x40 + k] = lambda op, c=cpu: c.s32(op & 7, c.incdec(c.g32(op & 7), False, 2))
        t[0x48 + k] = lambda op, c=cpu: c.s32(op & 7, c.incdec(c.g32(op & 7), True, 2))
        t[0x50 + k] = lambda op, c=cpu: c.push32(c.g32(op & 7))
        t[0x58 + k] = lambda op, c=cpu: c.s32(op & 7, c.pop32())
        t[0xB8 + k] = lambda op, c=cpu: c.s32(op & 7, c.fd())
    for k in range(1, 8):
        t[0x90 + k] = lambda op, c=cpu: _xchg_eax(c, op & 7)
    t[0x60] = lambda op, c=cpu: _pushad(c)
    t[0x61] = lambda op, c=cpu: _popad(c)
    t[0x68] = lambda op, c=cpu: c.push32(c.fd())
    t[0x6A] = lambda op, c=cpu: c.push32(c.fsb() & _M32)
    t[0x69] = t[0x6B] = lambda op, c=cpu: _imul_imm32(c, op)
    t[0x81] = t[0x83] = lambda op, c=cpu: _grp1_32(c, op)
    t[0x85] = lambda op, c=cpu: _test32(c)
    t[0x87] = lambda op, c=cpu: _xchg32(c)
    t[0x89] = t[0x8B] = lambda op, c=cpu: _mov32(c, op)
    t[0x8D] = lambda op, c=cpu: _lea32(c)
    t[0x8F] = lambda op, c=cpu: _pop_rm32(c)
    t[0x98] = lambda op, c=cpu: c.s32(AX, _s16(c.r[AX]) & _M32)                       # cwde
    t[0x99] = lambda op, c=cpu: c.s32(DX, _M32 if c.rh[AX] & 0x8000 else 0)           # cdq
    t[0x9A] = lambda op, c=cpu: _call_far32(c)
    t[0x9C] = lambda op, c=cpu: c.push32(c.flags & 0xFFFF)                           # pushfd (VM/RF = 0)
    t[0x9D] = lambda op, c=cpu: setattr(c, "flags", (c.pop32() & FLAGS_MASK) | 0x0002)
    t[0xA9] = lambda op, c=cpu: c.alu(4, c.g32(AX), c.fd(), 2)
    t[0xC1] = t[0xD1] = t[0xD3] = lambda op, c=cpu: _grp2_32(c, op)
    t[0xC2] = t[0xC3] = lambda op, c=cpu: _ret32(c, op)
    t[0xC4] = t[0xC5] = lambda op, c=cpu: _lxs32(c, ES if op == 0xC4 else DS)
    t[0xC7] = lambda op, c=cpu: _mov_imm32(c)
    t[0xC8] = lambda op, c=cpu: _enter32(c)
    t[0xC9] = lambda op, c=cpu: _leave32(c)
    t[0xCA] = t[0xCB] = lambda op, c=cpu: _retf32(c, op)
    t[0xCF] = lambda op, c=cpu: _iret32(c)
    t[0xE5] = t[0xED] = lambda op, c=cpu: _in32(c, op)
    t[0xE7] = t[0xEF] = lambda op, c=cpu: _out32(c, op)
    t[0xE8] = lambda op, c=cpu: _call_rel32(c)
    t[0xE9] = lambda op, c=cpu: _jmp_rel32(c)
    t[0xEA] = lambda op, c=cpu: _jmp_far32(c)
    t[0xF7] = lambda op, c=cpu: _grp3_32(c)
    t[0xFF] = lambda op, c=cpu: _grp5_32(c)


def _alu32(cpu, op: int) -> None:
    kind, aop = op & 7, op >> 3
    if kind == 1:
        reg = cpu.modrm()
        r = cpu.alu(aop, cpu.get_rm32(), cpu.g32(reg), 2)
        if aop != 7:
            cpu.set_rm32(r)
    elif kind == 3:
        reg = cpu.modrm()
        r = cpu.alu(aop, cpu.g32(reg), cpu.get_rm32(), 2)
        if aop != 7:
            cpu.s32(reg, r)
    else:
        r = cpu.alu(aop, cpu.g32(AX), cpu.fd(), 2)
        if aop != 7:
            cpu.s32(AX, r)


def _pop_sreg32(cpu, k: int) -> None:
    cpu.s[k] = cpu.pop32() & 0xFFFF


def _xchg_eax(cpu, k: int) -> None:
    a, b = cpu.g32(AX), cpu.g32(k)
    cpu.s32(AX, b)
    cpu.s32(k, a)


def _pushad(cpu) -> None:
    esp = cpu.g32(SP)
    for k in (AX, CX, DX, BX):
        cpu.push32(cpu.g32(k))
    cpu.push32(esp)
    for k in (BP, SI, DI):
        cpu.push32(cpu.g32(k))


def _popad(cpu) -> None:
    for k in (DI, SI, BP):
        cpu.s32(k, cpu.pop32())
    cpu.pop32()
    for k in (BX, DX, CX, AX):
        cpu.s32(k, cpu.pop32())


def _imul_imm32(cpu, op: int) -> None:
    reg = cpu.modrm()
    a = _s32(cpu.get_rm32())
    b = cpu.fsb() if op == 0x6B else _s32(cpu.fd())
    _imul_store(cpu, reg, a * b, 2)


def _imul_store(cpu, reg: int, res: int, w: int) -> None:
    if w == 2:
        lo = res & _M32
        cpu.s32(reg, lo)
        cpu.set_flag(CF | OF, res != _s32(lo))
    else:
        lo = res & 0xFFFF
        cpu.r[reg] = lo
        cpu.set_flag(CF | OF, res != _s16(lo))


def _grp1_32(cpu, op: int) -> None:
    aop = cpu.modrm()
    v = cpu.get_rm32()
    imm = cpu.fd() if op == 0x81 else cpu.fsb() & _M32
    r = cpu.alu(aop, v, imm, 2)
    if aop != 7:
        cpu.set_rm32(r)


def _test32(cpu) -> None:
    reg = cpu.modrm()
    cpu.alu(4, cpu.get_rm32(), cpu.g32(reg), 2)


def _xchg32(cpu) -> None:
    reg = cpu.modrm()
    a = cpu.get_rm32()
    cpu.set_rm32(cpu.g32(reg))
    cpu.s32(reg, a)


def _mov32(cpu, op: int) -> None:
    reg = cpu.modrm()
    if op == 0x89:
        cpu.set_rm32(cpu.g32(reg))
    else:
        cpu.s32(reg, cpu.get_rm32())


def _lea32(cpu) -> None:
    reg = cpu.modrm()
    cpu._need_mem("lea")
    cpu.s32(reg, cpu.ea_off)


def _pop_rm32(cpu) -> None:
    v = cpu.pop32()
    cpu.modrm()
    cpu.set_rm32(v)


def _call_far32(cpu) -> None:
    off = cpu.fd()
    seg = cpu.fw()
    cpu.push32(cpu.s[CS])
    cpu.push32(cpu.ip)
    cpu.s[CS] = seg
    _ip32(cpu, off)


def _jmp_far32(cpu) -> None:
    off = cpu.fd()
    seg = cpu.fw()
    cpu.s[CS] = seg
    _ip32(cpu, off)


def _grp2_32(cpu, op: int) -> None:
    sop = cpu.modrm()
    if op == 0xC1:
        cnt = cpu.fb()
    elif op == 0xD1:
        cnt = 1
    else:
        cnt = cpu.r[CX] & 0xFF
    cpu.set_rm32(cpu.shift(sop, cpu.get_rm32(), cnt, 2))


def _ret32(cpu, op: int) -> None:
    n = cpu.fw() if op == 0xC2 else 0
    _ip32(cpu, cpu.pop32())
    cpu.r[SP] = (cpu.r[SP] + n) & 0xFFFF


def _retf32(cpu, op: int) -> None:
    n = cpu.fw() if op == 0xCA else 0
    ip = cpu.pop32()
    cpu.s[CS] = cpu.pop32() & 0xFFFF
    _ip32(cpu, ip)
    cpu.r[SP] = (cpu.r[SP] + n) & 0xFFFF


def _iret32(cpu) -> None:
    ip = cpu.pop32()
    cpu.s[CS] = cpu.pop32() & 0xFFFF
    cpu.flags = (cpu.pop32() & FLAGS_MASK) | 0x0002
    _ip32(cpu, ip)


def _lxs32(cpu, sreg: int) -> None:
    reg = cpu.modrm()
    cpu._need_mem("les/lds/lss/lfs/lgs")
    off = cpu.rd(cpu.ea_seg, cpu.ea_off) if cpu.osz else cpu.rw(cpu.ea_seg, cpu.ea_off)
    seg = cpu.rw(cpu.ea_seg, cpu.ea_off + (4 if cpu.osz else 2))
    cpu.set_reg(reg, off, 2 if cpu.osz else 1)
    cpu.s[sreg] = seg
    if sreg >= FS:
        cpu.used32 = True


def _mov_imm32(cpu) -> None:
    cpu.modrm()
    cpu.set_rm32(cpu.fd())


def _enter32(cpu) -> None:
    size = cpu.fw()
    level = cpu.fb() & 0x1F
    cpu.push32(cpu.g32(BP))
    frame = cpu.g32(SP)
    if level:
        bp = cpu.g32(BP)
        for _ in range(1, level):
            bp = (bp - 4) & 0xFFFF
            cpu.push32(cpu.rd(cpu.s[SS], bp))
        cpu.push32(frame)
    cpu.s32(BP, frame)
    cpu.r[SP] = (cpu.r[SP] - size) & 0xFFFF


def _leave32(cpu) -> None:
    cpu.r[SP] = cpu.r[BP]
    cpu.s32(BP, cpu.pop32())


def _in32(cpu, op: int) -> None:
    port = cpu.fb() if op < 0xE8 else cpu.r[DX]
    lo = cpu.port_in(port, 1) & 0xFFFF
    hi = cpu.port_in((port + 2) & 0xFFFF, 1) & 0xFFFF
    cpu.s32(AX, hi << 16 | lo)


def _out32(cpu, op: int) -> None:
    port = cpu.fb() if op < 0xE8 else cpu.r[DX]
    v = cpu.g32(AX)
    cpu.port_out(port, v & 0xFFFF, 1)
    cpu.port_out((port + 2) & 0xFFFF, v >> 16, 1)


def _jmp_rel32(cpu) -> None:
    d = cpu.fd()                      # o destino e relativo ao fim da instrucao (IP depois do deslocamento)
    _ip32(cpu, cpu.ip + d)


def _call_rel32(cpu) -> None:
    d = cpu.fd()
    cpu.push32(cpu.ip)
    _ip32(cpu, cpu.ip + d)


def _grp3_32(cpu) -> None:
    sub = cpu.modrm()
    v = cpu.get_rm32()
    if sub < 2:
        cpu.alu(4, v, cpu.fd(), 2)
    elif sub == 2:
        cpu.set_rm32(~v & _M32)
    elif sub == 3:
        cpu.set_rm32(cpu.alu(5, 0, v, 2))
    elif sub == 4:
        res = cpu.g32(AX) * v
        cpu.s32(AX, res)
        cpu.s32(DX, res >> 32)
        cpu.set_flag(CF | OF, res >> 32)
    elif sub == 5:
        res = _s32(cpu.g32(AX)) * _s32(v)
        cpu.s32(AX, res & _M32)
        cpu.s32(DX, (res >> 32) & _M32)
        cpu.set_flag(CF | OF, res != _s32(res & _M32))
    elif sub == 6:
        if v == 0:
            cpu.divide_error()
            return
        n = cpu.g32(DX) << 32 | cpu.g32(AX)
        q, rem = divmod(n, v)
        if q > _M32:
            cpu.divide_error()
            return
        cpu.s32(AX, q)
        cpu.s32(DX, rem)
    else:
        if v == 0:
            cpu.divide_error()
            return
        n = cpu.g32(DX) << 32 | cpu.g32(AX)
        n = n - (1 << 64) if n >> 63 else n
        d = _s32(v)
        q = abs(n) // abs(d)
        if (n < 0) != (d < 0):
            q = -q
        rem = n - q * d
        if q < -0x80000000 or q > 0x7FFFFFFF:
            cpu.divide_error()
            return
        cpu.s32(AX, q & _M32)
        cpu.s32(DX, rem & _M32)


def _grp5_32(cpu) -> None:
    sub = cpu.modrm()
    if sub < 2:
        cpu.set_rm32(cpu.incdec(cpu.get_rm32(), sub == 1, 2))
    elif sub == 2:
        target = cpu.get_rm32()
        cpu.push32(cpu.ip)
        _ip32(cpu, target)
    elif sub == 3:
        cpu._need_mem("call far")
        off, seg = cpu.rd(cpu.ea_seg, cpu.ea_off), cpu.rw(cpu.ea_seg, cpu.ea_off + 4)
        cpu.push32(cpu.s[CS])
        cpu.push32(cpu.ip)
        cpu.s[CS] = seg
        _ip32(cpu, off)
    elif sub == 4:
        _ip32(cpu, cpu.get_rm32())
    elif sub == 5:
        cpu._need_mem("jmp far")
        off, seg = cpu.rd(cpu.ea_seg, cpu.ea_off), cpu.rw(cpu.ea_seg, cpu.ea_off + 4)
        cpu.s[CS] = seg
        _ip32(cpu, off)
    elif sub == 6:
        cpu.push32(cpu.get_rm32())
    else:
        raise CpuFault("invalid", "codificacao invalida FFh /7")


# ----------------------------------------------------------------- strings
def string_op(cpu, op: int) -> None:
    """movs/stos/lods/cmps/scas/ins/outs com 66h (dword) e/ou 67h (ESI/EDI/ECX)."""
    w = 0 if not op & 1 else (2 if cpu.osz else 1)
    size = (1, 2, 4)[w]
    delta = -size if cpu.flags & DF else size
    kind = op & 0xFE
    a32 = cpu.asz
    am = _M32 if a32 else 0xFFFF
    src = cpu._data_seg()
    es = cpu.s[ES]
    rep = cpu.rep

    def idx(k: int) -> int:
        return cpu.g32(k) if a32 else cpu.r[k]

    def setidx(k: int, v: int) -> None:
        if a32:
            cpu.s32(k, v & am)
        else:
            cpu.r[k] = v & 0xFFFF

    def chk(off: int) -> int:
        if off > 0xFFFF:
            raise CpuFault("gp", f"ESI/EDI = {off:08X}h passa do limite de 64 KiB do segmento no modo real (#GP)")
        return off

    def rd(seg: int, off: int) -> int:
        off = chk(off)
        return cpu.rd(seg, off) if w == 2 else cpu.rw(seg, off) if w else cpu.rb(seg, off)

    def wr(seg: int, off: int, v: int) -> None:
        off = chk(off)
        if w == 2:
            cpu.wd(seg, off, v)
        elif w:
            cpu.ww(seg, off, v)
        else:
            cpu.wb(seg, off, v)

    if rep and idx(CX) == 0:
        return
    while True:
        si, di = idx(SI), idx(DI)
        if kind == 0xA4:
            wr(es, di, rd(src, si))
            setidx(SI, si + delta)
            setidx(DI, di + delta)
        elif kind == 0xAA:
            wr(es, di, cpu.get_reg(AX, w))
            setidx(DI, di + delta)
        elif kind == 0xAC:
            cpu.set_reg(AX, rd(src, si), w)
            setidx(SI, si + delta)
        elif kind == 0xA6:
            cpu.alu(7, rd(src, si), rd(es, di), w)
            setidx(SI, si + delta)
            setidx(DI, di + delta)
        elif kind == 0xAE:
            cpu.alu(7, cpu.get_reg(AX, w), rd(es, di), w)
            setidx(DI, di + delta)
        elif kind == 0x6C:
            if w == 2:
                v = (cpu.port_in(cpu.r[DX], 1) & 0xFFFF) | (cpu.port_in((cpu.r[DX] + 2) & 0xFFFF, 1) & 0xFFFF) << 16
            else:
                v = cpu.port_in(cpu.r[DX], w)
            wr(es, di, v)
            setidx(DI, di + delta)
        else:
            v = rd(src, si)
            if w == 2:
                cpu.port_out(cpu.r[DX], v & 0xFFFF, 1)
                cpu.port_out((cpu.r[DX] + 2) & 0xFFFF, v >> 16, 1)
            else:
                cpu.port_out(cpu.r[DX], v, w)
            setidx(SI, si + delta)
        if not rep:
            return
        cx = (idx(CX) - 1) & am
        setidx(CX, cx)
        if cx == 0:
            return
        if kind == 0xA6 or kind == 0xAE:
            z = cpu.flags & ZF
            if (rep == 0xF3 and not z) or (rep == 0xF2 and z):
                return


# ----------------------------------------------------------------- 0Fh
def op_0f(cpu, b: int) -> None:
    w = 2 if cpu.osz else 1
    if 0x80 <= b <= 0x8F:                                   # jcc near
        if cpu.osz:
            d = _s32(cpu.fd())
            if cpu.cond(b & 0xF):
                _ip32(cpu, cpu.ip + d)
        else:
            d = cpu.fw()
            if cpu.cond(b & 0xF):
                cpu.ip = (cpu.ip + d) & 0xFFFF
        return
    if 0x90 <= b <= 0x9F:                                   # setcc
        cpu.modrm()
        cpu.set_rm8(1 if cpu.cond(b & 0xF) else 0)
        return
    if b in (0xA0, 0xA8):                                   # push fs / push gs
        cpu.used32 = True
        v = cpu.s[FS if b == 0xA0 else GS]
        cpu.push32(v) if cpu.osz else cpu.push(v)
        return
    if b in (0xA1, 0xA9):                                   # pop fs / pop gs
        cpu.used32 = True
        cpu.s[FS if b == 0xA1 else GS] = (cpu.pop32() if cpu.osz else cpu.pop()) & 0xFFFF
        return
    if b in (0xA3, 0xAB, 0xB3, 0xBB):                       # bt/bts/btr/btc r/m, reg
        reg = cpu.modrm()
        bit = cpu.get_reg(reg, w)
        _bt(cpu, {0xA3: 0, 0xAB: 1, 0xB3: 2, 0xBB: 3}[b], bit, w, signed=True)
        return
    if b == 0xBA:                                           # bt/bts/btr/btc r/m, imm8
        sub = cpu.modrm()
        if sub < 4:
            raise CpuFault("invalid", f"codificacao invalida 0Fh BAh /{sub}")
        _bt(cpu, sub - 4, cpu.fb(), w, signed=False)
        return
    if b in (0xA4, 0xA5, 0xAC, 0xAD):                       # shld / shrd
        reg = cpu.modrm()
        cnt = cpu.fb() if b in (0xA4, 0xAC) else cpu.r[CX] & 0xFF
        cpu.set_rm(dshift(cpu, b >= 0xAC, cpu.get_rm(w), cpu.get_reg(reg, w), cnt, w), w)
        return
    if b == 0xAF:                                           # imul r, r/m
        reg = cpu.modrm()
        if w == 2:
            _imul_store(cpu, reg, _s32(cpu.g32(reg)) * _s32(cpu.get_rm32()), 2)
        else:
            _imul_store(cpu, reg, _s16(cpu.r[reg]) * _s16(cpu.get_rm16()), 1)
        return
    if b in (0xB2, 0xB4, 0xB5):                             # lss / lfs / lgs
        _lxs32(cpu, {0xB2: SS, 0xB4: FS, 0xB5: GS}[b])
        return
    if b in (0xB6, 0xB7, 0xBE, 0xBF):                       # movzx / movsx
        reg = cpu.modrm()
        if b & 1:
            v = cpu.get_rm16()
            if b == 0xBF:
                v = _s16(v)
        else:
            v = cpu.get_rm8()
            if b == 0xBE:
                v = _s8(v)
        cpu.set_reg(reg, v & _M32, w)
        return
    if b in (0xBC, 0xBD):                                   # bsf / bsr
        reg = cpu.modrm()
        v = cpu.get_rm(w)
        if v == 0:
            cpu.flags |= ZF                                 # destino fica como estava
            return
        cpu.flags &= ~ZF
        cpu.set_reg(reg, (v & -v).bit_length() - 1 if b == 0xBC else v.bit_length() - 1, w)
        return
    if 0xC8 <= b <= 0xCF or b in (0xA2, 0xB0, 0xB1, 0xC0, 0xC1, 0x08, 0x09):
        names = {0xA2: "cpuid", 0xB0: "cmpxchg", 0xB1: "cmpxchg", 0xC0: "xadd", 0xC1: "xadd", 0x08: "invd",
                 0x09: "wbinvd"}
        name = names.get(b, "bswap")
        raise CpuFault("unsupported", f"{name} (0Fh {b:02X}h) e de 486 ou posterior: o emulador e um 386 em modo real")
    if b in (0x00, 0x01, 0x02, 0x03, 0x06, 0x20, 0x21, 0x22, 0x23, 0x24, 0x26):
        raise CpuFault("unsupported", f"instrucao de sistema (0Fh {b:02X}h: tabelas de descritores, registradores de "
                                      "controle/depuracao, modo protegido) nao suportada: o emulador roda o 386 so em "
                                      "modo real")
    raise CpuFault("invalid", f"opcode invalido 0Fh {b:02X}h")


def _bt(cpu, kind: int, bit: int, w: int, signed: bool) -> None:
    """kind: 0 bt, 1 bts, 2 btr, 3 btc. Com registrador como indice e operando de memoria, o indice
    (com sinal) escolhe a word/dword a partir do endereco, como no 386."""
    bits = 32 if w == 2 else 16
    size = bits // 8
    if cpu.ea_reg is None and signed:
        sb = _s32(bit) if w == 2 else _s16(bit & 0xFFFF)
        cpu.ea_off = (cpu.ea_off + (sb >> (5 if w == 2 else 4)) * size) & 0xFFFF
    bit &= bits - 1
    v = cpu.get_rm(w)
    cpu.set_flag(CF, (v >> bit) & 1)
    if kind == 0:
        return
    if kind == 1:
        v |= 1 << bit
    elif kind == 2:
        v &= ~(1 << bit)
    else:
        v ^= 1 << bit
    cpu.set_rm(v & ((1 << bits) - 1), w)


def dshift(cpu, right: bool, dest: int, src: int, cnt: int, w: int) -> int:
    """shld/shrd: desloca dest e completa com os bits de src. Contagem mascarada em 5 bits; com 16 bits e
    contagem acima de 16 o resultado e indefinido pela Intel (aqui: segue deslocando pela concatenacao)."""
    cnt &= 0x1F
    if cnt == 0:
        return dest
    bits = 32 if w == 2 else 16
    m = (1 << bits) - 1
    if right:
        cat = (src << bits) | dest
        r = (cat >> cnt) & m
        cf = (cat >> (cnt - 1)) & 1
    else:
        cat = (dest << bits) | src
        r = ((cat << cnt) >> bits) & m
        cf = (cat >> (2 * bits - cnt)) & 1
    top = bits - 1
    f = cpu.flags & ~(CF | OF | SF | ZF | PF)
    if cf:
        f |= CF
    if ((r ^ dest) >> top) & 1:                              # OF (definido so com contagem 1): mudou o sinal
        f |= OF
    if r >> top:
        f |= SF
    if r == 0:
        f |= ZF
    if PARITY[r & 0xFF]:
        f |= PF
    cpu.flags = f
    return r


__all__ = ["build_table32", "op_0f", "string_op", "dshift"]
