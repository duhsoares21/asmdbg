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
