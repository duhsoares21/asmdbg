"""P2: novo projeto CLI (CMake para Windows e/ou Linux, main em C ou asm, wrapper SysV, sample)."""

from __future__ import annotations

import itertools
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

import pytest

from asmdbg import toolchain
from asmdbg.config import ProjectConfig
from asmdbg.newproject import NewProjectOptions, create, files_for
from asmdbg.toolchain import cmakebuild

NASM = shutil.which("nasm")


def _opts(tmp_path, **kw) -> NewProjectOptions:
    base = dict(name="demo", location=tmp_path, platforms=("windows", "linux"), main_lang="asm")
    base.update(kw)
    return NewProjectOptions(**base)


def test_validation(tmp_path):
    assert _opts(tmp_path).validate() == []
    assert "nome invalido" in _opts(tmp_path, name="1x").validate()[0]
    assert "nome invalido" in _opts(tmp_path, name="a b").validate()[0]
    assert "Windows, Linux" in _opts(tmp_path, platforms=()).validate()[0]
    assert _opts(tmp_path, kind="gui").validate() == []
    assert "tipo" in _opts(tmp_path, kind="tui").validate()[0]
    (tmp_path / "demo").mkdir()
    (tmp_path / "demo" / "x.txt").write_text("x")
    assert "nao esta vazia" in _opts(tmp_path).validate()[0]
    with pytest.raises(ValueError, match="nao esta vazia"):
        create(_opts(tmp_path))


def test_files_layout(tmp_path):
    f = files_for(_opts(tmp_path))
    assert sorted(f) == [".gitignore", "CMakeLists.txt", "asmdbg.toml", "includes/platform.inc", "src/main.asm"]
    cm = f["CMakeLists.txt"]
    assert "file(GLOB_RECURSE PROJECT_SOURCES CONFIGURE_DEPENDS" in cm and "LINKER_LANGUAGE C" in cm
    assert cm.index("CMAKE_ASM_NASM_OBJECT_FORMAT win64") < cm.index("project(demo LANGUAGES C ASM_NASM)")
    assert "-DWIN32" in cm and "-Wl,-z,noexecstack" in cm and "-Fdwarf" in cm and "wrapper" not in cm
    inc = f["includes/platform.inc"]
    assert "section .note.GNU-stack noalloc noexec nowrite progbits" in inc and "f wrt ..plt" in inc
    assert "%define ARG1 rcx" in inc and "%define ARG1 rdi" in inc and "default rel" in inc
    assert "lea ARG1, [rel msg]" in f["src/main.asm"] and "call EXTCALL(puts)" in f["src/main.asm"]

    w = files_for(_opts(tmp_path, main_lang="c", wrapper=True, toml=False))
    assert sorted(w) == [".gitignore", "CMakeLists.txt", "includes/platform.inc", "src/demo.asm", "src/main.c",
                         "wrapper/wrapper_sysv.c"]
    cm = w["CMakeLists.txt"]
    assert cm.index("wrapper/wrapper_sysv.c") < cm.index("elseif(UNIX AND NOT APPLE)")      # wrapper so no Windows
    assert "extern SYSV int asm_main(void);" in w["src/main.c"] and "puts_sysv" in w["wrapper/wrapper_sysv.c"]
    assert "%define puts puts_sysv" in w["includes/platform.inc"] and "lea rdi, [rel msg]" in w["src/demo.asm"]

    win = files_for(_opts(tmp_path, platforms=("windows",)))
    assert 'FATAL_ERROR "este projeto foi criado so para Windows"' in win["CMakeLists.txt"]
    assert "GNU-stack" not in win["includes/platform.inc"] and "rdi" not in win["includes/platform.inc"]
    lin = files_for(_opts(tmp_path, platforms=("linux",), wrapper=True))
    assert "wrapper/wrapper_sysv.c" not in lin and "-DWIN32" not in lin["CMakeLists.txt"]   # wrapper so vale no Windows
    assert 'format = "elf64"' in lin["asmdbg.toml"]

    # sem sample: projeto em branco (so configuracao de build, fontes vazios, nenhum codigo)
    blank = files_for(_opts(tmp_path, sample=False, wrapper=True, main_lang="c"))
    assert sorted(blank) == [".gitignore", "CMakeLists.txt", "asmdbg.toml", "src/demo.asm", "src/main.c",
                             "wrapper/wrapper_sysv.c"]
    assert blank["src/demo.asm"] == blank["src/main.c"] == blank["wrapper/wrapper_sysv.c"] == ""
    assert "wrapper/wrapper_sysv.c" in blank["CMakeLists.txt"] and "known_externs = []" in blank["asmdbg.toml"]
    assert sorted(files_for(_opts(tmp_path, sample=False))) == [".gitignore", "CMakeLists.txt", "asmdbg.toml", "src/main.asm"]
    # platform.inc opcional (o sample sempre traz)
    pi = files_for(_opts(tmp_path, sample=False, wrapper=True, platform_inc=True))
    assert pi["src/main.asm"] == '%include "platform.inc"\n'
    assert "%macro SYSV_BRIDGE_ENTER 0" in pi["includes/platform.inc"] and "extern puts" not in pi["includes/platform.inc"].replace("; exemplo: extern puts", "")


def test_toml_matches_abi(tmp_path):
    for wrapper, internal, rules in ((False, "win64", []), (True, "sysv", [("main", "win64"), ("*_sysv", "sysv")])):
        o = _opts(tmp_path / str(wrapper), main_lang="c", wrapper=wrapper)
        create(o)
        data = tomllib.loads((o.root / "asmdbg.toml").read_text())
        assert data["default_abi"] == "win64" and data["internal_abi"] == internal and data["defines"] == ["WIN32"]
        assert [(r["match"], r["abi"]) for r in data.get("abi_rule", [])] == rules
        cfg = ProjectConfig.load(o.root / "asmdbg.toml")
        assert [p.name for p in cfg.sources] == ["demo.asm"] and cfg.include_dirs == [(o.root / "includes").resolve()]
        assert sorted(p.name for p in cfg.c_sources) == (["main.c", "wrapper_sysv.c"] if wrapper else ["main.c"])


def test_cli_new_and_git(tmp_path):
    from asmdbg.cli import main

    assert main(["new", "cli_demo", "--dir", str(tmp_path), "--platform", "windows", "--main", "c", "--wrapper",
                 "--no-sample", "--no-toml"] + (["--git"] if shutil.which("git") else [])) == 0
    root = tmp_path / "cli_demo"
    assert (root / "wrapper" / "wrapper_sysv.c").is_file() and not (root / "asmdbg.toml").exists()
    if shutil.which("git"):
        assert (root / ".git").is_dir()
    assert main(["new", "cli_demo", "--dir", str(tmp_path)]) == 2          # pasta ja existe


ALL = list(itertools.product((("windows",), ("windows", "linux"), ("linux",)), ("asm", "c"), (False, True), (True, False)))
# (plataformas, main, wrapper, sample, platform_inc): sem sample, com e sem platform.inc
ALLP = [(p, m, w, s, pi) for p, m, w, s in ALL for pi in ((True,) if s else (False, True))]


def _fill_blank(o: NewProjectOptions) -> None:
    """Projeto em branco: escreve o minimo que o dev escreveria (main que devolve 0), para provar que a
    configuracao gerada compila, roda e depura."""
    if o.sample:
        return
    inc = '%include "platform.inc"\n\n' if o.use_platform_inc else ""
    fn = "main" if o.main_lang == "asm" else "asm_main"
    src = o.root / "src"
    (src / ("main.asm" if o.main_lang == "asm" else f"{o.name}.asm")).write_text(
        f"{inc}global {fn}\n\nsection .text\n\n{fn}:\n    xor eax, eax\n    ret\n", newline="\n")
    if o.main_lang == "c":
        attr = ("#ifdef _WIN32\n#define SYSV __attribute__((sysv_abi))\n#else\n#define SYSV\n#endif\n\nextern SYSV int asm_main(void);\n"
                if o.use_wrapper else "extern int asm_main(void);\n")
        (src / "main.c").write_text(f"{attr}\nint main(void)\n{{\n    return asm_main();\n}}\n", newline="\n")


@pytest.mark.skipif(NASM is None, reason="precisa de nasm")
@pytest.mark.parametrize("fmt", ["win64", "elf64"])
def test_every_generated_asm_assembles(tmp_path, fmt):
    """Todo .asm gerado monta sem aviso no formato de cada plataforma escolhida."""
    n = 0
    for plats, main, wrapper, sample, pinc in ALLP:
        if ("windows" if fmt == "win64" else "linux") not in plats:
            continue
        o = _opts(tmp_path / f"{len(plats)}{main}{int(wrapper)}{int(sample)}{int(pinc)}", platforms=plats, main_lang=main,
                  wrapper=wrapper, sample=sample, platform_inc=pinc)
        create(o)
        for asm in (o.root / "src").glob("*.asm"):
            args = [NASM, "-f", fmt, "-I", str(o.root / "includes") + "/", "-o", str(tmp_path / "x.o"), str(asm)]
            if fmt == "win64":
                args.insert(1, "-DWIN32")
            r = subprocess.run(args, capture_output=True, text=True)
            assert r.returncode == 0 and not r.stderr.strip(), (plats, main, wrapper, sample, pinc, r.stderr)
            n += 1
    assert n == 24


# ---------------------------------------------------------------- criterio da P2 (ferramentas reais)

WINDOWS = [c for c in ALLP if "windows" in c[0]]


def _xor_line(asm: Path) -> int:
    return next(i for i, l in enumerate(asm.read_text().splitlines(), 1) if l.strip() == "xor eax, eax")


@pytest.mark.skipif(sys.platform != "win32", reason="so Windows")
@pytest.mark.parametrize("plats, main, wrapper, sample, pinc", WINDOWS,
                         ids=[f"{'+'.join(p)}-{m}-{'wrap' if w else 'nowrap'}-{'sample' if s else 'blank'}{'-pinc' if pi and not s else ''}"
                              for p, m, w, s, pi in WINDOWS])
def test_generated_project_builds_runs_and_stops_on_asm_breakpoint(tmp_path, plats, main, wrapper, sample, pinc):
    ts = toolchain.resolve()
    if not ts.ready:
        pytest.skip("ferramentas nao instaladas")
    o = _opts(tmp_path, name="proj", platforms=plats, main_lang=main, wrapper=wrapper, sample=sample,
              platform_inc=pinc, toml=sample, git=False)                 # metade sem asmdbg.toml (autodeteccao)
    info = create(o)
    _fill_blank(o)
    out: list[str] = []
    bd = cmakebuild.build(o.root, ts, out=out.append)
    exe = bd / "proj.exe"
    r = subprocess.run([str(exe)], capture_output=True, text=True, env=ts.env())
    assert r.returncode == 0 and r.stdout == ("Ola do asm!\n" if sample else ""), "\n".join(out[-20:])

    from test_server import _resp, _serve

    asm = next((o.root / "src").glob("*.asm"))
    line = _xor_line(asm)
    msgs = _serve([
        {"id": 1, "cmd": "open", "args": {"folder": info["root"]}},
        {"id": 2, "cmd": "check"},
        {"id": 3, "cmd": "break_set", "args": {"file": str(asm), "line": line}},
        {"id": 4, "cmd": "run"},
        {"id": 5, "cmd": "cont"},
    ])
    opened = _resp(msgs, 1)
    assert opened["program"] == str(exe)
    assert [f for f in _resp(msgs, 2)["findings"] if not f.get("suppressed")] == []   # projeto novo sem achados
    hit = _resp(msgs, 4)
    assert hit["reason"] == "breakpoint-hit" and hit["state"]["location"]["line"] == line, hit
    assert Path(hit["state"]["location"]["file"]).name == asm.name
    end = _resp(msgs, 5)
    assert end.get("exited") and end.get("exit_code", 0) == 0, end


def _wsl_ok() -> bool:
    if sys.platform != "win32" or shutil.which("wsl") is None:
        return False
    r = subprocess.run(["wsl", "-d", "archlinux", "--", "bash", "-lc", "command -v cmake ninja nasm gcc"],
                       capture_output=True, text=True)
    return r.returncode == 0


@pytest.mark.skipif(not _wsl_ok(), reason="sem WSL archlinux com cmake/ninja/nasm/gcc")
def test_generated_linux_projects_build_and_run_in_wsl(tmp_path):
    """Lado Linux (verificacao, nao recurso): cada combinacao com Linux compila sem aviso, roda,
    sai PIE e com a pilha nao executavel."""
    script = ["set -u"]
    combos = [c for c in ALLP if "linux" in c[0]]
    for k, (plats, main, wrapper, sample, pinc) in enumerate(combos):
        o = _opts(tmp_path, name=f"l{k}", platforms=plats, main_lang=main, wrapper=wrapper, sample=sample, platform_inc=pinc)
        create(o)
        _fill_blank(o)
        wp = "/mnt/" + str(o.root)[0].lower() + str(o.root)[2:].replace("\\", "/")
        b = f"/tmp/asmdbg_p2_{k}"
        script.append(
            f"rm -rf {b}; cmake -S '{wp}' -B {b} -G Ninja -DCMAKE_BUILD_TYPE=Debug >/dev/null 2>&1 && "
            f"cmake --build {b} > {b}.log 2>&1; bs=$?; {b}/l{k} > {b}.out; rc=$?; "
            f"echo \"R {k} build=$bs warn=$(grep -ci warn {b}.log) out=$(tr -d '\\n' < {b}.out) run=$rc"
            f" stack=$(readelf -lW {b}/l{k} | grep -c 'GNU_STACK.* RW ') pie=$(readelf -h {b}/l{k} | grep -c DYN)\"")

    sh = tmp_path / "build_all.sh"
    sh.write_bytes(("\n".join(script) + "\n").encode())                   # LF: roda no bash do WSL
    wsh = "/mnt/" + str(sh)[0].lower() + str(sh)[2:].replace("\\", "/")
    r = subprocess.run(["wsl", "-d", "archlinux", "--", "bash", "-l", wsh], capture_output=True, text=True, timeout=600)
    rows = [l for l in r.stdout.splitlines() if l.startswith("R ")]
    assert len(rows) == len(combos) == 24, r.stdout + r.stderr
    for row, (plats, main, wrapper, sample, pinc) in zip(rows, combos):
        want = "out=Ola do asm!" if sample else "out= "
        assert "build=0 warn=0" in row and want in row and "run=0" in row and "stack=1" in row and "pie=1" in row, \
            (row, plats, main, wrapper, sample)


# ---------------------------------------------------------------- P3: projeto GUI (SDL3)

GUI = list(itertools.product((("windows", "linux"), ("windows",)), ("asm", "c"), (False, True), (True, False)))
WINDOW_PROBE = r"""
import ctypes, os, subprocess, sys, time
from ctypes import wintypes
u = ctypes.WinDLL("user32")
exe, title = sys.argv[1], sys.argv[2]
p = subprocess.Popen([exe], cwd=os.path.dirname(exe))
hwnd = None
Proc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
for _ in range(150):
    found = []
    def cb(h, l):
        pid = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value == p.pid and u.IsWindowVisible(h):
            buf = ctypes.create_unicode_buffer(256)
            u.GetWindowTextW(h, buf, 256)
            if buf.value == title:
                found.append(h)
        return True
    u.EnumWindows(Proc(cb), 0)
    if found:
        hwnd = found[0]
        break
    if p.poll() is not None:
        break
    time.sleep(0.1)
if hwnd:
    time.sleep(0.5)
    u.PostMessageW(hwnd, 0x0010, 0, 0)   # WM_CLOSE -> SDL_EVENT_QUIT
try:
    code = p.wait(15)
except subprocess.TimeoutExpired:
    p.kill()
    code = "timeout"
print(f"window={bool(hwnd)} exit={code}")
"""


def test_gui_files(tmp_path):
    f = files_for(_opts(tmp_path, kind="gui"))
    assert sorted(f) == [".gitignore", "CMakeLists.txt", "asmdbg.toml", "includes/platform.inc", "includes/sdl.inc", "src/main.asm"]
    cm = f["CMakeLists.txt"]
    assert "cmake_minimum_required(VERSION 3.24)" in cm and "SDL3-devel-3.4.22-mingw.zip" in cm
    assert "URL_HASH SHA256=18ae5d4d6fd5ee3d2f1b1333d317f849a3e0ac4dc1c607e2d8adc20a652ad24f" in cm
    assert "find_package(SDL3 CONFIG QUIET)" in cm and "SDL3-3.4.22.tar.gz" in cm and "copy_if_different $<TARGET_FILE:SDL3::SDL3>" in cm
    assert "target_link_libraries(demo PRIVATE SDL3::SDL3)" in cm and "libx11-dev" in cm
    inc = f["includes/platform.inc"]
    assert "mov qword [rsp+32], %1" in inc and "mov r8, %1" in inc and "extern puts" not in inc
    asm = f["src/main.asm"]
    assert "SET_ARG5 rax" in asm and "call EXTCALL(SDL_CreateWindowAndRenderer)" in asm and "SDL_EVENT_QUIT" in asm
    assert "sub rsp, SHADOW + 24" in asm and "SDL_Init" in f["asmdbg.toml"]
    w = files_for(_opts(tmp_path, kind="gui", wrapper=True, main_lang="c"))
    assert "SYSV bool SDL_CreateWindowAndRenderer_sysv(" in w["wrapper/wrapper_sysv.c"] and "#include <SDL3/SDL.h>" in w["wrapper/wrapper_sysv.c"]
    assert "%define SDL_Init                     SDL_Init_sysv" in w["includes/sdl.inc"]
    assert "mov r8, rax" in w["src/demo.asm"] and "SET_ARG5" not in w["src/demo.asm"]
    blank = files_for(_opts(tmp_path, kind="gui", sample=False, wrapper=True))
    assert sorted(blank) == [".gitignore", "CMakeLists.txt", "asmdbg.toml", "src/main.asm", "wrapper/wrapper_sysv.c"]
    assert blank["src/main.asm"] == blank["wrapper/wrapper_sysv.c"] == "" and "SDL3::SDL3" in blank["CMakeLists.txt"]
    lin = files_for(_opts(tmp_path, kind="gui", platforms=("linux",)))
    assert "mingw" not in lin["CMakeLists.txt"] and "find_package(SDL3 CONFIG QUIET)" in lin["CMakeLists.txt"]


@pytest.mark.skipif(NASM is None, reason="precisa de nasm")
def test_every_generated_gui_asm_assembles(tmp_path):
    n = 0
    for fmt in ("win64", "elf64"):
        for plats, main, wrapper, sample in GUI + [(("linux",), m, w, s) for _, m, w, s in GUI[:8]]:
            if ("windows" if fmt == "win64" else "linux") not in plats:
                continue
            o = _opts(tmp_path / f"{fmt}{n}", platforms=plats, main_lang=main, wrapper=wrapper, sample=sample, kind="gui")
            create(o)
            asm = next((o.root / "src").glob("*.asm"))
            args = [NASM, "-f", fmt, "-I", str(o.root / "includes") + "/", "-o", str(tmp_path / "x.o"), str(asm)]
            if fmt == "win64":
                args.insert(1, "-DWIN32")
            r = subprocess.run(args, capture_output=True, text=True)
            assert r.returncode == 0 and not r.stderr.strip(), (fmt, plats, main, wrapper, sample, r.stderr)
            n += 1
    assert n == 32


@pytest.mark.parametrize("toml", [True, False], ids=["toml", "autodetect"])
def test_new_projects_open_without_findings(tmp_path, toml):
    """Projeto recem-criado nao pode abrir com erro do analisador. Antes: GUI sem wrapper e sem
    asmdbg.toml dava 10 HYG001 no sdl.inc (a autodeteccao nao sabia que o CMake liga o SDL3)."""
    import io

    from asmdbg.ui.server import Server

    combos = [(k, m, w, s) for k in ("cli", "gui") for m in ("asm", "c") for w in (False, True) for s in (True, False)]
    for kind, main, wrapper, sample in combos:
        o = _opts(tmp_path / f"{kind}{main}{int(wrapper)}{int(sample)}", main_lang=main, wrapper=wrapper, sample=sample,
                  kind=kind, toml=toml)
        create(o)
        srv = Server(out=io.StringIO())
        srv.cmd_open(folder=str(o.root))
        found = [(f["id"], f["message"]) for f in srv.cmd_check()["findings"]]
        assert not found, (kind, main, wrapper, sample, found)


@pytest.mark.skipif(NASM is None, reason="precisa de nasm")
@pytest.mark.parametrize("sample", [True, False], ids=["exemplo", "branco"])
def test_dos_com_project(tmp_path, sample, monkeypatch):
    """Tipo DOS .COM: sem CMake/C; 'tools build' so roda o nasm -f bin; analise sem regras de x86-64;
    executar roda no emulador de DOS do asmdbg."""
    import io

    from asmdbg.toolchain import combuild
    from asmdbg.ui.server import Server

    o = _opts(tmp_path, name="dosprog", kind="com", sample=sample, toml=False, wrapper=True, main_lang="c",
              platforms=())                              # opcoes que nao valem no .COM sao ignoradas
    info = create(o)
    assert info["files"] == [".gitignore", "asmdbg.toml", "src/main.asm"]
    cfg = ProjectConfig.load(o.root / "asmdbg.toml")
    assert cfg.is_com and cfg.nasm_format == "bin" and cfg.output == o.root / "build" / "dosprog.com"
    src = (o.root / "src" / "main.asm").read_text()
    assert (src.startswith("bits 16\norg 100h") and "int 21h" in src) if sample else src == ""
    lines: list[str] = []
    code, out = combuild.build_com(cfg, NASM, out=lines.append)
    assert code == 0 and out == cfg.output and lines[-1].startswith("compilado:"), lines
    data = out.read_bytes()
    if sample:   # mov ah,09h / mov dx,msg (org 100h: msg em 010Ch) / int 21h / mov ax,4C00h / int 21h
        assert data[:12] == bytes.fromhex("b409ba0c01cd21b8004ccd21") and data.endswith(b"Ola do DOS!\r\n$")
    else:
        assert data == b""
    srv = Server(out=io.StringIO())
    opened = srv.cmd_open(folder=str(o.root))
    assert opened["target"] == "com" and opened["output"] == str(cfg.output) and opened["program"] == str(cfg.output)
    assert srv.cmd_check()["findings"] == []
    # .COM sem 'section': dados junto do codigo sao o normal na imagem crua (antes: SEC002 de win64/elf64)
    (o.root / "src" / "main.asm").write_text(
        "bits 16\norg 100h\n\nstart:\n    mov ah, 0x09\n    mov dx, msg\n    int 0x21\n    call print\n"
        "    mov ax, 0x4C00\n    int 0x21\n\nprint:\n    push bx\n    pop bx\n    ret\n\n"
        "msg db \"Hello, DOS!\", 13, 10, \"$\"\n", newline="\n")
    assert srv.cmd_check()["findings"] == []
    (o.root / "src" / "main.asm").write_text(src, newline="\n")
    # X2: o .COM roda no emulador do asmdbg (antes: recusado)
    res = srv.cmd_run()
    assert res["exited"] and res["exit_code"] == 0, res
    assert "".join(srv.session.stdout) == ("Ola do DOS!\r\n" if sample else "")
    srv._close_session()
    # erro de montagem: o build falha sem deixar .COM e o analisador ja acusa ao salvar (BLD001 com -f bin)
    (o.root / "src" / "main.asm").write_text(src + "    movx ax, bx\n", newline="\n")
    bad_line = (src + "    movx ax, bx\n").count("\n")
    lines.clear()
    code, out = combuild.build_com(ProjectConfig.load(o.root / "asmdbg.toml"), NASM, out=lines.append)
    assert code != 0 and not out.exists()
    assert any(f"main.asm:{bad_line}: error:" in l for l in lines), lines
    found = [(f["id"], f["location"]["line"]) for f in srv.cmd_check()["findings"]]
    assert found == [("BLD001", bad_line)], found
    assert "-f bin" in srv.cmd_check()["findings"][0]["message"]


def test_dos_com_cli(tmp_path):
    from asmdbg import toolchain

    if toolchain.resolve().get("nasm") is None:
        pytest.skip("NASM do asmdbg nao instalado")
    run = lambda *a: subprocess.run([sys.executable, "-m", "asmdbg", *a], capture_output=True, text=True,
                                    cwd=Path(__file__).resolve().parents[1])
    r = run("new", "dosprog", "--com", "--dir", str(tmp_path))
    assert r.returncode == 0 and "asmdbg.toml" in r.stdout, r.stderr
    r = run("tools", "configure", str(tmp_path / "dosprog"))
    assert r.returncode == 0 and "nao ha configure" in r.stdout
    r = run("tools", "build", str(tmp_path / "dosprog"), "--clean")
    assert r.returncode == 0 and "compilado:" in r.stdout and (tmp_path / "dosprog" / "build" / "dosprog.com").stat().st_size == 26


def test_autodetect_accepts_only_libraries_the_cmake_links(tmp_path):
    from asmdbg.ui.project import autodetect, cmake_lib_externs

    assert cmake_lib_externs("find_package(SDL3 CONFIG)\ntarget_link_libraries(x PRIVATE SDL3::SDL3)")[0] == ["SDL_*"]
    assert cmake_lib_externs("# usa SDL3 um dia\nadd_executable(x main.c)") == ([], [])
    o = _opts(tmp_path, kind="gui", wrapper=False, toml=False)
    create(o)
    (o.root / "src" / "main.asm").write_text(
        (o.root / "src" / "main.asm").read_text().replace("global main", "extern nao_existe\nglobal main"), newline="\n")
    info = autodetect(o.root)
    assert "SDL_*" in info["data"]["known_externs"] and any("SDL3" in n for n in info["notes"])
    import io

    from asmdbg.ui.server import Server

    srv = Server(out=io.StringIO())
    srv.cmd_open(folder=str(o.root))
    ids = [(f["id"], f.get("subject")) for f in srv.cmd_check()["findings"]]
    assert ("HYG001", "nao_existe") in ids and all(s != "SDL_Init" for _, s in ids), ids


@pytest.mark.skipif(sys.platform != "win32", reason="so Windows")
@pytest.mark.parametrize("main, wrapper, sample", [(m, w, s) for m in ("asm", "c") for w in (False, True) for s in (True, False)],
                         ids=lambda v: str(v))
def test_gui_project_builds_and_opens_window(tmp_path, main, wrapper, sample):
    """Criterio da P3 (Windows): baixa o SDL3 (SHA256), compila, a DLL vai para o lado do exe e o sample
    abre a janela; WM_CLOSE vira SDL_EVENT_QUIT e o programa sai com 0. Sem sample: compila e sai com 0.
    O analisador nao acha nada no projeto novo."""
    ts = toolchain.resolve()
    if not ts.ready:
        pytest.skip("ferramentas nao instaladas")
    o = _opts(tmp_path, name="jogo", platforms=("windows", "linux"), main_lang=main, wrapper=wrapper, sample=sample, kind="gui")
    create(o)
    _fill_blank(o)
    out: list[str] = []
    try:
        bd = cmakebuild.build(o.root, ts, out=out.append)
    except RuntimeError:
        if any("download" in l.lower() and "error" in l.lower() for l in out):
            pytest.skip("sem rede para baixar o SDL3")
        raise AssertionError("\n".join(out[-30:]))
    exe = bd / "jogo.exe"
    assert (bd / "SDL3.dll").is_file()
    if sample:
        r = subprocess.run([sys.executable, "-c", WINDOW_PROBE, str(exe), "asmdbg + SDL3"], capture_output=True, text=True, timeout=60)
        assert r.stdout.strip() == "window=True exit=0", r.stdout + r.stderr
    else:
        assert subprocess.run([str(exe)], timeout=30).returncode == 0
    from asmdbg import api

    assert api.check(ProjectConfig.load(o.root / "asmdbg.toml")) == []


@pytest.mark.skipif(not _wsl_ok(), reason="sem WSL archlinux com cmake/ninja/nasm/gcc")
def test_gui_projects_build_and_run_in_wsl(tmp_path):
    """Lado Linux (verificacao): com o SDL3 do sistema compila sem aviso; o sample fica no laco ate o
    SIGTERM (que o SDL transforma em SDL_EVENT_QUIT) e sai com 0."""
    r = subprocess.run(["wsl", "-d", "archlinux", "--", "bash", "-lc", "pacman -Q sdl3 || test -d /usr/lib/cmake/SDL3"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        pytest.skip("SDL3 nao instalado no WSL")
    script = ["set -u"]
    combos = [c for c in GUI if c[0] == ("windows", "linux")]
    for k, (plats, main, wrapper, sample) in enumerate(combos):
        o = _opts(tmp_path, name=f"g{k}", platforms=plats, main_lang=main, wrapper=wrapper, sample=sample, kind="gui")
        create(o)
        _fill_blank(o)
        wp = "/mnt/" + str(o.root)[0].lower() + str(o.root)[2:].replace("\\", "/")
        b = f"/tmp/asmdbg_p3_{k}"
        script.append(f"rm -rf {b}; cmake -S '{wp}' -B {b} -G Ninja >/dev/null 2>&1 && cmake --build {b} > {b}.log 2>&1; "
                      f"bs=$?; timeout --preserve-status -s TERM 3 {b}/g{k} >/dev/null 2>&1; rc=$?; "
                      f"echo \"R {k} build=$bs warn=$(grep -ci warn {b}.log) run=$rc\"")
    sh = tmp_path / "gui.sh"
    sh.write_bytes(("\n".join(script) + "\n").encode())
    wsh = "/mnt/" + str(sh)[0].lower() + str(sh)[2:].replace("\\", "/")
    r = subprocess.run(["wsl", "-d", "archlinux", "--", "bash", "-l", wsh], capture_output=True, text=True, timeout=600)
    rows = [l for l in r.stdout.splitlines() if l.startswith("R ")]
    assert len(rows) == len(combos) == 8, r.stdout + r.stderr
    for row in rows:
        assert row.endswith("build=0 warn=0 run=0"), row
