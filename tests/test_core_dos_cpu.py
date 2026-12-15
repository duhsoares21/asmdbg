"""C core, phase C2 (core/dos/cpu, core/dos/disasm): the C CPU and disassembler against the Python ones.

The Python CPU (asmdbg/dos/cpu.py) is checked against the real processor by test_dos_cpu.py and
test_dos_386.py. Here both CPUs run the same random cases (random registers, FLAGS, prefixes,
opcodes and operand bytes, over the same random megabyte of memory) and must end in exactly the
same state: registers, FLAGS (undefined flags included), instruction count, fault kind and
message, every byte written and every port write. core/tests/dos_cpu_tool runs the C side; its
header describes the line format. The disassembler test does the same with random bytes and
core/tests/dos_disasm_tool: same length, kind and text.

Skipped when the toolchain (asmdbg tools install) is not present.
"""
import random
import subprocess

import pytest

from asmdbg.dos.cpu import CS, Cpu, CpuFault
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 (fixture)

pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists(),
                                reason="asmdbg toolchain not installed")

DOS_CPU_TOOL = BUILD / "tests" / "dos_cpu_tool.exe"
PREFIXES = (0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3)


def port_value(port: int, is_word: int) -> int:
    value = (port * 0x9E37 + 0x1234) & 0xFFFF
    return value if is_word else value & 0xFF


class PythonSide:
    """The Python CPU wired the way dos_cpu_tool wires the C one."""

    def __init__(self, image: bytes):
        self.image = image
        self.cpu = Cpu(bytearray(image))
        self.written: set[int] = set()
        self.ports: list[str] = []
        cpu = self.cpu
        cpu.port_in = port_value
        cpu.port_out = lambda port, value, w: self.ports.append(f"{port:X}:{value & 0xFFFF:X}:{1 if w else 0}")
        cpu.wb = self.write_byte
        cpu.ww = self.write_word

    def write_byte(self, seg: int, off: int, value: int) -> None:
        linear = ((seg << 4) + (off & 0xFFFF)) & 0xFFFFF
        self.written.add(linear)
        self.cpu.mem[linear] = value & 0xFF

    def write_word(self, seg: int, off: int, value: int) -> None:
        self.write_byte(seg, off, value)
        self.write_byte(seg, off + 1, value >> 8)

    def run(self, regs: list[int], segs: list[int], ip: int, flags: int, steps: int, code: bytes) -> str:
        cpu = self.cpu
        mem = cpu.mem
        code_addresses = []
        for k, byte in enumerate(code):
            linear = ((segs[CS] << 4) + ((ip + k) & 0xFFFF)) & 0xFFFFF
            mem[linear] = byte
            code_addresses.append(linear)
        cpu.r[:] = [v & 0xFFFF for v in regs]
        cpu.rh[:] = [v >> 16 for v in regs]
        cpu.s[:] = segs
        cpu.ip, cpu.flags, cpu.count, cpu.used32 = ip, flags, 0, False
        self.written.clear()
        self.ports.clear()

        outcome = "ok\t"
        for _ in range(steps):
            try:
                cpu.step()
            except CpuFault as fault:
                cpu.s[CS], cpu.ip = cpu.start_cs, cpu.start_ip
                outcome = f"{fault.kind}\t{fault.message}"
                break

        state = " ".join(f"{cpu.rh[i] << 16 | cpu.r[i]:X}" for i in range(8))
        state += " " + " ".join(f"{s:X}" for s in cpu.s)
        state += f" {cpu.ip:X} {cpu.flags:X} {cpu.count} {1 if cpu.used32 else 0}"
        writes = ",".join(f"{a:X}={mem[a]:X}" for a in sorted(self.written))
        line = f"{state}\t{outcome}\t{writes}\t{','.join(self.ports)}"

        for linear in self.written | set(code_addresses):
            mem[linear] = self.image[linear]
        return line


def random_register(rng: random.Random, allow_high: bool) -> int:
    kind = rng.random()
    if kind < 0.35:
        value = rng.randrange(0x40)
    elif kind < 0.7:
        value = rng.randrange(0x10000)
    else:
        value = rng.randrange(1 << 32) if allow_high else rng.randrange(0x10000)
    return value


def random_case(rng: random.Random) -> tuple[list[int], list[int], int, int, int, bytes]:
    code = bytearray()
    if rng.random() < 0.5:
        code += bytes(rng.choice(PREFIXES) for _ in range(rng.randint(1, 3)))
    if rng.random() < 0.2:
        code.append(0x0F)
    code += rng.randbytes(10)
    steps = rng.choice((1, 1, 1, 2, 3))
    # A REP with 67h counts with ECX: keep it small so a case never runs billions of times.
    small_counter = steps > 1 or 0x67 in code
    regs = [random_register(rng, allow_high=True) for _ in range(8)]
    regs[1] = rng.randrange(0x400) if small_counter else (regs[1] & 0xFFFF0000) | rng.randrange(0x400)
    segs = [rng.randrange(0x10000) for _ in range(6)]
    flags = (rng.randrange(0x10000) & 0x0FD5) | 0x0002
    ip = rng.randrange(0x10000)
    return regs, segs, ip, flags, steps, bytes(code)


def case_line(regs, segs, ip, flags, steps, code) -> str:
    numbers = [*regs, *segs, ip, flags, steps]
    return " ".join(f"{n:X}" for n in numbers) + " " + code.hex().upper()


@pytest.mark.parametrize("seed", range(8))
def test_c_cpu_matches_python_cpu(tmp_path, seed):
    rng = random.Random(386_000 + seed)
    image = rng.randbytes(0x100000)
    image_path = tmp_path / "memory.bin"
    image_path.write_bytes(image)

    cases = [random_case(rng) for _ in range(12_000)]
    lines = [case_line(*case) for case in cases]
    result = subprocess.run([str(DOS_CPU_TOOL), str(image_path)], input="\n".join(lines) + "\n",
                            capture_output=True, text=True, encoding="latin-1")
    assert result.returncode == 0, result.stderr
    c_lines = result.stdout.splitlines()
    assert len(c_lines) == len(cases)

    python = PythonSide(image)
    mismatches = []
    for case, line, c_line in zip(cases, lines, c_lines):
        expected = python.run(*case)
        if c_line != expected:
            mismatches.append(f"case:   {line}\npython: {expected}\nc:      {c_line}")
    assert not mismatches, f"{len(mismatches)} of {len(cases)} differ:\n\n" + "\n\n".join(mismatches[:8])


DOS_DISASM_TOOL = BUILD / "tests" / "dos_disasm_tool.exe"


def random_instruction_bytes(rng: random.Random) -> bytes:
    code = bytearray()
    if rng.random() < 0.5:
        code += bytes(rng.choice(PREFIXES) for _ in range(rng.randint(1, 3)))
    if rng.random() < 0.03:
        code += bytes(rng.choice(PREFIXES) for _ in range(16))       # beyond the 15-byte limit
    if rng.random() < 0.2:
        code.append(0x0F)
    return bytes(code) + rng.randbytes(10)


def test_c_disassembler_matches_python(tmp_path):
    """Length, kind and text of dos/disasm against asmdbg/dos/disasm.py, on random bytes."""
    from asmdbg.dos.disasm import decode

    rng = random.Random(8088)
    cases = []
    for _ in range(60_000):
        offset = rng.choice((0x0100, rng.randrange(0x10000), 0xFFFA))
        cases.append((offset, random_instruction_bytes(rng)))
    lines = [f"{offset:X} {code.hex().upper()}" for offset, code in cases]
    result = subprocess.run([str(DOS_DISASM_TOOL)], input="\n".join(lines) + "\n",
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    c_lines = result.stdout.splitlines()
    assert len(c_lines) == len(cases)

    mismatches = []
    for (offset, code), line, c_line in zip(cases, lines, c_lines):
        placed = {(offset + k) & 0xFFFF: b for k, b in enumerate(code)}
        insn = decode(lambda off, placed=placed: placed.get(off, 0), offset)
        expected = f"{insn.size}\t{insn.kind}\t{insn.text}"
        if c_line != expected:
            mismatches.append(f"bytes:  {line}\npython: {expected}\nc:      {c_line}")
    assert not mismatches, f"{len(mismatches)} of {len(cases)} differ:\n\n" + "\n\n".join(mismatches[:10])
