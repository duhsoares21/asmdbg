"""CM8b: the whole vector registers (ymm, and zmm and k where they exist) of a stopped program."""
import ctypes
import os
import re
import subprocess
from pathlib import Path

import pytest

from tests.test_core_server import crashdemo, exchange, without_c_only

ENABLED = ctypes.WinDLL("kernel32").GetEnabledXStateFeatures if os.name == "nt" else None
if ENABLED is not None:
    ENABLED.restype = ctypes.c_uint64
HAS_AVX = ENABLED is not None and ENABLED() & 0x4 != 0
HAS_AVX512 = HAS_AVX and ENABLED() & 0xE0 == 0xE0

pytestmark = pytest.mark.skipif(crashdemo.find_gcc() is None or not HAS_AVX,
                                reason="needs the MinGW gcc and a processor with AVX")

# Each thread fills ymm0-15 with bytes that say the thread, the register and the position.
PROGRAM = r"""
#include <windows.h>
static unsigned char tables[2][16][32];
static volatile LONG ready, leave;
static void fill(int who) {
    for (int n = 0; n < 16; n++)
        for (int i = 0; i < 32; i++) tables[who][n][i] = (unsigned char)(who * 97 + n * 32 + i * 5 + 1);
}
#define LOAD(n) "vmovdqu " #n "*32(%0), %%ymm" #n "\n\t"
#define ALL LOAD(0) LOAD(1) LOAD(2) LOAD(3) LOAD(4) LOAD(5) LOAD(6) LOAD(7) LOAD(8) LOAD(9) \
    LOAD(10) LOAD(11) LOAD(12) LOAD(13) LOAD(14) LOAD(15)
#define USED "memory", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", \
    "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15"
__attribute__((naked)) void loaded(void) { __asm__("nop\n\tret"); }
__attribute__((naked)) void cleared(void) { __asm__("nop\n\tret"); }
static DWORD WINAPI other(void *p) {
    (void)p;
    fill(1);
    __asm__ volatile(ALL "movl $1, %1\n1: pause\n\tcmpl $0, %2\n\tje 1b\n\tvzeroupper"
                     : : "r"(tables[1]), "m"(ready), "m"(leave) : USED);
    return 0;
}
int main(void) {
    HANDLE thread = CreateThread(0, 0, other, 0, 0, 0);
    while (!ready) Sleep(1);
    fill(0);
    __asm__ volatile("subq $256, %%rsp\n\t" ALL "call loaded\n\tvzeroupper\n\tcall cleared\n\t"
                     "addq $256, %%rsp" : : "r"(tables[0]) : USED);
    leave = 1;
    WaitForSingleObject(thread, INFINITE);
    return 0;
}
"""


def expected(who: int, n: int) -> str:
    return bytes((who * 97 + n * 32 + i * 5 + 1) & 0xFF for i in reversed(range(32))).hex()


def line_of(text: str) -> int:
    return next(n for n, line in enumerate(PROGRAM.split("\n"), 1) if text in line)


def wide(state: dict) -> dict[str, str]:
    """The 256 low bits of each register, whatever the name it came with."""
    return {re.sub(r"^[yz]mm", "", v["name"]): v["hex"][-64:] for v in state["wide_vectors"]}


@pytest.fixture(scope="module")
def answers(tmp_path_factory):
    folder = tmp_path_factory.mktemp("vectors")
    source, exe = folder / "largos.c", folder / "largos.exe"
    source.write_text(PROGRAM, encoding="utf-8")
    gcc = Path(crashdemo.find_gcc())
    subprocess.run([str(gcc), "-g", "-O1", "-mavx", "-o", str(exe), str(source)], check=True,
                   env=dict(os.environ, PATH=str(gcc.parent) + os.pathsep + os.environ["PATH"]))
    listing = []
    for number in range(2, 8):          # the other thread's number depends on Windows' own threads
        listing += [{"id": 100 + number, "cmd": "console", "args": {"command": f"thread {number}"}},
                    {"id": 200 + number, "cmd": "state"}]
    result, _ = exchange("c", [
        {"id": 1, "cmd": "open", "args": {"program": str(exe)}},
        {"id": 2, "cmd": "break_set", "args": {"file": str(source), "line": line_of("void loaded")}},
        {"id": 3, "cmd": "break_set", "args": {"file": str(source), "line": line_of("void cleared")}},
        {"id": 4, "cmd": "run"},
        {"id": 5, "cmd": "state"},
        *listing,
        {"id": 6, "cmd": "console", "args": {"command": "thread 1"}},
        {"id": 7, "cmd": "cont"},
        {"id": 8, "cmd": "state"},
        {"id": 9, "cmd": "console", "args": {"command": "set $xmm9.uint128 = 5"}},
        {"id": 10, "cmd": "state"},
        {"id": 11, "cmd": "kill"},
    ])
    return result


def test_the_whole_registers(answers):
    state = answers[5]["result"]
    assert state["avx"] is True and state["avx512"] is HAS_AVX512
    registers = wide(state)
    assert len(registers) == (32 if HAS_AVX512 else 16)
    assert {n: registers[str(n)] for n in range(16)} == {n: expected(0, n) for n in range(16)}
    assert len(state["masks"]) == (8 if HAS_AVX512 else 0)
    assert "wide_vectors" not in without_c_only(state) and "avx" not in without_c_only(state)


def test_the_selected_thread(answers):
    states = [wide(answers[200 + n]["result"]) for n in range(2, 8) if answers[200 + n].get("result")]
    whole = {str(n): expected(1, n) for n in range(16)}
    assert any({n: s.get(n) for n in whole} == whole for s in states)


def test_upper_halves_after_vzeroupper_are_zero(answers):
    registers = wide(answers[8]["result"])
    assert {n: registers[str(n)] for n in range(16)} == {
        n: "0" * 32 + expected(0, n)[32:] for n in range(16)}


def test_a_register_gdb_changed_is_left_out(answers):
    state = answers[10]["result"]
    assert {v["name"]: v["hex"] for v in state["vectors"]}["xmm9"] == f"{5:032x}"
    assert set(wide(state)) == set(wide(answers[8]["result"])) - {"9"}
