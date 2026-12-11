"""Parser das linhas do nasm -E: PPLine -> Statement.

Uma linha pre-processada vira um Statement com label opcional e no maximo uma operacao
(Instruction, Data, Reserve, Equ, Directive) ou Unknown. Labels locais (.x) recebem o nome
completo (Pai.x), como o NASM: o pai e o ultimo label nao-local; labels de equ, '..@' e
'..x' nao mudam o pai.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

from asmdbg.frontend.directives import strip_comment
from asmdbg.frontend.expr import (
    Bin,
    Expr,
    ExprError,
    Node,
    Num,
    RegRef,
    Unary,
    decode_string,
    is_float_literal,
    parse_expr,
    string_end,
    to_text,
)
from asmdbg.frontend.preprocess import PPLine, Preprocessed

# ------------------------------------------------------------------ registradores
@dataclass(frozen=True)
class Register:
    name: str
    bank: str  # gpr | xmm | ymm | zmm | k | seg | x87 | mmx | ctrl | dbg | ip
    width: int  # bits
    family: str  # gpr: nome de 64 bits (al/ah/ax/eax -> rax); outros: o proprio nome
    high: bool = False  # ah/bh/ch/dh


def _build_registers() -> dict[str, Register]:
    regs: dict[str, Register] = {}
    legacy = {"a": "ax", "b": "bx", "c": "cx", "d": "dx"}
    for k, w in legacy.items():
        fam = "r" + w
        regs[fam] = Register(fam, "gpr", 64, fam)
        regs["e" + w] = Register("e" + w, "gpr", 32, fam)
        regs[w] = Register(w, "gpr", 16, fam)
        regs[k + "l"] = Register(k + "l", "gpr", 8, fam)
        regs[k + "h"] = Register(k + "h", "gpr", 8, fam, high=True)
    for w in ("si", "di", "sp", "bp"):
        fam = "r" + w
        regs[fam] = Register(fam, "gpr", 64, fam)
        regs["e" + w] = Register("e" + w, "gpr", 32, fam)
        regs[w] = Register(w, "gpr", 16, fam)
        regs[w + "l"] = Register(w + "l", "gpr", 8, fam)
    for i in range(8, 16):
        fam = f"r{i}"
        regs[fam] = Register(fam, "gpr", 64, fam)
        regs[fam + "d"] = Register(fam + "d", "gpr", 32, fam)
        regs[fam + "w"] = Register(fam + "w", "gpr", 16, fam)
        regs[fam + "b"] = Register(fam + "b", "gpr", 8, fam)
        regs[fam + "l"] = Register(fam + "l", "gpr", 8, fam)
    for i in range(32):
        regs[f"xmm{i}"] = Register(f"xmm{i}", "xmm", 128, f"xmm{i}")
        regs[f"ymm{i}"] = Register(f"ymm{i}", "ymm", 256, f"xmm{i}")
        regs[f"zmm{i}"] = Register(f"zmm{i}", "zmm", 512, f"xmm{i}")
    for i in range(8):
        regs[f"k{i}"] = Register(f"k{i}", "k", 64, f"k{i}")
        regs[f"st{i}"] = Register(f"st{i}", "x87", 80, f"st{i}")
        regs[f"mm{i}"] = Register(f"mm{i}", "mmx", 64, f"mm{i}")
    regs["st"] = Register("st", "x87", 80, "st0")
    for s in ("es", "cs", "ss", "ds", "fs", "gs"):
        regs[s] = Register(s, "seg", 16, s)
    for i in range(16):
        regs[f"cr{i}"] = Register(f"cr{i}", "ctrl", 64, f"cr{i}")
        regs[f"dr{i}"] = Register(f"dr{i}", "dbg", 64, f"dr{i}")
    regs["rip"] = Register("rip", "ip", 64, "rip")
    return regs


REGISTERS = _build_registers()


def register(name: str) -> Register | None:
    return REGISTERS.get(name.lower())


# ------------------------------------------------------------------ mnemonicos
_CC = "o no b c nae ae nb nc e z ne nz be na a nbe s ns p pe np po l nge ge nl le ng g nle".split()

_GP = """
aaa aad aam aas adc adcx add adox and andn bextr blsi blsmsk blsr bsf bsr bswap bt btc btr bts
bzhi call cbw cdq cdqe clac clc cld clflush clflushopt cli clts clwb cmc cmp cmps cmpsb cmpsw
cmpsd cmpsq cmpxchg cmpxchg8b cmpxchg16b cpuid cqo crc32 cwd cwde daa das dec div endbr32 endbr64
enter hlt idiv imul in inc ins insb insw insd int int1 int3 into invd invlpg iret iretd iretq iretw
jmp jcxz jecxz jrcxz lahf lar lea leave lfence lgdt lidt lldt lmsw lods lodsb lodsw lodsd lodsq
loop loope loopne loopz loopnz lsl ltr lzcnt mfence monitor mov movbe movs movsb movsw movsd movsq
movsx movsxd movzx mul mulx mwait neg nop not or out outs outsb outsw outsd pause pdep pext pop popa
popad popcnt popf popfd popfq prefetch prefetchnta prefetcht0 prefetcht1 prefetcht2 prefetchw push
pusha pushad pushf pushfd pushfq rcl rcr rdmsr rdpmc rdrand rdseed rdtsc rdtscp ret retn retf retq
rol ror rorx sahf sal sar sarx sbb scas scasb scasw scasd scasq sfence sgdt shl shld shlx shr shrd
shrx sidt sldt smsw stac stc std sti stos stosb stosw stosd stosq str sub swapgs syscall sysenter
sysexit sysret test tzcnt ud0 ud1 ud2 ud2a ud2b verr verw wait fwait wbinvd wrmsr xadd xchg xgetbv
xlat xlatb xor xrstor xrstor64 xsave xsave64 xsaveopt xsetbv fxsave fxsave64 fxrstor fxrstor64
ldmxcsr stmxcsr emms femms
"""

_X87 = """
fld fst fstp fild fist fistp fisttp fbld fbstp fadd faddp fiadd fsub fsubp fsubr fsubrp fisub fisubr
fmul fmulp fimul fdiv fdivp fdivr fdivrp fidiv fidivr fcom fcomp fcompp fcomi fcomip fucom fucomp
fucompp fucomi fucomip ficom ficomp ftst fxam fld1 fldz fldpi fldl2e fldl2t fldlg2 fldln2 fchs fabs
fsqrt fsin fcos fsincos fptan fpatan f2xm1 fyl2x fyl2xp1 fscale frndint fxtract fprem fprem1 fxch
finit fninit fclex fnclex fstcw fnstcw fldcw fstsw fnstsw fstenv fnstenv fldenv fsave fnsave frstor
ffree ffreep fincstp fdecstp fnop fcmovb fcmove fcmovbe fcmovu fcmovnb fcmovne fcmovnbe fcmovnu
"""

_SSE = """
movss movsd movaps movapd movups movupd movd movq movdqa movdqu movhps movlps movhpd movlpd movhlps
movlhps movmskps movmskpd movntps movntpd movntdq movntdqa movnti movddup movshdup movsldup lddqu
maskmovdqu maskmovq movdq2q movq2dq comiss comisd ucomiss ucomisd cvtsi2ss cvtsi2sd cvtss2si cvtsd2si
cvttss2si cvttsd2si cvtss2sd cvtsd2ss cvtdq2ps cvtps2dq cvttps2dq cvtdq2pd cvtpd2dq cvttpd2dq cvtps2pd
cvtpd2ps cvtpi2ps cvtps2pi cvttps2pi cvtpi2pd cvtpd2pi cvttpd2pi shufps shufpd unpcklps unpckhps
unpcklpd unpckhpd blendps blendpd blendvps blendvpd dpps dppd haddps haddpd hsubps hsubpd addsubps
addsubpd extractps insertps roundss roundsd roundps roundpd pand pandn por pxor ptest pshufd pshufb
pshufhw pshuflw pshufw pslldq psrldq pmovmskb pavgb pavgw psadbw pmaddwd pmaddubsw pmulhw pmulhuw
pmulhrsw pmuludq pmuldq pmullw pmulld packsswb packssdw packuswb packusdw palignr pblendw pblendvb
pextrb pextrw pextrd pextrq pinsrb pinsrw pinsrd pinsrq pabsb pabsw pabsd psignb psignw psignd
phaddw phaddd phaddsw phsubw phsubd phsubsw phminposuw mpsadbw pclmulqdq aesenc aesenclast aesdec
aesdeclast aesimc aeskeygenassist pcmpestri pcmpestrm pcmpistri pcmpistrm sha1rnds4 sha256rnds2
"""


def _build_mnemonics() -> set[str]:
    m = set(_GP.split()) | set(_X87.split()) | set(_SSE.split())
    for cc in _CC:
        m |= {"j" + cc, "set" + cc, "cmov" + cc}
    for op in ("add", "sub", "mul", "div", "min", "max", "sqrt", "rcp", "rsqrt", "cmp"):
        m |= {op + s for s in ("ss", "sd", "ps", "pd")}
    for op in ("and", "andn", "or", "xor"):
        m |= {op + "ps", op + "pd"}
    for cc in ("eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord"):
        m |= {f"cmp{cc}{s}" for s in ("ss", "sd", "ps", "pd")}
    for s in ("b", "w", "d", "q"):
        m |= {f"padd{s}", f"psub{s}", f"pcmpeq{s}", f"pcmpgt{s}"}
    m |= {"paddsb", "paddsw", "paddusb", "paddusw", "psubsb", "psubsw", "psubusb", "psubusw"}
    m |= {"psllw", "pslld", "psllq", "psrlw", "psrld", "psrlq", "psraw", "psrad"}
    for a, b in (("bw", ""), ("wd", ""), ("dq", ""), ("qdq", "")):
        m |= {"punpckl" + a, "punpckh" + a}
    for s in ("sb", "sw", "sd", "ub", "uw", "ud"):
        m |= {"pmin" + s, "pmax" + s}
    for x in ("bw", "bd", "bq", "wd", "wq", "dq"):
        m |= {"pmovsx" + x, "pmovzx" + x}
    vex = {"v" + x for x in m if not x.startswith(("f", "j", "set", "cmov")) and x not in set(_GP.split())}
    m |= vex
    m |= {"vldmxcsr", "vstmxcsr", "vzeroupper", "vzeroall", "vbroadcastss", "vbroadcastsd", "vbroadcastf128",
          "vperm2f128", "vperm2i128", "vinsertf128", "vextractf128", "vinserti128", "vextracti128",
          "vpermilps", "vpermilpd", "vpermd", "vpermq", "vpermps", "vpermpd", "vpbroadcastb", "vpbroadcastw",
          "vpbroadcastd", "vpbroadcastq", "vmaskmovps", "vmaskmovpd", "vpmaskmovd", "vpmaskmovq",
          "vcvtph2ps", "vcvtps2ph", "vtestps", "vtestpd", "vpsllvd", "vpsllvq", "vpsrlvd", "vpsrlvq", "vpsravd"}
    for neg in ("", "n"):
        for op in ("add", "sub"):
            for order in ("132", "213", "231"):
                m |= {f"vf{neg}m{op}{order}{s}" for s in ("ss", "sd", "ps", "pd")}
    for order in ("132", "213", "231"):
        m |= {f"vfmaddsub{order}ps", f"vfmaddsub{order}pd", f"vfmsubadd{order}ps", f"vfmsubadd{order}pd"}
    return m


MNEMONICS = _build_mnemonics()
PREFIXES = {"lock", "rep", "repe", "repz", "repne", "repnz", "xacquire", "xrelease", "bnd", "nobnd",
            "o16", "o32", "o64", "a16", "a32", "a64", "rex", "rex.w", "evex", "vex", "vex2", "vex3", "wait"}
DATA_SIZES = {"db": 1, "dw": 2, "dd": 4, "dq": 8, "dt": 10, "do": 16, "dy": 32, "dz": 64}
RES_SIZES = {"resb": 1, "resw": 2, "resd": 4, "resq": 8, "rest": 10, "reso": 16, "resy": 32, "resz": 64}
SIZE_KEYWORDS = {"byte": 1, "word": 2, "dword": 4, "qword": 8, "tword": 10, "oword": 16, "yword": 32, "zword": 64}
DIRECTIVES = {"section", "segment", "global", "extern", "common", "static", "required", "bits", "use16",
              "use32", "use64", "default", "absolute", "cpu", "float", "org", "warning", "sectalign",
              "list", "map", "debug", "gprefix", "gpostfix", "lprefix", "lpostfix", "group", "uppercase"}


# ------------------------------------------------------------------ statements
@dataclass(frozen=True)
class Label:
    name: str  # nome completo (Pai.x para locais)
    local: bool  # comecava com '.' (nao '..')
    colon: bool
    special: bool = False  # '..@x' ou '..x': nao muda o pai


@dataclass(frozen=True)
class Reg:
    reg: Register
    text: str


@dataclass(frozen=True)
class Imm:
    expr: Expr
    size: int | None = None  # 'push dword 1' -> 4
    strict: bool = False
    jump: str | None = None  # short | near | far


@dataclass(frozen=True)
class Mem:
    size: int | None  # bytes do especificador explicito; None = ausente (base da MEM004)
    base: Register | None
    index: Register | None
    scale: int
    disp: Expr | None  # parte sem registradores
    seg: Register | None
    rel: bool  # enderecamento relativo a RIP (explicito ou por 'default rel')
    text: str

    @property
    def symbols(self) -> list[str]:
        return self.disp.symbols() if self.disp else []


Operand = Reg | Imm | Mem


@dataclass(frozen=True)
class Instruction:
    mnemonic: str
    operands: tuple[Operand, ...]
    prefixes: tuple[str, ...] = ()
    times: Expr | None = None


@dataclass(frozen=True)
class DataItem:
    kind: str  # expr | str | float | uninit
    text: str
    expr: Expr | None = None
    data: bytes | None = None

    def size(self, unit: int) -> int:
        if self.kind == "str":
            n = len(self.data or b"")
            return n if unit == 1 else -(-n // unit) * unit
        return unit


@dataclass(frozen=True)
class Data:
    keyword: str  # db, dw, ...
    unit: int
    items: tuple[DataItem, ...]
    times: Expr | None = None

    def size_once(self) -> int:
        return sum(i.size(self.unit) for i in self.items)


@dataclass(frozen=True)
class Reserve:
    keyword: str  # resb, ...
    unit: int
    count: Expr
    times: Expr | None = None


@dataclass(frozen=True)
class Incbin:
    args: str
    times: Expr | None = None


@dataclass(frozen=True)
class Equ:
    expr: Expr


@dataclass(frozen=True)
class Directive:
    name: str  # minusculo
    args: str
    bracketed: bool

    @property
    def names(self) -> list[str]:
        """global/extern/static/required: nomes declarados (sem ':function' etc.)."""
        out = []
        for part in self.args.split(","):
            part = part.strip()
            if part:
                out.append(part.split(":", 1)[0].strip().split()[0])
        return out


@dataclass(frozen=True)
class Unknown:
    text: str
    reason: str


Op = Instruction | Data | Reserve | Incbin | Equ | Directive | Unknown


@dataclass
class Statement:
    line: PPLine
    label: Label | None = None
    op: Op | None = None

    @property
    def site(self):
        return self.line.site


class ParseError(Exception):
    pass


_IDENT = re.compile(r"\$?[A-Za-z_.?@][\w.?$@#~]*")


def split_top(text: str, sep: str = ",") -> list[str]:
    """Divide por 'sep' fora de strings, colchetes, parenteses e chaves."""
    parts, depth, cur, i = [], 0, [], 0
    while i < len(text):
        ch = text[i]
        if ch in "'\"`":
            j = string_end(text, i)
            cur.append(text[i:j])
            i = j
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
        i += 1
    parts.append("".join(cur))
    return [p.strip() for p in parts]


class LineParser:
    """Parser com estado: pai dos labels locais e 'default rel'."""

    def __init__(self) -> None:
        self.parent: str | None = None
        self.default_rel = False

    # nomes ---------------------------------------------------------
    def canonical(self, name: str) -> str:
        if name.startswith("$"):
            name = name[1:]
        if name.startswith(".") and not name.startswith(".."):
            return (self.parent or "") + name
        return name

    def _label(self, name: str, colon: bool) -> Label:
        if name.startswith("$"):
            name = name[1:]
        special = name.startswith("..")
        local = name.startswith(".") and not special
        full = self.canonical(name)
        return Label(full, local, colon, special)

    def _commit_label(self, lab: Label, is_equ: bool) -> None:
        if not lab.local and not lab.special and not is_equ:
            self.parent = lab.name

    def expr(self, text: str) -> Expr:
        return parse_expr(text, self.canonical, lambda s: s in REGISTERS)

    # linha ---------------------------------------------------------
    def parse(self, line: PPLine) -> Statement:
        text = strip_comment(line.text).strip()
        st = Statement(line)
        if not text:
            return st
        try:
            self._parse_into(st, text)
        except (ParseError, ExprError, ValueError) as e:
            st.op = Unknown(text, str(e))
        return st

    def _parse_into(self, st: Statement, text: str) -> None:
        if text.startswith("["):
            if not text.endswith("]"):
                raise ParseError("diretiva entre colchetes sem ']'")
            inner = text[1:-1].strip()
            name, _, args = inner.partition(" ")
            st.op = Directive(name.lower(), args.strip(), True)
            self._directive_state(st.op)
            return
        m = _IDENT.match(text)
        if not m:
            raise ParseError("linha nao comeca com identificador")
        first = m.group(0)
        rest = text[m.end():]
        low = first.lower()
        if rest.startswith(":") and not rest.startswith("::"):
            lab = self._label(first, True)
            self._commit_label(lab, False)
            st.label = lab
            body = rest[1:].strip()
            if body:
                st.op = self._op(body)
            return
        rest = rest.strip()
        if self._is_keyword(low):
            st.op = self._op(text)
            return
        nxt = _IDENT.match(rest)
        nxt_low = nxt.group(0).lower() if nxt else ""
        if not rest:
            lab = self._label(first, False)  # label sozinho sem ':' (aviso label-orphan do NASM)
            self._commit_label(lab, False)
            st.label = lab
            return
        if nxt is not None and nxt_low == "equ":
            lab = self._label(first, False)
            self._commit_label(lab, True)
            st.label = lab
            st.op = Equ(self.expr(rest[nxt.end():]))
            return
        if self._is_keyword(nxt_low):
            lab = self._label(first, False)
            self._commit_label(lab, False)
            st.label = lab
            st.op = self._op(rest)
            return
        raise ParseError(f"instrucao desconhecida: {first!r}")

    @staticmethod
    def _is_keyword(low: str) -> bool:
        return (
            low in MNEMONICS
            or low in PREFIXES
            or low in DATA_SIZES
            or low in RES_SIZES
            or low in DIRECTIVES
            or low in {"times", "incbin"}
        )

    def _directive_state(self, d: Directive) -> None:
        if d.name == "default":
            words = d.args.lower().split()
            if "rel" in words:
                self.default_rel = True
            elif "abs" in words:
                self.default_rel = False

    def _op(self, text: str) -> Op:
        word, _, rest = text.partition(" ")
        w = word.lower()
        rest = rest.strip()
        times = None
        if w == "times":
            count, body = self._split_times(rest)
            times = self.expr(count)
            word, _, rest = body.partition(" ")
            w = word.lower()
            rest = rest.strip()
        if w in DATA_SIZES:
            return Data(w, DATA_SIZES[w], tuple(self._data_items(rest)), times)
        if w in RES_SIZES:
            return Reserve(w, RES_SIZES[w], self.expr(rest), times)
        if w == "incbin":
            return Incbin(rest, times)
        if w in DIRECTIVES and times is None:
            d = Directive(w, rest, False)
            self._directive_state(d)
            return d
        prefixes: list[str] = []
        while w in PREFIXES and w not in MNEMONICS:
            prefixes.append(w)
            word, _, rest = rest.partition(" ")
            w = word.lower()
            rest = rest.strip()
        if w in PREFIXES and rest and rest.split()[0].lower() in MNEMONICS:  # 'wait' tambem e instrucao
            prefixes.append(w)
            word, _, rest = rest.partition(" ")
            w = word.lower()
            rest = rest.strip()
        if w not in MNEMONICS:
            raise ParseError(f"instrucao desconhecida: {word!r}")
        ops = tuple(self._operand(o) for o in split_top(rest)) if rest else ()
        return Instruction(w, ops, tuple(prefixes), times)

    def _split_times(self, rest: str) -> tuple[str, str]:
        """'N db 0' -> ('N', 'db 0'): o corpo comeca na primeira palavra-chave fora de parenteses."""
        depth = 0
        for m in re.finditer(r"[()]|[A-Za-z_.?@$][\w.?$@#~]*", rest):
            tok = m.group(0)
            if tok == "(":
                depth += 1
            elif tok == ")":
                depth -= 1
            elif depth == 0 and m.start() > 0 and self._is_keyword(tok.lower()) and tok.lower() != "times":
                return rest[: m.start()].strip(), rest[m.start():].strip()
        raise ParseError("times sem corpo")

    def _data_items(self, text: str) -> list[DataItem]:
        items = []
        for part in split_top(text):
            if not part:
                raise ParseError("item de dado vazio")
            if part == "?":
                items.append(DataItem("uninit", part))
            elif part[0] in "'\"`" and string_end(part, 0) == len(part):
                items.append(DataItem("str", part, data=decode_string(part)))
            elif is_float_literal(part) or re.match(r"^[+-]?\s*__\??float", part, re.I):
                items.append(DataItem("float", part))
            elif re.search(r"\bdup\b", part, re.I):
                raise ParseError("dup nao suportado")
            else:
                items.append(DataItem("expr", part, expr=self.expr(part)))
        return items

    def _operand(self, text: str) -> Operand:
        if not text:
            raise ParseError("operando vazio")
        size = None
        strict = False
        jump = None
        rest = text
        while True:
            m = re.match(r"([A-Za-z]+)\b\s*", rest)
            if not m:
                break
            w = m.group(1).lower()
            if w in SIZE_KEYWORDS:
                size = SIZE_KEYWORDS[w]
            elif w == "strict":
                strict = True
            elif w in {"short", "near", "far"}:
                jump = w
            elif w == "to":
                pass
            else:
                break
            rest = rest[m.end():]
        rest = rest.strip()
        mseg = re.match(r"(es|cs|ss|ds|fs|gs)\s*:\s*(?=\[)", rest, re.I)
        seg = None
        if mseg:
            seg = REGISTERS[mseg.group(1).lower()]
            rest = rest[mseg.end():]
        if rest.startswith("["):
            if not rest.endswith("]"):
                raise ParseError(f"operando de memoria mal formado: {text!r}")
            return self._memory(rest[1:-1], size, seg, text)
        r = register(rest)
        if r is not None and size is None:
            return Reg(r, rest)
        return Imm(self.expr(rest), size, strict, jump)

    def _memory(self, inner: str, size: int | None, seg: Register | None, text: str) -> Mem:
        inner = inner.strip()
        explicit_rel = None
        while True:
            m = re.match(r"(rel|abs|byte|word|dword|qword|nosplit)\b\s*", inner, re.I)
            if not m:
                break
            w = m.group(1).lower()
            if w in ("rel", "abs"):
                explicit_rel = w == "rel"
            inner = inner[m.end():]
        mseg = re.match(r"(es|cs|ss|ds|fs|gs)\s*:\s*", inner, re.I)
        if mseg:
            seg = REGISTERS[mseg.group(1).lower()]
            inner = inner[mseg.end():]
        e = self.expr(inner)
        base, index, scale, disp_node = _decompose(e)
        disp = Expr(to_text(disp_node), disp_node) if disp_node is not None else None
        if base is not None and base.name == "rip":
            rel = True
        elif base is None and index is None:
            rel = self.default_rel if explicit_rel is None else explicit_rel
        else:
            rel = False
        return Mem(size, base, index, scale, disp, seg, rel, text)


def _decompose(e: Expr):
    """Separa base, indice*escala e deslocamento (no sem registradores) de um operando de memoria."""
    terms: list[tuple[int, Node]] = []

    def flatten(n: Node, sign: int) -> None:
        if isinstance(n, Bin) and n.op in ("+", "-"):
            flatten(n.a, sign)
            flatten(n.b, sign if n.op == "+" else -sign)
        elif isinstance(n, Unary) and n.op in ("+", "-"):
            flatten(n.x, sign if n.op == "+" else -sign)
        else:
            terms.append((sign, n))

    flatten(e.node, 1)
    base = index = None
    scale = 1
    disp: Node | None = None
    for sign, n in terms:
        reg_scale = None
        if isinstance(n, RegRef):
            reg_scale = (n.name, 1)
        elif isinstance(n, Bin) and n.op == "*":
            if isinstance(n.a, RegRef) and isinstance(n.b, Num):
                reg_scale = (n.a.name, n.b.value)
            elif isinstance(n.b, RegRef) and isinstance(n.a, Num):
                reg_scale = (n.b.name, n.a.value)
        if reg_scale is not None:
            if sign < 0:
                raise ParseError("registrador subtraido em operando de memoria")
            r = REGISTERS[reg_scale[0]]
            if reg_scale[1] == 1 and base is None:
                base = r
            elif index is None:
                index, scale = r, reg_scale[1]
            else:
                raise ParseError("registradores demais em operando de memoria")
            continue
        if Expr("", n).registers():
            raise ParseError("registrador em posicao invalida no operando de memoria")
        if disp is None:
            disp = n if sign > 0 else Unary("-", n)
        else:
            disp = Bin("+" if sign > 0 else "-", disp, n)
    return base, index, scale, disp


@dataclass
class ParsedUnit:
    pp: Preprocessed
    statements: list[Statement] = field(default_factory=list)

    def unknown(self) -> list[Statement]:
        return [s for s in self.statements if isinstance(s.op, Unknown)]


def parse_lines(lines: list[PPLine]) -> list[Statement]:
    p = LineParser()
    return [p.parse(ln) for ln in lines if ln.text.strip()]


def parse_unit(pp: Preprocessed) -> ParsedUnit:
    return ParsedUnit(pp, parse_lines(pp.lines))
