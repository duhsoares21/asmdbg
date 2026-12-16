"""C core, phase C5 (core/gdb, nasm/objfile, nasm/listing): the C gdb side against the Python one
(asmdbg/gdb, asmdbg/frontend/objfile).

core/tests/gdb_tool prints what the C side read; the same is built here from the Python objects:
- MI records: a real gdb transcript (a session on the crashdemo, stop at a breakpoint, registers,
  disassembly, memory, the crash) and hand-written lines with escapes and repeated names;
- objects: the symbol table of every corpus and example source assembled for win64 and elf64;
- listings: offset, size and the fixed bytes of every listed line of the same sources.

Skipped without the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import json
import re
import subprocess
import sys
from pathlib import Path

import pytest

from asmdbg.frontend.objfile import read_coff, read_elf64
from asmdbg.gdb.mi import find_gdb, parse_line
from asmdbg.gdb.srcmap import listing_bytes, parse_listing
from asmdbg.toolchain import resolve
from tests.test_core_base import BUILD, CMAKE_BIN, REPO, built_core  # noqa: F401 (fixture)
from tests.test_core_server import C_EXPLANATION_LINE

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

GDB_TOOL = BUILD / "tests" / "gdb_tool.exe"
DEMO = REPO / "examples" / "crashdemo"


def run_tool(mode: str, path: Path) -> list[str]:
    result = subprocess.run([str(GDB_TOOL), mode, str(path)], capture_output=True)
    assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
    return result.stdout.decode("utf-8").replace("\r\n", "\n").split("\n")[:-1]


def compare(expected: list[str], actual: list[str]) -> None:
    # the C lines of a crash explanation exist only in the C version (phase C10c)
    actual = [line for line in actual if not C_EXPLANATION_LINE.match(line)]
    for n, (a, b) in enumerate(zip(expected, actual)):
        assert b == a, f"line {n}:\n  python: {a}\n  c:      {b}"
    assert len(actual) == len(expected), f"{len(expected)} python lines, {len(actual)} c lines"


# ------------------------------------------------------------------ MI records

HAND_LINES = [
    '12^done,bkpt={number="1",type="breakpoint",addr="0x0000000140001680",func="GameLoop"}',
    '*stopped,reason="signal-received",signal-name="SIGSEGV",frame={addr="0x1",args=[{name="a",value="1"}]}',
    '~"line\\n\\"q\\"\\t"',
    '~"acentua\\303\\247\\303\\243o \\e[0m \\101\\x"',
    '@"sa\xc3\xadda do programa\\n"',
    '&"warning: no symbol\\n"',
    '^done,stack=[frame={level="0"},frame={level="1"}]',
    '^done,frame={level="0"},frame={level="1"},frame={level="2"}',
    '=library-loaded,id="C:\\\\x.dll",ranges=[{from="0x10",to="0x20"}]',
    '^done,a={},b=[],c=[[],["x","y"],{k="v",k="w"}],d=[n="1",m={o="2"}]',
    '^running', '*running,thread-id="all"', '+download,{section=".text"}', '^done,', '^exit',
    '(gdb)', '(gdb) ', '', '42', 'texto cru do programa', '7^error,msg="No symbol \\"x\\" in current context."',
    '~"sem fim', '~semaspas',
]


def python_record(line: str) -> str:
    rec = parse_line(line)
    if rec is None:
        return "null"
    return json.dumps({"kind": rec.kind, "cls": rec.cls, "token": rec.token, "data": rec.data, "text": rec.text},
                      ensure_ascii=False)


def gdb_transcript(tmp_path: Path) -> list[str]:
    """MI output of a real gdb session on the crashdemo (the crash included)."""
    import importlib.util

    gdb = find_gdb()
    if gdb is None:
        pytest.skip("gdb nao encontrado")
    spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)  # type: ignore[union-attr]
    exe = build.build(tmp_path / "bad")
    commands = [
        "-gdb-set confirm off", "-gdb-set disassembly-flavor intel", "-gdb-set new-console off",
        "-file-exec-and-symbols " + json.dumps(str(exe)), "-break-insert GameLoop", "-exec-run",
        "-stack-list-frames", "-data-list-register-names", "-data-list-register-values --skip-unavailable x",
        '-data-disassemble -s $pc -e "$pc+32" -- 0', "-data-read-memory-bytes $sp 64", "-break-list",
        '-data-evaluate-expression "$xmm0.v4_float"', '-interpreter-exec console "info sharedlibrary"',
        '-interpreter-exec console "info registers rip"', "-exec-continue", "-stack-list-frames", "-gdb-exit",
    ]
    out = subprocess.run([gdb, "-q", "-nx", "--interpreter=mi3"], input=("\n".join(commands) + "\n").encode(),
                         capture_output=True, env=resolve().env(), timeout=120, cwd=exe.parent)
    lines = out.stdout.decode("utf-8", "replace").replace("\r\n", "\n").split("\n")
    assert any(ln.startswith("*stopped") and "SIGSEGV" in ln for ln in lines), lines[-20:]
    return lines


def test_mi_records_match(tmp_path):
    lines = HAND_LINES + gdb_transcript(tmp_path)
    path = tmp_path / "mi.txt"
    path.write_bytes("".join(ln + "\n" for ln in lines).encode("utf-8"))
    compare([python_record(ln) for ln in lines], run_tool("mi", path))


# ------------------------------------------------------------------ objects and listings

def sources() -> list[Path]:
    found = sorted((REPO / "tests" / "corpus").rglob("*.asm")) + sorted((REPO / "examples").rglob("*.asm"))
    return [p for p in found if "build" not in p.parts]


def assemble(src: Path, fmt: str, out: Path) -> tuple[Path, Path] | None:
    obj, lst = out / (src.stem + "." + fmt + ".o"), out / (src.stem + "." + fmt + ".lst")
    r = subprocess.run([NASM, "-f", fmt, "-DWIN32" if fmt == "win64" else "-DLINUX", f"-I{src.parent}/",
                        f"-I{src.parent.parent}/", "-l", str(lst), "-o", str(obj), str(src)], capture_output=True)
    return (obj, lst) if r.returncode == 0 else None


def python_object(data: bytes) -> list[str]:
    syms = read_elf64(data) if data[:4] == b"\x7fELF" else read_coff(data)
    out = [f"section {name} {size}" for name, size in syms.sections.items()]
    out += [f"symbol {name} {sec} {value} {int(name in syms.globals)}" for name, (sec, value) in syms.symbols.items()]
    return out


def python_listing(text: str) -> list[str]:
    offsets, code = parse_listing(text), listing_bytes(text)
    out = []
    for n, (off, size) in offsets.items():
        found = code.get(n, [])
        shown = "".join(".." if b is None else f"{b:02x}" for b in found) if size and len(found) == size else "-"
        out.append(f"{n} {off} {size} {shown}")
    return out


@pytest.mark.parametrize("fmt", ["win64", "elf64"])
def test_objects_and_listings_match(tmp_path, fmt):
    checked = 0
    for k, src in enumerate(sources()):
        out = tmp_path / str(k)
        out.mkdir()
        built = assemble(src, fmt, out)
        if built is None:
            continue
        obj, lst = built
        compare(python_object(obj.read_bytes()), run_tool("object", obj))
        compare(python_listing(lst.read_text(encoding="utf-8", errors="replace")), run_tool("listing", lst))
        checked += 1
    assert checked > 50


# ------------------------------------------------------------------ sessions and `run`

def _mask(text: str) -> str:
    return re.sub(r"0x[0-9a-f]+", "0xADDR", text)


class PySession:
    """The commands of `gdb_tool session` on the Python Session, printed the same way."""

    def __init__(self):
        self.s = None
        self.out: list[str] = []

    def line_of(self, code_line) -> str:
        return f" {code_line.site.file.name}:{code_line.site.line}" if code_line is not None else " -"

    def stop(self, st) -> None:
        text = f"stop {st.reason}"
        if st.signal:
            text += f" {st.signal}"
        if st.exit_code is not None:
            text += f" code={st.exit_code}"
        if st.bkpt:
            text += f" bkpt={st.bkpt}"
        if st.addr is not None:
            text += self.line_of(self.s.asm_line(st.addr))
        self.out.append(text + f" crashed={int(st.crashed)} exited={int(st.exited)}")

    def frames(self, frames) -> None:
        for f in frames:
            name = Path(f.file).name if f.file else ""
            self.out.append(f"frame {f.level} {f.func or ''}{self.line_of(f.asm)} {name}:{f.line or 0}")

    def run(self, lines: list[str]) -> list[str]:
        from asmdbg.config import ProjectConfig
        from asmdbg.gdb.aligncheck import AlignmentChecker
        from asmdbg.gdb.explain import explain
        from asmdbg.gdb.session import Session

        for line in lines:
            words = line.split(" ", 3)
            cmd = words[0]
            self.out.append(f"> {line}")
            try:
                if cmd == "open":
                    cfg = ProjectConfig.load(Path(words[2])) if len(words) > 2 else None
                    self.s = Session(Path(words[1]), config=cfg)
                elif cmd in ("start", "run", "cont", "stepi", "nexti", "finish"):
                    self.stop(getattr(self.s, cmd)())
                elif cmd == "stepline":
                    self.stop(self.s.step_line(into=words[1] == "1"))
                elif cmd == "finishasm":
                    self.stop(self.s.finish_asm())
                elif cmd == "break":
                    self.out.append(f"breakpoint {self.s.break_insert(words[1])}")
                elif cmd == "delete":
                    self.s.break_delete(words[1])
                elif cmd == "regs":
                    regs = self.s.registers()
                    self.out.append(f"rsp mod 16 = {regs['rsp'] % 16}, {len(regs)} registers")
                elif cmd == "bt":
                    self.frames(self.s.backtrace())
                elif cmd == "fullbt":
                    self.frames(self.s.full_backtrace())
                elif cmd == "explain":
                    ex = explain(self.s, self.s.last_stop)
                    self.out += _mask(ex.text()).splitlines()
                    self.out.append(f"cause {ex.cause}")
                elif cmd == "align":
                    checker = AlignmentChecker(self.s, max_good_hits=3)
                    self.stop(checker.run())
                    self.out += _mask(checker.report()).splitlines()
                elif cmd == "output":
                    self.out += _mask("".join(self.s.stdout)).splitlines()
                elif cmd == "close":
                    self.s.close()
                    self.s = None
            except Exception as e:  # noqa: BLE001 - the C side prints the same "error" line
                self.out.append("error " + _mask(str(e)))
        if self.s is not None:
            self.s.close()
        return self.out


@pytest.fixture(scope="module")
def demo(tmp_path_factory):
    """The crashdemo built with and without the bug, and a project for each build's source."""
    import importlib.util

    if find_gdb() is None:
        pytest.skip("gdb nao encontrado")
    spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)  # type: ignore[union-attr]
    root = tmp_path_factory.mktemp("demo")
    out = {}
    for name, fixed in (("bad", False), ("ok", True)):
        exe = build.build(root / name, fixed)
        (root / name / "main.c").write_text((DEMO / "main.c").read_text(encoding="utf-8"), encoding="utf-8")
        (root / name / "asmdbg.toml").write_text(
            'sources = ["game.asm"]\nentry_points = ["main"]\ndefault_abi = "win64"\ninternal_abi = "win64"\n'
            'c_sources = ["main.c"]\n')
        out[name] = (exe, root / name / "asmdbg.toml")
    return out


SCRIPTS = {
    "crash": ("bad", ["start", "regs", "cont", "bt", "fullbt", "explain", "output"]),
    "steps": ("ok", ["break game.asm:22", "run", "stepline 0", "stepline 0", "stepline 1", "fullbt",
                     "finishasm", "break game.asm:999", "regs", "cont", "delete 2", "cont", "output"]),
    "step_into": ("ok", ["break game.asm:23", "run", "stepline 1", "stepi", "nexti", "bt", "finishasm"]),
    "align_bad": ("bad", ["align", "output"]),
    "align_ok": ("ok", ["align"]),
    "no_project": ("bad", ["run", "bt", "explain"]),
    # the executable of the fixed source with the project of the buggy one: the map does not match the
    # program, so the .asm breakpoint is refused and the program runs to the end (no int3 inside an instruction)
    "mismatch": ("ok", ["break game.asm:22", "run", "break game.asm:23"]),
}


@pytest.mark.parametrize("name", sorted(SCRIPTS))
def test_session_scripts_match(demo, tmp_path, name):
    which, commands = SCRIPTS[name]
    exe, config = demo[which]
    if name == "mismatch":
        config = demo["bad"][1]
    opening = f"open {exe}" if name == "no_project" else f"open {exe} {config}"
    lines = [opening, *commands, "close"]
    path = tmp_path / "script.txt"
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    result = subprocess.run([str(GDB_TOOL), "session", str(path)], capture_output=True, env=resolve().env(),
                            timeout=180)
    actual = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n").split("\n")[:-1]
    compare(PySession().run(lines), actual)


CORE = BUILD / "asmdbg.exe"


@pytest.mark.parametrize("case", ["crash", "exit", "align_crash", "align_exit", "no_config", "missing"])
def test_run_matches(demo, tmp_path, case):
    """`asmdbg.exe run` and `asmdbg run`: same output, same messages, same exit code."""
    exe_bad, cfg_bad = demo["bad"]
    exe_ok, cfg_ok = demo["ok"]
    args = {
        "crash": ["--config", str(cfg_bad), str(exe_bad)],
        "exit": ["--config", str(cfg_ok), str(exe_ok)],
        "align_crash": ["--config", str(cfg_bad), "--check-alignment", str(exe_bad)],
        "align_exit": ["--config", str(cfg_ok), "--check-alignment", str(exe_ok)],
        "no_config": [str(exe_bad)],
        "missing": ["--config", str(cfg_ok), str(tmp_path / "nao_existe.exe")],
    }[case]
    env = resolve().env()
    py = subprocess.run([sys.executable, "-m", "asmdbg", "run", *args], capture_output=True, env={**env, "PYTHONPATH": str(REPO)},
                        cwd=tmp_path, timeout=180)
    c = subprocess.run([str(CORE), "run", *args], capture_output=True, env=env, cwd=tmp_path, timeout=180)
    decode = lambda b: _mask(b.decode("utf-8", "replace").replace("\r\n", "\n"))  # noqa: E731
    assert c.returncode == py.returncode
    compare(decode(py.stdout).split("\n"), decode(c.stdout).split("\n"))
    assert decode(c.stderr) == decode(py.stderr)
