"""C core, phase C2 (core/dos/omf, mz): the C OMF linker against the Python one.

Each scenario assembles a few sources with the toolchain's NASM (-f obj) and links them on both
sides: core/tests/dos_omf_tool runs the C linker, python_link() the one in asmdbg/dos/omf.py. The
printed facts (output segments, where each object's segments landed, public symbols, entry point,
stack, relocations, image size, warnings, groups) must be the same, and so must the .EXE and .map
files byte for byte, or the error message when the link fails. The `asmdbg link --info` summaries
of the objects and of the program are compared as well.

Skipped without the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

from asmdbg.dos.omf import OmfError, describe_mz, describe_obj, link, read_obj
from asmdbg.toolchain import resolve
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 (fixture)

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

DOS_OMF_TOOL = BUILD / "tests" / "dos_omf_tool.exe"

MAIN = """bits 16
extern imprime
global msg, contador

segment code

..start:
    mov ax, data
    mov ds, ax
    mov dx, msg
    call imprime
    call far longe
    inc word [contador]
    mov ax, [tabela+2]
    mov [copia], ax
    mov ax, seg longe
    mov [copia+2], ax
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
ponteiro: dd longe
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

GROUPED = """bits 16
group dgroup dados bss
extern outro, buf_comum
common pequeno 32
segment code
..start:
    mov ax, dgroup
    mov ds, ax
    mov ax, [valor]
    mov [zeros], ax
    mov ax, seg outro
    mov es, ax
    mov cx, [es:outro]
    mov [buf_comum], cx
    mov ax, 4C00h
    int 21h
segment dados public class=DATA
valor: dw 1234h
segment bss public class=BSS
zeros: resw 4
segment stack stack class=STACK
    resb 128
"""

OTHER = """bits 16
global outro
common buf_comum 16
common grande 300
segment far_dados private class=FAR_DATA
outro: dw 0BEEFh
"""

RECIPE_MAIN = """bits 16
group dgroup dados bss
extern desenha
global placar
segment code
..start:
    mov ax, dgroup
    mov ds, ax
    call desenha
    mov al, [placar]
    mov ah, 4Ch
    int 21h
segment dados public class=DATA
placar: dw 0
segment bss public class=BSS
buffer: resb 1024
segment stack stack class=STACK
    resb 512
"""

RECIPE_VIDEO = """bits 16
group dgroup dados
extern placar
global desenha
segment code
desenha:
    inc word [placar]
    ret
segment dados public class=DATA align=16
cor: db 0Fh
"""

MIXED = """bits 16
segment code
..start:
    mov bx, perto wrt code32
    jmp far longe32
perto:
    mov ax, 4C00h
    int 21h
segment code32 use32 class=CODE
bits 32
longe32:
    mov eax, [tabela]
    call longe32
    jmp near longe32
tabela: dd tabela
    dd longe32
segment comum common class=DATA
    dw 1, 2, 3
segment stack stack
    resb 64
"""

MIXED_OTHER = """bits 16
segment comum common class=DATA
    dw 9
segment code
    times 3 db 90h
"""

LATIN1 = b"""bits 16
global v\xe9u
segment dad\xe9s public class=D\xc1DOS
v\xe9u: db 1
segment code
..start:
    mov ax, dad\xe9s
    ret
"""


def assemble(folder: Path, name: str, source: str | bytes) -> Path:
    asm = folder / f"{name}.asm"
    asm.write_bytes(source if isinstance(source, bytes) else source.encode())
    obj = folder / f"{name}.obj"
    result = subprocess.run([NASM, "-f", "obj", "-o", str(obj), str(asm)], capture_output=True,
                            text=True)
    assert result.returncode == 0, result.stderr
    return obj


def run_tool(*args: str) -> str:
    result = subprocess.run([str(DOS_OMF_TOOL), *args], capture_output=True)
    assert result.returncode in (0, 1), result.stderr.decode("utf-8", "replace")
    return result.stdout.decode("utf-8").replace("\r\n", "\n")


def python_link(objects: list[Path], output: Path, map_file: Path | None) -> str:
    try:
        res = link([read_obj(o.read_bytes(), str(o)) for o in objects])
    except OmfError as e:
        return f"erro: {e}\n"
    output.write_bytes(res.exe)
    if map_file is not None:
        map_file.write_text(res.map_text(), encoding="utf-8", newline="\n")
    lines = [f"segment {s.name}|{s.cls}|{s.combine}|{s.align}|{s.start}|{s.size}|{int(s.use32)}"
             for s in res.segments]
    lines += [f"contribution {m}|{name}|{linear}" for (m, name), linear in res.contribs.items()]
    lines += [f"public {name}|{frame}|{offset}" for name, (frame, offset) in res.publics.items()]
    lines.append(f"entry {res.entry[0]} {res.entry[1]}")
    lines.append(f"stack {res.stack[0]} {res.stack[1]}")
    lines += [f"relocation {seg} {off}" for seg, off in res.relocs]
    lines.append(f"image {res.image_size}")
    lines += [f"warning {w}" for w in res.warnings]
    lines += [f"group {name} {frame}" for name, frame in res.groups.items()]
    return "\n".join(lines) + "\n"


def python_describe(path: Path) -> str:
    data = path.read_bytes()
    try:
        text = describe_mz(data) if data[:2] in (b"MZ", b"ZM") else describe_obj(read_obj(data, str(path)))
    except OmfError as e:
        return f"erro: {e}\n"
    return text + "\n"


def compare_link(folder: Path, objects: list[Path], with_map: bool = True) -> str:
    """Links on both sides and checks that everything matches; returns the printed facts."""
    c_exe, py_exe = folder / "c.exe", folder / "py.exe"
    c_map, py_map = folder / "c.map", folder / "py.map"
    for old in (c_exe, py_exe, c_map, py_map):
        old.unlink(missing_ok=True)
    c_out = run_tool("link", str(c_exe), str(c_map) if with_map else "-", *map(str, objects))
    py_out = python_link(objects, py_exe, py_map if with_map else None)
    assert c_out == py_out
    if not py_out.startswith("erro"):
        assert c_exe.read_bytes() == py_exe.read_bytes()
        if with_map:
            assert c_map.read_bytes() == py_map.read_bytes()
        else:
            assert not c_map.exists()
        assert run_tool("describe", str(c_exe)) == python_describe(py_exe)
    for obj in objects:
        assert run_tool("describe", str(obj)) == python_describe(obj)
    return py_out


def test_two_objects_far_calls_and_relocations(tmp_path):
    out = compare_link(tmp_path, [assemble(tmp_path, "main", MAIN), assemble(tmp_path, "lib", LIB)])
    assert out.count("relocation") == 3 and "public imprime" in out


def test_groups_commons_and_private_segments(tmp_path):
    objects = [assemble(tmp_path, "g", GROUPED), assemble(tmp_path, "h", OTHER)]
    out = compare_link(tmp_path, objects)
    assert "group DGROUP" in out and "public grande" in out
    out = compare_link(tmp_path, objects[::-1])         # the other order changes the layout
    assert "group DGROUP" in out


def test_contribution_alignment_and_dgroup_recipe(tmp_path):
    objects = [assemble(tmp_path, "main", RECIPE_MAIN), assemble(tmp_path, "video", RECIPE_VIDEO)]
    compare_link(tmp_path, objects)
    compare_link(tmp_path, objects[::-1], with_map=False)


def test_lidata_public_join_and_no_stack(tmp_path):
    a = assemble(tmp_path, "c1", "segment code\n..start:\n mov ax, 4C00h\n int 21h\n"
                                 "segment dados public\n times 40 db 7\n")
    b = assemble(tmp_path, "c2", "segment dados public\nv: dw 1234h\n")
    out = compare_link(tmp_path, [a, b])
    assert "warning sem segmento de pilha" in out


def test_use32_and_common_combine(tmp_path):
    objects = [assemble(tmp_path, "mixed", MIXED), assemble(tmp_path, "other", MIXED_OTHER)]
    out = compare_link(tmp_path, objects)
    assert "|1\n" in out                                 # the use32 segment


def test_big_segment_warnings(tmp_path):
    big = assemble(tmp_path, "big", "segment code\n..start:\n jmp fim\n times 70000 db 0\n"
                                    "fim: mov ax, [fim]\nsegment stack stack\n resb 16\n")
    out = compare_link(tmp_path, [big])
    assert "passa de 64 KiB" in out


def test_latin1_names(tmp_path):
    compare_link(tmp_path, [assemble(tmp_path, "latin", LATIN1)])


@pytest.mark.parametrize("sources, message", [
    ([("a", "extern nada, outro\nsegment code\n..start:\n call nada\n call outro\n")],
     "simbolo externo sem definicao"),
    ([("b", "segment code\nx: ret\n")], "..start"),
    ([("c", "segment code\n..start: ret\n"), ("d", "segment code\n..start: ret\n")],
     "mais de um ponto de entrada"),
    ([("e", "global x\nsegment code\n..start:\nx: ret\n"), ("f", "global x\nsegment code\nx: ret\n")],
     "definido em mais de um objeto"),
    ([("g", "segment tela absolute=0B800h\nx: resb 1\nsegment code\n..start: ret\n")], "absoluto"),
])
def test_link_errors(tmp_path, sources, message):
    objects = [assemble(tmp_path, name, text) for name, text in sources]
    out = compare_link(tmp_path, objects)
    assert out.startswith("erro: ") and message in out


def test_not_an_object_or_program(tmp_path):
    junk = tmp_path / "junk.obj"
    junk.write_bytes(b"MZ\x00")
    assert run_tool("describe", str(junk)) == python_describe(junk)
