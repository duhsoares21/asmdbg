"""Explicar um crash: instrucao que falhou, causa provavel, de onde veio o valor, DLLs."""

from __future__ import annotations

import os
import re
from dataclasses import dataclass, field

from asmdbg.gdb.session import Frame, Session, Stop

ALIGNED16 = {"movaps", "movapd", "movdqa", "movntps", "movntpd", "movntdq", "movntdqa", "fxsave", "fxrstor",
             "fxsave64", "fxrstor64", "cmpxchg16b", "addps", "subps", "mulps", "divps", "andps", "orps",
             "xorps", "andpd", "orpd", "xorpd", "paddd", "pand", "por", "pxor", "pshufd", "punpckldq"}
ALIGNED32 = {"vmovaps", "vmovapd", "vmovdqa", "vmovntps", "vmovntdq"}
SYSTEM_DIRS = ("\\windows\\system32", "\\windows\\syswow64", "/lib", "/usr/lib")

_MEM = re.compile(r"\[([^\]]+)\]")


@dataclass
class Explanation:
    title: str
    lines: list[str] = field(default_factory=list)
    instruction: str | None = None
    address: int | None = None
    effective_address: int | None = None
    cause: str | None = None  # misaligned-sse | null-pointer | bad-pointer | unknown
    frames: list[Frame] = field(default_factory=list)
    related_findings: list = field(default_factory=list)
    libraries: list[str] = field(default_factory=list)

    def text(self) -> str:
        return "\n".join([self.title, *("  " + ln for ln in self.lines)]) + "\n"


def effective_address(operand: str, regs: dict[str, int]) -> int | None:
    """Calcula [base + indice*escala + desl] na sintaxe Intel do gdb."""
    m = _MEM.search(operand)
    if not m:
        return None
    expr = m.group(1).replace(" ", "")
    total = 0
    for sign, term in re.findall(r"([+-]?)([^+-]+)", expr):
        k = -1 if sign == "-" else 1
        if "*" in term:
            a, b = term.split("*", 1)
            r, c = (a, b) if a in regs else (b, a)
            if r not in regs:
                return None
            total += k * regs[r] * int(c, 0)
        elif term in regs:
            total += k * regs[term]
        elif term == "rip":
            return None
        else:
            try:
                total += k * int(term, 0)
            except ValueError:
                return None
    return total & 0xFFFFFFFFFFFFFFFF


def explain(s: Session, stop: Stop) -> Explanation:
    pc = stop.addr
    regs = s.registers()
    if pc is None:
        pc = regs.get("rip")
    ins = s.instruction_at(pc) if pc is not None else None
    sig = f"{stop.signal} ({stop.meaning})" if stop.signal else stop.reason
    ex = Explanation(f"O programa parou: {sig} em {pc:#x}" if pc is not None else f"O programa parou: {sig}", address=pc,
                     instruction=ins)
    lib = s.library_of(pc) if pc is not None else None
    asm = s.asm_line(pc) if pc is not None else None
    where = f"{asm.site.file.name}:{asm.site.line}" if asm else (stop.func or "?")
    if lib is not None:
        where += f" dentro de {os.path.basename(lib.path)}"
    ex.lines.append(f"instrucao: {ins or '?'}  [{where}]")
    rsp = regs.get("rsp")
    if rsp is not None:
        ex.lines.append(f"RSP = {rsp:#x} ({rsp % 16} mod 16)")
    mnem = (ins or "").split()[0].lower() if ins else ""
    ea = effective_address(ins or "", regs) if ins else None
    ex.effective_address = ea
    if ea is not None:
        ex.lines.append(f"endereco acessado: {ea:#x} ({ea % 16} mod 16)")
    need = 32 if mnem in ALIGNED32 else 16 if mnem in ALIGNED16 else None
    frames = s.full_backtrace()
    ex.frames = frames
    if need and ea is not None and ea % need:
        ex.cause = "misaligned-sse"
        ex.lines.append(f"causa: '{mnem}' exige endereco alinhado em {need} bytes; o endereco esta {ea % need} mod {need}.")
        mo = _MEM.search(ins or "")
        if mo is not None and ("rsp" in mo.group(1) or "rbp" in mo.group(1)):
            ex.lines.append("o endereco e relativo a pilha: a funcao foi chamada com RSP desalinhado "
                            "(a ABI exige RSP = 0 mod 16 no momento do call).")
            culprit = next((f for f in frames[1:] if f.asm is not None), None)
            if culprit is not None and culprit.asm is not None:
                ex.lines.append(f"call desalinhado provavel: {culprit.where()} ({culprit.asm.text}) em {culprit.func}")
    elif ea is not None and ea < 0x10000:
        ex.cause = "null-pointer"
        ex.lines.append("causa: acesso a endereco quase nulo (ponteiro NULL ou nao inicializado).")
    elif ea is not None:
        ex.cause = "bad-pointer"
        ex.lines.append("causa: acesso a endereco nao mapeado/invalido.")
    else:
        ex.cause = "unknown"
    # de onde veio o ponteiro (instrucao asm): valor do registrador base pela analise de valores
    if asm is not None and ins:
        origin = _pointer_origin(s, asm, ins)
        if origin:
            ex.lines.append(origin)
    # achados estaticos que batem com a cadeia
    an = s.analysis()
    if an is not None:
        _prog, _sm, findings = an
        sites = {(f.asm.site.file, f.asm.site.line) for f in frames if f.asm is not None}
        root = s.config.root if s.config else None
        for fd in findings:
            if not fd.id.startswith(("STK", "ABI", "PRT", "MEM")):
                continue
            path = (root / fd.location.file).resolve() if root else None
            if path is not None and (path, fd.location.line) in sites:
                ex.related_findings.append(fd)
        for fd in ex.related_findings:
            ex.lines.append(f"o analisador estatico ja apontava {fd.id} em {fd.location.file}:{fd.location.line}: {fd.message}")
            if fd.chain:
                ex.lines.append("    cadeia: " + " -> ".join(fd.chain))
            if fd.origin:
                ex.lines.append(f"    origem: {fd.origin.file}:{fd.origin.line}")
    ex.lines.append("pilha de chamadas:")
    for f in frames:
        ex.lines.append(f"  #{f.level} {f.addr:#x} {f.func or '??'} em {f.where()}")
    odd = [lib.path for lib in s.libraries if not any(d in lib.path.lower().replace("/", "\\") or d in lib.path for d in SYSTEM_DIRS)]
    ex.libraries = [lib.path for lib in s.libraries]
    by_name: dict[str, list[str]] = {}
    for path in ex.libraries:
        by_name.setdefault(os.path.basename(path).lower(), []).append(path)
    duplicates = [paths for paths in by_name.values() if len(set(paths)) > 1]
    if duplicates:
        ex.lines.append("DLLs com mesmo nome carregadas de caminhos diferentes:")
        for paths in duplicates:
            ex.lines.append(f"  {os.path.basename(paths[0])}: " + " | ".join(sorted(set(paths))))
    if odd:
        ex.lines.append("DLLs fora das pastas do sistema (confira se vieram de onde deviam):")
        for p in odd:
            ex.lines.append(f"  {p}")
    return ex


def _pointer_origin(s: Session, asm, ins: str) -> str | None:
    an = s.analysis()
    mo = _MEM.search(ins)
    if an is None or mo is None:
        return None
    prog, _sm, _f = an
    base = re.match(r"\s*([a-z0-9]+)", mo.group(1))
    if not base or base.group(1) in ("rsp", "rbp", "rip"):
        return None
    reg = base.group(1)
    from asmdbg.frontend.parser import REGISTERS

    fam = REGISTERS[reg].family if reg in REGISTERS else reg
    from asmdbg.analysis.values import ValueAnalysis

    va = ValueAnalysis(prog)
    va.run()
    for res in va.results.values():
        if res.func.key.unit != asm.unit:
            continue
        st = res.states.get(asm.stmt)
        if st is None:
            continue
        v = st.regs.get(fam)
        if v is None or v.site is None:
            return f"{reg}: valor sem origem rastreavel nesta funcao ({v.kind if v else '?'})"
        u, i = v.site
        site = prog.site(u, i)
        text = prog.units[u].st(i).line.text.strip()
        kind = {"ret": "retorno de call", "load": "lido da memoria", "clob": "destruido por call",
                "addr": "endereco de simbolo"}.get(v.kind, "definido")
        return f"{reg} veio de {site.file.name}:{site.line} ({text}) - {kind}"
    return None
