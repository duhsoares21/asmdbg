"""C core, phase FX5b (core/analysis/loop_counter): LOOP001, a loop counter kept in memory that
reaches its loop with what another count left in it.

The frozen Python version has no such rule, so its cases live here instead of tests/corpus. Each
source marks the lines that must be reported with "; EXPECT"; a source without marks must give no
LOOP001. The measurements behind each condition are in docs/timeflow/MEDICAO5.md.

Skipped without the asmdbg toolchain (NASM comes from it).
"""
from __future__ import annotations

import json
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401

CORE = BUILD / "asmdbg.exe"
ANALYSIS_TOOL = BUILD / "tests" / "analysis_tool.exe"
FIXTURE = REPO / "tests" / "fixtures" / "bricksmash_c524549"

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")

HEADER = """\
default rel
global main
extern ReadKey
section .bss
count: resd 1
row: resd 1
state: resd 1
items: resd 16
section .text
"""


def loop(label: str, body: str = "    mov dword [items], 1\n", mark: str = "",
         variable: str = "count") -> str:
    """A loop of 4 turns that counts in `variable`, with its test at the top."""
    return (f".{label}:\n    cmp dword [{variable}], 4{mark}\n    jge .{label}_done\n{body}"
            f"    inc dword [{variable}]\n    jmp .{label}\n.{label}_done:\n")


EXPECT = "   ; EXPECT"
MAIN_TWICE = "main:\n    call setup\n    call play\n    call setup\n    ret\n"
PLAY = "play:\n    mov dword [count], 0\n" + loop("turn") + "    ret\n"


def check(root: Path, config: Path | None = None) -> list[dict]:
    result = subprocess.run([str(CORE), "check", "--config", str(config or root / "asmdbg.toml"),
                             "--root", str(root), "--format", "json"],
                            capture_output=True, text=True, encoding="utf-8")
    assert result.returncode in (0, 1), result.stdout + result.stderr
    return [f for f in json.loads(result.stdout)["findings"] if f["id"] == "LOOP001"]


def check_source(root: Path, source: str, settings: str = "", header: str = HEADER) -> list[dict]:
    """The LOOP001 findings of a one-file project, which must be on the marked lines."""
    text = header + source
    (root / "main.asm").write_text(text, encoding="utf-8")
    (root / "asmdbg.toml").write_text('sources = ["main.asm"]\nentry_points = ["main"]\n'
                                      'known_externs = ["ReadKey"]\n' + settings, encoding="utf-8")
    findings = check(root)
    marked = [n for n, line in enumerate(text.splitlines(), 1) if "; EXPECT" in line]
    assert [f["location"]["line"] for f in findings] == marked, findings
    return findings


def line_of(text: str, source: str, header: str = HEADER) -> int:
    lines = [n for n, line in enumerate((header + source).splitlines(), 1) if text in line]
    assert len(lines) == 1
    return lines[0]


# ------------------------------------------------------------------ catalog and documents

def test_catalog_row_matches_the_documents():
    catalog = json.loads(subprocess.run([str(ANALYSIS_TOOL), "catalog"], capture_output=True,
                                        text=True, encoding="utf-8").stdout)
    ((rule_id, title, severity, _, hint),) = [r for r in catalog if r[3] == "FX5b"]
    assert (rule_id, severity) == ("LOOP001", "warning")
    regras = (REPO / "docs" / "REGRAS.md").read_text(encoding="utf-8")
    (row,) = [[c.strip() for c in line.strip().strip("|").split("|")]
              for line in regras.splitlines() if line.startswith("| LOOP001 |")]
    assert row[1:3] == ["aviso", title] and row[6] == hint
    guide = (REPO / "docs" / "GUIA.md").read_text(encoding="utf-8")
    assert f"| LOOP001 | aviso | {title} | {hint} |" in guide


# ------------------------------------------------------------------ reported

def test_leftover_of_another_function(tmp_path):
    source = (MAIN_TWICE + "setup:\n" + loop("next", mark=EXPECT) + "    ret\n"
              + PLAY.replace("inc dword [count]", "inc dword [count]   ; in play"))
    (finding,) = check_source(tmp_path, source)
    message = finding["message"]
    assert finding["subject"] == "count" and finding["function"] == "setup"
    assert finding["chain"] == ["main", "setup"]
    assert "por main -> setup, com 0 (valor inicial), mas com 1" in message
    counting = line_of("; in play", source)
    assert f"contagem em main.asm:{counting}, play" in message
    assert {"file": "main.asm", "line": counting} in finding["related"]


def test_leftover_of_the_loop_itself(tmp_path):
    check_source(tmp_path, "main:\n    call setup\n    call setup\n    ret\nsetup:\n"
                 + loop("next", mark=EXPECT) + "    ret\n")


def test_paths_through_different_callers(tmp_path):
    source = ("main:\n    call first\n    call second\n    ret\n"
              "first:\n    call setup\n    ret\nsecond:\n    call play\n    call setup\n    ret\n"
              "setup:\n" + loop("next", mark=EXPECT) + "    ret\n" + PLAY)
    (finding,) = check_source(tmp_path, source)
    assert "com 0 (valor inicial) por main -> first -> setup" in finding["message"]
    assert "por main -> second -> setup" in finding["message"]
    assert finding["chain"] == ["main", "second", "setup"]


def test_inner_loop_without_its_reset(tmp_path):
    """The inner loop is the first thing in the outer one: both have the same head."""
    inner = (".col:\n    mov dword [items], 1   ; EXPECT\n    inc dword [count]\n"
             "    cmp dword [count], 4\n    jl .col\n")
    check_source(tmp_path, "main:\n    mov dword [row], 0\n.row:\n" + inner
                 + "    inc dword [row]\n    cmp dword [row], 3\n    jl .row\n    ret\n")


def test_counter_through_a_register(tmp_path):
    check_source(tmp_path, "main:\n    call setup\n    call setup\n    ret\nsetup:\n.next:\n"
                 "    mov eax, [count]   ; EXPECT\n    cmp eax, 4\n    jge .done\n    add eax, 1\n"
                 "    mov [count], eax\n    jmp .next\n.done:\n    ret\n")


def test_way_out_that_ends_the_program(tmp_path):
    body = ("    call ReadKey\n    test eax, eax\n    jz .more\n    mov eax, 60\n    syscall\n"
            ".more:\n")
    check_source(tmp_path, "main:\n    sub rsp, 8\n    call wait4\n    call wait4\n"
                 "    add rsp, 8\n    ret\nwait4:\n    sub rsp, 8\n"
                 + loop("next", body, EXPECT) + "    add rsp, 8\n    ret\n")


def test_dos_program(tmp_path):
    source = ("org 100h\nstart:\n    call setup\n    call setup\n    mov ax, 4C00h\n    int 21h\n"
              "setup:\n.next:\n    cmp word [count], 4   ; EXPECT\n    jge .done\n"
              "    inc word [count]\n    jmp .next\n.done:\n    ret\ncount: dw 0\n")
    check_source(tmp_path, source, 'target = "com"\n', header="")


def test_original_defect_of_a_real_game():
    (finding,) = check(FIXTURE, REPO / "asmdbg.toml")
    assert finding["subject"] == "ball_counter" and finding["function"] == "SetupBalls"
    assert finding["location"]["file"] == "src/game.asm"


# ------------------------------------------------------------------ not reported

SETUP = "setup:\n" + loop("next") + "    ret\n"

GOOD = {
    "reset before the loop":
        MAIN_TWICE + "setup:\n    mov dword [count], 0\n" + loop("next") + "    ret\n" + PLAY,
    "reset by a function called before the loop":
        MAIN_TWICE + "setup:\n    call clear\n" + loop("next") + "    ret\n" + PLAY
        + "clear:\n    mov dword [count], 0\n    ret\n",
    "reset by the one who counted":
        MAIN_TWICE + SETUP + PLAY[:-len("    ret\n")] + "    mov dword [count], 0\n    ret\n",
    "runs once": "main:\n    call setup\n    ret\n" + SETUP,
    "a control variable rules the second time out":
        "main:\n    call maybe\n    call maybe\n    ret\n"
        "maybe:\n    cmp dword [state], 1\n    je .done\n    call setup\n"
        "    mov dword [state], 1\n.done:\n    ret\n" + SETUP,
    "an accumulator, changed outside the loops it controls":
        "main:\n    call setup\n    call setup\n    call play\n    ret\n" + SETUP
        + "play:\n    dec dword [count]\n    ret\n",
    "a cursor that stops halfway and goes on later":
        "main:\n    call word1\n    call word1\n    ret\nword1:\n.next:\n"
        "    mov eax, [count]\n    cmp eax, 4\n    jge .done\n    lea rdx, [items]\n"
        "    cmp dword [rdx + rax*4], 0\n    je .done\n    inc dword [count]\n    jmp .next\n"
        ".done:\n    ret\n",
    "an outer loop that goes on with the same counter":
        "main:\n.outer:\n    cmp dword [count], 9\n    jge .end\n    add dword [row], 3\n"
        ".next:\n    mov eax, [row]\n    cmp [count], eax\n    jge .outer\n"
        "    inc dword [count]\n    jmp .next\n.end:\n    ret\n",
    "a limit that only some turns change":
        "main:\n    mov dword [row], 0\n.turn:\n    inc dword [row]\n    cmp dword [row], 3\n"
        "    jne .same\n    dec dword [count]\n.same:\n    mov eax, [count]\n"
        "    cmp [row], eax\n    jl .turn\n    call ReadKey\n    jmp main\n",
    "its address is taken: other code may reset it":
        MAIN_TWICE + SETUP + PLAY + "other:\n    lea rax, [count]\n    ret\n",
    "a callback writes it, though the program calls it too":
        "main:\n    call on_event\n    lea rdi, [on_event]\n    call ReadKey\n    call setup\n"
        "    call setup\n    ret\non_event:\n    mov dword [count], 0\n    ret\n" + SETUP,
    "only a callback writes it":
        "main:\n    lea rdi, [on_event]\n    call ReadKey\n    call setup\n    call setup\n"
        "    ret\non_event:\n    mov dword [count], 0\n    ret\n" + SETUP,
}


@pytest.mark.parametrize("source", GOOD.values(), ids=GOOD.keys())
def test_not_reported(tmp_path, source):
    check_source(tmp_path, source)


def test_variable_the_c_sources_use(tmp_path):
    source = MAIN_TWICE + SETUP.replace("4\n", "4   ; EXPECT\n", 1) + PLAY
    header = HEADER.replace("global main", "global main\nglobal count")
    (tmp_path / "other.c").write_text("int counted;\n", encoding="utf-8")
    check_source(tmp_path, source, 'c_sources = ["other.c"]\n', header)
    (tmp_path / "other.c").write_text("extern int count;\nvoid clear(void) { count = 0; }\n",
                                      encoding="utf-8")
    check_source(tmp_path, source.replace("; EXPECT", ""), 'c_sources = ["other.c"]\n', header)


def test_without_entry_point_in_assembly(tmp_path):
    check_source(tmp_path, (MAIN_TWICE + SETUP + PLAY).replace("main:", "run:"),
                 header=HEADER.replace("main", "run"))


def test_suppressed_by_the_variable(tmp_path):
    source = MAIN_TWICE + SETUP + PLAY
    check_source(tmp_path, source, '[suppress]\n"main.asm:count" = "LOOP001"\n')
