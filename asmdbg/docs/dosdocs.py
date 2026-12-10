"""Documentacao do MS-DOS (16 bits): dois importadores.

``convert_msdos``: documentos tecnicos do MS-DOS 2.0 que a Microsoft publicou sob licenca MIT
(github.com/microsoft/MS-DOS): SYSCALL.DOC vira uma pagina por chamada de sistema (o numero da
funcao do INT 21h vem do DOSSYM.ASM do mesmo repositorio), os outros .DOC uma pagina cada. O texto
e mantido como esta (blocos pre-formatados, um por pagina do documento original).

``convert_rbil``: Ralf Brown's Interrupt List, release 61 (os arquivos INTERRUP.A-R dos pacotes
inter61a-d, baixados sem modificacao). Entram so as entradas do nucleo: categoria D (kernel do
DOS), B (BIOS), C (geradas pela CPU), V no INT 10h (video) e M no INT 33h (mouse). Uma pagina por
entrada, com o texto original; os "SeeAlso" viram links quando a entrada citada tambem entrou.
"""

from __future__ import annotations

import re
import zipfile
from pathlib import Path

from asmdbg.docs.model import Page, span

# ------------------------------------------------------------------ MS-DOS 2.0 (MIT)

MSDOS_DOCS = [  # (arquivo em v2.0/bin, id, titulo)
    ("INT24.DOC", "int24", "INT 24h hard error handler (MS-DOS 2.0)"),
    ("DEVDRIV.DOC", "devdriv", "Installable device drivers (MS-DOS 2.0)"),
    ("ANSI.DOC", "ansi", "ANSI escape sequences (ANSI.SYS, MS-DOS 2.0)"),
    ("CONFIG.DOC", "config", "CONFIG.SYS (MS-DOS 2.0)"),
    ("UTILITY.DOC", "utility", "Utility extensions (MS-DOS 2.0)"),
    ("INCOMP.DOC", "incomp", "Incompatibilities with MS-DOS 1.x (MS-DOS 2.0)"),
]

# nome usado no SYSCALL.DOC -> nome do EQU no DOSSYM.ASM, quando nao bate so tirando '_' e maiusculas
SYSCALL_EQU = {
    "DUP": "XDUP", "DUP2": "XDUP2", "GETFREESPACE": "GET_DRIVE_FREESPACE", "GETINDOSF": "GET_INDOS_FLAG",
    "GETVECTOR": "GET_INTERRUPT_VECTOR", "GETVERIFYFLAG": "GET_VERIFY_ON_WRITE", "FILETIMES": "FILE_TIMES",
    "FINDFIRST": "FIND_FIRST", "FINDNEXT": "FIND_NEXT", "SETBLOCK": "SETBLOCK", "EXEC": "EXEC", "EXIT": "EXIT",
    "WAIT": "WAIT", "RENAME": "RENAME", "DEALLOC": "DEALLOC", "KEEPPROCESS": "KEEP_PROCESS",
}


def _paginas(text: str) -> list[str]:
    """Paginas do documento (separadas por form feed), sem as linhas em branco das pontas."""
    out = []
    for chunk in text.replace("\r\n", "\n").split("\f"):
        lines = [ln.rstrip() for ln in chunk.split("\n")]
        while lines and not lines[0]:
            lines.pop(0)
        while lines and not lines[-1]:
            lines.pop()
        if lines:
            out.append("\n".join(lines))
    return out


def _dossym_numbers(text: str) -> dict[str, int]:
    """EQUs das chamadas de sistema do DOSSYM.ASM (bloco ABORT EQU 0 ... com o numero na coluna)."""
    nums: dict[str, int] = {}
    started = False
    for m in re.finditer(r"^\s*(\w+)\s+EQU\s+(\d+)\s*(;.*)?$", text, re.M):
        name, value = m.group(1).upper(), int(m.group(2))
        if name == "ABORT":
            started = True
        if started and m.group(3) and re.match(r";\s*\d+\s+[0-9A-F]+\b", m.group(3)):
            nums[name] = value
    return nums


def syscall_number(name: str, nums: dict[str, int]) -> int | None:
    key = name.upper()
    for cand in (SYSCALL_EQU.get(key.replace("_", "")), key, key.replace("_", "")):
        if cand and cand in nums:
            return nums[cand]
    squash = {k.replace("_", ""): v for k, v in nums.items()}
    return squash.get(key.replace("_", ""))


def _read(folder: Path, rel: str) -> str:
    return (folder / rel).read_bytes().decode("cp437")


def convert_msdos(folder: Path, version: str = "") -> list[Page]:
    folder = Path(folder)
    nums = _dossym_numbers(_read(folder, "v2.0/source/DOSSYM.ASM"))
    pages: list[Page] = []
    calls: list[tuple[int | None, str, str, str]] = []   # (numero, nome, resumo, id)
    intro: list[str] = []
    for chunk in _paginas(_read(folder, "v2.0/bin/SYSCALL.DOC")):
        # a pagina pode abrir com a moldura "CAVEAT PROGRAMMER" antes do Name: (chamada interna do DOS)
        m = re.search(r"^[ \t]*Name:[ \t]*\*?[ \t]*(\w+)[ \t]*-[ \t]*(.+?)\n\s*\n", chunk + "\n\n", re.S | re.M)
        if not m:
            intro.append(chunk)
            continue
        name = m.group(1)
        summary = " ".join(m.group(2).split())
        num = syscall_number(name, nums)
        pid = f"dos/syscall/{name}"
        where = f"INT 21h, AH = {num:02X}h" if num is not None else "INT 21h"
        title = f"{name} - {summary}"
        keywords = [f"!{name.lower()}", f"@{name.lower()}"]
        if num is not None:
            keywords += [f"@ah={num:02x}h", f"@int 21h/ah={num:02x}h", f"~{num:02X}h"]
        blocks = [{"t": "h", "level": 1, "id": "", "spans": [span(title)]},
                  {"t": "p", "spans": [span(where, "b"), span(f" (function {num}, DOSSYM.ASM: "
                                                               f"{_equ_name(name, nums)})" if num is not None else "")]},
                  {"t": "code", "lang": "text", "text": chunk}]
        pages.append(Page(id=pid, library="dos", title=title, kind="syscall", signature=where, blocks=blocks,
                          keywords=keywords, parent="dos/syscall"))
        calls.append((num, name, summary, pid))
    calls.sort(key=lambda c: (c[0] is None, c[0] or 0, c[1]))
    items = [[{"t": "p", "spans": [span(f"AH={n:02X}h" if n is not None else "INT 21h", "c"), span("  "),
                                   span(name, "", pid), span(f" - {summary}")]}] for n, name, summary, pid in calls]
    pages.append(Page(
        id="dos/syscall", library="dos", title="MS-DOS 2.0 System Calls Reference", kind="chapter",
        keywords=["!syscall", "@system calls", "@int 21h", "~int 21h"], parent="dos/index",
        blocks=[{"t": "h", "level": 1, "id": "", "spans": [span("MS-DOS 2.0 System Calls Reference")]},
                {"t": "p", "spans": [span("Calls documented in SYSCALL.DOC, by INT 21h function number (AH). The numbers "
                                          "come from the EQUs in DOSSYM.ASM of the same release. Calls that already "
                                          "existed in MS-DOS 1.x (00h-2Eh) are not described in this document; see "
                                          "the interrupt list.")]},
                {"t": "list", "ordered": False, "items": items},
                {"t": "h", "level": 2, "id": "intro", "spans": [span("Introduction (SYSCALL.DOC)")]},
                *({"t": "code", "lang": "text", "text": c} for c in intro)]))
    for fname, pid, title in MSDOS_DOCS:
        chunks = _paginas(_read(folder, "v2.0/bin/" + fname))
        pages.append(Page(id=f"dos/{pid}", library="dos", title=title, kind="chapter", parent="dos/index",
                          keywords=[f"!{fname.split('.')[0].lower()}"],
                          blocks=[{"t": "h", "level": 1, "id": "", "spans": [span(title)]},
                                  {"t": "p", "spans": [span(f"{fname} from the MS-DOS 2.0 source release.")]},
                                  *({"t": "code", "lang": "text", "text": c} for c in chunks)]))
    pages.append(Page(
        id="dos/index", library="dos", title="MS-DOS 2.0 technical documentation", kind="index",
        keywords=["!ms-dos", "@msdos", "@dos"],
        blocks=[{"t": "h", "level": 1, "id": "", "spans": [span("MS-DOS 2.0 technical documentation")]},
                {"t": "p", "spans": [span("Documents shipped with the MS-DOS 2.0 source code that Microsoft released "
                                          "under the MIT license. For every INT 21h function (including the 1.x ones) "
                                          "and the BIOS interrupts see "),
                                     span("the x86/MS-DOS interrupt list", "", "dosint/index"), span(".")]},
                {"t": "list", "ordered": False, "items": [
                    [{"t": "p", "spans": [span("System Calls Reference (SYSCALL.DOC)", "", "dos/syscall")]}],
                    *([{"t": "p", "spans": [span(f"{title} ({fname})", "", f"dos/{pid}")]}]
                      for fname, pid, title in MSDOS_DOCS)]}]))
    return pages


def _equ_name(name: str, nums: dict[str, int]) -> str:
    key = name.upper()
    for cand in (SYSCALL_EQU.get(key.replace("_", "")), key):
        if cand and cand in nums:
            return cand
    return next((k for k in nums if k.replace("_", "") == key.replace("_", "")), key)


# ------------------------------------------------------------------ Ralf Brown's Interrupt List

RBIL_PARTS = ("inter61a.zip", "inter61b.zip", "inter61c.zip", "inter61d.zip")
_HEAD = re.compile(r"^--------(.)-([0-9A-F]{2})([0-9A-F-]*?)-*$")
_REG = re.compile(r"^\s+([A-Z]{2})\s*=\s*([0-9A-F]+h)\b")
INT_NAMES = {
    "00": "Divide error", "01": "Single step", "02": "NMI", "03": "Breakpoint", "04": "Overflow",
    "05": "Print screen / BOUND", "08": "System timer (IRQ0)", "09": "Keyboard (IRQ1)",
    "10": "Video BIOS", "11": "Equipment list", "12": "Memory size", "13": "Disk BIOS", "14": "Serial ports",
    "15": "System services (cassette/AT BIOS)", "16": "Keyboard BIOS", "17": "Printer BIOS",
    "18": "ROM BASIC / boot failure", "19": "Bootstrap loader", "1A": "Time of day / RTC", "1B": "Ctrl-Break",
    "1C": "Timer tick", "1D": "Video parameters", "1E": "Diskette parameters", "1F": "Graphics font",
    "20": "Terminate program", "21": "DOS function calls", "22": "Terminate address", "23": "Ctrl-C handler",
    "24": "Critical error handler", "25": "Absolute disk read", "26": "Absolute disk write",
    "27": "Terminate and stay resident", "28": "DOS idle", "29": "Fast console output", "2E": "Pass command to COMMAND",
    "2F": "Multiplex", "33": "Mouse driver",
}


def rbil_selected(intnum: str, cat: str) -> bool:
    """Entradas do nucleo: kernel do DOS, BIOS, CPU, video BIOS (INT 10h) e mouse (INT 33h)."""
    return cat in "DBC" or (cat == "V" and intnum == "10") or (cat == "M" and intnum == "33")


def _rbil_texts(folder: Path) -> list[tuple[str, str]]:
    out = []
    for part in RBIL_PARTS:
        with zipfile.ZipFile(folder / part) as z:
            for n in sorted(z.namelist()):
                if re.fullmatch(r"INTERRUP\.[A-R]", n):
                    out.append((n, z.read(n).decode("cp437")))
    return sorted(out)


def _entries(text: str):
    """(categoria, INT, codigo do cabecalho, linhas) de cada entrada do arquivo."""
    cur = None
    for line in text.replace("\r\n", "\n").split("\n"):
        m = _HEAD.match(line)
        if m or line.startswith("--------!"):
            if cur:
                yield cur
            cur = (m.group(1), m.group(2), m.group(2) + m.group(3).rstrip("-"), []) if m else None
            continue
        if cur is not None:
            cur[3].append(line)
    if cur:
        yield cur


def _detab(line: str) -> str:
    return line.expandtabs(8).rstrip()


def convert_rbil(folder: Path, version: str = "") -> list[Page]:
    folder = Path(folder)
    raw: list[dict] = []
    for _, text in _rbil_texts(folder):
        for cat, intnum, code, lines in _entries(text):
            if not rbil_selected(intnum, cat):
                continue
            while lines and not lines[-1].strip():
                lines.pop()
            if not lines or not lines[0].startswith("INT "):
                continue
            head = lines[0].strip()
            body = [_detab(ln) for ln in lines[1:]]
            reg = next((f"{m.group(1)}={m.group(2)}" for ln in body if (m := _REG.match(ln))), "")
            desc = head.rsplit(" - ", 1)[-1].strip() if " - " in head else head
            raw.append({"cat": cat, "int": intnum, "code": code, "head": head, "body": body, "reg": reg, "desc": desc})
    # ids unicos e mapa para os SeeAlso: (INT, "AH=09h") -> pagina (prefere D/B/C, depois a primeira)
    seen: dict[str, int] = {}
    by_reg: dict[tuple[str, str], str] = {}
    by_int: dict[str, str] = {}
    tables: dict[str, str] = {}
    for e in raw:
        base = f"dosint/{e['code'].lower()}"
        n = seen.get(base, 0) + 1
        seen[base] = n
        e["id"] = base if n == 1 else f"{base}-{n}"
        key = (e["int"], e["reg"].upper())
        if e["reg"]:
            by_reg.setdefault(key, e["id"])
        by_int.setdefault(e["int"], e["id"])
        for ln in e["body"]:
            for t in re.findall(r"\(Table (\d{4,5})\)", ln):
                tables.setdefault(t, e["id"])
    pages: list[Page] = []
    for e in raw:
        pages.append(_rbil_page(e, by_reg, by_int, tables))
    groups: dict[str, list[dict]] = {}
    for e in raw:
        groups.setdefault(e["int"], []).append(e)
    for intnum, items in groups.items():
        pages.append(_rbil_group(intnum, items))
    pages.append(Page(
        id="dosint/index", library="dosint", title="x86/MS-DOS interrupts (Ralf Brown's Interrupt List)", kind="index",
        keywords=["!interrupts", "@interrupt list", "@rbil"],
        blocks=[{"t": "h", "level": 1, "id": "", "spans": [span("x86/MS-DOS interrupts")]},
                {"t": "p", "spans": [span("From Ralf Brown's Interrupt List, release 61 (16 Jul 2000). Only the core "
                                          "entries are here: DOS kernel, BIOS, CPU-generated, video BIOS (INT 10h) and "
                                          "mouse driver (INT 33h); entries of third-party programs are left out. The "
                                          "text of each entry is unchanged.")]},
                {"t": "list", "ordered": False, "items": [
                    [{"t": "p", "spans": [span(f"INT {i}h", "c", f"dosint/int{i.lower()}"),
                                          span((f" - {INT_NAMES[i]}" if i in INT_NAMES else "")
                                               + f" ({len(groups[i])} {'entry' if len(groups[i]) == 1 else 'entries'})")]}]
                    for i in sorted(groups)]}]))
    return pages


def _title(e: dict) -> str:
    return f"INT {e['int']}h" + (f" {e['reg']}" if e["reg"] else "") + f": {e['desc']}"


def _see_also(line: str, e: dict, by_reg, by_int, tables) -> list[dict]:
    spans = [span("SeeAlso: ", "b")]
    items = [x.strip() for x in line.split(":", 1)[1].split(",") if x.strip()]
    for k, item in enumerate(items):
        if k:
            spans.append(span(", "))
        target = None
        ref = re.sub(r'"[^"]*"', "", item).strip()
        if m := re.fullmatch(r"#(\d{4,5})(?: at .*)?", ref):
            target = tables.get(m.group(1))
        else:
            m = re.fullmatch(r"(?:INT ([0-9A-F]{2})/?)?((?:[A-Z]{2}=[0-9A-F]+h/?)*)", ref)
            if m and (m.group(1) or m.group(2)):
                intnum = m.group(1) or e["int"]
                first = m.group(2).split("/")[0].upper() if m.group(2) else ""
                target = by_reg.get((intnum, first)) if first else by_int.get(intnum) and f"dosint/int{intnum.lower()}"
        spans.append(span(item, "c", target) if target else span(item, "c"))
    return spans


def _rbil_page(e: dict, by_reg, by_int, tables) -> Page:
    blocks: list[dict] = [{"t": "h", "level": 1, "id": "", "spans": [span(_title(e))]},
                          {"t": "p", "spans": [span(e["head"], "b")]}]
    buf: list[str] = []
    own = {t for ln in e["body"] for t in re.findall(r"\(Table (\d{4,5})\)", ln)}
    refs: list[str] = []

    def flush():
        while buf and not buf[-1].strip():
            buf.pop()
        if buf:
            blocks.append({"t": "code", "lang": "text", "text": "\n".join(buf)})
        buf.clear()

    for ln in e["body"]:
        if ln.startswith("SeeAlso:"):
            flush()
            blocks.append({"t": "p", "spans": _see_also(ln, e, by_reg, by_int, tables)})
            continue
        for t in re.findall(r"#(\d{4,5})", ln):
            if t not in own and t in tables and t not in refs:
                refs.append(t)
        if not buf and not ln.strip():
            continue
        buf.append(ln)
    flush()
    if refs:
        spans = [span("Tables in other entries: ", "b")]
        for k, t in enumerate(refs):
            spans += [span(", ")] if k else []
            spans.append(span(f"#{t}", "c", tables[t]))
        blocks.append({"t": "p", "spans": spans})
    kw = [f"@int {e['int'].lower()}h"]
    if e["reg"]:
        kw += [f"!int {e['int'].lower()}h/{e['reg'].lower()}", f"@{e['reg'].lower()}"]
    return Page(id=e["id"], library="dosint", title=_title(e), kind="interrupt", signature=e["head"], blocks=blocks,
                keywords=kw, parent=f"dosint/int{e['int'].lower()}")


def _rbil_group(intnum: str, items: list[dict]) -> Page:
    name = INT_NAMES.get(intnum, "")
    title = f"INT {intnum}h" + (f" - {name}" if name else "")
    # lista (nao tabela): o painel da documentacao e estreito e colunas quebravam no meio da palavra
    items_out = []
    for e in sorted(items, key=lambda x: (x["code"], x["id"])):
        owner = e["head"].split(" - ")[1] if e["head"].count(" - ") >= 2 else ""
        spans = ([span(e["reg"], "c"), span("  ")] if e["reg"] else []) + [span(e["desc"], "", e["id"])]
        if owner:
            spans.append(span(f"  ({owner})"))
        items_out.append([{"t": "p", "spans": spans}])
    low = intnum.lower()
    return Page(id=f"dosint/int{low}", library="dosint", title=title, kind="chapter", parent="dosint/index",
                keywords=[f"!int {low}h", f"!{low}h", f"@int {low}", f"@int {intnum}h".lower()],
                blocks=[{"t": "h", "level": 1, "id": "", "spans": [span(title)]},
                        {"t": "list", "ordered": False, "items": items_out}])
