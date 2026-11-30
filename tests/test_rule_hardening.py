"""Revisao R1 das regras: comportamentos que nao cabem num caso bad/good do corpus
(configuracao, supressao, deduplicacao, contagens agrupadas) e regressoes pontuais."""

from __future__ import annotations

import shutil
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.config import ProjectConfig

NASM = shutil.which("nasm")
pytestmark = pytest.mark.skipif(NASM is None, reason="nasm nao encontrado no PATH")

HDR = "bits 64\ndefault rel\n"


def _check(tmp_path: Path, source: str, **cfg):
    (tmp_path / "a.asm").write_text(HDR + source, encoding="utf-8")
    data = {"sources": ["a.asm"], "default_abi": "sysv", "internal_abi": "sysv", **cfg}
    return api.check(ProjectConfig.from_dict(data, tmp_path))


def _keys(findings):
    return sorted((f.id, f.location.line) for f in findings)


def test_two_registers_on_the_same_line_are_two_findings(tmp_path):
    got = _check(tmp_path, """global F
extern ext
section .text
F:
    push rbx
    mov ecx, 1
    mov edx, 2
    call ext
    add ecx, edx
    pop rbx
    ret
""", known_externs=["ext"])
    abi2 = [f for f in got if f.id == "ABI002"]
    assert sorted(str(f.subject) for f in abi2) == ["rcx", "rdx"]
    assert {f.location.line for f in abi2} == {11}


SRC_EXTERN = """global F
extern unused_thing
extern used_thing
section .text
F:
    jmp used_thing
"""


def test_suppress_by_symbol_and_by_line(tmp_path):
    base = _keys(_check(tmp_path, SRC_EXTERN))
    assert ("HYG003", 4) in base and ("HYG001", 4) in base
    by_name = _keys(_check(tmp_path, SRC_EXTERN, suppress={"a.asm:unused_thing": "HYG001,HYG003"}))
    assert ("HYG003", 4) not in by_name and ("HYG001", 4) not in by_name and ("HYG001", 5) in by_name
    by_line = _keys(_check(tmp_path, SRC_EXTERN, suppress={"a.asm:5": "HYG001"}))
    assert ("HYG001", 5) not in by_line and ("HYG001", 4) in by_line
    by_glob = _check(tmp_path, SRC_EXTERN, suppress={"*.asm:*": "HYG001,HYG003"})
    assert not by_glob


def test_suppress_with_unknown_id_is_an_error(tmp_path):
    with pytest.raises(ValueError, match="ID desconhecido"):
        _check(tmp_path, SRC_EXTERN, suppress={"a.asm:*": "HYG999"})
    with pytest.raises(ValueError, match="chave invalida"):
        _check(tmp_path, SRC_EXTERN, suppress={"a.asm": "HYG003"})


def test_known_externs_accept_wildcards(tmp_path):
    got = _keys(_check(tmp_path, SRC_EXTERN.replace("unused_thing", "SDL_Foo").replace("used_thing", "SDL_Bar"),
                       known_externs=["SDL_*"]))
    assert not [k for k in got if k[0] == "HYG001"]


def test_no_sources_is_an_error_not_a_clean_report(tmp_path):
    cfg = ProjectConfig.from_dict({"sources": ["src/*.asm"]}, tmp_path / "nao_existe")
    with pytest.raises(ValueError, match="nenhum fonte"):
        api.check(cfg)


def test_global_also_declared_extern_is_hyg004(tmp_path):
    got = _keys(_check(tmp_path, """global LoadWAV
extern LoadWAV
global F
section .text
F:
    call LoadWAV
    ret
""", known_externs=["LoadWAV"]))
    assert ("HYG004", 3) in got


def test_stk002_is_one_finding_per_function(tmp_path):
    got = _check(tmp_path, """global main
extern ext
section .text
main:
    call Helper                         ; sem ajuste: Helper entra com e = 0
    ret
Helper:
    call ext
    call ext
    call ext
    ret
""", known_externs=["ext"])
    stk2 = [f for f in got if f.id == "STK002"]
    assert len(stk2) == 1 and stk2[0].location.line == 10
    assert "3 calls alinhados" in stk2[0].message
    assert {r.line for r in stk2[0].related} == {7, 11, 12}  # call que causou + os outros dois


def test_mem003_negative_offset_checks_the_symbol_it_lands_in(tmp_path):
    got = _keys(_check(tmp_path, """global F
section .data
    pad dw 0
    val dd 0
section .text
F:
    mov ax, [val - 2]                   ; le pad inteiro: ok
    mov eax, [val - 2]                  ; 4 bytes a partir de pad (2 bytes)
    ret
"""))
    assert [k for k in got if k[0] == "MEM003"] == [("MEM003", 10)]


def test_field_offset_and_array_fields(tmp_path):
    got = _keys(_check(tmp_path, """struc Rec
    .name: resb 16
    .val:  resd 4
endstruc
global recs
global F
section .bss
    recs resb Rec_size * 4
section .text
F:
    lea rbx, [recs]
    mov al, [rbx + Rec.name + 3]        ; byte de um campo char[16]: ok
    mov byte [rbx + Rec.name], 0        ; elemento inteiro do array: ok
    mov eax, [rbx + Rec.val + 12]       ; ultimo dword do campo: ok
    mov rax, [rbx + Rec.val + 12]       ; 8 bytes a partir de +12 de um campo de 16: passa
    mov eax, [rbx + Rec_size + Rec.val] ; proximo elemento, mesmo campo: ok
    mov word [rbx + Rec.val], 0         ; parcial de um dword
    ret
""", known_externs=[]))
    mem = [k for k in got if k[0].startswith("MEM")]
    assert mem == [("MEM006", 17), ("MEM007", 19)]


def test_function_abi_from_abi_rule_applies_to_definitions(tmp_path):
    src = """global main
section .text
main:
    mov rsi, 1                          ; rsi e callee-saved no Win64 (main e chamada pela CRT)
    xor eax, eax
    ret
"""
    assert not [f for f in _check(tmp_path, src) if f.id == "ABI001"]
    got = _check(tmp_path, src, abi_rule=[{"match": "main", "abi": "win64"}])
    assert [(f.id, f.location.line, f.subject) for f in got if f.id == "ABI001"] == [("ABI001", 6, "rsi")]


def test_stk001_reports_extra_call_chains(tmp_path):
    got = _check(tmp_path, """global A
global B
extern ext
section .text
A:
    push rbx
    call C
    pop rbx
    ret
B:
    sub rsp, 8
    call C
    add rsp, 8
    ret
C:
    call ext                            ; desalinhado vindo de A e de B
    ret
""", known_externs=["ext"])
    stk1 = [f for f in got if f.id == "STK001"]
    assert len(stk1) == 1 and "mais 1 cadeia" in stk1[0].message


# ------------------------------------------------------------------ R2
API_C = """typedef struct Thing Thing;
const char *get_error(void);
void log_msg(const char *fmt, const char *arg);
Thing *Thing_Create(int size);
void Thing_Destroy(Thing *t);
"""


def _check_c(tmp_path: Path, source: str, **cfg):
    (tmp_path / "api.c").write_text(API_C, encoding="utf-8")
    return _check(tmp_path, source, c_sources=["api.c"], **cfg)


def test_abi002_argument_destroyed_by_previous_call(tmp_path):
    got = _check_c(tmp_path, """global F
extern get_error
extern log_msg
section .rodata
    fmt db "erro: %s", 0
section .text
F:
    sub rsp, 8
    lea rdi, [fmt]
    call get_error
    mov rsi, rax
    call log_msg
    add rsp, 8
    ret
""")
    abi2 = [(f.location.line, f.subject) for f in got if f.id == "ABI002"]
    assert abi2 == [(14, "rdi")]  # rsi foi recarregado; rdi nao
    assert not [f for f in got if f.id == "REG001"]  # o achado certo e ABI002, nao valor morto


def test_reg001_respects_outputs_read_by_callers(tmp_path):
    got = _check(tmp_path, """global main
section .text
main:
    sub rsp, 8
    call Pair
    add rsp, 8
    lea eax, [rcx + rax]                ; le a segunda saida de Pair (rcx)
    ret
Pair:
    mov eax, 1
    mov ecx, 2                          ; saida deliberada: nao e valor morto
    ret
""")
    assert not [f for f in got if f.id == "REG001"]


def test_res001_follows_the_pointer_through_a_global(tmp_path):
    src = """global Make
global Release
extern Thing_Create
extern Thing_Destroy
section .bss
    thing resq 1
section .text
Make:
    sub rsp, 8
    mov edi, 4
    call Thing_Create
    mov [thing], rax
    {check}
    mov rdi, [thing]
    call Thing_Destroy
    add rsp, 8
    ret
Release:
    ret
"""
    bad = _check_c(tmp_path, src.format(check=""))
    assert [(f.id, f.location.line) for f in bad if f.id == "RES001"] == [("RES001", 17)]
    good = _check_c(tmp_path, src.format(check="cmp qword [thing], 0"))
    assert not [f for f in good if f.id == "RES001"]


def test_void_call_leaves_rax_destroyed(tmp_path):
    got = _check_c(tmp_path, """global F
extern log_msg
section .text
F:
    sub rsp, 8
    call log_msg
    add rsp, 8
    test eax, eax                       ; log_msg e void: eax e lixo
    ret
""")
    assert [(f.id, f.location.line, f.subject) for f in got if f.id == "ABI002"] == [("ABI002", 10, "rax")]


def test_hint_is_in_every_report_format(tmp_path):
    from asmdbg.catalog import RULES
    from asmdbg.report.formats import to_json, to_sarif, to_text

    got = _check(tmp_path, """global F
section .text
F:
    mov ecx, 3
    xor eax, eax
    ret
""")
    assert [f.id for f in got] == ["REG001"]
    hint = RULES["REG001"].hint
    assert "como corrigir: " + hint in to_text(got)
    assert hint in to_json(got) and hint in to_sarif(got)


def test_inc001_message_points_to_first_include_and_file_to_edit(tmp_path):
    (tmp_path / "types.inc").write_text("NUM equ 3\n", encoding="utf-8")
    f = [f for f in _check(tmp_path, '%include "types.inc"\n%include "types.inc"\nglobal main\nmain:\n    ret\n')
         if f.id == "INC001"]
    assert [(x.location.file, x.location.line) for x in f] == [("a.asm", 4)]
    assert "1a vez em a.asm:3" in f[0].message
    assert "corrija em types.inc (nao neste %include)" in f[0].message
    assert "%ifndef TYPES_INC + %define TYPES_INC antes da primeira linha de codigo e %endif depois da ultima" in f[0].message
    assert [(r.file, r.line) for r in f[0].related] == [("a.asm", 3)]


# ------------------------------------------------------------ S1: secoes e montagem real (BLD001)
def test_bld001_reports_assembly_error_that_nasm_e_does_not_see(tmp_path):
    # nasm -E so pre-processa: simbolo inexistente so falha na montagem.
    got = _check(tmp_path, """global F
section .text
F:
    mov eax, [nao_existe]
    ret
""")
    bld = [f for f in got if f.id == "BLD001"]
    assert [(f.location.file, f.location.line) for f in bld] == [("a.asm", 6)]
    assert "nao monta a.asm" in bld[0].message and "nao_existe" in bld[0].message
    assert "so aparece na compilacao" in bld[0].message


def test_bld001_crash_message_names_debug_flags_and_sections(tmp_path):
    (tmp_path / "d.inc").write_text("tabela:\n    dd 3\n", encoding="utf-8")
    got = _check(tmp_path, """%include "d.inc"
global F
section .rodata
    k dd 2
section .text
F:
    mov eax, [tabela]
    imul eax, [k]
    ret
""", format="win64", nasm_flags=["-g", "-Fcv8"], include_dirs=["."])
    bld = [f for f in got if f.id == "BLD001"]
    assert len(bld) == 1 and bld[0].location.line == 1
    m = bld[0].message
    assert "falha interna" in m and "-g -Fcv8" in m and "sem as flags de debug a unidade monta" in m
    assert ".rodata: a.asm" in m and ".text: a.asm, d.inc" in m
    assert {(r.file, r.line) for r in bld[0].related} >= {("a.asm", 5), ("d.inc", 2)}
    # sem as flags de debug o mesmo fonte monta: so SEC001/SEC002
    assert {f.id for f in _check(tmp_path, (tmp_path / "a.asm").read_text(encoding="utf-8")[len(HDR):],
                                   format="win64", include_dirs=["."])} == {"SEC001", "SEC002"}


def test_sec001_only_for_coff_and_data_sections(tmp_path):
    src = """global F
section .rodata
    k dd 2
section .text
F:
    mov eax, [k]
    ret
"""
    assert [f.id for f in _check(tmp_path, src, format="win64")] == ["SEC001"]
    assert _check(tmp_path, src, format="elf64") == []  # no elf64 .rodata e somente leitura
    sec = _check(tmp_path, src, format="win64")[0]
    assert "section .rdata" in sec.message and "%ifdef WIN32" in sec.message and sec.subject == ".rodata"
    # secao de nome proprio com codigo e intencional
    assert [f.id for f in _check(tmp_path, """global F
section .text.init
F:
    ret
""", format="win64")] == []


def test_nasm_flags_reach_the_build_args(tmp_path):
    from asmdbg.frontend.units import load_units

    (tmp_path / "a.asm").write_text("ret\n", encoding="utf-8")
    cfg = ProjectConfig.from_dict({"sources": ["a.asm"], "format": "win64", "nasm_flags": ["-g", "-Fcv8"]}, tmp_path)
    (u,) = load_units(cfg)
    assert u.build_args()[-2:] == ["-g", "-Fcv8"] and "-g" not in u.nasm_args()


def test_autodetect_reads_debug_flags_from_cmakelists():
    from asmdbg.ui.project import cmake_nasm_flags

    cmake = """project(x C ASM_NASM)
target_compile_options(x PRIVATE
        $<$<COMPILE_LANGUAGE:ASM_NASM>:-g>
        $<$<AND:$<COMPILE_LANGUAGE:ASM_NASM>,$<BOOL:${WIN32}>>:-Fcv8>
        $<$<AND:$<COMPILE_LANGUAGE:ASM_NASM>,$<BOOL:${UNIX}>>:-Fdwarf>)
"""
    assert cmake_nasm_flags(cmake, windows=True) == ["-g", "-Fcv8"]
    assert cmake_nasm_flags(cmake, windows=False) == ["-g", "-Fdwarf"]
    assert cmake_nasm_flags('set(CMAKE_ASM_NASM_FLAGS_DEBUG "-g -F cv8")', windows=True) == ["-g", "-Fcv8"]
    assert cmake_nasm_flags("project(x C)", windows=True) == []


# ------------------------------------------------------------ S2: HYG009 e dica no HYG001
def _multi(tmp_path: Path, files: dict[str, str]):
    for n, src in files.items():
        (tmp_path / n).write_text(HDR + src, encoding="utf-8")
    data = {"sources": sorted(files), "default_abi": "sysv", "internal_abi": "sysv"}
    return api.check(ProjectConfig.from_dict(data, tmp_path))


def test_hyg009_names_owner_and_extern_users(tmp_path):
    got = _multi(tmp_path, {
        "game.asm": "global count\nsection .bss\n    count resd 1\nsection .text\nglobal L\nL:\n    mov dword [count], 1\n    ret\n",
        "menu.asm": "global M\nsection .bss\n    count resd 1\nsection .text\nM:\n    mov dword [count], 2\n    ret\n",
        "render.asm": "extern count\nglobal R\nsection .text\nR:\n    mov eax, [count]\n    ret\n",
    })
    (f,) = [f for f in got if f.id == "HYG009"]
    assert (f.location.file, f.location.line, f.subject) == ("menu.asm", 5, "count")
    assert "game.asm exporta outro count" in f.message and "render.asm (extern count) usa o de game.asm" in f.message
    assert {(r.file, r.line) for r in f.related} == {("game.asm", 5), ("render.asm", 3)}


def test_hyg009_local_function_shadowing_global(tmp_path):
    got = _multi(tmp_path, {
        "a.asm": "global Helper\nsection .text\nHelper:\n    ret\n",
        "b.asm": "global B\nsection .text\nB:\n    call Helper\n    ret\nHelper:\n    ret\n",
    })
    (f,) = [f for f in got if f.id == "HYG009"]
    assert f.location.file == "b.asm" and "(codigo)" in f.message


def test_hyg001_points_to_definition_missing_global(tmp_path):
    got = _multi(tmp_path, {
        "a.asm": "section .bss\n    count resd 1\nsection .text\nglobal A\nA:\n    mov dword [count], 1\n    ret\n",
        "b.asm": "extern count\nglobal B\nsection .text\nB:\n    mov eax, [count]\n    ret\n",
    })
    (f,) = [f for f in got if f.id == "HYG001"]
    assert "existe count sem global em a.asm: falta global count la" in f.message
    assert [(r.file, r.line) for r in f.related] == [("a.asm", 4)]
    assert not [f for f in got if f.id == "HYG009"]
