from __future__ import annotations

import shutil
from pathlib import Path

import pytest

from asmdbg import api
from asmdbg.config import ProjectConfig

NASM = shutil.which("nasm")
pytestmark = pytest.mark.skipif(NASM is None, reason="nasm nao encontrado no PATH")


def _findings(tmp_path: Path, source: str, suppress: dict[str, str] | None = None):
    asm = tmp_path / "widths.asm"
    asm.write_text(source, encoding="utf-8")
    cfg = ProjectConfig.from_dict({"sources": ["widths.asm"], "default_abi": "win64", "suppress": suppress or {}}, tmp_path)
    return api.check(cfg)


def test_indexed_dd_uses_data_width_not_index_register(tmp_path):
    findings = _findings(tmp_path, """bits 64
default rel
global values
section .bss
values: resd 8
section .text
global inspect
inspect:
    lea r9, [values]
    mov eax, 0
    imul eax, 4
    cmp dword [r9 + rax], 0
    ret
""")
    assert not [f for f in findings if f.id in {"MEM006", "MEM007"}]


def test_indexed_dd_qword_reports_stride_overrun(tmp_path):
    findings = _findings(tmp_path, """bits 64
default rel
global values
section .bss
values: resd 8
section .text
global inspect
inspect:
    lea r9, [values]
    mov eax, 0
    imul eax, 4
    cmp qword [r9 + rax], 0
    ret
""")
    errors = [f for f in findings if f.id == "MEM006"]
    assert len(errors) == 1
    assert "values" in errors[0].message and "stride de 4 bytes" in errors[0].message


def test_indexed_struct_field_width_and_partial_suppression(tmp_path):
    source = """bits 64
default rel
struc Record
    .value: resd 1
    .next: resd 1
endstruc
global records
section .bss
records: resb Record_size * 4
section .text
global inspect
inspect:
    lea r9, [records]
    mov eax, 0
    imul eax, Record_size
    mov qword [r9 + rax + Record.value], 0
    mov byte [r9 + rax + Record.value], 0
    movzx eax, byte [r9 + rax + Record.value]
    ret
"""
    findings = _findings(tmp_path, source)
    assert [f.id for f in findings].count("MEM006") == 1
    partial = [f for f in findings if f.id == "MEM007"]
    assert len(partial) == 2 and all("campo Record.value" in f.message for f in partial)
    suppressed = _findings(tmp_path, source, {"widths.asm:inspect": "MEM007"})
    assert not [f for f in suppressed if f.id == "MEM007"]
    assert [f for f in suppressed if f.id == "MEM006"]
