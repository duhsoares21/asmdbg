"""Importador do Win32 basico de janelas e botoes (Microsoft Learn: MicrosoftDocs/sdk-api e
MicrosoftDocs/win32, markdown com HTML embutido).

As paginas do sdk-api nao trazem o bloco de sintaxe (o site monta a partir do header), entao as
declaracoes ficam aqui (PROTOS, STRUCTS, CONSTANTS, conferidas com o winuser.h do mingw-w64 em
teste) e viram o "Syntax" da pagina e os exemplos: funcao = chamada C (ou o exemplo oficial em C)
e chamada NASM Win64; estrutura = struct C e ``struc`` NASM com os deslocamentos; mensagem =
``#define`` C e ``equ`` NASM.
"""

from __future__ import annotations

import html
import re
from pathlib import Path

from asmdbg.docs import callgen
from asmdbg.docs.cppref import _Conv, _parse
from asmdbg.docs.model import Page, span

LIB = "win32"
LEARN = "https://learn.microsoft.com/en-us/windows/win32/"
LICENSE_NOTE = "Microsoft Learn, CC-BY 4.0 (code: MIT)"

# tipos do Windows usados aqui (x64): (tamanho, classe, com sinal); 'p' = ponteiro/handle
WIN_TYPES = {
    "BOOL": (4, "i", True), "WINBOOL": (4, "i", True), "BYTE": (1, "i", False), "WORD": (2, "i", False),
    "ATOM": (2, "i", False), "DWORD": (4, "i", False), "UINT": (4, "i", False), "INT": (4, "i", True),
    "LONG": (4, "i", True), "ULONG": (4, "i", False), "WPARAM": (8, "i", False), "LPARAM": (8, "i", True),
    "LRESULT": (8, "i", True), "LONG_PTR": (8, "i", True), "UINT_PTR": (8, "i", False), "VOID": (0, "v", False),
    **{k: (8, "p", False) for k in (
        "HANDLE", "HWND", "HINSTANCE", "HMODULE", "HMENU", "HICON", "HCURSOR", "HBRUSH", "HDC", "LPVOID",
        "LPCVOID", "LPCWSTR", "LPWSTR", "PCWSTR", "LPMSG", "LPPAINTSTRUCT", "WNDPROC")},
}

# funcao -> (retorno, [(tipo, nome)]) com os nomes de parametro da propria pagina
PROTOS: dict[str, tuple[str, list[tuple[str, str]]]] = {
    "RegisterClassExW": ("ATOM", [("const WNDCLASSEXW *", "unnamedParam1")]),
    "CreateWindowExW": ("HWND", [("DWORD", "dwExStyle"), ("LPCWSTR", "lpClassName"), ("LPCWSTR", "lpWindowName"),
                                 ("DWORD", "dwStyle"), ("int", "X"), ("int", "Y"), ("int", "nWidth"), ("int", "nHeight"),
                                 ("HWND", "hWndParent"), ("HMENU", "hMenu"), ("HINSTANCE", "hInstance"), ("LPVOID", "lpParam")]),
    "ShowWindow": ("BOOL", [("HWND", "hWnd"), ("int", "nCmdShow")]),
    "UpdateWindow": ("BOOL", [("HWND", "hWnd")]),
    "GetMessageW": ("BOOL", [("LPMSG", "lpMsg"), ("HWND", "hWnd"), ("UINT", "wMsgFilterMin"), ("UINT", "wMsgFilterMax")]),
    "TranslateMessage": ("BOOL", [("const MSG *", "lpMsg")]),
    "DispatchMessageW": ("LRESULT", [("const MSG *", "lpMsg")]),
    "DefWindowProcW": ("LRESULT", [("HWND", "hWnd"), ("UINT", "Msg"), ("WPARAM", "wParam"), ("LPARAM", "lParam")]),
    "PostQuitMessage": ("void", [("int", "nExitCode")]),
    "DestroyWindow": ("BOOL", [("HWND", "hWnd")]),
    "GetModuleHandleW": ("HMODULE", [("LPCWSTR", "lpModuleName")]),
    "LoadCursorW": ("HCURSOR", [("HINSTANCE", "hInstance"), ("LPCWSTR", "lpCursorName")]),
    "LoadIconW": ("HICON", [("HINSTANCE", "hInstance"), ("LPCWSTR", "lpIconName")]),
    "BeginPaint": ("HDC", [("HWND", "hWnd"), ("LPPAINTSTRUCT", "lpPaint")]),
    "EndPaint": ("BOOL", [("HWND", "hWnd"), ("const PAINTSTRUCT *", "lpPaint")]),
    "SendMessageW": ("LRESULT", [("HWND", "hWnd"), ("UINT", "Msg"), ("WPARAM", "wParam"), ("LPARAM", "lParam")]),
    "SetWindowTextW": ("BOOL", [("HWND", "hWnd"), ("LPCWSTR", "lpString")]),
    "GetWindowTextW": ("int", [("HWND", "hWnd"), ("LPWSTR", "lpString"), ("int", "nMaxCount")]),
    "MessageBoxW": ("int", [("HWND", "hWnd"), ("LPCWSTR", "lpText"), ("LPCWSTR", "lpCaption"), ("UINT", "uType")]),
}

# estrutura -> (tag C, [(tipo, campo, quantidade)])
STRUCTS: dict[str, tuple[str, list[tuple[str, str, int]]]] = {
    "POINT": ("tagPOINT", [("LONG", "x", 1), ("LONG", "y", 1)]),
    "RECT": ("tagRECT", [("LONG", "left", 1), ("LONG", "top", 1), ("LONG", "right", 1), ("LONG", "bottom", 1)]),
    "WNDCLASSEXW": ("tagWNDCLASSEXW", [
        ("UINT", "cbSize", 1), ("UINT", "style", 1), ("WNDPROC", "lpfnWndProc", 1), ("int", "cbClsExtra", 1),
        ("int", "cbWndExtra", 1), ("HINSTANCE", "hInstance", 1), ("HICON", "hIcon", 1), ("HCURSOR", "hCursor", 1),
        ("HBRUSH", "hbrBackground", 1), ("LPCWSTR", "lpszMenuName", 1), ("LPCWSTR", "lpszClassName", 1),
        ("HICON", "hIconSm", 1)]),
    "MSG": ("tagMSG", [("HWND", "hwnd", 1), ("UINT", "message", 1), ("WPARAM", "wParam", 1), ("LPARAM", "lParam", 1),
                       ("DWORD", "time", 1), ("POINT", "pt", 1)]),   # lPrivate so existe com _MAC
    "PAINTSTRUCT": ("tagPAINTSTRUCT", [("HDC", "hdc", 1), ("BOOL", "fErase", 1), ("RECT", "rcPaint", 1),
                                       ("BOOL", "fRestore", 1), ("BOOL", "fIncUpdate", 1), ("BYTE", "rgbReserved", 32)]),
    "CREATESTRUCTW": ("tagCREATESTRUCTW", [
        ("LPVOID", "lpCreateParams", 1), ("HINSTANCE", "hInstance", 1), ("HMENU", "hMenu", 1), ("HWND", "hwndParent", 1),
        ("int", "cy", 1), ("int", "cx", 1), ("int", "y", 1), ("int", "x", 1), ("LONG", "style", 1),
        ("LPCWSTR", "lpszName", 1), ("LPCWSTR", "lpszClass", 1), ("DWORD", "dwExStyle", 1)]),
}

CALLBACKS = {"WNDPROC": "typedef LRESULT (CALLBACK *WNDPROC)(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);"}

CONSTANTS = {
    "WM_CREATE": 0x0001, "WM_DESTROY": 0x0002, "WM_PAINT": 0x000F, "WM_CLOSE": 0x0010, "WM_COMMAND": 0x0111,
    "BN_CLICKED": 0, "BM_GETCHECK": 0x00F0, "BM_SETCHECK": 0x00F1, "BM_GETSTATE": 0x00F2, "BM_SETSTATE": 0x00F3,
    "BM_SETSTYLE": 0x00F4, "BM_CLICK": 0x00F5, "BM_GETIMAGE": 0x00F6, "BM_SETIMAGE": 0x00F7, "BM_SETDONTCLICK": 0x00F8,
}


def type_db() -> callgen.TypeDB:
    db = callgen.TypeDB(WIN_TYPES)
    for name, (tag, fields) in STRUCTS.items():
        db.add_code(struct_c(name))
    return db


def struct_c(name: str) -> str:
    tag, fields = STRUCTS[name]
    w = max(len(t) for t, _, _ in fields)
    body = "\n".join(f"    {t.ljust(w)} {f}{f'[{n}]' if n > 1 else ''};" for t, f, n in fields)
    return f"typedef struct {tag} {{\n{body}\n}} {name};"


def proto_c(name: str) -> str:
    ret, params = PROTOS[name]

    def one(t: str, n: str) -> str:
        return f"{t}{n}" if t.endswith("*") else f"{t} {n}"

    if len(params) > 2:
        return f"{ret} {name}(\n" + ",\n".join("    " + one(t, n) for t, n in params) + "\n);"
    return f"{ret} {name}(" + ", ".join(one(t, n) for t, n in params) + ");"


def proto(name: str) -> callgen.Proto:
    ret, params = PROTOS[name]
    return callgen.Proto(ret, name, [callgen.Param(t, n) for t, n in params], False)


def struc_nasm(name: str, db: callgen.TypeDB) -> str:
    """struc NASM com os campos na ordem e o preenchimento de alinhamento do x64 explicito."""
    tag, fields = STRUCTS[name]
    st = db.resolve(name)
    rows: list[tuple[str, str]] = []
    off = 0
    for t, f, n in fields:
        ft = db.resolve(t)
        if off % ft.align:
            pad = ft.align - off % ft.align
            rows.append(("", f"resb {pad}"))
            off += pad
        size = ft.size * n
        unit = {1: "resb", 2: "resw", 4: "resd", 8: "resq"}.get(ft.size) if ft.kind != "struct" else None
        rows.append(("." + f + ":", f"{unit} {n}" if unit else f"resb {size}"))
        off += size
    if off < st.size:
        rows.append(("", f"resb {st.size - off}"))
    w = max(len(a) for a, _ in rows) + 1
    lines = [f"struc {name}"] + [f"    {a.ljust(w)}{b}" if a else f"    {''.ljust(w)}{b}" for a, b in rows] + ["endstruc"]
    return "\n".join(lines)


# ------------------------------------------------------------------ notas

def _sp(x, f="", l=None):
    return callgen._sp(x, f, l)


def win64_notes(text: str) -> list[list[dict]]:
    notes: list[list[dict]] = []
    if "__imp_" in text:
        name = re.search(r"__imp_(\w+)", text).group(1)
        notes.append([
            _sp("call [rel __imp_" + name + "]", "c"),
            _sp(" calls through the import address table. With the import library (user32.lib / libuser32.a), "
                "a plain "), _sp("extern " + name, "c"), _sp(" + "), _sp("call " + name, "c"),
            _sp(" also links: the linker adds a small stub that does the same indirect jump; "),
            _sp("__imp_", "c"), _sp(" just skips that extra jump.")])
    if re.search(r"sub rsp, \d+", text):
        notes.append([
            _sp("The 32 bytes of shadow space ("), _sp("sub rsp", "c"),
            _sp(") are required even when the function has fewer than 4 arguments: the callee may store rcx, rdx, "
                "r8 and r9 there. Arguments 5 and up go above them, at "), _sp("[rsp+32]", "c"), _sp(", "),
            _sp("[rsp+40]", "c"), _sp("...")])
        notes.append([
            _sp("The block assumes rsp is a multiple of 16 before it (the frame size keeps that alignment at the "),
            _sp("call", "c"), _sp("). At a function's entry rsp is 8 mod 16, so a function usually reserves 40 (32 + 8) "
                              "or pushes one register in its prologue.")])
    if text.startswith("default rel"):
        notes.append([
            _sp("default rel", "c"), _sp(" makes "), _sp("[label]", "c"),
            _sp(" RIP-relative. Without it the address is a 32-bit absolute value, which the linker rejects at the "
                "default x64 image base ("), _sp("relocation truncated to fit: IMAGE_REL_AMD64_ADDR32", "c"),
            _sp("); it only links when the image is placed below 2 GB (e.g. "), _sp("--image-base=0x400000", "c"),
            _sp("). See NASM "), _sp("8.2", "", "nasm/8.2"), _sp(".")])
    if re.search(r"\bmov[sz]x\b", text):
        notes.append([
            _sp("movzx", "c"), _sp("/"), _sp("movsx", "c"),
            _sp(" fill the whole register for an argument narrower than 32 bits. The Microsoft x64 convention does "
                "not require it (the callee ignores the upper bits), so a plain 8/16-bit load also works; the "
                "extension does no harm.")])
    if re.search(r"movq (rcx|rdx|r8|r9), xmm", text):
        notes.append([_sp("In a variadic call a float/double argument also goes in the matching integer register "
                          "(the "), _sp("movq", "c"), _sp(" after the loads); it is not optional there.")])
    if "section .bss" in text:
        notes.append([
            _sp("The "), _sp(".bss", "c"),
            _sp(" labels only stand for the arguments and the result; in a real program the values can come from "
                "any register, memory or immediate of the right size.")])
    return notes


def struc_notes(name: str) -> list[list[dict]]:
    return [[
        _sp("NASM has no Windows headers: the "), _sp("struc", "c"),
        _sp(" gives the field offsets (for example "), _sp(f"{name}.{STRUCTS[name][1][1][1]}", "c"),
        _sp(") and the total size ("), _sp(f"{name}_size", "c"),
        _sp("). The unnamed "), _sp("resb", "c"),
        _sp(" lines are the x64 alignment padding the C compiler inserts; they are required for the offsets to match. "
            "Use "), _sp("istruc", "c"), _sp("/"), _sp("at", "c"), _sp(" to fill a static instance. See NASM "),
        _sp("6.14", "", "nasm/6.14"), _sp(".")]]


def equ_notes() -> list[list[dict]]:
    return [[_sp("NASM has no "), _sp("windows.h", "c"), _sp(": define the constant yourself with "),
             _sp("equ", "c"), _sp(" (or "), _sp("%define", "c"), _sp("). See NASM "),
             _sp("3.2.4", "", "nasm/3.2#section-3.2.4"), _sp(".")]]


# ------------------------------------------------------------------ markdown + HTML -> HTML

_HEADS = {"-description": None, "-parameters": "Parameters", "-returns": "Return value", "-remarks": "Remarks",
          "-see-also": "See also", "-struct-fields": "Members", "-syntax": "Syntax"}
_BLOCK_TAG = re.compile(r"^\s*</?(table|thead|tbody|tr|td|th|dl|dt|dd|ul|ol|li|div|p|br|hr|blockquote|pre|h\d)\b", re.I)


def _inline_md(text: str) -> str:
    """Markdown em linha -> HTML; tags HTML ja presentes passam como estao."""
    parts = re.split(r"(`+[^`]*?`+|<[^>]+>)", text)
    out = []
    for p in parts:
        if not p:
            continue
        if p.startswith("`"):
            out.append("<code>" + html.escape(p.strip("`")) + "</code>")
            continue
        if p.startswith("<"):
            out.append(p)
            continue
        p = re.sub(r"\[([^\]]+)\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)", lambda m: f'<a href="{m.group(2)}">{m.group(1)}</a>', p)
        p = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", p)
        p = re.sub(r"(?<![\w*])\*([^*\s][^*]*?)\*(?!\w)", r"<i>\1</i>", p)
        p = re.sub(r"\\([\\`*_{}\[\]()#+\-.!<>|])", r"\1", p)
        out.append(p)
    return "".join(out)


def md_to_html(md: str) -> str:
    md = md.replace("\r\n", "\n")
    if md.startswith("---"):
        end = md.find("\n---", 3)
        md = md[end + 4:] if end > 0 else md
    lines = md.split("\n")
    out: list[str] = []
    para: list[str] = []

    def flush():
        if para:
            out.append("<p>" + _inline_md(" ".join(x.strip() for x in para)) + "</p>")
            para.clear()

    i = 0
    while i < len(lines):
        line = lines[i]
        s = line.strip()
        fm = re.match(r"^\s*```\s*([\w+#-]*)", line)
        if fm:
            flush()
            lang = fm.group(1).lower()
            body = []
            i += 1
            while i < len(lines) and not lines[i].strip().startswith("```"):
                body.append(lines[i])
                i += 1
            i += 1
            cls = "source-c" if lang in ("c", "cpp", "c++", "h") else "source-text"
            out.append(f'<div class="{cls}"><pre>' + html.escape("\n".join(body)) + "</pre></div>")
            continue
        hm = re.match(r"^(#{1,6})\s+(.*)$", s)
        if hm:
            flush()
            level, text = len(hm.group(1)), hm.group(2).strip()
            if level == 1:
                i += 1
                continue
            pm = re.match(r"^-(param|field)\s+(\S+)\s*(.*)$", text)
            if pm:
                hid = f"{pm.group(1)}-{pm.group(2)}"
                out.append(f'<h4 id="{hid}"><code>{html.escape(pm.group(2))}</code> {html.escape(pm.group(3))}</h4>')
            elif text in _HEADS:
                if _HEADS[text]:
                    out.append(f'<h3 id="{text.strip("-")}">{_HEADS[text]}</h3>')
            else:
                hid = re.sub(r"[^\w]+", "-", re.sub(r"<[^>]+>|\\", "", text).lower()).strip("-")
                out.append(f'<h{min(level + 1, 4)} id="{hid}">{_inline_md(text)}</h{min(level + 1, 4)}>')
            i += 1
            continue
        if s.startswith("|"):
            flush()
            rows = []
            while i < len(lines) and lines[i].strip().startswith("|"):
                rows.append(lines[i].strip())
                i += 1
            from asmdbg.docs.sdlwiki import _split_row
            cells = [[c.strip() for c in _split_row(r)] for r in rows]
            html_rows = []
            for k, r in enumerate(cells):
                if k == 1 and all(re.match(r"^:?-{2,}:?$", c) for c in r if c):
                    continue
                tag = "th" if k == 0 and len(cells) > 1 and all(re.match(r"^:?-{2,}:?$", c) for c in cells[1] if c) else "td"
                html_rows.append("<tr>" + "".join(f"<{tag}>{_inline_md(c)}</{tag}>" for c in r) + "</tr>")
            out.append("<table>" + "".join(html_rows) + "</table>")
            continue
        if s.startswith(">"):
            flush()
            quote = []
            while i < len(lines) and lines[i].strip().startswith(">"):
                quote.append(re.sub(r"^\s*>\s?", "", lines[i]))
                i += 1
            kind = re.match(r"^\[!(\w+)\]\s*$", quote[0].strip()) if quote else None
            if kind:
                quote = quote[1:]
            label = f"<p><b>{kind.group(1).capitalize()}</b></p>" if kind else ""
            out.append("<dl><dd>" + label + md_to_html("\n".join(quote)) + "</dd></dl>")
            continue
        lm = re.match(r"^(\s*)([-*+]|\d+\.)\s+(.*)$", line)
        if lm and not _BLOCK_TAG.match(line):
            flush()
            ordered = lm.group(2)[0].isdigit()
            items = []
            while i < len(lines):
                m2 = re.match(r"^(\s*)([-*+]|\d+\.)\s+(.*)$", lines[i])
                if m2:
                    items.append([m2.group(3)])
                elif lines[i].strip() and lines[i].startswith((" ", "\t")) and items:
                    items[-1].append(lines[i].strip())
                else:
                    break
                i += 1
            tag = "ol" if ordered else "ul"
            out.append(f"<{tag}>" + "".join("<li>" + _inline_md(" ".join(it)) + "</li>" for it in items) + f"</{tag}>")
            continue
        if not s:
            flush()
            i += 1
            continue
        if _BLOCK_TAG.match(line):
            flush()
            out.append(_inline_md(line))
            i += 1
            continue
        para.append(line)
        i += 1
    flush()
    return "\n".join(out)


# ------------------------------------------------------------------ paginas

def _page_name(repo: str, path: str, meta: dict) -> str:
    base = Path(path).stem
    if repo == "sdk-api":
        uid = meta.get("UID", "")
        name = uid.split(".", 1)[-1] if "." in uid else base
        return re.sub(r"^tag", "", name) if uid.startswith("NS:") else name
    title = meta.get("title", base)
    m = re.match(r"^([A-Z][A-Z0-9_]+)\s+(message|notification code)", title)
    if m:
        return m.group(1)
    return re.sub(r"\s+", "_", re.sub(r"\s*\(.*\)$", "", title)).strip("_")


def _front_matter(md: str) -> dict:
    md = md.replace("\r\n", "\n")
    out: dict = {}
    if not md.startswith("---"):
        return out
    end = md.find("\n---", 3)
    key = None
    for line in md[3:end].split("\n"):
        m = re.match(r"^([\w.\-]+):\s*(.*)$", line)
        if m:
            key = m.group(1)
            out[key] = m.group(2).strip()
        elif key and line.strip().startswith("- "):
            v = out.get(key)
            if not isinstance(v, list):
                out[key] = [] if not v else [v]
            out[key].append(line.strip()[2:].strip())
    return out


def convert_files(files: dict[tuple[str, str], str], version: str = "") -> list[Page]:
    """``files``: (repositorio, caminho no repositorio) -> markdown."""
    db = type_db()
    names: dict[tuple[str, str], str] = {}
    metas: dict[tuple[str, str], dict] = {}
    by_base: dict[str, str] = {}
    for key, md in files.items():
        meta = _front_matter(md)
        metas[key] = meta
        names[key] = _page_name(key[0], key[1], meta)
        by_base[Path(key[1]).stem.lower()] = names[key]

    def make_link(repo: str, path: str):
        def link(href: str) -> str | None:
            if href.startswith(("http://", "https://")):
                return href
            if href.startswith(("#", "mailto:")):
                return None
            target, _, anchor = href.partition("#")
            base = Path(target).stem.lower()
            for cand in (base, base[:-1] + "w" if base.endswith("a") else None):
                if cand and cand in by_base:
                    return f"{LIB}/{by_base[cand]}"
            if target.startswith("/"):
                url = "https://learn.microsoft.com/en-us" + re.sub(r"^/windows/desktop/", "/windows/win32/", target)
            else:   # relativo ao arquivo do repositorio win32 (desktop-src/<area>/x.md)
                folder = str(Path(path).parent).replace("\\", "/").replace("desktop-src", "").strip("/")
                url = LEARN + "/".join(p for p in (folder.lower(), target) if p)
            url = re.sub(r"\.md$", "", url)
            return url + (f"#{anchor}" if anchor else "")
        return link

    pages: list[Page] = []
    for key, md in sorted(files.items()):
        repo, path = key
        name = names[key]
        meta = metas[key]
        conv = _Conv(path, make_link(repo, path))
        root = _parse("<div>" + md_to_html(md) + "</div>")
        blocks = conv.blocks(root.kids[0])
        title_raw = meta.get("title", name)
        kind = "page"
        syntax = None
        example = None
        if name in PROTOS:
            kind, syntax = "function", proto_c(name)
            example = _function_example(name, blocks, db)
        elif name in STRUCTS:
            kind, syntax = "struct", struct_c(name)
            example = {"t": "example", "official": False, "variants": [
                {"lang": "c", "text": struct_c(name)}, {"lang": "nasm", "text": struc_nasm(name, db)}],
                "notes": {"nasm": struc_notes(name)}}
            syntax = None   # o proprio exemplo mostra a struct em C
        elif name in CALLBACKS:
            kind, syntax = "callback", CALLBACKS[name]
        elif name in CONSTANTS:
            kind = "message"
            example = _constant_example(name, blocks)
        title = re.sub(r"\s*\((winuser|windef|libloaderapi|winuser\.h|Winuser\.h|windef\.h)\)$", "", title_raw).strip()
        head: list[dict] = [{"t": "h", "level": 1, "id": "", "spans": [span(title)]}]
        insert = []
        if syntax:
            insert += [{"t": "h", "level": 2, "id": "syntax", "spans": [span("Syntax")]},
                       {"t": "code", "lang": "c", "text": syntax}]
        if example is not None and example.pop("_inline", True):
            insert += [{"t": "h", "level": 2, "id": "example", "spans": [span("Example" if kind == "function" else
                                                                             "Definition")]}, example]
        # depois da descricao (primeiros paragrafos ate o primeiro titulo)
        k = next((j for j, b in enumerate(blocks) if b["t"] == "h"), len(blocks))
        blocks = head + blocks[:k] + insert + blocks[k:]
        url = LEARN + (path.split("content/", 1)[1].replace(".md", "") if repo == "sdk-api"
                       else path.replace("desktop-src/", "").replace(".md", "").lower())
        if repo == "sdk-api":
            url = LEARN + "api/" + path.split("content/", 1)[1].replace(".md", "")
        blocks.append({"t": "p", "spans": [span("Source: "), span(url, "", url), span(" \u00b7 " + LICENSE_NOTE)]})
        page = Page(id=f"{LIB}/{name}", library=LIB, title=title, kind=kind, signature=(syntax or "").replace("\n", " "))
        page.blocks = blocks
        page.keywords.append("!" + name.lower())
        for alias in _aliases(name, meta):
            page.keywords.append("!" + alias.lower())
        page.keywords.append("~" + title)
        for b in blocks:   # constantes listadas em tabelas (BS_*, WS_*, SW_*)
            if b["t"] == "table":
                for row in b["rows"]:
                    if row:
                        for w in re.findall(r"\b([A-Z]{2,}_[A-Z0-9_]+)\b", "".join(s["x"] for s in row[0])):
                            page.keywords.append("@" + w.lower())
        pages.append(page)
    pages.append(_index_page(pages))
    return pages


def _index_page(pages: list[Page]) -> Page:
    groups = [("Functions", "function"), ("Structures", "struct"), ("Callbacks", "callback"),
              ("Messages and notifications", "message"), ("Other", "page")]
    blocks: list[dict] = [{"t": "h", "level": 1, "id": "", "spans": [span("Win32: windows and buttons")]},
                          {"t": "p", "spans": [span("Basic Win32 window and button reference. NASM blocks use the "
                                                    "Microsoft x64 calling convention (the only one Win32 has).")]}]
    for title, kind in groups:
        items = [[{"t": "p", "spans": [span(p.title, "", p.id)]}] for p in sorted(pages, key=lambda p: p.title.lower())
                 if p.kind == kind]
        if items:
            blocks += [{"t": "h", "level": 2, "id": kind, "spans": [span(title)]},
                       {"t": "list", "ordered": False, "items": items}]
    page = Page(id=f"{LIB}/index", library=LIB, title="Win32: windows and buttons", kind="index", blocks=blocks)
    page.keywords += ["win32", "windows api", "winapi"]
    return page


def _aliases(name: str, meta: dict) -> list[str]:
    out = []
    for key in ("api_name", "f1_keywords"):
        v = meta.get(key)
        for a in (v if isinstance(v, list) else [v] if v else []):
            a = a.split("/")[-1].strip()
            if re.match(r"^[A-Za-z_]\w*$", a) and a != name and not (a.endswith("A") and a[:-1] + "W" == name):
                out.append(a)
    if name.endswith("W") and name[:-1] not in out and name in PROTOS:
        out.append(name[:-1])
    if name.endswith("W") and name in STRUCTS:
        out.append(name[:-1])
    return list(dict.fromkeys(out))


def _is_cpp(code: str) -> bool:
    return bool(re.search(r"::|\bclass\b|\btemplate\b|\bthis\b|\bnew\b|\bnamespace\b|\w+\s*=\s*\w+\s*[,)]\s*$", code, re.M))


def _function_example(name: str, blocks: list[dict], db: callgen.TypeDB) -> dict:
    p = proto(name)
    nasm = callgen.nasm_win64(p, db)
    c = callgen.c_call(p)
    official = False
    # exemplo oficial em C (nao C++) na secao "Example"/"Examples": vira a variante C, no lugar dele
    ex_h = next((j for j, b in enumerate(blocks) if b["t"] == "h" and b.get("id", "").startswith("example")), None)
    if ex_h is not None:
        code_j = next((j for j in range(ex_h + 1, len(blocks)) if blocks[j]["t"] == "code" and blocks[j]["lang"] == "c"), None)
        if code_j is not None and not any(blocks[j]["t"] == "h" for j in range(ex_h + 1, code_j)) \
                and not _is_cpp(blocks[code_j]["text"]):
            ex = {"t": "example", "official": True, "variants": [{"lang": "c", "text": blocks[code_j]["text"]},
                                                                 {"lang": "nasm", "text": nasm}],
                  "notes": {"nasm": win64_notes(nasm)}}
            blocks[code_j] = ex
            # ja esta na pagina: so devolve um exemplo vazio para nao inserir outro
            return {"_inline": False}
    return {"t": "example", "official": official, "variants": [{"lang": "c", "text": c}, {"lang": "nasm", "text": nasm}],
            "notes": {"nasm": win64_notes(nasm)}}


def _constant_example(name: str, blocks: list[dict]) -> dict:
    value = CONSTANTS[name]
    hexv = f"0x{value:04X}"
    for j, b in enumerate(blocks):   # o #define oficial da pagina vira a variante C
        if b["t"] == "code" and re.match(rf"^\s*#define\s+{name}\b", b["text"]):
            blocks[j] = {"t": "example", "official": True, "variants": [
                {"lang": "c", "text": b["text"].strip()}, {"lang": "nasm", "text": f"{name} equ {hexv}"}],
                "notes": {"nasm": equ_notes()}}
            return {"_inline": False}
    return {"t": "example", "official": False, "variants": [
        {"lang": "c", "text": f"#define {name} {hexv}"}, {"lang": "nasm", "text": f"{name} equ {hexv}"}],
        "notes": {"nasm": equ_notes()}}


def read_folder(path: Path) -> dict[tuple[str, str], str]:
    from asmdbg.docs.sources import WIN32

    files = {}
    for base, rel, _sha in WIN32.files:
        repo = "sdk-api" if "sdk-api" in base else "win32"
        files[(repo, rel)] = (path / rel).read_text(encoding="utf-8", errors="replace")
    return files


def convert_folder(path: Path, version: str = "") -> list[Page]:
    return convert_files(read_folder(path), version)
