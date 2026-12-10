"""Regras de memoria (F4 + revisao R1): largura do acesso vs simbolo, campo de struc e elemento.

MEM001-MEM003: simbolo de dados + offset constante (sem registrador no endereco).
MEM004: operando de memoria sem tamanho que o NASM monta como byte.
MEM006/MEM007: campo de struc resolvido pela expressao do deslocamento (offset dentro do campo
incluido) e stride de array comprovado por lea/imul/shl no bloco que domina o acesso.
MEM010: indice escalado num registrador e acesso com outro registrador de indice.
O alinhamento SIMD (MEM008) e checado em stack.py (precisa de RSP mod 16); a tabela de quais
instrucoes exigem alinhamento fica aqui (simd_alignment).
"""

from __future__ import annotations

from dataclasses import dataclass

from asmdbg.analysis.program import Program
from asmdbg.findings import Finding
from asmdbg.frontend.expr import Bin, ExprError, Sym, Unary, Unresolved, evaluate
from asmdbg.frontend.parser import Imm, Instruction, Mem, Reg
from asmdbg.frontend.symbols import Symbol


@dataclass(frozen=True)
class MemoryTarget:
    name: str
    size: int
    field: bool = False
    element_size: int | None = None


# Escalares SSE/AVX: largura do dado na memoria independe do registrador xmm.
SSE4 = {"movss", "addss", "subss", "mulss", "divss", "minss", "maxss", "sqrtss", "comiss", "ucomiss", "cvtss2sd",
        "cvtss2si", "cvttss2si", "movd", "rcpss", "rsqrtss", "vmovss", "vaddss", "vsubss", "vmulss", "vdivss",
        "vcomiss", "vucomiss", "insertps", "extractps", "vinsertps", "vextractps", "vbroadcastss", "roundss",
        "vminss", "vmaxss", "vsqrtss", "vcvtss2sd", "vcvtss2si", "vcvttss2si", "vmovd", "cmpss", "vcmpss",
        "pinsrd", "pextrd", "vpinsrd", "vpextrd"}
SSE8 = {"movsd", "addsd", "subsd", "mulsd", "divsd", "minsd", "maxsd", "sqrtsd", "comisd", "ucomisd", "cvtsd2ss",
        "cvtsd2si", "cvttsd2si", "movq", "movlps", "movhps", "movlpd", "movhpd", "vmovsd", "vaddsd", "vsubsd",
        "vmulsd", "vdivsd", "vcomisd", "vucomisd", "vbroadcastsd", "movddup", "cvtps2pd", "cvtdq2pd", "roundsd",
        "vminsd", "vmaxsd", "vsqrtsd", "vcvtsd2ss", "vcvtsd2si", "vcvttsd2si", "vmovq", "cmpsd", "vcmpsd",
        "pinsrq", "pextrq", "vpinsrq", "vpextrq", "vmovlps", "vmovhps", "vmovlpd", "vmovhpd"}
# SIMD cuja largura na memoria nao e a do registrador nem fixa (depende da variante).
SIMD_VARIABLE = {"pinsrb", "pinsrw", "pextrb", "pextrw", "vpinsrb", "vpinsrw", "vpextrb", "vpextrw",
                 "vcvtph2ps", "vcvtps2ph", "vinsertf128", "vinserti128", "vextractf128", "vextracti128",
                 "vbroadcastf128", "vbroadcasti128", "vpbroadcastb", "vpbroadcastw", "vpbroadcastd", "vpbroadcastq",
                 "cvtpd2ps", "cvtpd2dq", "cvttpd2dq", "vcvtpd2ps", "vcvtpd2dq", "vcvttpd2dq", "vcvtps2pd", "vcvtdq2pd",
                 "maskmovdqu", "vmaskmovps", "vmaskmovpd", "vpmaskmovd", "vpmaskmovq"}
# Legacy SSE com operando de 128 bits que NAO exige alinhamento (o resto exige 16 bytes).
SSE_UNALIGNED = {"movups", "movupd", "movdqu", "lddqu", "pcmpestri", "pcmpestrm", "pcmpistri", "pcmpistrm"}
# VEX/EVEX: so estas exigem alinhamento ao tamanho do vetor.
VEX_ALIGNED = {"vmovaps", "vmovapd", "vmovdqa", "vmovdqa32", "vmovdqa64", "vmovntps", "vmovntpd", "vmovntdq",
               "vmovntdqa"}

NO_DATA_WRITE = {"cmp", "test", "bt", "push", "comiss", "comisd", "ucomiss", "ucomisd", "vcomiss", "vucomiss",
                 "vcomisd", "vucomisd", "ptest", "vptest"}
# instrucoes inteiras em que o tamanho do operando vem dos operandos (base da MEM004)
INT_SIZED = {"mov", "add", "sub", "adc", "sbb", "and", "or", "xor", "cmp", "test", "inc", "dec", "neg", "not",
             "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr", "bt", "bts", "btr", "btc", "mul", "div",
             "idiv", "imul", "xadd", "cmpxchg"}
SHIFTS = {"shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr"}


def _vector_reg(ins: Instruction) -> Reg | None:
    for op in ins.operands:
        if isinstance(op, Reg) and op.reg.bank in ("xmm", "ymm", "zmm"):
            return op
    return None


def access_width(ins: Instruction, mem: Mem) -> int | None:
    """Bytes lidos/escritos pelo operando de memoria (None = nao da para saber)."""
    if mem.size is not None:
        return mem.size
    m = ins.mnemonic
    if m in SSE4:
        return 4
    if m in SSE8:
        return 8
    if m in SIMD_VARIABLE or m.startswith(("pmovzx", "pmovsx", "vpmovzx", "vpmovsx", "vgather", "vpgather")):
        return None
    if m.startswith("vf") and m.endswith(("ss", "sd")):  # FMA escalar
        return 4 if m.endswith("ss") else 8
    vec = _vector_reg(ins)
    if vec is not None:
        if m.startswith("cvtsi2") or m.startswith("vcvtsi2"):
            return None
        return vec.reg.width // 8  # operacao packed: o vetor inteiro
    if m in ("push", "pop"):
        return 8
    if m in ("movzx", "movsx", "lea") or m.startswith(("j", "call", "set")):
        return None
    if m == "movsxd":
        return 4
    for op in ins.operands:
        if isinstance(op, Reg) and op.reg.bank == "gpr":
            if m in SHIFTS and op.reg.name == "cl":
                continue
            return op.reg.width // 8
        if isinstance(op, Reg) and op.reg.bank == "mmx":
            return 8
    return None


def simd_alignment(ins: Instruction) -> int | None:
    """Alinhamento exigido (bytes) pelo operando de memoria da instrucao SIMD; None = nenhum."""
    m = ins.mnemonic
    mem = next((op for op in ins.operands if isinstance(op, Mem)), None)
    if mem is None:
        return None
    vec = _vector_reg(ins)
    if m in VEX_ALIGNED:
        return vec.reg.width // 8 if vec is not None else 16
    if m.startswith("v") or vec is None or vec.reg.bank != "xmm" or m in SSE_UNALIGNED:
        return None
    return 16 if access_width(ins, mem) == 16 else None


def writes_memory(ins: Instruction, k: int) -> bool:
    """O operando k (de memoria) e escrito pela instrucao?"""
    m = ins.mnemonic
    if m in ("xchg", "xadd", "cmpxchg"):
        return True
    if k != 0 or m in NO_DATA_WRITE or m == "lea":
        return False
    if m in ("mul", "div", "idiv") or (m == "imul" and len(ins.operands) == 1):
        return False
    if m.startswith(("j", "call", "prefetch")) or m in ("clflush", "clflushopt", "push"):
        return False
    return True


def _split(node, sign=1, out=None):
    """Termos assinados de uma soma."""
    if out is None:
        out = []
    if isinstance(node, Bin) and node.op in ("+", "-"):
        _split(node.a, sign, out)
        _split(node.b, sign if node.op == "+" else -sign, out)
    elif isinstance(node, Unary) and node.op in ("+", "-"):
        _split(node.x, sign if node.op == "+" else -sign, out)
    else:
        out.append((sign, node))
    return out


class MemoryRules:
    def __init__(self, prog: Program):
        self.p = prog
        self._written: set[str] | None = None

    # ------------------------------------------------------------ resolucao
    def symbol(self, unit: int, name: str) -> Symbol | None:
        du = self.p.defined_in(unit, name)
        if du is None:
            return None
        s = self.p.units[du].table.symbols.get(name)
        return s if s is not None and s.kind == "label" else None

    def struc_field(self, name: str):
        """(Struc, Field) para 'Struc.campo', senao None."""
        base, _, f = name.rpartition(".")
        for u in self.p.units:
            st = u.table.strucs.get(base)
            if st is not None and f in st.fields:
                return st, st.fields[f]
        return None

    def field(self, name: str):
        sf = self.struc_field(name)
        return sf[1] if sf is not None else None

    def _const(self, unit: int, node) -> int | None:
        try:
            v = evaluate(node, self.p.units[unit].table.lookup)
        except (Unresolved, ExprError):
            return None
        return v if isinstance(v, int) else None

    def field_target(self, unit: int, mem: Mem):
        """(Struc, Field, offset dentro do campo) quando o deslocamento codifica um unico campo
        mais constantes; None se nao houver campo ou se algum termo nao for constante."""
        if mem.disp is None:
            return None
        found = None
        extra = 0
        for sign, n in _split(mem.disp.node):
            if isinstance(n, Sym) and found is None and sign > 0:
                sf = self.struc_field(n.name)
                if sf is not None:
                    found = sf
                    continue
            v = self._const(unit, n)
            if v is None:
                return None
            extra += sign * v
        if found is None:
            return None
        st, fld = found
        if st.size > 0:
            extra %= st.size  # multiplos do tamanho da struc = outro elemento do array
        return st, fld, extra

    def target(self, unit: int, mem: Mem):
        """(simbolo de dados, offset constante) quando o endereco e simbolo + constante, senao None."""
        if mem.disp is None or mem.base is not None or mem.index is not None:
            return None
        sym = None
        off = 0
        for sign, n in _split(mem.disp.node):
            if isinstance(n, Sym):
                s = self.symbol(unit, n.name)
                if s is not None and s.section not in (None, "*abs*") and sign > 0 and sym is None:
                    sym = s
                    continue
            v = self._const(unit, n)
            if v is None:
                return None
            off += sign * v
        if sym is None or sym.size is None:
            return None
        return sym, off

    def containing(self, unit: int, sym: Symbol, addr: int) -> Symbol | None:
        """Simbolo da mesma secao/unidade que contem o offset 'addr' (o mais interno)."""
        du = self.p.defined_in(unit, sym.name)
        if du is None:
            return None
        best = None
        for s in self.p.units[du].table.symbols.values():
            if s.kind != "label" or s.section != sym.section or s.value is None or not s.size:
                continue
            if s.value <= addr < s.value + s.size and (best is None or s.value > best.value):
                best = s
        return best

    # ------------------------------------------------------------ fluxo local
    def window(self, unit: int, index: int, n: int = 16) -> list[int]:
        """Statements anteriores (mais recente primeiro) que certamente executam antes de 'index'
        sem desvio: para num alvo de salto (outro caminho entra ali) e em jmp/ret/call."""
        view = self.p.units[unit]
        info = view.pos.get(index)
        if info is None:
            return []
        targets = self.p.jump_targets(unit)
        if index in targets:
            return []
        sec, pos = info
        out = []
        for j in reversed(view.order[sec][max(0, pos - n):pos]):
            op = view.st(j).op
            if isinstance(op, Instruction) and (op.mnemonic in ("jmp", "call") or op.mnemonic.startswith("ret")):
                break
            out.append(j)
            if j in targets:
                break
        return out

    def scaling(self, unit: int, ins: Instruction) -> tuple[str, int] | None:
        """(familia destino, fator) quando a instrucao multiplica um indice por constante."""
        ops = ins.operands
        if not ops or not isinstance(ops[0], Reg) or ops[0].reg.bank != "gpr":
            return None
        dest = ops[0].reg.family
        m = ins.mnemonic
        if m == "imul" and len(ops) >= 2 and isinstance(ops[-1], Imm):
            v = self._const(unit, ops[-1].expr.node)
            return (dest, v) if v is not None and v > 0 else None
        if m in ("shl", "sal") and len(ops) == 2 and isinstance(ops[1], Imm):
            v = self._const(unit, ops[1].expr.node)
            return (dest, 1 << v) if v is not None and 0 <= v < 32 else None
        if m == "lea" and len(ops) == 2 and isinstance(ops[1], Mem):
            src = ops[1]
            if src.disp is not None or src.index is None:
                return None
            if src.base is None:
                return dest, src.scale
            if src.base.family == src.index.family:
                return dest, src.scale + 1
        return None

    def indexed_array(self, unit: int, index: int, mem: Mem):
        """(array, stride) para [base + indice] com base de 'lea [array]' e stride comprovado."""
        if mem.base is None or mem.index is None:
            return None
        view = self.p.units[unit]
        base_name = None
        stride = mem.scale if mem.scale > 1 else None
        index_scaled = stride is not None
        for j in self.window(unit, index):
            ins = view.st(j).op
            if not isinstance(ins, Instruction):
                continue
            sc = self.scaling(unit, ins)
            if ins.operands and isinstance(ins.operands[0], Reg):
                dest = ins.operands[0].reg.family
                is_base_setup = ins.mnemonic == "lea" and dest == mem.base.family and sc is None
                is_index_setup = sc is not None and dest == mem.index.family
                if dest == mem.base.family and not is_base_setup:
                    return None
                if dest == mem.index.family and not index_scaled and not is_index_setup:
                    return None
            if sc is not None and sc[0] == mem.index.family and not index_scaled:
                stride = sc[1]
                index_scaled = True
            if ins.mnemonic == "lea" and len(ins.operands) == 2 and isinstance(ins.operands[0], Reg) \
                    and ins.operands[0].reg.family == mem.base.family and isinstance(ins.operands[1], Mem):
                names = ins.operands[1].symbols
                if len(names) == 1 and self.symbol(unit, names[0]) is not None:
                    base_name = names[0]
                    break
        if base_name is None:
            return None
        sym = self.symbol(unit, base_name)
        if sym is None or sym.unit is None:
            return None
        if stride is None:
            stride = sym.unit
        return MemoryTarget(sym.name, sym.size or 0, False, sym.unit), stride

    # ------------------------------------------------------------ regras
    def run(self) -> list[Finding]:
        out: dict = {}
        for u in self.p.units:
            for sec in u.order.values():
                for i in sec:
                    ins = u.st(i).op
                    if not isinstance(ins, Instruction):
                        continue
                    for f in self.check(u.index, i, ins):
                        out.setdefault(f.dedup_key(), f)
        return list(out.values())

    def check(self, unit: int, i: int, ins: Instruction) -> list[Finding]:
        out = []
        loc = self.p.location(self.p.site(unit, i))
        owner = self.p.owner(unit, i)
        fname = owner.name if owner else None
        m = ins.mnemonic

        def add(id_: str, msg: str, subject: str | None) -> None:
            out.append(Finding(id_, loc, msg, fname, subject=subject))

        if m in ("div", "idiv"):
            hit = self.unchecked_divisor(unit, i, ins)
            if hit is not None:
                add("DIV001", f"o divisor de {m} vem de {hit}, que pode ser zero, e nao e testado antes: div por zero "
                    "gera excecao (#DE); teste-o (test reg, reg / jz) ou garanta que nunca e zero", hit)

        for k, op in enumerate(ins.operands):
            if not isinstance(op, Mem) or m == "lea" or m.startswith("prefetch"):
                continue
            # MEM004
            if m in INT_SIZED and op.size is None:
                others = [o for j, o in enumerate(ins.operands) if j != k]
                sized = any(isinstance(o, Reg) and o.reg.bank == "gpr" and not (m in SHIFTS and o.reg.name == "cl") for o in others)
                if not sized and not self.provably_byte(unit, op):
                    add("MEM004", f"{m} com operando de memoria sem tamanho: o NASM monta como byte; "
                        "use byte/word/dword/qword", None)
                    continue
            w = access_width(ins, op)
            write = writes_memory(ins, k)
            verb = "escrita" if write else "leitura"
            ft = self.field_target(unit, op) if (op.base is not None or op.index is not None) else None
            unchecked = self.unchecked_index(unit, i, op)
            if unchecked is not None:
                add("MEM011", unchecked, op.index.family if op.index is not None else None)
            wrong_index = self.mismatched_scaled_index(unit, i, op)
            if wrong_index is not None:
                add("MEM010", f"acesso ao array {wrong_index[0]} usa {op.index.name}, mas o indice escalado por "
                    f"{wrong_index[1]} bytes neste bloco esta em {wrong_index[2]}; provavel registrador de indice "
                    "incorreto", wrong_index[0])
            if w is None:
                continue
            if ft is not None:
                st, fld, off = ft
                label = f"{st.name}.{fld.name}"
                if off + w > fld.size:
                    where = f"+{off} " if off else ""
                    add("MEM006", f"{verb} de {w} bytes no campo {label} {where}(campo de {fld.size} bytes): "
                        "a operacao ultrapassa o campo e atinge o campo seguinte", label)
                elif op.size is not None and w < (fld.unit or fld.size):
                    add("MEM007", f"{verb} parcial de {w} byte(s) no campo {label}, declarado com elemento de "
                        f"{fld.unit or fld.size} bytes; se intencional, suprima com "
                        f"\"{loc.file}:{loc.line}\" = \"MEM007\" em [suppress]", label)
                continue
            indexed = self.indexed_array(unit, i, op)
            if indexed is not None:
                target, stride = indexed
                if target.element_size and target.element_size > 1 and w > stride:
                    add("MEM006", f"acesso de {w} bytes a elemento de {target.name} com stride de {stride} bytes; "
                        "o acesso atravessa o elemento seguinte", target.name)
                continue
            t = self.target(unit, op)
            if t is None:
                continue
            sym, off = t
            if off == 0 and w > sym.size:
                add("MEM001" if write else "MEM002", f"{verb} de {w} bytes em {sym.name}, que tem {sym.size}", sym.name)
            elif off > 0 and off + w > sym.size:
                add("MEM003", f"acesso de {w} bytes em {sym.name}+{off} passa do fim ({sym.size} bytes)", sym.name)
            elif off < 0 and sym.value is not None:
                addr = sym.value + off
                inner = self.containing(unit, sym, addr)
                if inner is None:
                    add("MEM003", f"acesso em {sym.name}{off} comeca antes de qualquer simbolo da secao", sym.name)
                elif addr + w > inner.value + inner.size:
                    add("MEM003", f"acesso de {w} bytes em {sym.name}{off} (dentro de {inner.name}) passa do fim de "
                        f"{inner.name} ({inner.size} bytes)", inner.name)
        return out

    # ------------------------------------------------------------ MEM011 / DIV001
    def written_symbols(self) -> set[str]:
        if self._written is None:
            w: set[str] = set()
            for u in self.p.units:
                for st in u.table.statements:
                    op = st.op
                    if isinstance(op, Instruction):
                        for k, o in enumerate(op.operands):
                            if isinstance(o, Mem) and writes_memory(op, k):
                                w |= set(o.symbols)
            self._written = w
        return self._written

    def _origin(self, unit: int, index: int, fam: str):
        """(origem, ajustado, guardado): como o registrador 'fam' recebeu o valor no bloco que domina
        o acesso. origem = Mem de onde foi carregado (ou None); ajustado = passou por dec/sub/add/inc;
        guardado = houve cmp/test do registrador (ou da memoria de origem) no caminho."""
        view = self.p.units[unit]
        adjusted = False
        guarded = False
        origin = None
        recent = self.window(unit, index, 24)
        for j in recent:
            ins = view.st(j).op
            if not isinstance(ins, Instruction) or not ins.operands:
                continue
            m = ins.mnemonic
            if m in ("cmp", "test") and any(isinstance(o, Reg) and o.reg.family == fam for o in ins.operands):
                guarded = True
            d = ins.operands[0]
            if not (isinstance(d, Reg) and d.reg.family == fam) or m in ("cmp", "test"):
                continue
            if m in ("dec", "inc") or (m in ("sub", "add") and len(ins.operands) == 2 and isinstance(ins.operands[1], Imm)):
                adjusted = True
                continue
            if self.scaling(unit, ins) is not None:
                continue
            if m in ("mov", "movzx", "movsx", "movsxd") and len(ins.operands) == 2 and isinstance(ins.operands[1], Mem):
                origin = ins.operands[1]
                # cmp da mesma memoria antes da carga tambem protege
                pos = recent.index(j)
                for k in recent[pos + 1:]:
                    other = view.st(k).op
                    if isinstance(other, Instruction) and other.mnemonic in ("cmp", "test") and any(
                            isinstance(o, Mem) and o.symbols == origin.symbols and o.base == origin.base
                            and o.index == origin.index for o in other.operands):
                        guarded = True
            break
        return origin, adjusted, guarded

    def unchecked_index(self, unit: int, index: int, mem: Mem) -> str | None:
        """MEM011: [tabela + idx*escala] com idx carregado de um campo/elemento de outro dado (ou de um
        id ajustado por dec/sub) sem cmp/test do indice no bloco que domina o acesso."""
        if mem.index is None or mem.index.family in ("rsp", "rbp"):
            return None
        table = None
        if mem.disp is not None and mem.base is None:
            names = [n for n in mem.symbols if self.symbol(unit, n) is not None]
            table = names[0] if names else None
        elif mem.base is not None:
            view = self.p.units[unit]
            for j in self.window(unit, index):
                ins = view.st(j).op
                if isinstance(ins, Instruction) and ins.operands and isinstance(ins.operands[0], Reg) \
                        and ins.operands[0].reg.family == mem.base.family:
                    if ins.mnemonic == "lea" and isinstance(ins.operands[1], Mem):
                        names = [n for n in ins.operands[1].symbols if self.symbol(unit, n) is not None]
                        table = names[0] if names else None
                    break
        if table is None:
            return None
        origin, adjusted, guarded = self._origin(unit, index, mem.index.family)
        if origin is None or guarded:
            return None
        from_record = origin.base is not None or origin.index is not None
        if not (from_record or adjusted):
            return None
        sym = self.symbol(unit, table)
        count = ""
        if sym is not None and sym.size and mem.scale:
            count = f" ({sym.size // mem.scale} elemento(s) de {mem.scale} bytes)"
        src = "campo/elemento de outro dado" if from_record else "variavel"
        adj = " e ajustado por dec/sub" if adjusted else ""
        return (f"indice {mem.index.name} vem de um {src}{adj} e indexa {table}{count} sem verificacao de limites; "
                f"um valor fora da faixa (ex.: 0 - 1 = 0xFFFFFFFF) le fora da tabela; compare-o com o numero de "
                f"elementos (cmp {mem.index.name}, N / jae erro) antes")

    def unchecked_divisor(self, unit: int, index: int, ins: Instruction) -> str | None:
        if not ins.operands:
            return None
        op = ins.operands[0]
        view = self.p.units[unit]
        src = None
        if isinstance(op, Mem):
            src = op
        elif isinstance(op, Reg) and op.reg.bank == "gpr":
            origin, _adj, guarded = self._origin(unit, index, op.reg.family)
            if guarded:
                return None
            src = origin
        if src is None or src.base is not None or src.index is not None or len(src.symbols) != 1:
            return None
        name = src.symbols[0]
        for j in self.window(unit, index, 24):
            other = view.st(j).op
            if isinstance(other, Instruction) and other.mnemonic in ("cmp", "test") and any(
                    isinstance(o, Mem) and name in o.symbols for o in other.operands):
                return None
        sym = self.symbol(unit, name)
        du = self.p.defined_in(unit, name)
        mutable = name in self.written_symbols() or du is None
        if sym is not None and du is not None:
            sec = self.p.units[du].table.sections.get(sym.section or "")
            mutable = mutable or (sec is not None and sec.nobits)
        return name if mutable else None

    def mismatched_scaled_index(self, unit: int, index: int, mem: Mem) -> tuple[str, int, str] | None:
        """Acesso [base + idx + Struc.campo] em que o indice escalado pelo tamanho da struc, no
        bloco que domina o acesso, esta em outro registrador (ex.: imul ecx, Rec_size e depois
        [rbx + rax + Rec.f]). Exige base de 'lea [array]' e stride constante."""
        view = self.p.units[unit]
        if mem.base is None or mem.index is None or mem.scale > 1:
            return None
        recent = self.window(unit, index)
        base_name = None
        for j in recent:
            ins = view.st(j).op
            if isinstance(ins, Instruction) and ins.operands and isinstance(ins.operands[0], Reg) \
                    and ins.operands[0].reg.family == mem.base.family:
                if ins.mnemonic == "lea" and len(ins.operands) == 2 and isinstance(ins.operands[1], Mem):
                    names = ins.operands[1].symbols
                    if len(names) == 1:
                        base_name = names[0]
                break
        if base_name is None or self.symbol(unit, base_name) is None:
            return None
        field_strides = set()
        for name in mem.symbols:
            sf = self.struc_field(name)
            if sf is not None:
                field_strides.add(sf[0].size)
        if not field_strides:
            return None
        scaled_elsewhere = None
        for j in recent:
            ins = view.st(j).op
            if not isinstance(ins, Instruction):
                continue
            sc = self.scaling(unit, ins)
            if sc is None or sc[1] not in field_strides:
                continue
            if sc[0] == mem.index.family:
                return None  # o proprio indice foi escalado: acesso coerente
            if scaled_elsewhere is None:
                scaled_elsewhere = (base_name, sc[1], ins.operands[0].reg.name)
        return scaled_elsewhere

    def provably_byte(self, unit: int, mem: Mem) -> bool:
        syms = mem.symbols
        for n in syms:
            f = self.field(n)
            if f is not None:
                return f.unit == 1 and f.size == 1
        if mem.base is None and mem.index is None:
            for n in syms:
                s = self.symbol(unit, n)
                if s is not None and s.section not in (None, "*abs*"):
                    return s.unit == 1
        return False


def check_memory(prog: Program) -> list[Finding]:
    return MemoryRules(prog).run()
