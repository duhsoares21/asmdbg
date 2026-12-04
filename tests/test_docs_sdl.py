"""D3: SDL Wiki (SDL3, ttf, image, mixer) e exemplos de chamada C/NASM gerados do prototipo."""

from __future__ import annotations

import concurrent.futures as cf
import shutil
import subprocess
import zipfile
from pathlib import Path

import pytest

from asmdbg.docs import callgen, sdlwiki, sources
from asmdbg.docs import index as docs_index
from asmdbg.docs.model import blocks_text

from conftest import _real_archive  # noqa: F401

TYPES = """
typedef struct SDL_FRect { float x; float y; float w; float h; } SDL_FRect;
typedef struct SDL_FPoint { float x, y; } SDL_FPoint;
typedef struct SDL_Rect { int x, y; int w, h; } SDL_Rect;
typedef struct SDL_Color { Uint8 r; Uint8 g; Uint8 b; Uint8 a; } SDL_Color;
typedef struct SDL_GUID { Uint8 data[16]; } SDL_GUID;
typedef struct Big { double a, b, c; } Big;
typedef struct Mixed { float f; int i; double d; } Mixed;
typedef union U { Uint32 type; Uint8 padding[128]; } U;
typedef struct SDL_Window SDL_Window;
typedef Uint64 SDL_WindowFlags;
typedef enum SDL_ScaleMode { SDL_SCALEMODE_NEAREST, SDL_SCALEMODE_LINEAR } SDL_ScaleMode;
typedef void (SDLCALL *SDL_Callback)(void *userdata, int x);
"""


@pytest.fixture(scope="module")
def db():
    d = callgen.TypeDB()
    d.add_code(TYPES)
    return d


def gen(db, proto: str) -> str:
    p = callgen.parse_proto(proto)
    assert p is not None
    return callgen.nasm_sysv(p, db)


def body(text: str) -> list[str]:
    return [l.strip() for l in text.split("section .text", 1)[1].splitlines() if l.strip()]


def bss(text: str) -> dict[str, str]:
    part = text.split("section .bss", 1)[1].split("section .text", 1)[0] if "section .bss" in text else ""
    out = {}
    for l in part.splitlines():
        if ":" in l:
            k, v = l.split(":", 1)
            out[k.strip()] = v.strip()
    return out


def test_layout(db):
    assert (db.resolve("SDL_FRect").size, db.resolve("SDL_FRect").align) == (16, 4)
    assert db.resolve("SDL_Color").size == 4
    assert db.resolve("SDL_GUID").size == 16
    assert db.resolve("Mixed").size == 16
    assert db.resolve("U").size == 128
    assert db.resolve("SDL_Window").kind == "unknown"      # opaco
    assert db.resolve("SDL_Window *").kind == "ptr"
    assert db.resolve("SDL_WindowFlags").size == 8
    assert db.resolve("SDL_ScaleMode").size == 4
    assert db.resolve("SDL_Callback").kind == "ptr"
    assert db.resolve("const char *").kind == "ptr"
    assert (db.resolve("unsigned short").size, db.resolve("unsigned short").signed) == (2, False)
    assert callgen._eightbytes(db.resolve("Mixed")) == ["i", "f"]
    assert callgen._eightbytes(db.resolve("SDL_FRect")) == ["f", "f"]
    assert callgen._eightbytes(db.resolve("Big")) is None


def test_create_window_exact(db):
    assert gen(db, "SDL_Window * SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);") == (
        "default rel\nextern SDL_CreateWindow\n\nsection .bss\n"
        "title:  resq 1\nw:      resd 1\nh:      resd 1\nflags:  resq 1\nresult: resq 1\n\n"
        "section .text\n    mov rdi, [title]\n    mov esi, [w]\n    mov edx, [h]\n    mov rcx, [flags]\n"
        "    call SDL_CreateWindow wrt ..plt\n    mov [result], rax")
    p = callgen.parse_proto("SDL_Window * SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);")
    assert callgen.c_call(p) == "SDL_Window *result = SDL_CreateWindow(title, w, h, flags);"
    assert callgen.c_call(callgen.parse_proto("void SDL_Quit(void);")) == "SDL_Quit();"


def test_scalars_and_floats(db):
    b = body(gen(db, "bool F(Uint8 a, Sint16 b, float c, double d, bool e);"))
    assert b == ["movzx edi, byte [a]", "movsx esi, word [b]", "movss xmm0, [c]", "movsd xmm1, [d]",
                 "movzx edx, byte [e]", "call F wrt ..plt", "mov [result], al"]
    b = body(gen(db, "float G(void);"))
    assert b == ["call G wrt ..plt", "movss [result], xmm0"]


def test_structs_by_value(db):
    t = gen(db, "void F(SDL_Color c, SDL_FRect r, SDL_Rect q, Mixed m, SDL_FPoint p);")
    assert body(t) == ["mov rdi, [c]", "movq xmm0, [r]", "movq xmm1, [r+8]", "mov rsi, [q]", "mov rdx, [q+8]",
                       "mov rcx, [m]", "movq xmm2, [m+8]", "movq xmm3, [p]", "call F wrt ..plt"]
    assert bss(t)["c"] == "resq 1" and bss(t)["r"] == "resq 2"
    # struct grande vai na pilha (copia em qwords), alinhada em 16
    b = body(gen(db, "void H(SDL_Window *w, Big big);"))
    assert b == ["sub rsp, 8", "push qword [big+16]", "push qword [big+8]", "push qword [big]",
                 "mov rdi, [w]", "call H wrt ..plt", "add rsp, 32"]


def test_stack_args_and_alignment(db):
    t = gen(db, "int F(int a, int b, int c, int d, int e, int f, int g, SDL_Window *h, short i);")
    b = body(t)
    assert b[:6] == ["sub rsp, 8", "movsx eax, word [i]", "push rax", "push qword [h]", "mov eax, [g]", "push rax"]
    assert b[-3:] == ["call F wrt ..plt", "add rsp, 32", "mov [result], eax"]
    assert bss(t)["g"] == "resd 1" and bss(t)["i"] == "resw 1"
    b = body(gen(db, "void K(float a, float b, float c, float d, float e, float f, float g, float h, float i);"))
    assert b[:3] == ["sub rsp, 8", "mov eax, [i]", "push rax"] and "movss xmm7, [h]" in b


def test_returns(db):
    assert body(gen(db, "SDL_GUID G(int x);"))[-2:] == ["mov [result], rax", "mov [result+8], rdx"]
    assert body(gen(db, "SDL_FRect R(void);"))[-2:] == ["movq [result], xmm0", "movq [result+8], xmm1"]
    assert body(gen(db, "Mixed M(void);"))[-2:] == ["mov [result], rax", "movq [result+8], xmm0"]
    b = body(gen(db, "Big B(int x);"))
    assert b == ["lea rdi, [result]", "mov esi, [x]", "call B wrt ..plt"]


def test_variadic_names_inline(db):
    assert body(gen(db, "void SDL_Log(const char *fmt, ...);")) == ["mov rdi, [fmt]", "xor eax, eax", "call SDL_Log wrt ..plt"]
    assert "mov eax, 1" in body(gen(db, "int P(float x, const char *fmt, ...);"))
    t = gen(db, "int S(const char *str, int loop, int result);")
    assert "mov rdi, [$str]" in t and "$loop:" in t and "result_:" in t and "mov [result_], eax" in t
    p = callgen.parse_proto("SDL_FORCE_INLINE bool SDL_RectEmpty(const SDL_Rect *r)\n{\n    return r;\n}")
    assert p.inline and p.ret == "bool"
    with pytest.raises(callgen.GenError, match="inline"):
        callgen.nasm_sysv(p, db)
    with pytest.raises(callgen.GenError, match="desconhecido"):
        gen(db, "void X(Mystery m);")
    p = callgen.parse_proto("void F(const float v[4], int (*cb)(void *), ...);\n\n#define X 1")
    assert [(x.text, x.name) for x in p.params] == [("const float *", "v"), ("int (*cb)(void *)", "cb")] and p.variadic


def test_notes(db):
    def text(notes):
        return ["".join(s["x"] for s in n) for n in notes]

    t = text(callgen.sysv_notes(gen(db, "SDL_Window * SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);")))
    assert any("wrt ..plt" in n and "-no-pie" in n and "call SDL_CreateWindow" in n for n in t)
    assert any(n.startswith("default rel") and "-no-pie" in n and "[rel label]" in n for n in t)
    assert any(".bss labels only stand for" in n for n in t)
    assert not any("movzx" in n for n in t) and not any("variadic" in n for n in t)
    t = text(callgen.sysv_notes(gen(db, "void SDL_Log(const char *fmt, ...);")))
    assert any("variadic" in n and "not optional" in n for n in t)
    t = text(callgen.sysv_notes(gen(db, "bool F(Uint8 a);")))
    assert any("movzx" in n and "keep the extension" in n for n in t)
    links = [s.get("l") for n in callgen.sysv_notes(gen(db, "void SDL_Quit(void);")) for s in n if s.get("l")]
    assert links == ["nasm/9.10#section-9.10.3", "nasm/8.2"]


def _nasm() -> str | None:
    return shutil.which("nasm")


def test_generated_snippets_assemble(db, tmp_path):
    if not _nasm():
        pytest.skip("nasm nao encontrado")
    protos = ["SDL_Window * SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);",
              "void F(SDL_Color c, SDL_FRect r, SDL_Rect q, Mixed m, SDL_FPoint p);", "Big B(int x);",
              "int F2(int a, int b, int c, int d, int e, int f, int g, SDL_Window *h, short i);",
              "int S(const char *str, int loop, int result);", "void SDL_Log(const char *fmt, ...);"]
    for k, pr in enumerate(protos):
        f = tmp_path / f"s{k}.asm"
        f.write_text(gen(db, pr) + "\n")
        r = subprocess.run([_nasm(), "-f", "elf64", "-o", str(tmp_path / f"s{k}.o"), str(f)], capture_output=True, text=True)
        assert r.returncode == 0 and not r.stderr.strip(), (pr, r.stderr)


# ---------------------------------------------------------------- markdown e importador

FILES = {
    ("SDL3", "SDL_CreateWindow"): """# SDL_CreateWindow

Create a window. See [SDL_Window](SDL_Window) and [`SDL_WINDOW_OPENGL`](SDL_WINDOW_OPENGL), **bold**, *it*,
`code_x`, snake_case_name, <https://libsdl.org>, [2D](https://wiki.libsdl.org/SDL3/SDL_Window).

<!-- hidden comment -->
## Syntax

```c
SDL_Window * SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);
```

## Function Parameters

|              |           |                    |
| ------------ | --------- | ------------------ |
| const char * | **title** | the title \\| text |

## Remarks

- item one
  continued
  - nested
- item two

1. first
2. second

## See Also

- [SDL_Quit](SDL_Quit)

----
[CategoryAPI](CategoryAPI), [CategoryAPIFunction](CategoryAPIFunction), [CategoryVideo](CategoryVideo)
""",
    ("SDL3", "SDL_Quit"): """# SDL_Quit

## Syntax

```c
void SDL_Quit(void);
```

## Code Examples

```c
SDL_Quit();
return 0;
```

----
[CategoryAPI](CategoryAPI), [CategoryAPIFunction](CategoryAPIFunction)
""",
    ("SDL3", "SDL_Window"): "# SDL_Window\n\n## Syntax\n\n```c\ntypedef struct SDL_Window SDL_Window;\n```\n\n----\n[CategoryAPIStruct](CategoryAPIStruct)\n",
    ("SDL3", "SDL_WindowFlags"): ("# SDL_WindowFlags\n\n## Syntax\n\n```c\ntypedef Uint64 SDL_WindowFlags;\n\n"
                                  "#define SDL_WINDOW_FULLSCREEN SDL_UINT64_C(1)\n#define SDL_WINDOW_OPENGL SDL_UINT64_C(2)\n```\n\n"
                                  "----\n[CategoryAPIDatatype](CategoryAPIDatatype)\n"),
    ("SDL3", "SDL_WINDOW_OPENGL"): "# SDL_WINDOW_OPENGL\n\nOpenGL.\n\n----\n[CategoryAPIMacro](CategoryAPIMacro)\n",
    ("SDL3", "SDL_RectEmpty"): ("# SDL_RectEmpty\n\n## Syntax\n\n```c\nSDL_FORCE_INLINE bool SDL_RectEmpty(const SDL_Rect *r)\n{\n"
                                "    return r;\n}\n```\n\n----\n[CategoryAPIFunction](CategoryAPIFunction)\n"),
    ("SDL3_ttf", "TTF_Init"): ("###### (This function is part of SDL_ttf, a separate library from SDL.)\n# TTF_Init\n\n"
                               "Uses [SDL_Window](SDL_Window).\n\n## Syntax\n\n```c\nbool TTF_Init(void);\n```\n\n"
                               "----\n[CategoryAPIFunction](CategoryAPIFunction)\n"),
}


@pytest.fixture(scope="module")
def pages():
    return {p.id: p for p in sdlwiki.convert_files(dict(FILES))}


def test_markdown(pages):
    b = pages["sdl3/SDL_CreateWindow"].blocks
    assert b[0] == {"t": "h", "level": 1, "id": "sdl_createwindow", "spans": [{"x": "SDL_CreateWindow", "f": ""}]}
    p = b[1]["spans"]
    got = {s["x"]: (s["f"], s.get("l")) for s in p}
    assert got["SDL_Window"] == ("", "sdl3/SDL_Window")
    assert got["SDL_WINDOW_OPENGL"] == ("c", "sdl3/SDL_WINDOW_OPENGL")
    assert got["bold"][0] == "b" and got["it"][0] == "i" and got["code_x"][0] == "c"
    assert "snake_case_name" in "".join(s["x"] for s in p)            # '_' dentro de palavra nao e italico
    assert got["https://libsdl.org"][1] == "https://libsdl.org"
    assert got["2D"][1] == "sdl3/SDL_Window"                           # URL do wiki vira pagina interna
    assert "hidden comment" not in blocks_text(b)
    table = next(x for x in b if x["t"] == "table")
    assert table["header"] is False and table["rows"][0][1] == [{"x": "title", "f": "b"}]
    assert table["rows"][0][2][0]["x"] == "the title | text"
    lists = [x for x in b if x["t"] == "list"]
    assert lists[0]["items"][0][0]["spans"][0]["x"] == "item one continued"
    assert lists[0]["items"][0][1]["t"] == "list" and lists[1]["ordered"] is True
    assert b[-1]["spans"][0]["x"] == "Categories: " and b[-2]["spans"][1]["l"] == "https://wiki.libsdl.org/SDL3/SDL_CreateWindow"
    ttf = pages["sdl3_ttf/TTF_Init"].blocks
    assert ttf[0]["t"] == "p" and ttf[0]["spans"][0]["f"] == "i"
    assert any(s.get("l") == "sdl3/SDL_Window" for x in ttf if x["t"] == "p" for s in x["spans"])   # link entre bibliotecas


def test_examples(pages):
    b = pages["sdl3/SDL_CreateWindow"].blocks
    k = next(i for i, x in enumerate(b) if x["t"] == "example")
    assert b[k - 1]["t"] == "h" and b[k - 1]["id"] == "example" and b[k - 2]["t"] == "code"   # logo apos a sintaxe
    ex = b[k]
    assert ex["official"] is False and [v["lang"] for v in ex["variants"]] == ["c", "nasm"]
    assert ex["variants"][0]["text"] == "SDL_Window *result = SDL_CreateWindow(title, w, h, flags);"
    assert "call SDL_CreateWindow wrt ..plt" in ex["variants"][1]["text"]
    assert ex["notes"]["nasm"] == callgen.sysv_notes(ex["variants"][1]["text"]) and ex["notes"]["nasm"]
    q = pages["sdl3/SDL_Quit"].blocks
    ex = next(x for x in q if x["t"] == "example")
    assert ex["official"] is True and ex["variants"][0]["text"] == "SDL_Quit();\nreturn 0;"
    assert not any(x["t"] == "h" and x["id"] == "example" for x in q)
    r = next(x for x in pages["sdl3/SDL_RectEmpty"].blocks if x["t"] == "example")
    assert [v["lang"] for v in r["variants"]] == ["c"] and r["missing"] == {"nasm": "inline"} and "notes" not in r
    assert "result = SDL_CreateWindow" in blocks_text(b) and "wrt ..plt" not in blocks_text(b)


def test_kinds_and_keywords(pages):
    assert pages["sdl3/SDL_CreateWindow"].kind == "function"
    assert pages["sdl3/SDL_Window"].kind == "struct"
    assert pages["sdl3_ttf/TTF_Init"].library == "sdl3_ttf"
    kw = pages["sdl3/SDL_WindowFlags"].keywords
    assert "!sdl_windowflags" in kw and "@sdl_window_fullscreen" in kw


def test_index_library_filter(tmp_path, pages):
    path = tmp_path / "docs.sqlite"
    docs_index.write(path, list(pages.values()), {"sources": {}})
    idx = docs_index.DocsIndex(path)
    try:
        assert idx.lookup("SDL_CreateWindow", library="nasm,sdl3*")["id"] == "sdl3/SDL_CreateWindow"
        assert idx.lookup("TTF_Init", library="c,sdl3*")["id"] == "sdl3_ttf/TTF_Init"
        assert idx.lookup("TTF_Init", library="sdl3") is None
        assert idx.search("SDL_WINDOW_FULLSCREEN")[0]["id"] == "sdl3/SDL_WindowFlags"
        assert idx.search("SDL_WINDOW_OPENGL")[0]["id"] == "sdl3/SDL_WINDOW_OPENGL"
    finally:
        idx.close()


# ---------------------------------------------------------------- wiki real

@pytest.fixture(scope="module")
def real_pages():
    z = _real_archive(sources.SDLWIKI)
    if z is None:
        pytest.skip("SDL Wiki nao baixado (rode 'asmdbg docs build')")
    return sdlwiki.convert_archive(z)


def test_real_every_nasm_example_assembles(real_pages, tmp_path):
    """Criterio da D3: todo exemplo NASM gerado monta com nasm -f elf64, sem aviso."""
    nasm = _nasm()
    if not nasm:
        pytest.skip("nasm nao encontrado")
    snippets = {}
    funcs = 0
    missing = []
    for p in real_pages:
        if p.kind != "function":
            continue
        funcs += 1
        ex = next((b for b in p.blocks if b["t"] == "example"), None)
        assert ex is not None, p.id
        v = {x["lang"]: x["text"] for x in ex["variants"]}
        if "nasm" in v:
            snippets[p.id] = v["nasm"]
        else:
            missing.append((p.id, ex.get("missing")))
    assert funcs > 1500 and len(snippets) >= funcs - 20, missing
    assert all(m == {"nasm": "inline"} for _, m in missing), missing

    def run(item):
        pid, text = item
        name = pid.replace("/", "_")
        f = tmp_path / f"{name}.asm"
        f.write_text(text + "\n")
        r = subprocess.run([nasm, "-f", "elf64", "-o", str(tmp_path / f"{name}.o"), str(f)], capture_output=True, text=True)
        return pid, r.returncode, r.stderr.strip()

    with cf.ThreadPoolExecutor(16) as ex:
        bad = [r for r in ex.map(run, snippets.items()) if r[1] != 0 or r[2]]
    assert not bad, bad[:5]


@pytest.mark.parametrize("query, page", [
    ("SDL_CreateWindow", "sdl3/SDL_CreateWindow"),
    ("SDL_Init", "sdl3/SDL_Init"),
    ("SDL_RenderTexture", "sdl3/SDL_RenderTexture"),
    ("SDL_FRect", "sdl3/SDL_FRect"),
    ("SDL_Event", "sdl3/SDL_Event"),
    ("SDL_WINDOW_FULLSCREEN", "sdl3/SDL_WINDOW_FULLSCREEN"),
    ("TTF_OpenFont", "sdl3_ttf/TTF_OpenFont"),
    ("TTF_RenderText_Blended", "sdl3_ttf/TTF_RenderText_Blended"),
    ("IMG_Load", "sdl3_image/IMG_Load"),
    ("MIX_PlayTrack", "sdl3_mixer/MIX_PlayTrack"),
])
def test_real_sdl_search(real_index, query, page):
    if "sdl3" not in {x["library"] for x in real_index.libraries()}:
        pytest.skip("SDL Wiki nao baixado")
    r = real_index.search(query, limit=3, library="sdl3*")
    assert r and r[0]["id"] == page, r


def test_real_sdl_page(real_index):
    if "sdl3" not in {x["library"] for x in real_index.libraries()}:
        pytest.skip("SDL Wiki nao baixado")
    p = real_index.page("sdl3/SDL_CreateWindow")
    ex = next(b for b in p["blocks"] if b["t"] == "example")
    assert ex["official"] is True and "SDL_CreateWindow(" in ex["variants"][0]["text"]
    assert ex["variants"][1]["text"].startswith("default rel\nextern SDL_CreateWindow")
    home = real_index.page("about/index")
    labels = ["".join(s["x"] for s in it[0]["spans"]) for it in home["blocks"][1]["items"]]
    assert {"SDL3", "SDL3_ttf", "SDL3_image", "SDL3_mixer"} <= set(labels)
