"""Processador 8086/80186 e (X8) 386 em modo real.

Conjunto: todo o 8086, as instrucoes do 80186 que o NASM gera em ``bits 16`` sem ``cpu``
(push imediato, imul de 3 operandos, shifts com imediato, pusha/popa, enter/leave, bound,
ins/outs) e o 386 em modo real (X8): registradores de 32 bits pelo prefixo 66h, enderecamento de
32 bits (67h, com SIB), FS/GS, jcc near, setcc, movzx/movsx, bt/bts/btr/btc, bsf/bsr, shld/shrd,
imul de 2 operandos, lss/lfs/lgs, pushad/popad, pushfd/popfd, cwde/cdq. Comportamento nos detalhes
como o de um 386 em modo real: contagem de shift mascarada em 5 bits, ``push sp`` empilha o valor
antigo, divisao por zero para com CS:IP na propria instrucao, offset acima de FFFFh e #GP.

Fora do conjunto (instrucoes de sistema/modo protegido, 486+ como bswap/cpuid, FPU) a execucao para
com ``CpuFault``, explicando o que faltou, em vez de seguir com resultado errado.

Registradores gerais em ``r`` (16 bits baixos) e ``rh`` (16 bits altos do registrador de 32 bits),
na ordem de codificacao do x86 (AX CX DX BX SP BP SI DI); de segmento em ``s`` (ES CS SS DS FS GS).
Escrever em ``r`` preserva a metade alta, como no 386.
"""

from __future__ import annotations

PARITY = bytes(1 if bin(i).count("1") % 2 == 0 else 0 for i in range(256))

CF, PF, AF, ZF, SF, TF, IF, DF, OF = 0x1, 0x4, 0x10, 0x40, 0x80, 0x100, 0x200, 0x400, 0x800
_ARITH = CF | PF | AF | ZF | SF | OF
FLAGS_MASK = 0x7FD5        # bits que existem no FLAGS de 16 bits do 386 (IOPL/NT incluidos); o bit 1 e sempre 1

AX, CX, DX, BX, SP, BP, SI, DI = range(8)
ES, CS, SS, DS, FS, GS = range(6)

REG16 = ("ax", "cx", "dx", "bx", "sp", "bp", "si", "di")
REG32 = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
REG8 = ("al", "cl", "dl", "bl", "ah", "ch", "dh", "bh")
SREG = ("es", "cs", "ss", "ds", "fs", "gs")
_PREFIXES = frozenset((0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3))
_SEG_PREFIX = {0x26: ES, 0x2E: CS, 0x36: SS, 0x3E: DS, 0x64: FS, 0x65: GS}
_SIGN = (0x80, 0x8000, 0x80000000)
_MASK = (0xFF, 0xFFFF, 0xFFFFFFFF)


class CpuFault(Exception):
    """A execucao nao pode seguir. ``kind``: divide, invalid, unsupported, dos, bound..."""

    def __init__(self, kind: str, message: str, rewind: bool = True):
        super().__init__(message)
        self.kind = kind
        self.message = message
        self.rewind = rewind      # CS:IP volta para o inicio da instrucao


def _s8(v: int) -> int:
    return v - 0x100 if v & 0x80 else v


def _s16(v: int) -> int:
    return v - 0x10000 if v & 0x8000 else v


def _s32(v: int) -> int:
    return v - 0x100000000 if v & 0x80000000 else v


class Cpu:
    def __init__(self, mem: bytearray):
        self.mem = mem
        self.r = [0] * 8
        self.rh = [0] * 8             # 386: metade alta de EAX..EDI
        self.s = [0] * 6
        self.ip = 0
        self.flags = 0x0202
        self.count = 0                # instrucoes executadas
        self.start_cs = 0
        self.start_ip = 0
        self.seg_ovr: int | None = None
        self.rep = 0                  # 0, 0xF2 (repne) ou 0xF3 (rep/repe)
        self.osz = False              # prefixo 66h: operando de 32 bits
        self.asz = False              # prefixo 67h: enderecamento de 32 bits
        self.used32 = False           # o programa ja usou 32 bits/FS/GS (o painel mostra EAX...)
        self.last_op = 0              # opcode da ultima instrucao (sem prefixos)
        self.ea_reg: int | None = None
        self.ea_seg = 0
        self.ea_off = 0
        # ganchos da maquina
        self.int_hook = None          # fn(n) -> True se tratou a interrupcao de forma nativa
        self.port_in = lambda port, w: 0xFFFF if w else 0xFF
        self.port_out = lambda port, value, w: None
        self.ops = [self._op_invalid] * 256
        self._build_table()
        self.ops32 = list(self.ops)
        self._build_table32()

    # ------------------------------------------------------------ memoria
    def rb(self, seg: int, off: int) -> int:
        return self.mem[((seg << 4) + (off & 0xFFFF)) & 0xFFFFF]

    def rw(self, seg: int, off: int) -> int:
        m = self.mem
        base = seg << 4
        return m[(base + (off & 0xFFFF)) & 0xFFFFF] | m[(base + ((off + 1) & 0xFFFF)) & 0xFFFFF] << 8

    def wb(self, seg: int, off: int, v: int) -> None:
        self.mem[((seg << 4) + (off & 0xFFFF)) & 0xFFFFF] = v & 0xFF

    def ww(self, seg: int, off: int, v: int) -> None:
        m = self.mem
        base = seg << 4
        m[(base + (off & 0xFFFF)) & 0xFFFFF] = v & 0xFF
        m[(base + ((off + 1) & 0xFFFF)) & 0xFFFFF] = (v >> 8) & 0xFF

    def rd(self, seg: int, off: int) -> int:
        return self.rw(seg, off) | self.rw(seg, off + 2) << 16

    def wd(self, seg: int, off: int, v: int) -> None:
        self.ww(seg, off, v & 0xFFFF)
        self.ww(seg, off + 2, (v >> 16) & 0xFFFF)

    def fb(self) -> int:
        v = self.mem[((self.s[CS] << 4) + self.ip) & 0xFFFFF]
        self.ip = (self.ip + 1) & 0xFFFF
        return v

    def fw(self) -> int:
        lo = self.fb()
        return lo | self.fb() << 8

    def fsb(self) -> int:
        return _s8(self.fb())

    def fd(self) -> int:
        lo = self.fw()
        return lo | self.fw() << 16

    def push32(self, v: int) -> None:
        sp = (self.r[SP] - 4) & 0xFFFF
        self.r[SP] = sp
        self.wd(self.s[SS], sp, v)

    def pop32(self) -> int:
        sp = self.r[SP]
        v = self.rd(self.s[SS], sp)
        self.r[SP] = (sp + 4) & 0xFFFF
        return v

    def g32(self, i: int) -> int:
        return self.rh[i] << 16 | self.r[i]

    def s32(self, i: int, v: int) -> None:
        self.r[i] = v & 0xFFFF
        self.rh[i] = (v >> 16) & 0xFFFF

    def push(self, v: int) -> None:
        sp = (self.r[SP] - 2) & 0xFFFF
        self.r[SP] = sp
        self.ww(self.s[SS], sp, v)

    def pop(self) -> int:
        sp = self.r[SP]
        v = self.rw(self.s[SS], sp)
        self.r[SP] = (sp + 2) & 0xFFFF
        return v

    # ------------------------------------------------------------ registradores
    def get8(self, i: int) -> int:
        return self.r[i] & 0xFF if i < 4 else self.r[i - 4] >> 8

    def set8(self, i: int, v: int) -> None:
        if i < 4:
            self.r[i] = (self.r[i] & 0xFF00) | (v & 0xFF)
        else:
            self.r[i - 4] = (self.r[i - 4] & 0x00FF) | ((v & 0xFF) << 8)

    def set_flag(self, f: int, on) -> None:
        self.flags = (self.flags | f) if on else (self.flags & ~f)

    # ------------------------------------------------------------ ModR/M
    def modrm(self) -> int:
        """Le o byte ModR/M (e o deslocamento); guarda o operando r/m; devolve o campo reg."""
        b = self.fb()
        mod, rm = b >> 6, b & 7
        if mod == 3:
            self.ea_reg = rm
            return (b >> 3) & 7
        self.ea_reg = None
        if self.asz:
            return self._modrm32(b)
        r = self.r
        if mod == 0 and rm == 6:
            off = self.fw()
            seg = DS
        else:
            if rm == 0:
                off = r[BX] + r[SI]
            elif rm == 1:
                off = r[BX] + r[DI]
            elif rm == 2:
                off = r[BP] + r[SI]
            elif rm == 3:
                off = r[BP] + r[DI]
            elif rm == 4:
                off = r[SI]
            elif rm == 5:
                off = r[DI]
            elif rm == 6:
                off = r[BP]
            else:
                off = r[BX]
            seg = SS if rm in (2, 3, 6) else DS
            if mod == 1:
                off += self.fsb()
            elif mod == 2:
                off += self.fw()
        self.ea_off = off & 0xFFFF
        self.ea_seg = self.s[self.seg_ovr if self.seg_ovr is not None else seg]
        return (b >> 3) & 7

    def _modrm32(self, b: int) -> int:
        """Enderecamento de 32 bits (67h): base + indice*escala + deslocamento, com SIB."""
        mod, rm = b >> 6, b & 7
        seg = DS
        if rm == 4:
            sib = self.fb()
            scale, idx, base = sib >> 6, (sib >> 3) & 7, sib & 7
            if base == 5 and mod == 0:
                off = self.fd()
            else:
                off = self.g32(base)
                if base == SP or base == BP:
                    seg = SS
            if idx != 4:
                off += self.g32(idx) << scale
        elif rm == 5 and mod == 0:
            off = self.fd()
        else:
            off = self.g32(rm)
            if rm == BP:
                seg = SS
        if mod == 1:
            off += self.fsb()
        elif mod == 2:
            off += self.fd()
        off &= 0xFFFFFFFF
        if off > 0xFFFF and self.last_op != 0x8D:
            raise CpuFault("gp", f"endereco {off:08X}h passa do limite de 64 KiB do segmento no modo real "
                                 "(excecao 13, #GP): no modo real o offset de 32 bits tem de ficar abaixo de 10000h")
        self.ea_off = off
        self.ea_seg = self.s[self.seg_ovr if self.seg_ovr is not None else seg]
        return (b >> 3) & 7

    def get_rm32(self) -> int:
        if self.ea_reg is not None:
            return self.rh[self.ea_reg] << 16 | self.r[self.ea_reg]
        return self.rd(self.ea_seg, self.ea_off)

    def set_rm32(self, v: int) -> None:
        if self.ea_reg is not None:
            self.s32(self.ea_reg, v)
        else:
            self.wd(self.ea_seg, self.ea_off, v)

    def get_rm(self, w: int) -> int:
        return self.get_rm32() if w == 2 else self.get_rm16() if w else self.get_rm8()

    def set_rm(self, v: int, w: int) -> None:
        if w == 2:
            self.set_rm32(v)
        elif w:
            self.set_rm16(v)
        else:
            self.set_rm8(v)

    def get_reg(self, i: int, w: int) -> int:
        return self.rh[i] << 16 | self.r[i] if w == 2 else self.r[i] if w else self.get8(i)

    def set_reg(self, i: int, v: int, w: int) -> None:
        if w == 2:
            self.s32(i, v)
        elif w:
            self.r[i] = v & 0xFFFF
        else:
            self.set8(i, v)

    def get_rm8(self) -> int:
        if self.ea_reg is not None:
            return self.get8(self.ea_reg)
        return self.rb(self.ea_seg, self.ea_off)

    def get_rm16(self) -> int:
        if self.ea_reg is not None:
            return self.r[self.ea_reg]
        return self.rw(self.ea_seg, self.ea_off)

    def set_rm8(self, v: int) -> None:
        if self.ea_reg is not None:
            self.set8(self.ea_reg, v)
        else:
            self.wb(self.ea_seg, self.ea_off, v)

    def set_rm16(self, v: int) -> None:
        if self.ea_reg is not None:
            self.r[self.ea_reg] = v & 0xFFFF
        else:
            self.ww(self.ea_seg, self.ea_off, v)

    def _need_mem(self, what: str) -> None:
        if self.ea_reg is not None:
            raise CpuFault("invalid", f"{what} exige um operando de memoria (codificacao invalida)")

    def _data_seg(self) -> int:
        return self.s[self.seg_ovr if self.seg_ovr is not None else DS]

    # ------------------------------------------------------------ ULA
    def alu(self, op: int, a: int, b: int, w: int) -> int:
        """op: 0 add, 1 or, 2 adc, 3 sbb, 4 and, 5 sub, 6 xor, 7 cmp. Atualiza os flags."""
        if w == 1:
            m, sb = 0xFFFF, 0x8000
        elif w:
            m, sb = 0xFFFFFFFF, 0x80000000
        else:
            m, sb = 0xFF, 0x80
        f = self.flags & ~_ARITH
        if op == 0 or op == 2:
            r = a + b + (1 if op == 2 and self.flags & CF else 0)
            if r > m:
                f |= CF
            if (a ^ r) & (b ^ r) & sb:
                f |= OF
            if (a ^ b ^ r) & 0x10:
                f |= AF
        elif op == 5 or op == 7 or op == 3:
            r = a - b - (1 if op == 3 and self.flags & CF else 0)
            if r < 0:
                f |= CF
            if (a ^ b) & (a ^ r) & sb:
                f |= OF
            if (a ^ b ^ r) & 0x10:
                f |= AF
        elif op == 1:
            r = a | b
        elif op == 4:
            r = a & b
        else:
            r = a ^ b
        r &= m
        if r & sb:
            f |= SF
        if r == 0:
            f |= ZF
        if PARITY[r & 0xFF]:
            f |= PF
        self.flags = f
        return r

    def _szp(self, r: int, w: int) -> None:
        f = self.flags & ~(SF | ZF | PF)
        if r & _SIGN[w]:
            f |= SF
        if r == 0:
            f |= ZF
        if PARITY[r & 0xFF]:
            f |= PF
        self.flags = f

    def incdec(self, v: int, dec: bool, w: int) -> int:
        c = self.flags & CF
        r = self.alu(5 if dec else 0, v, 1, w)
        self.flags = (self.flags & ~CF) | c
        return r

    def shift(self, op: int, v: int, cnt: int, w: int) -> int:
        """op: 0 rol, 1 ror, 2 rcl, 3 rcr, 4 shl, 5 shr, 6 sal (=shl), 7 sar."""
        cnt &= 0x1F
        if cnt == 0:
            return v
        bits = (8, 16, 32)[w]
        m = (1 << bits) - 1
        top = bits - 1
        f = self.flags
        if op == 0:
            c = cnt % bits
            r = ((v << c) | (v >> (bits - c))) & m if c else v
            cf = r & 1
            f = (f & ~(CF | OF)) | (CF if cf else 0) | (OF if ((r >> top) & 1) ^ cf else 0)
        elif op == 1:
            c = cnt % bits
            r = ((v >> c) | (v << (bits - c))) & m if c else v
            msb, nxt = (r >> top) & 1, (r >> (top - 1)) & 1
            f = (f & ~(CF | OF)) | (CF if msb else 0) | (OF if msb ^ nxt else 0)
        elif op == 2:
            c = 1 if f & CF else 0
            r = v
            for _ in range(cnt % (bits + 1)):
                nc = (r >> top) & 1
                r = ((r << 1) | c) & m
                c = nc
            f = (f & ~(CF | OF)) | (CF if c else 0) | (OF if ((r >> top) & 1) ^ c else 0)
        elif op == 3:
            c = 1 if f & CF else 0
            r = v
            for _ in range(cnt % (bits + 1)):
                nc = r & 1
                r = (r >> 1) | (c << top)
                c = nc
            msb, nxt = (r >> top) & 1, (r >> (top - 1)) & 1
            f = (f & ~(CF | OF)) | (CF if c else 0) | (OF if msb ^ nxt else 0)
        else:
            if op == 4 or op == 6:
                full = v << cnt
                cf = (full >> bits) & 1 if cnt <= bits else 0
                r = full & m
                of = ((r >> top) & 1) ^ cf
            elif op == 5:
                cf = (v >> (cnt - 1)) & 1 if cnt <= bits else 0
                r = v >> cnt if cnt < bits else 0
                of = (v >> top) & 1
            else:
                sv = v - (1 << bits) if v >> top else v
                cf = (sv >> (cnt - 1)) & 1 if cnt <= bits else (1 if sv < 0 else 0)
                r = (sv >> min(cnt, bits)) & m
                of = 0
            f &= ~(CF | OF | SF | ZF | PF | AF)
            if cf:
                f |= CF
            if of:
                f |= OF
            if r >> top:
                f |= SF
            if r == 0:
                f |= ZF
            if PARITY[r & 0xFF]:
                f |= PF
        self.flags = f
        return r

    def cond(self, c: int) -> bool:
        f = self.flags
        k = c >> 1
        if k == 0:
            t = f & OF
        elif k == 1:
            t = f & CF
        elif k == 2:
            t = f & ZF
        elif k == 3:
            t = f & (CF | ZF)
        elif k == 4:
            t = f & SF
        elif k == 5:
            t = f & PF
        elif k == 6:
            t = bool(f & SF) != bool(f & OF)
        else:
            t = (f & ZF) or (bool(f & SF) != bool(f & OF))
        return bool(t) != bool(c & 1)

    # ------------------------------------------------------------ interrupcoes
    def interrupt(self, n: int) -> None:
        hook = self.int_hook
        if hook is not None and hook(n):
            return
        self.push(self.flags)
        self.push(self.s[CS])
        self.push(self.ip)
        self.flags &= ~(IF | TF)
        self.ip = self.rw(0, n * 4)
        self.s[CS] = self.rw(0, n * 4 + 2)

    def divide_error(self) -> None:
        # 286+: CS:IP do INT 0 e o da propria divisao (o depurador mostra a linha certa)
        self.s[CS], self.ip = self.start_cs, self.start_ip
        self.interrupt(0)

    # ------------------------------------------------------------ execucao
    def step(self) -> None:
        self.start_cs = self.s[CS]
        self.start_ip = self.ip
        self.seg_ovr = None
        self.rep = 0
        self.asz = False
        op = self.fb()
        if op in _PREFIXES:
            op, osz = self._prefixes(op)
            self.last_op = op
            if osz:
                self.osz = True
                try:
                    self.ops32[op](op)
                finally:
                    self.osz = False
                self.count += 1
                return
        self.last_op = op
        self.ops[op](op)
        self.count += 1

    def _prefixes(self, op: int) -> tuple[int, bool]:
        osz = False
        while op in _PREFIXES:
            if op in _SEG_PREFIX:
                self.seg_ovr = _SEG_PREFIX[op]
                if op >= 0x64:
                    self.used32 = True
            elif op == 0x66:
                osz = True
                self.used32 = True
            elif op == 0x67:
                self.asz = True
                self.used32 = True
            elif op != 0xF0:          # lock: sem efeito aqui
                self.rep = op
            op = self.fb()
        return op, osz

    def _build_table(self) -> None:
        t = self.ops
        for row in range(8):
            for k in range(6):
                t[row * 8 + k] = self._op_alu
        for opc in (0x06, 0x0E, 0x16, 0x1E):
            t[opc] = self._op_push_sreg
        for opc in (0x07, 0x17, 0x1F):
            t[opc] = self._op_pop_sreg
        t[0x0F] = self._op_0f
        t[0x27] = self._op_daa
        t[0x2F] = self._op_das
        t[0x37] = self._op_aaa
        t[0x3F] = self._op_aas
        for k in range(8):
            t[0x40 + k] = self._op_inc_r
            t[0x48 + k] = self._op_dec_r
            t[0x50 + k] = self._op_push_r
            t[0x58 + k] = self._op_pop_r
            t[0x90 + k] = self._op_xchg_ax
            t[0xB0 + k] = self._op_mov_r8_imm
            t[0xB8 + k] = self._op_mov_r16_imm
        t[0x60] = self._op_pusha
        t[0x61] = self._op_popa
        t[0x62] = self._op_bound
        t[0x68] = self._op_push_imm16
        t[0x69] = self._op_imul_imm
        t[0x6A] = self._op_push_imm8
        t[0x6B] = self._op_imul_imm
        for opc in (0x6C, 0x6D, 0x6E, 0x6F, 0xA4, 0xA5, 0xA6, 0xA7, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF):
            t[opc] = self._op_string
        for k in range(16):
            t[0x70 + k] = self._op_jcc
        t[0x80] = t[0x81] = t[0x82] = t[0x83] = self._op_grp1
        t[0x84] = t[0x85] = self._op_test_rm
        t[0x86] = t[0x87] = self._op_xchg_rm
        t[0x88] = t[0x89] = t[0x8A] = t[0x8B] = self._op_mov_rm
        t[0x8C] = self._op_mov_rm_sreg
        t[0x8D] = self._op_lea
        t[0x8E] = self._op_mov_sreg_rm
        t[0x8F] = self._op_pop_rm
        t[0x98] = self._op_cbw
        t[0x99] = self._op_cwd
        t[0x9A] = self._op_call_far
        t[0x9B] = self._op_nop
        t[0x9C] = self._op_pushf
        t[0x9D] = self._op_popf
        t[0x9E] = self._op_sahf
        t[0x9F] = self._op_lahf
        t[0xA0] = t[0xA1] = t[0xA2] = t[0xA3] = self._op_mov_moffs
        t[0xA8] = t[0xA9] = self._op_test_acc
        t[0xC0] = t[0xC1] = t[0xD0] = t[0xD1] = t[0xD2] = t[0xD3] = self._op_grp2
        t[0xC2] = t[0xC3] = self._op_ret
        t[0xC4] = t[0xC5] = self._op_lxs
        t[0xC6] = t[0xC7] = self._op_mov_rm_imm
        t[0xC8] = self._op_enter
        t[0xC9] = self._op_leave
        t[0xCA] = t[0xCB] = self._op_retf
        t[0xCC] = self._op_int3
        t[0xCD] = self._op_int
        t[0xCE] = self._op_into
        t[0xCF] = self._op_iret
        t[0xD4] = self._op_aam
        t[0xD5] = self._op_aad
        t[0xD6] = self._op_salc
        t[0xD7] = self._op_xlat
        for k in range(8):
            t[0xD8 + k] = self._op_fpu
        t[0xE0] = t[0xE1] = t[0xE2] = t[0xE3] = self._op_loop
        t[0xE4] = t[0xE5] = t[0xEC] = t[0xED] = self._op_in
        t[0xE6] = t[0xE7] = t[0xEE] = t[0xEF] = self._op_out
        t[0xE8] = self._op_call
        t[0xE9] = self._op_jmp16
        t[0xEA] = self._op_jmp_far
        t[0xEB] = self._op_jmp8
        t[0xF1] = self._op_invalid
        t[0xF4] = self._op_hlt
        t[0xF5] = self._op_cmc
        t[0xF6] = t[0xF7] = self._op_grp3
        t[0xF8] = t[0xF9] = t[0xFA] = t[0xFB] = t[0xFC] = t[0xFD] = self._op_flag
        t[0xFE] = self._op_grp4
        t[0xFF] = self._op_grp5

    # ------------------------------------------------------------ opcodes
    def _op_invalid(self, op: int) -> None:
        raise CpuFault("invalid", f"opcode invalido {op:02X}h: o processador executou bytes que nao sao instrucao "
                                  "(salto para dados ou para memoria nao inicializada?)")

    def _op_0f(self, op: int) -> None:
        self._0f(self, self.fb())

    def _op_fpu(self, op: int) -> None:
        raise CpuFault("unsupported", "instrucao de ponto flutuante (x87) nao suportada pelo emulador")

    def _op_nop(self, op: int) -> None:
        pass

    def _op_alu(self, op: int) -> None:
        kind, aop = op & 7, op >> 3
        if kind == 0:
            reg = self.modrm()
            r = self.alu(aop, self.get_rm8(), self.get8(reg), 0)
            if aop != 7:
                self.set_rm8(r)
        elif kind == 1:
            reg = self.modrm()
            r = self.alu(aop, self.get_rm16(), self.r[reg], 1)
            if aop != 7:
                self.set_rm16(r)
        elif kind == 2:
            reg = self.modrm()
            r = self.alu(aop, self.get8(reg), self.get_rm8(), 0)
            if aop != 7:
                self.set8(reg, r)
        elif kind == 3:
            reg = self.modrm()
            r = self.alu(aop, self.r[reg], self.get_rm16(), 1)
            if aop != 7:
                self.r[reg] = r
        elif kind == 4:
            r = self.alu(aop, self.r[AX] & 0xFF, self.fb(), 0)
            if aop != 7:
                self.set8(0, r)
        else:
            r = self.alu(aop, self.r[AX], self.fw(), 1)
            if aop != 7:
                self.r[AX] = r

    def _op_push_sreg(self, op: int) -> None:
        self.push(self.s[op >> 3])

    def _op_pop_sreg(self, op: int) -> None:
        self.s[op >> 3] = self.pop()

    def _op_daa(self, op: int) -> None:
        al = self.r[AX] & 0xFF
        old_al, old_cf = al, self.flags & CF
        f = self.flags & ~(CF | AF)
        if (al & 0xF) > 9 or self.flags & AF:
            al += 6
            f |= AF
            if old_cf or al > 0xFF:
                f |= CF
        if old_al > 0x99 or old_cf:
            al += 0x60
            f |= CF
        else:
            f &= ~CF
        self.flags = f
        al &= 0xFF
        self.set8(0, al)
        self._szp(al, 0)

    def _op_das(self, op: int) -> None:
        al = self.r[AX] & 0xFF
        old_al, old_cf = al, self.flags & CF
        f = self.flags & ~(CF | AF)
        if (al & 0xF) > 9 or self.flags & AF:
            al -= 6
            f |= AF
            if old_cf or al < 0:
                f |= CF
        if old_al > 0x99 or old_cf:
            al -= 0x60
            f |= CF
        self.flags = f
        al &= 0xFF
        self.set8(0, al)
        self._szp(al, 0)

    def _op_aaa(self, op: int) -> None:
        ax = self.r[AX]
        if (ax & 0xF) > 9 or self.flags & AF:
            al = ((ax & 0xFF) + 6) & 0xFF
            ah = ((ax >> 8) + 1) & 0xFF
            self.flags |= AF | CF
        else:
            al, ah = ax & 0xFF, ax >> 8
            self.flags &= ~(AF | CF)
        self.r[AX] = (ah << 8) | (al & 0x0F)

    def _op_aas(self, op: int) -> None:
        ax = self.r[AX]
        if (ax & 0xF) > 9 or self.flags & AF:
            al = ((ax & 0xFF) - 6) & 0xFF
            ah = ((ax >> 8) - 1) & 0xFF
            self.flags |= AF | CF
        else:
            al, ah = ax & 0xFF, ax >> 8
            self.flags &= ~(AF | CF)
        self.r[AX] = (ah << 8) | (al & 0x0F)

    def _op_inc_r(self, op: int) -> None:
        self.r[op & 7] = self.incdec(self.r[op & 7], False, 1)

    def _op_dec_r(self, op: int) -> None:
        self.r[op & 7] = self.incdec(self.r[op & 7], True, 1)

    def _op_push_r(self, op: int) -> None:
        self.push(self.r[op & 7])     # push sp: valor antes do decremento (286+)

    def _op_pop_r(self, op: int) -> None:
        v = self.pop()
        self.r[op & 7] = v

    def _op_pusha(self, op: int) -> None:
        sp = self.r[SP]
        for k in (AX, CX, DX, BX):
            self.push(self.r[k])
        self.push(sp)
        for k in (BP, SI, DI):
            self.push(self.r[k])

    def _op_popa(self, op: int) -> None:
        for k in (DI, SI, BP):
            self.r[k] = self.pop()
        self.pop()
        for k in (BX, DX, CX, AX):
            self.r[k] = self.pop()

    def _op_bound(self, op: int) -> None:
        reg = self.modrm()
        self._need_mem("bound")
        lo = _s16(self.rw(self.ea_seg, self.ea_off))
        hi = _s16(self.rw(self.ea_seg, self.ea_off + 2))
        v = _s16(self.r[reg])
        if v < lo or v > hi:
            self.s[CS], self.ip = self.start_cs, self.start_ip
            self.interrupt(5)

    def _op_push_imm16(self, op: int) -> None:
        self.push(self.fw())

    def _op_push_imm8(self, op: int) -> None:
        self.push(self.fsb() & 0xFFFF)

    def _op_imul_imm(self, op: int) -> None:
        reg = self.modrm()
        a = _s16(self.get_rm16())
        b = self.fsb() if op == 0x6B else _s16(self.fw())
        res = a * b
        lo = res & 0xFFFF
        self.r[reg] = lo
        self.set_flag(CF | OF, res != _s16(lo))

    def _op_jcc(self, op: int) -> None:
        d = self.fsb()
        if self.cond(op & 0xF):
            self.ip = (self.ip + d) & 0xFFFF

    def _op_grp1(self, op: int) -> None:
        aop = self.modrm()
        if op == 0x81:
            r = self.alu(aop, self.get_rm16(), self.fw(), 1)
            if aop != 7:
                self.set_rm16(r)
        elif op == 0x83:
            r = self.alu(aop, self.get_rm16(), self.fsb() & 0xFFFF, 1)
            if aop != 7:
                self.set_rm16(r)
        else:
            r = self.alu(aop, self.get_rm8(), self.fb(), 0)
            if aop != 7:
                self.set_rm8(r)

    def _op_test_rm(self, op: int) -> None:
        reg = self.modrm()
        if op & 1:
            self.alu(4, self.get_rm16(), self.r[reg], 1)
        else:
            self.alu(4, self.get_rm8(), self.get8(reg), 0)

    def _op_xchg_rm(self, op: int) -> None:
        reg = self.modrm()
        if op & 1:
            a = self.get_rm16()
            self.set_rm16(self.r[reg])
            self.r[reg] = a
        else:
            a = self.get_rm8()
            self.set_rm8(self.get8(reg))
            self.set8(reg, a)

    def _op_mov_rm(self, op: int) -> None:
        reg = self.modrm()
        if op == 0x88:
            self.set_rm8(self.get8(reg))
        elif op == 0x89:
            self.set_rm16(self.r[reg])
        elif op == 0x8A:
            self.set8(reg, self.get_rm8())
        else:
            self.r[reg] = self.get_rm16()

    def _op_mov_rm_sreg(self, op: int) -> None:
        reg = self.modrm()
        if reg > 5:
            raise CpuFault("invalid", f"registrador de segmento {reg} nao existe (8Ch /{reg})")
        if reg > 3:
            self.used32 = True
        if self.osz and self.ea_reg is not None:
            self.s32(self.ea_reg, self.s[reg])     # mov r32, sreg: zera a metade alta
        else:
            self.set_rm16(self.s[reg])

    def _op_lea(self, op: int) -> None:
        reg = self.modrm()
        self._need_mem("lea")
        self.r[reg] = self.ea_off & 0xFFFF

    def _op_mov_sreg_rm(self, op: int) -> None:
        reg = self.modrm()
        if reg > 5:
            raise CpuFault("invalid", f"registrador de segmento {reg} nao existe (8Eh /{reg})")
        if reg > 3:
            self.used32 = True
        if reg == CS:
            raise CpuFault("invalid", "mov cs, ... e invalido (use jmp far para trocar o CS)")
        self.s[reg] = self.get_rm16()

    def _op_pop_rm(self, op: int) -> None:
        v = self.pop()
        self.modrm()
        self.set_rm16(v)

    def _op_xchg_ax(self, op: int) -> None:
        k = op & 7
        self.r[AX], self.r[k] = self.r[k], self.r[AX]

    def _op_cbw(self, op: int) -> None:
        self.r[AX] = (self.r[AX] & 0xFF) | (0xFF00 if self.r[AX] & 0x80 else 0)

    def _op_cwd(self, op: int) -> None:
        self.r[DX] = 0xFFFF if self.r[AX] & 0x8000 else 0

    def _op_call_far(self, op: int) -> None:
        off = self.fw()
        seg = self.fw()
        self.push(self.s[CS])
        self.push(self.ip)
        self.s[CS], self.ip = seg, off

    def _op_pushf(self, op: int) -> None:
        self.push(self.flags)

    def _op_popf(self, op: int) -> None:
        self.flags = (self.pop() & FLAGS_MASK) | 0x0002

    def _build_table32(self) -> None:
        from asmdbg.dos.cpu386 import build_table32, op_0f, string_op

        self._0f = op_0f
        self._str = string_op
        build_table32(self)

    def _op_sahf(self, op: int) -> None:
        self.flags = (self.flags & 0xFF00) | ((self.r[AX] >> 8) & 0xD5) | 0x02

    def _op_lahf(self, op: int) -> None:
        self.set8(4, self.flags & 0xFF)

    def _op_mov_moffs(self, op: int) -> None:
        off = self.fd() if self.asz else self.fw()
        if off > 0xFFFF:
            raise CpuFault("gp", f"endereco {off:08X}h passa do limite de 64 KiB do segmento no modo real (#GP)")
        if self.osz and op & 1:
            seg = self._data_seg()
            if op == 0xA1:
                self.s32(AX, self.rd(seg, off))
            else:
                self.wd(seg, off, self.g32(AX))
            return
        seg = self._data_seg()
        if op == 0xA0:
            self.set8(0, self.rb(seg, off))
        elif op == 0xA1:
            self.r[AX] = self.rw(seg, off)
        elif op == 0xA2:
            self.wb(seg, off, self.r[AX])
        else:
            self.ww(seg, off, self.r[AX])

    def _op_test_acc(self, op: int) -> None:
        if op & 1:
            self.alu(4, self.r[AX], self.fw(), 1)
        else:
            self.alu(4, self.r[AX] & 0xFF, self.fb(), 0)

    def _op_string(self, op: int) -> None:
        if self.asz or self.osz:
            self._str(self, op)
            return
        w = op & 1
        size = 2 if w else 1
        delta = -size if self.flags & DF else size
        kind = op & 0xFE
        r = self.r
        src = self._data_seg()
        es = self.s[ES]
        rep = self.rep
        if rep and r[CX] == 0:
            return
        while True:
            if kind == 0xA4:            # movs
                if w:
                    self.ww(es, r[DI], self.rw(src, r[SI]))
                else:
                    self.wb(es, r[DI], self.rb(src, r[SI]))
                r[SI] = (r[SI] + delta) & 0xFFFF
                r[DI] = (r[DI] + delta) & 0xFFFF
            elif kind == 0xAA:          # stos
                if w:
                    self.ww(es, r[DI], r[AX])
                else:
                    self.wb(es, r[DI], r[AX])
                r[DI] = (r[DI] + delta) & 0xFFFF
            elif kind == 0xAC:          # lods
                if w:
                    r[AX] = self.rw(src, r[SI])
                else:
                    self.set8(0, self.rb(src, r[SI]))
                r[SI] = (r[SI] + delta) & 0xFFFF
            elif kind == 0xA6:          # cmps
                if w:
                    self.alu(7, self.rw(src, r[SI]), self.rw(es, r[DI]), 1)
                else:
                    self.alu(7, self.rb(src, r[SI]), self.rb(es, r[DI]), 0)
                r[SI] = (r[SI] + delta) & 0xFFFF
                r[DI] = (r[DI] + delta) & 0xFFFF
            elif kind == 0xAE:          # scas
                if w:
                    self.alu(7, r[AX], self.rw(es, r[DI]), 1)
                else:
                    self.alu(7, r[AX] & 0xFF, self.rb(es, r[DI]), 0)
                r[DI] = (r[DI] + delta) & 0xFFFF
            elif kind == 0x6C:          # ins
                v = self.port_in(r[DX], w)
                if w:
                    self.ww(es, r[DI], v)
                else:
                    self.wb(es, r[DI], v)
                r[DI] = (r[DI] + delta) & 0xFFFF
            else:                       # outs
                v = self.rw(src, r[SI]) if w else self.rb(src, r[SI])
                self.port_out(r[DX], v, w)
                r[SI] = (r[SI] + delta) & 0xFFFF
            if not rep:
                return
            r[CX] = (r[CX] - 1) & 0xFFFF
            if r[CX] == 0:
                return
            if kind == 0xA6 or kind == 0xAE:
                z = self.flags & ZF
                if (rep == 0xF3 and not z) or (rep == 0xF2 and z):
                    return

    def _op_mov_r8_imm(self, op: int) -> None:
        self.set8(op & 7, self.fb())

    def _op_mov_r16_imm(self, op: int) -> None:
        self.r[op & 7] = self.fw()

    def _op_grp2(self, op: int) -> None:
        sop = self.modrm()
        if op in (0xC0, 0xC1):
            cnt = self.fb()
        elif op in (0xD0, 0xD1):
            cnt = 1
        else:
            cnt = self.r[CX] & 0xFF
        if op & 1:
            self.set_rm16(self.shift(sop, self.get_rm16(), cnt, 1))
        else:
            self.set_rm8(self.shift(sop, self.get_rm8(), cnt, 0))

    def _op_ret(self, op: int) -> None:
        n = self.fw() if op == 0xC2 else 0
        self.ip = self.pop()
        self.r[SP] = (self.r[SP] + n) & 0xFFFF

    def _op_lxs(self, op: int) -> None:
        reg = self.modrm()
        self._need_mem("les/lds")
        self.r[reg] = self.rw(self.ea_seg, self.ea_off)
        self.s[ES if op == 0xC4 else DS] = self.rw(self.ea_seg, self.ea_off + 2)

    def _op_mov_rm_imm(self, op: int) -> None:
        self.modrm()
        if op & 1:
            self.set_rm16(self.fw())
        else:
            self.set_rm8(self.fb())

    def _op_enter(self, op: int) -> None:
        size = self.fw()
        level = self.fb() & 0x1F
        self.push(self.r[BP])
        frame = self.r[SP]
        if level:
            bp = self.r[BP]
            for _ in range(1, level):
                bp = (bp - 2) & 0xFFFF
                self.push(self.rw(self.s[SS], bp))
            self.push(frame)
        self.r[BP] = frame
        self.r[SP] = (self.r[SP] - size) & 0xFFFF

    def _op_leave(self, op: int) -> None:
        self.r[SP] = self.r[BP]
        self.r[BP] = self.pop()

    def _op_retf(self, op: int) -> None:
        n = self.fw() if op == 0xCA else 0
        self.ip = self.pop()
        self.s[CS] = self.pop()
        self.r[SP] = (self.r[SP] + n) & 0xFFFF

    def _op_int3(self, op: int) -> None:
        self.interrupt(3)

    def _op_int(self, op: int) -> None:
        self.interrupt(self.fb())

    def _op_into(self, op: int) -> None:
        if self.flags & OF:
            self.interrupt(4)

    def _op_iret(self, op: int) -> None:
        self.ip = self.pop()
        self.s[CS] = self.pop()
        self.flags = (self.pop() & FLAGS_MASK) | 0x0002

    def _op_aam(self, op: int) -> None:
        base = self.fb()
        if base == 0:
            self.divide_error()
            return
        al = self.r[AX] & 0xFF
        self.r[AX] = ((al // base) << 8) | (al % base)
        self._szp(al % base, 0)

    def _op_aad(self, op: int) -> None:
        base = self.fb()
        ax = self.r[AX]
        al = ((ax & 0xFF) + (ax >> 8) * base) & 0xFF
        self.r[AX] = al
        self._szp(al, 0)

    def _op_salc(self, op: int) -> None:
        self.set8(0, 0xFF if self.flags & CF else 0)

    def _op_xlat(self, op: int) -> None:
        base = self.g32(BX) if self.asz else self.r[BX]
        self.set8(0, self.rb(self._data_seg(), base + (self.r[AX] & 0xFF)))

    def _op_loop(self, op: int) -> None:
        d = self.fsb()
        if self.asz:                  # 67h: o contador e ECX
            ecx = self.g32(CX)
            if op == 0xE3:
                take = ecx == 0
            else:
                ecx = (ecx - 1) & 0xFFFFFFFF
                self.s32(CX, ecx)
                take = ecx != 0 and (op == 0xE2 or (op == 0xE1) == bool(self.flags & ZF))
            if take:
                self.ip = (self.ip + d) & 0xFFFF
            return
        if op == 0xE3:
            take = self.r[CX] == 0
        else:
            cx = (self.r[CX] - 1) & 0xFFFF
            self.r[CX] = cx
            if op == 0xE2:
                take = cx != 0
            elif op == 0xE1:
                take = cx != 0 and bool(self.flags & ZF)
            else:
                take = cx != 0 and not (self.flags & ZF)
        if take:
            self.ip = (self.ip + d) & 0xFFFF

    def _op_in(self, op: int) -> None:
        port = self.fb() if op < 0xE8 else self.r[DX]
        if op & 1:
            self.r[AX] = self.port_in(port, 1) & 0xFFFF
        else:
            self.set8(0, self.port_in(port, 0))

    def _op_out(self, op: int) -> None:
        port = self.fb() if op < 0xE8 else self.r[DX]
        if op & 1:
            self.port_out(port, self.r[AX], 1)
        else:
            self.port_out(port, self.r[AX] & 0xFF, 0)

    def _op_call(self, op: int) -> None:
        d = self.fw()
        self.push(self.ip)
        self.ip = (self.ip + d) & 0xFFFF

    def _op_jmp16(self, op: int) -> None:
        d = self.fw()
        self.ip = (self.ip + d) & 0xFFFF

    def _op_jmp_far(self, op: int) -> None:
        off = self.fw()
        seg = self.fw()
        self.s[CS], self.ip = seg, off

    def _op_jmp8(self, op: int) -> None:
        d = self.fsb()
        self.ip = (self.ip + d) & 0xFFFF

    def _op_hlt(self, op: int) -> None:
        pass                          # sem interrupcoes de hardware pendentes: segue

    def _op_cmc(self, op: int) -> None:
        self.flags ^= CF

    def _op_flag(self, op: int) -> None:
        f = (CF, CF, IF, IF, DF, DF)[op - 0xF8]
        self.set_flag(f, op & 1)

    def _op_grp3(self, op: int) -> None:
        sub = self.modrm()
        w = op & 1
        v = self.get_rm16() if w else self.get_rm8()
        if sub < 2:
            self.alu(4, v, self.fw() if w else self.fb(), w)
        elif sub == 2:
            if w:
                self.set_rm16(~v)
            else:
                self.set_rm8(~v)
        elif sub == 3:
            r = self.alu(5, 0, v, w)
            if w:
                self.set_rm16(r)
            else:
                self.set_rm8(r)
        elif sub == 4:
            if w:
                res = self.r[AX] * v
                self.r[AX], self.r[DX] = res & 0xFFFF, res >> 16
                self.set_flag(CF | OF, res >> 16)
            else:
                res = (self.r[AX] & 0xFF) * v
                self.r[AX] = res
                self.set_flag(CF | OF, res >> 8)
        elif sub == 5:
            if w:
                res = _s16(self.r[AX]) * _s16(v)
                self.r[AX], self.r[DX] = res & 0xFFFF, (res >> 16) & 0xFFFF
                self.set_flag(CF | OF, res != _s16(res & 0xFFFF))
            else:
                res = _s8(self.r[AX] & 0xFF) * _s8(v)
                self.r[AX] = res & 0xFFFF
                self.set_flag(CF | OF, res != _s8(res & 0xFF))
        elif sub == 6:
            if v == 0:
                self.divide_error()
                return
            if w:
                n = (self.r[DX] << 16) | self.r[AX]
                q, rem = divmod(n, v)
                if q > 0xFFFF:
                    self.divide_error()
                    return
                self.r[AX], self.r[DX] = q, rem
            else:
                q, rem = divmod(self.r[AX], v)
                if q > 0xFF:
                    self.divide_error()
                    return
                self.r[AX] = (rem << 8) | q
        else:
            if v == 0:
                self.divide_error()
                return
            if w:
                n = (self.r[DX] << 16) | self.r[AX]
                n = n - (1 << 32) if n & 0x80000000 else n
                d = _s16(v)
                lim_lo, lim_hi = -0x8000, 0x7FFF
            else:
                n = _s16(self.r[AX])
                d = _s8(v)
                lim_lo, lim_hi = -0x80, 0x7F
            q = abs(n) // abs(d)
            if (n < 0) != (d < 0):
                q = -q
            rem = n - q * d
            if q < lim_lo or q > lim_hi:
                self.divide_error()
                return
            if w:
                self.r[AX], self.r[DX] = q & 0xFFFF, rem & 0xFFFF
            else:
                self.r[AX] = ((rem & 0xFF) << 8) | (q & 0xFF)

    def _op_grp4(self, op: int) -> None:
        sub = self.modrm()
        if sub > 1:
            raise CpuFault("invalid", f"codificacao invalida FEh /{sub}")
        self.set_rm8(self.incdec(self.get_rm8(), sub == 1, 0))

    def _op_grp5(self, op: int) -> None:
        sub = self.modrm()
        if sub < 2:
            self.set_rm16(self.incdec(self.get_rm16(), sub == 1, 1))
        elif sub == 2:
            target = self.get_rm16()
            self.push(self.ip)
            self.ip = target
        elif sub == 3:
            self._need_mem("call far")
            off, seg = self.rw(self.ea_seg, self.ea_off), self.rw(self.ea_seg, self.ea_off + 2)
            self.push(self.s[CS])
            self.push(self.ip)
            self.s[CS], self.ip = seg, off
        elif sub == 4:
            self.ip = self.get_rm16()
        elif sub == 5:
            self._need_mem("jmp far")
            off, seg = self.rw(self.ea_seg, self.ea_off), self.rw(self.ea_seg, self.ea_off + 2)
            self.s[CS], self.ip = seg, off
        elif sub == 6:
            self.push(self.get_rm16())
        else:
            raise CpuFault("invalid", "codificacao invalida FFh /7")
