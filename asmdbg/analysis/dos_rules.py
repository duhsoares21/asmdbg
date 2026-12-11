"""Regras de DOS .COM e .EXE (X5/X7): DOS001-DOS006.

Interpretacao abstrata de 16 bits por caminho, dentro de cada rotina:

- valores constantes de AX..BP (numero, endereco de simbolo ``Sym`` ou o segmento do programa ``PROG``);
- estado de AH (constante, definido com valor desconhecido, parametro vindo do chamador ou destruido);
- profundidade da pilha em bytes desde a entrada da rotina (push/pop/pusha/sub sp/enter/leave);
- DS/ES/SS (segmento do programa, constante ou desconhecido) e uma pilha simbolica para push/pop.

O programa comeca na primeira instrucao da imagem (CS:0100h), com DS = ES = SS = segmento do programa
e AH sem funcao definida. As outras rotinas (alvos de call, globais e trechos orfaos que o caminho
principal nao alcanca) comecam com AH e os segmentos desconhecidos: nada e acusado so por eles.
Erro so com prova: valor desconhecido nunca gera achado.

No .EXE (X7) o programa comeca no label ``..start`` (de qualquer unidade) com DS = ES = PSP (``PSP``):
acessar variavel ou imprimir com DS ainda no PSP e DOS005; ``ret`` no programa principal e ``int 20h`` /
``int 21h``/00h (que so encerram com CS = PSP, caso do .COM) sao DOS004.
"""

from __future__ import annotations

from dataclasses import dataclass, replace

from asmdbg.analysis.program import JCC, RETS, STOPS, Program, branch_symbol
from asmdbg.findings import Finding
from asmdbg.frontend.expr import Bin, ExprError, Num, Sym as SymNode, Unresolved, evaluate
from asmdbg.frontend.parser import Data, Imm, Instruction, Mem, Reg, Reserve, register

PROG = "PROG"  # segmento do programa (CS do .COM)
PSP = "PSP"    # segmento do PSP (DS/ES na entrada de um .EXE)


@dataclass(frozen=True)
class SymV:
    """Endereco (offset) de um simbolo do programa."""

    name: str
    off: int = 0


# ----------------------------------------------------------------- estado de AH
@dataclass(frozen=True)
class Clob:
    """AH sem a funcao pretendida: destruido por 'site' (None = inicio do programa)."""

    site: tuple[int, int] | None
    why: str


SET = "SET"      # escrito com valor desconhecido (mov ah, bl; call ...): nao acusa
PARAM = "PARAM"  # veio do chamador: nao acusa

# Funcoes do INT 21h que devolvem o resultado (ou o codigo de erro) em AX inteiro.
AX_RETURN_21 = {0x30, 0x36, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46,
                0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4D, 0x4E, 0x4F, 0x56, 0x57, 0x59, 0x5A, 0x5B, 0x5C}
# Funcoes que so mexem em AL (ou em nada): BX..DI ficam como estavam.
KEEP_REGS_21 = {0x01, 0x02, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0E, 0x19, 0x25, 0x3C, 0x3D, 0x3E,
                0x3F, 0x40, 0x41}
EXIT_21 = {0x00: "AH=00h", 0x31: "AH=31h", 0x4C: "AH=4Ch"}
CLOBBER_AX = {"mul": "mul", "div": "div", "idiv": "idiv", "cbw": "cbw", "aad": "aad", "aam": "aam", "lodsw": "lodsw",
              "lahf": None}
NO_WRITE = {"cmp", "test", "push", "pushf", "pushfd", "out", "outsb", "outsw", "cld", "std", "cli", "sti", "clc",
            "stc", "cmc", "nop", "jmp", "call", "int", "into", "int3", "bt", "wait", "fwait", "hlt", "stosb", "stosw",
            "movsb", "movsw", "cmpsb", "cmpsw", "scasb", "scasw", "bound", "enter", "leave", "push", "pusha"}
STRING_OPS = {"movs", "movsb", "movsw", "movsd", "stos", "stosb", "stosw", "stosd", "cmps", "cmpsb", "cmpsw", "cmpsd",
              "scas", "scasb", "scasw", "scasd", "lods", "lodsd", "insb", "insw", "outsb", "outsw"}
SEGS = ("ds", "es", "ss")
GPR16 = ("rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp")  # familias (o parser chama ax de rax)


def _hex(v: int, w: int = 2) -> str:
    return f"{v:0{w}X}h"


@dataclass(frozen=True)
class State:
    depth: int | None
    ah: object  # int | SET | PARAM | Clob
    regs: tuple  # valores de GPR16, na ordem
    segs: tuple  # ds, es, ss: PROG | int | None
    stack: tuple  # pilha simbolica (topo no fim)
    bp_depth: int | None = None

    def reg(self, fam: str):
        return self.regs[GPR16.index(fam)] if fam in GPR16 else None

    def with_reg(self, fam: str, v) -> "State":
        if fam not in GPR16:
            return self
        r = list(self.regs)
        r[GPR16.index(fam)] = v
        return replace(self, regs=tuple(r))

    def seg(self, name: str):
        if name == "cs":
            return PROG
        return self.segs[SEGS.index(name)] if name in SEGS else None

    def with_seg(self, name: str, v) -> "State":
        if name not in SEGS:
            return self
        s = list(self.segs)
        s[SEGS.index(name)] = v
        return replace(self, segs=tuple(s))


def _join_val(a, b):
    return a if a == b else None


def _join_ah(a, b):
    if a == b:
        return a
    if isinstance(a, Clob):
        return a
    if isinstance(b, Clob):
        return b
    if PARAM in (a, b):
        return PARAM
    return SET


def join(a: State, b: State) -> State:
    stack = a.stack if a.stack == b.stack else (
        tuple(_join_val(x, y) for x, y in zip(a.stack, b.stack)) if len(a.stack) == len(b.stack) else ())
    return State(
        a.depth if a.depth == b.depth else None,
        _join_ah(a.ah, b.ah),
        tuple(_join_val(x, y) for x, y in zip(a.regs, b.regs)),
        tuple(_join_val(x, y) for x, y in zip(a.segs, b.segs)),
        stack,
        a.bp_depth if a.bp_depth == b.bp_depth else None,
    )


# ----------------------------------------------------------------- analise
class _Dos:
    def __init__(self, p: Program, exe: bool = False):
        self.p = p
        self.exe = exe
        self.out: dict = {}

    # achados -------------------------------------------------------------
    def add(self, id_: str, unit: int, i: int, msg: str, related=(), subject: str | None = None):
        p = self.p
        owner = p.owner(unit, i)
        f = Finding(id_, p.location(p.site(unit, i)), msg, owner.name if owner else None,
                    related=[p.location(p.site(*r)) for r in related if r is not None], subject=subject)
        self.out.setdefault(f.dedup_key(), f)

    # valores --------------------------------------------------------------
    def value(self, unit: int, node):
        """Valor de uma expressao imediata: int, SymV ou None."""
        table = self.p.units[unit].table
        if isinstance(node, SymNode):
            c = table.constant(node.name)
            if c is not None:
                return c & 0xFFFF
            s = table.symbols.get(node.name)
            if s is not None and s.kind == "label":
                return SymV(node.name)
            return None
        if isinstance(node, Bin) and node.op in "+-":
            a, b = self.value(unit, node.a), self.value(unit, node.b)
            if isinstance(a, SymV) and isinstance(b, int):
                return SymV(a.name, a.off + (b if node.op == "+" else -b))
            if isinstance(b, SymV) and isinstance(a, int) and node.op == "+":
                return SymV(b.name, b.off + a)
        try:
            v = evaluate(node, table.lookup)
        except (Unresolved, ExprError, ZeroDivisionError, OverflowError):
            return None
        return v & 0xFFFF if isinstance(v, int) else None

    def operand_value(self, unit: int, st: State, op):
        if isinstance(op, Imm):
            return self.value(unit, op.expr.node)
        if isinstance(op, Reg):
            r = op.reg
            if r.bank == "seg":
                return st.seg(r.name)
            if r.bank == "gpr" and r.width == 16:
                return st.reg(r.family)
            if r.bank == "gpr" and r.width == 8:
                v = st.reg(r.family)
                if isinstance(v, int):
                    return (v >> 8) & 0xFF if r.high else v & 0xFF
                if r.family == "rax" and r.high and isinstance(st.ah, int):
                    return st.ah
        return None

    # escrita em registrador -------------------------------------------------
    def write_reg(self, st: State, r, v, site=None, why: str | None = None) -> State:
        """Escreve o valor v (int/SymV/PROG/None) no registrador r e atualiza AH."""
        if r.bank == "seg":
            return st.with_seg(r.name, v if v in (PROG, PSP) or isinstance(v, int) else None)
        if r.bank != "gpr":
            return st
        fam = r.family
        if r.width == 8:
            old = st.reg(fam)
            new = None
            if isinstance(old, int) and isinstance(v, int):
                new = (old & 0x00FF) | (v << 8) if r.high else (old & 0xFF00) | v
            st = st.with_reg(fam, new)
            if fam == "rax" and r.high:
                st = replace(st, ah=v if isinstance(v, int) else SET)
            return st
        if fam == "rsp":
            return replace(st, depth=None)
        v16 = v if r.width == 16 else None
        st = st.with_reg(fam, v16)
        if fam == "rax":
            if why is not None:
                st = replace(st, ah=Clob(site, why))
            elif isinstance(v, int):
                st = replace(st, ah=(v >> 8) & 0xFF)
            else:
                st = replace(st, ah=SET)
        return st

    def clobber_ax(self, st: State, site, why: str) -> State:
        st = st.with_reg("rax", None)
        return replace(st, ah=Clob(site, why))

    # pilha -------------------------------------------------------------------
    @staticmethod
    def push(st: State, v, n: int = 2) -> State:
        depth = None if st.depth is None else st.depth + n
        stack = (st.stack + (v,))[-64:] if n == 2 else st.stack + (None,) * (n // 2)
        return replace(st, depth=depth, stack=stack[-64:])

    @staticmethod
    def pop(st: State, n: int = 2) -> tuple[State, object]:
        depth = None if st.depth is None else st.depth - n
        k = n // 2
        v = st.stack[-1] if st.stack else None
        stack = st.stack[:-k] if len(st.stack) >= k else ()
        return replace(st, depth=depth, stack=stack), (v if n == 2 else None)

    # ------------------------------------------------------------------ passo
    def step(self, unit: int, i: int, ins: Instruction, st: State, entry: bool):
        """Efeito da instrucao; devolve (estado depois, termina_o_caminho)."""
        site = (unit, i)
        m = ins.mnemonic
        ops = ins.operands
        self.check_memory(unit, i, ins, st)

        if m == "int" and ops:
            n = self.operand_value(unit, st, ops[0])
            return self.interrupt(unit, i, n, st, entry)
        if m in ("int3", "into"):
            return st, False
        if m == "mov" and len(ops) == 2 and isinstance(ops[0], Reg):
            if ops[0].reg.family == "rsp" and ops[0].reg.bank == "gpr":
                if isinstance(ops[1], Reg) and ops[1].reg.family == "rbp":
                    return replace(st, depth=st.bp_depth), False
                return replace(st, depth=None), False
            if ops[0].reg.family == "rbp" and ops[0].reg.width == 16 and isinstance(ops[1], Reg) \
                    and ops[1].reg.family == "rsp":
                st = replace(st, bp_depth=st.depth)
            v = self.operand_value(unit, st, ops[1]) if not isinstance(ops[1], Mem) else None
            return self.write_reg(st, ops[0].reg, v), False
        if m == "lea" and len(ops) == 2 and isinstance(ops[0], Reg) and isinstance(ops[1], Mem):
            mem = ops[1]
            v = None
            if mem.base is None and mem.index is None and mem.disp is not None:
                v = self.value(unit, mem.disp.node)
            return self.write_reg(st, ops[0].reg, v), False
        if m in ("xor", "sub") and len(ops) == 2 and isinstance(ops[0], Reg) and isinstance(ops[1], Reg) \
                and ops[0].reg.name == ops[1].reg.name:
            return self.write_reg(st, ops[0].reg, 0), False
        if m in ("inc", "dec", "add", "sub") and ops and isinstance(ops[0], Reg):
            r = ops[0].reg
            if r.bank == "gpr" and r.family == "rsp" and r.width == 16:
                if m in ("add", "sub") and len(ops) == 2:
                    k = self.operand_value(unit, st, ops[1])
                    if isinstance(k, int) and st.depth is not None:
                        k = k - 0x10000 if k & 0x8000 else k
                        return replace(st, depth=st.depth + (k if m == "sub" else -k)), False
                return replace(st, depth=None), False
            cur = self.operand_value(unit, st, ops[0])
            delta = None
            if m in ("inc", "dec"):
                delta = 1 if m == "inc" else -1
            elif len(ops) == 2:
                k = self.operand_value(unit, st, ops[1])
                if isinstance(k, int):
                    delta = k if m == "add" else -k
            v = None
            if isinstance(cur, int) and delta is not None:
                v = (cur + delta) & (0xFF if r.width == 8 else 0xFFFF)
            elif isinstance(cur, SymV) and delta is not None and r.width == 16:
                v = SymV(cur.name, cur.off + delta)
            return self.write_reg(st, r, v), False
        if m == "push":
            if ops and isinstance(ops[0], Reg) and ops[0].reg.width == 32:
                return self.push(st, None, 4), False
            v = self.operand_value(unit, st, ops[0]) if ops else None
            return self.push(st, v), False
        if m == "pop":
            st, v = self.pop(st)
            if ops and isinstance(ops[0], Reg):
                return self.write_reg(st, ops[0].reg, v), False
            return st, False
        if m in ("pushf", "pushfw"):
            return self.push(st, None), False
        if m in ("popf", "popfw"):
            return self.pop(st)[0], False
        if m in ("pushfd",):
            return self.push(st, None, 4), False
        if m in ("popfd",):
            return self.pop(st, 4)[0], False
        if m in ("pusha", "pushaw"):
            return self.push(st, None, 16), False
        if m in ("popa", "popaw"):
            st = self.pop(st, 16)[0]
            st = replace(st, regs=(None,) * len(GPR16), ah=SET)
            return st, False
        if m == "pushad":
            return self.push(st, None, 32), False
        if m == "popad":
            st = self.pop(st, 32)[0]
            return replace(st, regs=(None,) * len(GPR16), ah=SET), False
        if m == "enter":
            n = self.operand_value(unit, st, ops[0]) if ops else None
            st = self.push(st, st.reg("rbp"))
            st = replace(st, bp_depth=st.depth, depth=None if (st.depth is None or not isinstance(n, int))
                         else st.depth + n).with_reg("rbp", None)
            return st, False
        if m == "leave":
            d = st.bp_depth
            st = replace(st, depth=None if d is None else d - 2, stack=st.stack[:-1] if st.stack else ())
            return st.with_reg("rbp", None), False
        if m == "call":
            st = replace(st, regs=(None,) * len(GPR16), ah=SET)
            return st, False
        if m in ("lds", "les") and ops and isinstance(ops[0], Reg):
            st = self.write_reg(st, ops[0].reg, None)
            return st.with_seg("ds" if m == "lds" else "es", None), False
        if m == "xchg" and len(ops) == 2:
            a = self.operand_value(unit, st, ops[0]) if not isinstance(ops[0], Mem) else None
            b = self.operand_value(unit, st, ops[1]) if not isinstance(ops[1], Mem) else None
            if isinstance(ops[0], Reg):
                st = self.write_reg(st, ops[0].reg, b)
            if isinstance(ops[1], Reg):
                st = self.write_reg(st, ops[1].reg, a)
            return st, False
        if m in CLOBBER_AX or (m in ("imul",) and len(ops) == 1):
            if m in ("mul", "imul", "div", "idiv") and ops and isinstance(ops[0], (Reg, Mem)):
                width = ops[0].reg.width if isinstance(ops[0], Reg) else (ops[0].size or 1) * 8
                if width >= 16:
                    st = st.with_reg("rdx", None)
            if m == "lahf":
                return replace(st.with_reg("rax", None), ah=SET), False
            return self.clobber_ax(st, site, f"'{m}' grava o resultado em AX"), False
        if m == "in" and ops and isinstance(ops[0], Reg):
            if ops[0].reg.width >= 16:
                return self.clobber_ax(st, site, "'in ax' grava a porta em AX"), False
            return self.write_reg(st, ops[0].reg, None), False
        if m in ("lodsb", "xlat", "xlatb"):
            return self.write_reg(st, _AL, None), False
        if m == "cwd":
            return st.with_reg("rdx", None), False
        if m in ("loop", "loope", "loopne", "loopz", "loopnz"):
            return st.with_reg("rcx", None), False
        if m in ("rep", "repe", "repne") or ins.prefixes:
            st = st.with_reg("rcx", None)
        if m in STRING_OPS:
            return st.with_reg("rsi", None).with_reg("rdi", None), False
        if m in NO_WRITE or m == "jmp" or m in JCC or m in RETS:
            return st, False
        # outras instrucoes: o primeiro operando registrador e escrito com valor desconhecido
        if ops and isinstance(ops[0], Reg):
            st = self.write_reg(st, ops[0].reg, None)
        return st, False

    # INT -----------------------------------------------------------------------
    def interrupt(self, unit: int, i: int, n, st: State, entry: bool):
        site = (unit, i)
        if n == 0x20 or n == 0x27:
            if self.exe:
                self.exe_exit(unit, i, f"int {n:02X}h")
            return st, True
        ah = st.ah
        if n == 0x21:
            if isinstance(ah, Clob):
                if ah.site is None:
                    msg = ("int 21h sem a funcao em AH: nenhum caminho desde o inicio do programa carrega AH "
                           "(mov ah, NNh antes do int 21h)")
                else:
                    msg = (f"int 21h sem a funcao em AH: {ah.why} e AH nao foi carregado de novo (mov ah, NNh antes "
                           "do int 21h)")
                self.add("DOS002", unit, i, msg, related=[ah.site], subject="ah")
                ah = SET
            if isinstance(ah, int):
                if ah in EXIT_21:
                    if self.exe and ah == 0x00:
                        self.exe_exit(unit, i, "int 21h/00h")
                    return st, True
                if ah == 0x09:
                    self.check_dollar(unit, i, st)
                if ah in AX_RETURN_21:
                    st = self.clobber_ax(st, site, f"o int 21h com AH={_hex(ah)} devolve o resultado em AX")
                else:
                    st = replace(st.with_reg("rax", None), ah=ah)
                if ah not in KEEP_REGS_21:
                    st = replace(st, regs=(st.regs[0], None, None, None, st.regs[4], st.regs[5], st.regs[6]))
                if ah == 0x35:
                    st = st.with_seg("es", None)
                return st, False
            st = replace(st, regs=(None,) * len(GPR16), ah=SET if ah != PARAM else PARAM)
            return st.with_seg("es", None), False
        if n == 0x16:
            if isinstance(ah, int) and ah in (0x00, 0x01, 0x10, 0x11):
                return self.clobber_ax(st, site, "o int 16h devolve a tecla em AX (AH = scancode)"), False
            if isinstance(ah, int):
                return st.with_reg("rax", None), False
            return replace(st.with_reg("rax", None), ah=SET if not isinstance(ah, Clob) else ah), False
        if n == 0x10:
            if isinstance(ah, int) and ah in (0x08, 0x0F):
                return self.clobber_ax(st, site, f"o int 10h com AH={_hex(ah)} devolve o resultado em AX"), False
            return st, False
        if n == 0x33:
            return self.clobber_ax(st, site, "o int 33h devolve o resultado em AX"), False
        st = replace(st, regs=(None,) * len(GPR16), ah=SET)
        return st, False

    def exe_exit(self, unit: int, i: int, what: str) -> None:
        self.add("DOS004", unit, i, f"{what} so encerra o programa com CS = PSP (caso do .COM): num .EXE o CS e o "
                 "segmento de codigo e o DOS nao acha o PSP; termine com mov ax, 4C00h / int 21h")

    @staticmethod
    def psp_msg(seg: str, what: str) -> str:
        return (f"{what} com {seg.upper()} ainda apontando para o PSP: o .EXE comeca com DS = ES = PSP, nao com o "
                f"segmento dos dados; carregue-o antes (mov ax, seg_dos_dados / mov {seg}, ax)")

    # DOS001 ---------------------------------------------------------------------
    def check_dollar(self, unit: int, i: int, st: State) -> None:
        ds = st.seg("ds")
        if ds == PSP:
            self.add("DOS005", unit, i, self.psp_msg("ds", "int 21h/09h le a string em DS:DX"), subject="ds")
            return
        if isinstance(ds, int):
            self.add("DOS005", unit, i, f"int 21h/09h le a string em DS:DX com DS = {_hex(ds, 4)} ({_seg_desc(ds)}), "
                     "nao o segmento do programa: restaure DS (push cs / pop ds) antes", subject="ds")
            return
        dx = st.reg("rdx")
        if not isinstance(dx, SymV):
            return
        table = self.p.units[unit].table
        sym = table.symbols.get(dx.name)
        if sym is None or sym.kind != "label":
            return
        data = self.symbol_bytes(unit, sym.index)
        if data is None:
            return
        rest = data[max(dx.off, 0):]
        if b"$" not in rest:
            self.add("DOS001", unit, i,
                     f"int 21h/09h imprime ate o primeiro '$', mas {dx.name} nao tem '$': o DOS continua imprimindo "
                     "o que vier depois na memoria (termine a string com \"$\")",
                     related=[(unit, sym.index)], subject=dx.name)

    def symbol_bytes(self, unit: int, idx: int) -> bytes | None:
        """Bytes dos dados de um label (ate o proximo label ou instrucao); None = nao calculavel."""
        table = self.p.units[unit].table
        sts = table.statements
        sec = table.placement[idx][0] if idx < len(table.placement) else None
        out = bytearray()
        for j in range(idx, len(sts)):
            st = sts[j]
            if j > idx and st.label is not None:
                break
            if j < len(table.placement) and table.placement[j][0] != sec:
                continue
            op = st.op
            if op is None:
                continue
            if isinstance(op, Instruction):
                break
            if isinstance(op, Reserve):
                return None if not out else bytes(out)
            if not isinstance(op, Data):
                continue
            if op.times is not None:
                return None
            for it in op.items:
                if it.kind == "str" and it.data is not None:
                    b = bytes(it.data)
                    if op.unit > 1 and len(b) % op.unit:
                        b += b"\0" * (op.unit - len(b) % op.unit)
                    out += b
                elif it.kind == "expr" and it.expr is not None:
                    v = self.value(unit, it.expr.node)
                    if not isinstance(v, int):
                        try:
                            v = evaluate(it.expr.node, table.lookup)
                        except (Unresolved, ExprError, ZeroDivisionError):
                            return None
                        if not isinstance(v, int):
                            return None
                    out += (v & ((1 << (8 * op.unit)) - 1)).to_bytes(op.unit, "little")
                else:
                    return None
        return bytes(out)

    # DOS005 ---------------------------------------------------------------------
    def check_memory(self, unit: int, i: int, ins: Instruction, st: State) -> None:
        if ins.mnemonic == "lea":
            return
        table = self.p.units[unit].table
        for op in ins.operands:
            if not isinstance(op, Mem):
                continue
            names = [n for n in op.symbols if (s := table.symbols.get(n)) is not None and s.kind == "label"]
            if not names:
                continue
            if op.seg is not None:
                seg = op.seg.name
            elif op.base is not None and op.base.family == "rbp":
                seg = "ss"
            else:
                seg = "ds"
            v = st.seg(seg)
            if v == PSP:
                self.add("DOS005", unit, i, self.psp_msg(seg, f"[{names[0]}] e acessado"), subject=names[0])
            elif isinstance(v, int):
                self.add("DOS005", unit, i,
                         f"[{names[0]}] usa {seg.upper()} = {_hex(v, 4)} ({_seg_desc(v)}), nao o segmento do programa: "
                         f"o acesso vai para {_hex(v, 4)}:{names[0]} e nao para a variavel (restaure {seg.upper()} "
                         "ou use cs:)", subject=names[0])

    # caminhada ----------------------------------------------------------------------
    def walk(self, unit: int, start: int, entry: bool, called: set[int], stop_at: set[int]) -> set[int]:
        """Percorre a rotina a partir de 'start'; devolve as instrucoes alcancadas."""
        p = self.p
        view = p.units[unit]
        if entry:
            init = State(0, Clob(None, "inicio do programa"), (None,) * len(GPR16),
                         (PSP, PSP, None) if self.exe else (PROG, PROG, PROG), ())
        else:
            init = State(0, PARAM, (None,) * len(GPR16), (None, None, None), ())
        states: dict[int, State] = {start: init}
        reported_join: set[int] = set()
        work = [start]
        seen: set[int] = set()
        budget = 20000
        while work and budget:
            budget -= 1
            i = work.pop()
            seen.add(i)
            st = states[i]
            ins = view.instr(i)
            m = ins.mnemonic
            after, terminates = self.step(unit, i, ins, st, entry)
            succ: list[int] = []
            if m in RETS:
                if entry and self.exe and m == "ret" and after.depth == 0:
                    self.add("DOS004", unit, i, "'ret' no programa principal do .EXE: o DOS nao deixa endereco de "
                             "retorno na pilha (no .COM ha um 0000 que leva ao INT 20h); termine com "
                             "mov ax, 4C00h / int 21h")
                    continue
                if after.depth not in (None, 0):
                    d = after.depth
                    what = f"{d} bytes a mais na pilha (push sem pop)" if d > 0 else \
                        f"{-d} bytes a menos na pilha (pop sem push)"
                    self.add("DOS003", unit, i, f"'{m}' com {what}: o {m} usa como endereco de retorno uma word que "
                             "nao e o retorno")
                continue
            if terminates or m in STOPS:
                continue
            if m == "jmp" or m in JCC:
                t = p.target(unit, ins)
                if self.into_data(unit, i, ins):
                    pass
                elif t.unit == unit and t.index is not None:
                    if not (t.kind == "function" and t.func is not None and t.index != start
                            and "call" in t.func.reasons):
                        succ.append(t.index)
                if m == "jmp":
                    succ_fall = None
                else:
                    succ_fall = view.next_instr(i)
            elif m == "call":
                self.into_data(unit, i, ins)
                succ_fall = view.next_instr(i)
            else:
                succ_fall = view.next_instr(i)
            if m != "jmp":
                if succ_fall is None:
                    self.fell_off(unit, i, ins, entry)
                elif succ_fall in called and succ_fall != start:
                    if entry:
                        fname = self.func_name(unit, succ_fall)
                        self.add("DOS004", unit, i,
                                 f"o programa nao encerra antes de {fname}: falta mov ax, 4C00h / int 21h (ou int 20h); "
                                 f"a execucao cai em {fname}", subject=fname)
                else:
                    succ.append(succ_fall)
            for s in succ:
                if s in stop_at and s != start:
                    continue
                old = states.get(s)
                if old is None:
                    states[s] = after
                    work.append(s)
                    continue
                if old.depth is not None and after.depth is not None and old.depth != after.depth \
                        and s not in reported_join:
                    reported_join.add(s)
                    self.add("DOS003", unit, s,
                             f"a pilha chega aqui com profundidades diferentes ({old.depth} e {after.depth} bytes): "
                             "algum caminho tem push sem pop (ou pop sem push)", related=[(unit, i)])
                new = join(old, after)
                if new != old:
                    states[s] = new
                    work.append(s)
        return seen

    def func_name(self, unit: int, i: int) -> str:
        for f in self.p.functions_in(unit):
            if f.entry == i:
                return f.name
        return "a rotina seguinte"

    def into_data(self, unit: int, i: int, ins: Instruction) -> bool:
        """DOS006 para jmp/call/jcc cujo alvo e um label de dados."""
        name = branch_symbol(ins)
        if name is None:
            return False
        table = self.p.units[unit].table
        s = table.symbols.get(name)
        if s is None or s.kind != "label" or not s.is_data:
            return False
        if self.p.units[unit].first_instr_from(s.index) is not None:
            return False
        self.add("DOS006", unit, i, f"'{ins.mnemonic} {name}' desvia para dados: o processador executa os bytes de "
                 f"{name} como instrucoes", related=[(unit, s.index)], subject=name)
        return True

    def fell_off(self, unit: int, i: int, ins: Instruction, entry: bool) -> None:
        view = self.p.units[unit]
        sec, k = view.pos[i]
        nxt = view.order[sec][k + 1] if k + 1 < len(view.order[sec]) else None
        into = "nos dados que vem a seguir" if nxt is not None else "no fim do codigo (o que vier depois na memoria)"
        if entry:
            self.add("DOS004", unit, i,
                     f"o programa chega ao fim sem encerrar: depois de '{ins.mnemonic}' a execucao continua {into}; "
                     "termine com mov ax, 4C00h / int 21h (ou int 20h)")
        else:
            self.add("DOS006", unit, i, f"depois de '{ins.mnemonic}' a execucao continua {into}: falta ret ou jmp")

    def run(self) -> list[Finding]:
        p = self.p
        if not p.units:
            return []
        for u in p.units:
            called = {f.entry for f in p.functions_in(u.index) if f.entry is not None
                      and ("call" in f.reasons or "global" in f.reasons)}
            done: set[int] = set()
            if self.exe:
                s = u.table.symbols.get("..start")
                first = u.first_instr_from(s.index) if s is not None and s.kind == "label" else None
                if first is not None:
                    done |= self.walk(u.index, first, True, called, set())
            elif u.index == 0:
                first = self.first_instruction(u)
                if first is not None:
                    done |= self.walk(u.index, first, True, called, set())
            entries = sorted({f.entry for f in p.functions_in(u.index) if f.entry is not None})
            for e in entries:
                if e in done:
                    continue
                done |= self.walk(u.index, e, False, called, called)
        return list(self.out.values())

    @staticmethod
    def first_instruction(view) -> int | None:
        secs = list(view.order)
        if ".text" in secs:
            secs.remove(".text")
            secs.insert(0, ".text")
        for sec in secs[:1]:
            for i in view.order[sec]:
                op = view.st(i).op
                if isinstance(op, Instruction):
                    return i
                if isinstance(op, (Data, Reserve)):
                    return None
        return None


def _seg_desc(v: int) -> str:
    return {0xB800: "memoria de video de texto", 0xB000: "memoria de video monocromatica",
            0xA000: "memoria de video VGA", 0x0040: "area de dados do BIOS",
            0x0000: "tabela de vetores de interrupcao"}.get(v, "outro segmento")


_AL = register("al")


def check_dos(p: Program, exe: bool = False) -> list[Finding]:
    return _Dos(p, exe).run()
