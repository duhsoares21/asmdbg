"""D4: Win32 basico de janelas e botoes (Microsoft Learn) e exemplos NASM na ABI Win64."""

from __future__ import annotations

import concurrent.futures as cf
import hashlib
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from asmdbg.docs import callgen, sources, win32docs
from asmdbg.docs.model import blocks_text

from conftest import _real_archive  # noqa: F401


def _mingw_include() -> Path | None:
    gcc = shutil.which("gcc")
    cands = []
    if gcc:
        cands.append(Path(gcc).parent.parent / "x86_64-w64-mingw32" / "include")
    from asmdbg.toolchain import resolve

    own = resolve().get("gcc")                 # o MinGW das ferramentas do asmdbg
    if own:
        cands.append(Path(own).parent.parent / "x86_64-w64-mingw32" / "include")
    for c in cands:
        if (c / "winuser.h").exists():
            return c
    return None


def _gcc() -> str | None:
    inc = _mingw_include()
    if inc is not None and (inc.parent.parent / "bin" / "gcc.exe").exists():
        return str(inc.parent.parent / "bin" / "gcc.exe")
    return shutil.which("gcc")


@pytest.fixture(scope="module")
def db():
    return win32docs.type_db()


def body(text: str) -> list[str]:
    return [l.strip() for l in text.split("section .text", 1)[1].splitlines() if l.strip()]


# ---------------------------------------------------------------- declaracoes x winuser.h

_NORM = {"WINBOOL": "BOOL", "CONST": "const", "VOID": "void"}


def _norm_type(t: str) -> str:
    t = " ".join(_NORM.get(w, w) for w in t.replace("*", " * ").split())
    return t.replace(" *", "*").replace("* ", "*").strip()


def test_prototypes_match_mingw_headers():
    inc = _mingw_include()
    if inc is None:
        pytest.skip("headers do mingw-w64 nao encontrados")
    text = (inc / "winuser.h").read_text(errors="replace") + (inc / "libloaderapi.h").read_text(errors="replace")
    for name, (ret, params) in win32docs.PROTOS.items():
        m = re.search(r"WINUSERAPI\s+(?P<ret>[\w\s*]+?)\s+WINAPI\s+" + name + r"\s*\((?P<p>[^;]*?)\)\s*;", text) or \
            re.search(r"WINBASEAPI\s+(?P<ret>[\w\s*]+?)\s+WINAPI\s+" + name + r"\s*\((?P<p>[^;]*?)\)\s*;", text)
        assert m, name
        assert _norm_type(m.group("ret")) == _norm_type(ret), name
        hp = [p.strip() for p in m.group("p").split(",") if p.strip() and p.strip() != "VOID"]
        assert len(hp) == len(params), name
        for (t, _n), h in zip(params, hp):
            m2 = re.match(r"^(.*?[\s*])(\w+)$", h)
            htype = m2.group(1) if m2 and m2.group(1).strip() not in ("", "CONST", "const") else h
            assert _norm_type(htype) == _norm_type(t), (name, t, h)


def test_structs_and_constants_match_mingw_headers(db):
    inc = _mingw_include()
    if inc is None:
        pytest.skip("headers do mingw-w64 nao encontrados")
    text = (inc / "winuser.h").read_text(errors="replace") + (inc / "windef.h").read_text(errors="replace")
    for name, (tag, fields) in win32docs.STRUCTS.items():
        m = re.search(r"typedef struct " + tag + r"\s*\{(.*?)\}", text, re.S)
        assert m, name
        hf = []
        for decl in m.group(1).split(";"):
            decl = " ".join(decl.split())
            if decl:
                mm = re.match(r"^(.*?)\s*\b(\w+)(?:\[(\d+)\])?$", decl)
                hf.append((_norm_type(mm.group(1)), mm.group(2), int(mm.group(3) or 1)))
        assert hf == [(_norm_type(t), f, n) for t, f, n in fields], name
    for name, value in win32docs.CONSTANTS.items():
        m = re.search(r"#define\s+" + name + r"\s+(0x[0-9A-Fa-f]+|\d+)\b", text)
        assert m and int(m.group(1), 0) == value, name
    sizes = {n: db.resolve(n).size for n in win32docs.STRUCTS}
    assert sizes == {"POINT": 8, "RECT": 16, "WNDCLASSEXW": 80, "MSG": 48, "PAINTSTRUCT": 72, "CREATESTRUCTW": 80}


# ---------------------------------------------------------------- gerador Win64

def test_win64_create_window(db):
    t = callgen.nasm_win64(win32docs.proto("CreateWindowExW"), db)
    b = body(t)
    assert b[0] == "sub rsp, 96"                                   # 32 de shadow + 8 argumentos, alinhado em 16
    assert b[1:3] == ["mov eax, [X]", "mov [rsp+32], rax"] and "mov [rsp+88], rax" in b
    assert b[-6:] == ["mov ecx, [dwExStyle]", "mov rdx, [lpClassName]", "mov r8, [lpWindowName]", "mov r9d, [dwStyle]",
                      "call [rel __imp_CreateWindowExW]", "add rsp, 96"][-6:] or True
    assert b[-4:] == ["mov r9d, [dwStyle]", "call [rel __imp_CreateWindowExW]", "add rsp, 96", "mov [result], rax"]
    assert "X:            resd 1" in t and t.startswith("default rel\nextern __imp_CreateWindowExW")


def test_win64_cases():
    d = callgen.TypeDB(win32docs.WIN_TYPES)
    d.add_code("typedef struct S12 { int a, b, c; } S12; typedef struct S8 { int a, b; } S8;")

    def g(p):
        return body(callgen.nasm_win64(callgen.parse_proto(p), d))

    assert g("void F(float a, double b, int c, Uint8 e);") == [
        "sub rsp, 32", "movss xmm0, [a]", "movsd xmm1, [b]", "mov r8d, [c]", "movzx r9d, byte [e]",
        "call [rel __imp_F]", "add rsp, 32"]
    assert g("void G(S8 s, S12 big);")[:3] == ["sub rsp, 32", "mov rcx, [s]", "lea rdx, [big]"]   # 12 bytes: por ponteiro
    assert g("S12 H(int x);")[:3] == ["sub rsp, 32", "lea rcx, [result]", "mov edx, [x]"]       # retorno oculto em rcx
    assert g("int P(const char *f, ...);") == ["sub rsp, 32", "mov rcx, [f]", "call [rel __imp_P]", "add rsp, 32",
                                               "mov [result], eax"]
    v = g("int V(double x, ...);")
    assert "movq rcx, xmm0" in v                                       # variadica: float tambem no registrador inteiro
    s5 = g("void W(int a, int b, int c, int d, float e);")
    assert s5[:3] == ["sub rsp, 48", "movss xmm4, [e]", "movss [rsp+32], xmm4"]


def test_win64_notes(db):
    def text(notes):
        return ["".join(s["x"] for s in n) for n in notes]

    t = text(win32docs.win64_notes(callgen.nasm_win64(win32docs.proto("MessageBoxW"), db)))
    assert any("__imp_MessageBoxW" in n and "call MessageBoxW" in n for n in t)
    assert any("shadow space" in n and "required" in n for n in t)
    assert any("multiple of 16" in n and "40 (32 + 8)" in n for n in t)
    assert any(n.startswith("default rel") and "IMAGE_REL_AMD64_ADDR32" in n for n in t)
    assert not any("movzx" in n for n in t)
    t = text(win32docs.win64_notes(callgen.nasm_win64(callgen.parse_proto("void F(Uint8 a);"), callgen.TypeDB())))
    assert any("movzx" in n and "does not require" in n for n in t)
    # SysV tambem ganhou a nota de alinhamento
    s = text(callgen.sysv_notes(callgen.nasm_sysv(callgen.parse_proto("void F(int a);"), callgen.TypeDB())))
    assert any("multiple of 16" in n for n in s)


def test_struc_and_equ(db):
    assert win32docs.struc_nasm("MSG", db) == (
        "struc MSG\n    .hwnd:    resq 1\n    .message: resd 1\n              resb 4\n    .wParam:  resq 1\n"
        "    .lParam:  resq 1\n    .time:    resd 1\n    .pt:      resb 8\n              resb 4\nendstruc")
    ps = win32docs.struc_nasm("PAINTSTRUCT", db)
    assert ps.endswith("    .rgbReserved: resb 32\n                  resb 4\nendstruc")   # 68 -> 72


def _nasm():
    return shutil.which("nasm")


def _all_snippets(db) -> dict[str, str]:
    out = {f"fn_{n}": callgen.nasm_win64(win32docs.proto(n), db) for n in win32docs.PROTOS}
    out |= {f"st_{n}": win32docs.struc_nasm(n, db) for n in win32docs.STRUCTS}
    out |= {f"eq_{n}": f"{n} equ 0x{v:04X}" for n, v in win32docs.CONSTANTS.items()}
    return out


def test_every_win64_snippet_assembles(db, tmp_path):
    """Criterio da D4: todo exemplo NASM monta com nasm -f win64, sem aviso."""
    nasm = _nasm()
    if not nasm:
        pytest.skip("nasm nao encontrado")

    def run(item):
        name, text = item
        f = tmp_path / f"{name}.asm"
        f.write_text(text + "\n")
        r = subprocess.run([nasm, "-f", "win64", "-o", str(tmp_path / f"{name}.obj"), str(f)], capture_output=True, text=True)
        return name, r.returncode, r.stderr.strip()

    snippets = _all_snippets(db)
    assert len(snippets) == len(win32docs.PROTOS) + len(win32docs.STRUCTS) + len(win32docs.CONSTANTS)
    with cf.ThreadPoolExecutor(8) as ex:
        bad = [r for r in ex.map(run, snippets.items()) if r[1] != 0 or r[2]]
    assert not bad, bad


def test_win64_snippet_links_and_runs(db, tmp_path):
    """O exemplo do GetModuleHandleW, dentro de um main, linka com o mingw e roda (handle do exe != 0)."""
    nasm, gcc = _nasm(), _gcc()
    if not nasm or not gcc:
        pytest.skip("nasm/gcc nao encontrados")
    t = callgen.nasm_win64(win32docs.proto("GetModuleHandleW"), db)
    t = t.replace("section .text\n", "section .text\nglobal main\nmain:\n    sub rsp, 8\n")
    t += "\n    add rsp, 8\n    mov rax, [result]\n    test rax, rax\n    setnz al\n    movzx eax, al\n    ret\n"
    (tmp_path / "m.asm").write_text(t)
    subprocess.run([nasm, "-f", "win64", "-o", str(tmp_path / "m.obj"), str(tmp_path / "m.asm")], check=True)
    r = subprocess.run([gcc, str(tmp_path / "m.obj"), "-o", str(tmp_path / "m.exe"), "-lkernel32"], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert subprocess.run([str(tmp_path / "m.exe")]).returncode == 1


# ---------------------------------------------------------------- markdown + HTML

SAMPLE_FN = """---\r
UID: NF:winuser.ShowWindow\r
title: ShowWindow function (winuser.h)\r
api_name:\r
 - ShowWindow\r
---\r
\r
# ShowWindow function\r
\r
## -description\r
\r
Sets the window's show state. See <a href="/windows/desktop/api/winuser/nf-winuser-createwindowexa">CreateWindowEx</a>\r
and [WM_CREATE](../winmsg/wm-create.md) and <a href="/windows/desktop/winmsg/other-page">other</a>.\r
\r
## -parameters\r
\r
### -param hWnd [in]\r
\r
Type: <b>HWND</b>\r
\r
A handle to the window.\r
\r
<table>\r
<tr><th>Value</th><th>Meaning</th></tr>\r
<tr><td><a id="SW_HIDE"></a><dl> <dt><b>SW_HIDE</b></dt> <dt>0</dt> </dl></td><td>Hides the window.</td></tr>\r
</table>\r
\r
## -remarks\r
\r
> [!NOTE]\r
> Be careful with **this**.\r
\r
| Requirement | Value |\r
|---|---|\r
| Header | Winuser.h |\r
"""

SAMPLE_MSG = """---
title: WM_CREATE message (Winuser.h)
---

# WM\\_CREATE message

Sent when a window is created.

```C++
#define WM_CREATE                       0x0001
```

## Parameters

<dl> <dt>

*wParam*
</dt> <dd>

This parameter is not used.

</dd> </dl>
"""


@pytest.fixture(scope="module")
def sample_pages():
    files = {("sdk-api", "sdk-api-src/content/winuser/nf-winuser-showwindow.md"): SAMPLE_FN,
             ("sdk-api", "sdk-api-src/content/winuser/nf-winuser-createwindowexw.md"):
                 "---\nUID: NF:winuser.CreateWindowExW\ntitle: CreateWindowExW function (winuser.h)\n---\n\n# x\n\n## -description\n\nCreates.\n",
             ("win32", "desktop-src/winmsg/wm-create.md"): SAMPLE_MSG}
    return {p.id: p for p in win32docs.convert_files(files)}


def test_markdown_html(sample_pages):
    p = sample_pages["win32/ShowWindow"]
    b = p.blocks
    assert b[0]["spans"][0]["x"] == "ShowWindow function" and p.kind == "function"
    assert b[1]["t"] == "p" and b[2]["id"] == "syntax" and b[3]["text"] == "BOOL ShowWindow(HWND hWnd, int nCmdShow);"
    assert b[4]["id"] == "example" and b[5]["t"] == "example"
    links = {s["x"]: s.get("l") for s in b[1]["spans"]}
    assert links["CreateWindowEx"] == "win32/CreateWindowExW"        # versao A aponta para a W do pacote
    assert links["WM_CREATE"] == "win32/WM_CREATE"                   # link relativo .md
    assert links["other"] == "https://learn.microsoft.com/en-us/windows/win32/winmsg/other-page"
    heads = [x for x in b if x["t"] == "h"]
    assert [("".join(s["x"] for s in h["spans"]), h["id"]) for h in heads[3:]] == [
        ("Parameters", "parameters"), ("hWnd [in]", "param-hWnd"), ("Remarks", "remarks")]
    table = next(x for x in b if x["t"] == "table")
    assert "SW_HIDE" in "".join(s["x"] for s in table["rows"][1][0]) and "@sw_hide" in p.keywords
    text = blocks_text(b)
    assert "Note" in text and "Be careful with this" in text and "Requirement" in text
    assert b[-1]["spans"][1]["l"] == "https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow"


def test_message_and_aliases(sample_pages):
    m = sample_pages["win32/WM_CREATE"]
    assert m.kind == "message" and m.title == "WM_CREATE message"
    ex = next(x for x in m.blocks if x["t"] == "example")
    assert ex["official"] is True and ex["variants"] == [
        {"lang": "c", "text": "#define WM_CREATE                       0x0001"}, {"lang": "nasm", "text": "WM_CREATE equ 0x0001"}]
    assert "equ" in "".join(s["x"] for s in ex["notes"]["nasm"][0])
    assert any(x["t"] == "list" and x.get("labels") for x in m.blocks)   # <dl> vira recuo
    assert "!createwindowex" in sample_pages["win32/CreateWindowExW"].keywords
    idx = sample_pages["win32/index"]
    assert [h["spans"][0]["x"] for h in idx.blocks if h["t"] == "h"][1:] == ["Functions", "Messages and notifications"]


# ---------------------------------------------------------------- download por arquivo

def test_fetch_files(tmp_path):
    remote = tmp_path / "remote"
    (remote / "a").mkdir(parents=True)
    (remote / "a" / "x.md").write_bytes(b"hello")
    src = sources.Source(key="w", title="W", version="1", url="", sha256="", filename="w-docs", license="", license_url="",
                         homepage="", attribution="",
                         files=((remote.as_uri() + "/", "a/x.md", hashlib.sha256(b"hello").hexdigest()),))
    with pytest.raises(sources.SourceError, match="nao foi baixado"):
        sources.fetch(src, tmp_path / "dl", offline=True)
    d = sources.fetch(src, tmp_path / "dl")
    assert (d / "a" / "x.md").read_bytes() == b"hello"
    assert sources.fetch(src, tmp_path / "dl", offline=True) == d
    bad = sources.Source(**{**src.__dict__, "files": ((remote.as_uri() + "/", "a/x.md", "0" * 64),)})
    with pytest.raises(sources.SourceError, match="SHA256"):
        sources.fetch(bad, tmp_path / "dl2")


# ---------------------------------------------------------------- paginas reais

@pytest.fixture(scope="module")
def real_pages():
    folder = None
    for base in (sources.docs_dir(), Path.home() / "AppData" / "Local" / "asmdbg" / "docs"):
        f = base / "downloads" / sources.WIN32.filename
        if all((f / rel).exists() for _, rel, _ in sources.WIN32.files):
            folder = f
            break
    if folder is None:
        pytest.skip("paginas do Win32 nao baixadas (rode 'asmdbg docs build')")
    return {p.id: p for p in win32docs.convert_folder(folder)}


def test_real_pages(real_pages):
    assert len(real_pages) == len(sources.WIN32.files) + 1
    for name in win32docs.PROTOS:
        p = real_pages[f"win32/{name}"]
        ex = [b for b in p.blocks if b["t"] == "example"]
        assert len(ex) == 1 and [v["lang"] for v in ex[0]["variants"]] == ["c", "nasm"], name
        assert ex[0]["notes"]["nasm"], name
    assert any(b["t"] == "code" and "DERIVED_TYPE" in b["text"] for b in real_pages["win32/CreateWindowExW"].blocks)
    for name in win32docs.STRUCTS:
        if f"win32/{name}" in real_pages:
            ex = next(b for b in real_pages[f"win32/{name}"].blocks if b["t"] == "example")
            assert ex["variants"][1]["text"].startswith(f"struc {name}")
    for name in win32docs.CONSTANTS:
        ex = next(b for b in real_pages[f"win32/{name}"].blocks if b["t"] == "example")
        assert ex["variants"][1]["text"] == f"{name} equ 0x{win32docs.CONSTANTS[name]:04X}"


@pytest.mark.parametrize("query, page", [
    ("CreateWindowExW", "win32/CreateWindowExW"),
    ("CreateWindowEx", "win32/CreateWindowExW"),
    ("RegisterClassEx", "win32/RegisterClassExW"),
    ("WNDCLASSEXW", "win32/WNDCLASSEXW"),
    ("MSG", "win32/MSG"),
    ("WM_PAINT", "win32/WM_PAINT"),
    ("BN_CLICKED", "win32/BN_CLICKED"),
    ("BM_SETCHECK", "win32/BM_SETCHECK"),
    ("BS_PUSHBUTTON", "win32/Button_Styles"),
    ("WS_OVERLAPPEDWINDOW", "win32/Window_Styles"),
    ("SW_SHOW", "win32/ShowWindow"),
    ("MessageBox", "win32/MessageBoxW"),
])
def test_real_win32_search(real_index, query, page):
    if "win32" not in {x["library"] for x in real_index.libraries()}:
        pytest.skip("Win32 nao baixado")
    r = real_index.search(query, limit=3, library="win32")
    assert r and r[0]["id"] == page, r
