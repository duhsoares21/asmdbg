"""C core, phase C10c (core/gdb/c_crash): the C side of a crash explanation.

When the program stops in the project's C, or inside a DLL function the C called, the explanation
names the C line, the values of the variables on it and the pointer that is NULL or unreadable; it
tells apart abort() (a failed assert), an integer division by zero and a runaway recursion. The
frozen Python version has none of this, so these tests check behaviour on small C programs built
with debugging information, and that the asm crash of the crashdemo only gains the C line.

Skipped without the asmdbg toolchain (gcc and gdb come from it).
"""
from __future__ import annotations

import importlib.util
import os
import subprocess
from pathlib import Path

import pytest

from tests.test_core_base import REPO, TOOLCHAIN, built_core  # noqa: F401
from tests.test_core_server import exchange

GCC = TOOLCHAIN / "mingw-16.2.0-r3" / "bin" / "gcc.exe"
DEMO = REPO / "examples" / "crashdemo"

pytestmark = pytest.mark.skipif(not GCC.exists(), reason="asmdbg toolchain not installed")

PROGRAM = r"""#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct Node { int x; struct Node *next; } Node;
int depth(int n) { volatile int pad[64]; pad[0] = n; return depth(n + 1) + pad[0]; }
int divide(int a, int b) { return a / b; }
int main(void)
{
    Node last = { 7, 0 };
    Node first = { 1, &last };
    Node *p = &first;
    const char *name = 0;
    int *bad = (int *)0xdeadbeef00ULL;
    int mode = MODE;
    if (mode == 0) { int v = p->next->next->x; printf("%d\n", v); }
    if (mode == 1) { printf("%zu\n", strlen(name)); }
    if (mode == 2) { assert(p->x == 2); }
    if (mode == 3) { printf("%d\n", divide(10, mode - 3)); }
    if (mode == 4) { printf("%d\n", depth(0)); }
    if (mode == 5) { printf("%d\n", *bad); }
    return 0;
}
"""


@pytest.fixture(scope="module")
def programs(tmp_path_factory) -> Path:
    folder = tmp_path_factory.mktemp("ccrash")
    (folder / "c.c").write_text(PROGRAM)
    env = dict(os.environ, PATH=str(GCC.parent) + os.pathsep + os.environ.get("PATH", ""))
    for mode in range(6):
        subprocess.run([str(GCC), "-g", "-O0", f"-DMODE={mode}", "-o", str(folder / f"c{mode}.exe"),
                        str(folder / "c.c")], check=True, env=env)
    return folder


def explain(exe: Path, config: Path | None = None) -> dict:
    args = {"program": str(exe)}
    if config is not None:
        args["config"] = str(config)
    answers, _ = exchange("c", [{"id": 1, "cmd": "open", "args": args},
                                {"id": 2, "cmd": "run"},
                                {"id": 3, "cmd": "explain"}])
    assert answers[2]["ok"] and answers[2]["result"]["reason"] == "signal-received", answers[2]
    assert answers[3]["ok"], answers[3]
    return answers[3]["result"]


def lines(result: dict) -> list[str]:
    return [line.strip() for line in result["text"].splitlines()]


def test_null_pointer_in_a_chain(programs):
    result = explain(programs / "c0.exe")
    text = lines(result)
    assert result["cause"] == "null-pointer"
    assert "linha do C: c.c:15: if (mode == 0) { int v = p->next->next->x; printf(\"%d\\n\", v); }" in text
    assert any(line.startswith("valores nesta linha: ") and "p = 0x" in line and "mode = 0" in line
               for line in text)
    # p and p->next are fine: the NULL one is p->next->next
    assert "'p->next->next' vale NULL (0x0) e e acessado com '->' nesta linha" in text
    assert not any(line.startswith("'p' ") or line.startswith("'p->next' ") for line in text)


def test_null_passed_to_a_library_function(programs):
    text = lines(explain(programs / "c1.exe"))
    assert any(line.startswith("o crash foi dentro de strlen (ucrtbase.dll), chamada de c.c:16: ")
               for line in text), text
    assert "'name' vale NULL (0x0) nesta linha: passar NULL para strlen e a causa mais provavel" in text


def test_failed_assert(programs):
    result = explain(programs / "c2.exe")
    text = lines(result)
    assert result["cause"] == "abort"
    assert "causa: o programa chamou abort() (um assert que falhou termina assim)" in text
    assert "assert que falhou: p->x == 2" in text
    assert any(line.startswith("mensagem do programa: Assertion failed: p->x == 2") for line in text)


def test_division_by_zero_replaces_the_instruction_cause(programs):
    result = explain(programs / "c3.exe")
    text = lines(result)
    assert result["cause"] == "division-by-zero"
    assert "linha do C: c.c:6: int divide(int a, int b) { return a / b; }" in text
    causes = [line for line in text if line.startswith("causa")]
    assert causes == ["causa: divisao inteira por zero (ou o menor inteiro dividido por -1) nesta linha"]


def test_runaway_recursion(programs):
    result = explain(programs / "c4.exe")
    assert result["cause"] == "stack-overflow"
    assert any(line.startswith("causa provavel: recursao sem fim: depth aparece ")
               for line in lines(result))


def test_unreadable_pointer(programs):
    result = explain(programs / "c5.exe")
    assert result["cause"] == "bad-pointer"
    assert ("'bad' = 0xdeadbeef00 aponta para memoria que nao pode ser lida (ponteiro invalido, "
            "liberado ou fora do bloco)") in lines(result)


def test_project_compiled_with_forward_slashes(programs, tmp_path):
    """CMake passes C:/x/main.c to gcc, so gdb names the file with '/': still the project's C."""
    root = tmp_path / "proj"
    root.mkdir()
    (root / "c.c").write_text(PROGRAM)
    (root / "asmdbg.toml").write_text('sources = []\nc_sources = ["c.c"]\n')
    env = dict(os.environ, PATH=str(GCC.parent) + os.pathsep + os.environ.get("PATH", ""))
    subprocess.run([str(GCC), "-g", "-O0", "-DMODE=0", "-o", (root / "c.exe").as_posix(),
                    (root / "c.c").as_posix()], check=True, env=env)
    text = lines(explain(root / "c.exe", root / "asmdbg.toml"))
    assert any(line.startswith("linha do C: c.c:15: ") for line in text), text


_spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
crashdemo = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(crashdemo)  # type: ignore[union-attr]


def test_asm_cause_only_gains_the_c_line(tmp_path):
    """The crashdemo faults in a C function called with a misaligned stack: the asm explains the
    cause; the C side adds the line and nothing about pointers."""
    exe = crashdemo.build(tmp_path / "bad")
    result = explain(exe, DEMO / "asmdbg.toml")
    text = lines(result)
    assert result["cause"] == "misaligned-sse"
    c_lines = [line for line in text if line.startswith(("linha do C", "valores", "'"))]
    assert len(c_lines) == 1 and c_lines[0].startswith("linha do C: main.c:16: ")
