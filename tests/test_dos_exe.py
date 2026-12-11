"""X7: programa DOS .EXE (nasm -f obj + linker OMF do asmdbg): link, carga MZ, depuracao e regras."""

from __future__ import annotations

import struct
import subprocess
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.dos.machine import PSP_SEG, Machine
from asmdbg.dos.omf import OmfError, link, parse_mz, read_obj
from asmdbg.toolchain import resolve

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(NASM is None, reason="precisa do nasm do asmdbg")

MAIN = """bits 16
extern imprime
global msg, contador

segment code

..start:
    mov ax, data
    mov ds, ax
    mov dx, msg
    call imprime                ; near, no mesmo segmento (outra unidade)
    call far longe              ; far: CS:IP na pilha
    inc word [contador]
    mov ax, [tabela+2]          ; offset de 'longe' gravado pelo linker
    mov [copia], ax
    mov ax, seg longe
    mov [copia+2], ax
fim:
    mov ax, 4C00h
    int 21h

segment code2
longe:
    inc word [contador]
    retf

segment data
msg: db "oi do exe$"
contador: dw 0
tabela: dw 0, longe
copia: dw 0, 0

segment stack stack
    resb 512
"""

LIB = """bits 16
global imprime
segment code
imprime:
    mov ah, 09h
    int 21h
    ret
"""


def _project(tmp_path: Path, main: str = MAIN, lib: str | None = LIB) -> ProjectConfig:
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "src" / "main.asm").write_text(main, encoding="utf-8", newline="\n")
    sources = '"src/main.asm"'
    if lib is not None:
        (root / "src" / "lib.asm").write_text(lib, encoding="utf-8", newline="\n")
        sources += ', "src/lib.asm"'
    (root / "asmdbg.toml").write_text(f'target = "exe"\nsources = [{sources}]\noutput = "build/prog.exe"\n'
                                      'entry_points = ["..start"]\n', encoding="utf-8")
    return ProjectConfig.load(root / "asmdbg.toml")


def _build(cfg: ProjectConfig) -> Path:
    from asmdbg.toolchain.combuild import build_dos

    lines: list[str] = []
    code, out = build_dos(cfg, NASM, out=lines.append)
    assert code == 0, "\n".join(lines)
    return out


def _obj(tmp_path: Path, name: str, src: str) -> Path:
    p = tmp_path / f"{name}.asm"
    p.write_text(src, encoding="utf-8", newline="\n")
    o = tmp_path / f"{name}.obj"
    r = subprocess.run([NASM, "-f", "obj", "-o", str(o), str(p)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return o


def test_config_and_format(tmp_path):
    cfg = _project(tmp_path)
    assert cfg.is_exe and cfg.is_dos and not cfg.is_com
    assert cfg.nasm_format == "obj"


def test_link_layout_relocations_and_entry(tmp_path):
    cfg = _project(tmp_path)
    exe = _build(cfg)
    data = exe.read_bytes()
    h = parse_mz(data)
    assert data[:2] == b"MZ" and h["crlc"] >= 3          # mov ax, data / call far / seg longe (e dw longe nao)
    assert exe.with_suffix(".map").is_file()
    assert "..start" not in exe.with_suffix(".map").read_text()   # entrada vem do MODEND, nao de publico
    # SS:SP no fim da pilha de 512 bytes
    assert h["sp"] % 16 == 0 or h["sp"] >= 512


def test_exe_runs_with_far_calls_and_relocations(tmp_path):
    cfg = _project(tmp_path)
    exe = _build(cfg)
    m = Machine(exe.parent, timer=False, blocking_input=False)
    m.load_program_file(exe)
    assert m.is_exe and m.cpu.s[3] == PSP_SEG and m.cpu.s[0] == PSP_SEG   # DS = ES = PSP na entrada
    st = m.run(limit=100_000)
    assert st.reason == "exited" and m.exit_code == 0, st
    assert "".join(m.output).startswith("oi do exe")
    from asmdbg.dos.srcmap import dos_source_map

    smap, tables = dos_source_map(cfg)
    assert len(tables) == 2
    cont = smap.symbol_address("contador")
    assert m.read(cont, 2) == b"\x02\x00"
    copia = m.read(smap.symbol_address("copia"), 4)
    off, seg = struct.unpack("<HH", copia)
    assert (seg << 4) + off == smap.symbol_address("longe")


def test_source_map_lines_and_breakpoints(tmp_path):
    from asmdbg.dos.session import DosSession

    cfg = _project(tmp_path)
    exe = _build(cfg)
    s = DosSession(exe, config=cfg, timer=False)
    main = cfg.root / "src" / "main.asm"
    lib = cfg.root / "src" / "lib.asm"
    s.start()
    start = s.symbol_address("..start")
    assert s.machine.pc() == start
    cl = s.asm_line(start)
    assert cl is not None and cl.site.file == main.resolve() and "mov ax, data" in cl.text
    # breakpoint em outra unidade (lib.asm) e em outro segmento de codigo (code2)
    line_lib = next(i for i, t in enumerate(LIB.splitlines(), 1) if "int 21h" in t)
    line_far = next(i for i, t in enumerate(MAIN.splitlines(), 1) if "inc word [contador]" in t and "    " in t)
    s.break_insert(f"{lib}:{line_lib}")
    stop = s.cont()
    cl = s.asm_line(s.machine.pc())
    assert cl is not None and cl.site.file == lib.resolve() and cl.site.line == line_lib, stop
    frames = s.full_backtrace()
    assert len(frames) >= 2                                  # imprime <- ..start (call near)
    longe_line = next(i for i, t in enumerate(MAIN.splitlines(), 1) if t.startswith("longe:")) + 1
    s.break_insert(f"{main}:{longe_line}")
    s.cont()
    cl = s.asm_line(s.machine.pc())
    assert cl is not None and cl.site.line == longe_line
    frames = s.full_backtrace()
    assert any(f.addr is not None for f in frames[1:])      # retorno do call far reconhecido
    assert s.cont().reason in ("exited-normally", "exited")
    del line_far


def test_int20_in_exe_stops_with_explanation(tmp_path):
    prog = """bits 16
segment code
..start:
    int 20h
segment stack stack
    resb 64
"""
    cfg = _project(tmp_path, prog, None)
    exe = _build(cfg)
    m = Machine(exe.parent, timer=False, blocking_input=False)
    m.load_program_file(exe)
    st = m.run(limit=1000)
    assert st.reason == "fault" and "PSP" in (st.message or ""), st


def test_linker_errors(tmp_path):
    a = _obj(tmp_path, "a", "extern nada\nsegment code\n..start:\n call nada\n")
    with pytest.raises(OmfError, match="nada"):
        link([read_obj(a.read_bytes(), str(a))])
    b = _obj(tmp_path, "b", "segment code\nx: ret\n")
    with pytest.raises(OmfError, match="..start"):
        link([read_obj(b.read_bytes(), str(b))])


def test_lidata_and_common_segments(tmp_path):
    a = _obj(tmp_path, "c1", "segment code\n..start:\n mov ax, 4C00h\n int 21h\n"
                             "segment dados public\n times 40 db 7\nsegment stack stack\n resb 16\n")
    b = _obj(tmp_path, "c2", "segment dados public\nv: dw 1234h\n")
    res = link([read_obj(a.read_bytes(), "c1"), read_obj(b.read_bytes(), "c2")])
    dados = next(s for s in res.segments if s.name == "dados")
    assert dados.size == 42                          # as duas contribuicoes concatenadas
    img = res.exe[parse_mz(res.exe)["cparhdr"] * 16:]
    assert img[dados.start:dados.start + 40] == b"\x07" * 40
    assert img[dados.start + 40:dados.start + 42] == b"\x34\x12"


def test_dos_rules_for_exe(tmp_path):
    from asmdbg.api import check

    bad = """bits 16
segment code
..start:
    mov ah, 09h
    mov dx, msg
    int 21h                     ; DS ainda e o PSP
    ret                         ; nao ha retorno no .EXE
segment data
msg: db "x$"
segment stack stack
    resb 64
"""
    ids = sorted(f.id for f in check(_project(tmp_path / "b", bad, None)))
    assert ids == ["DOS004", "DOS005"], ids
    good = """bits 16
segment code
..start:
    mov ax, data
    mov ds, ax
    mov ah, 09h
    mov dx, msg
    int 21h
    mov ax, 4C00h
    int 21h
segment data
msg: db "x$"
segment stack stack
    resb 64
"""
    assert [f.id for f in check(_project(tmp_path / "g", good, None))] == []


def test_new_exe_project_builds_and_runs(tmp_path):
    from asmdbg.newproject import NewProjectOptions, create

    o = NewProjectOptions(name="hello", location=tmp_path, kind="exe", git=False)
    info = create(o)
    assert "asmdbg.toml" in info["files"]
    cfg = ProjectConfig.load(o.root / "asmdbg.toml")
    assert cfg.is_exe
    exe = _build(cfg)
    m = Machine(exe.parent, timer=False, blocking_input=False)
    m.load_program_file(exe)
    assert m.run(limit=100_000).reason == "exited"
    assert "".join(m.output).startswith("Ola do DOS (.EXE)!")
    from asmdbg.api import check

    assert check(cfg) == []
