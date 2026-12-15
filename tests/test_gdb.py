"""F5: protocolo MI, mapa .asm <-> endereco, sessao gdb e explicacao do crash (crashdemo)."""

from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.gdb.explain import effective_address, explain
from asmdbg.gdb.mi import find_gdb, parse_line
from asmdbg.gdb.srcmap import parse_listing
from test_parser import needs_nasm

DEMO = Path(__file__).resolve().parents[1] / "examples" / "crashdemo"
_spec = importlib.util.spec_from_file_location("crashdemo_build", DEMO / "build.py")
build = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(build)  # type: ignore[union-attr]

needs_gdb = pytest.mark.skipif(find_gdb() is None or build.find_gcc() is None or sys.platform != "win32",
                               reason="precisa de gdb e gcc MinGW no Windows")


def test_parse_mi_records():
    r = parse_line('12^done,bkpt={number="1",type="breakpoint",addr="0x0000000140001680",func="GameLoop"}')
    assert r.kind == "result" and r.cls == "done" and r.token == 12 and r.data["bkpt"]["number"] == "1"
    r = parse_line('*stopped,reason="signal-received",signal-name="SIGSEGV",frame={addr="0x1",args=[{name="a",value="1"}]}')
    assert r.kind == "exec" and r.data["signal-name"] == "SIGSEGV" and r.data["frame"]["args"][0]["value"] == "1"
    r = parse_line('~"line\\n\\"q\\"\\t"')
    assert r.kind == "console" and r.text == 'line\n"q"\t'
    r = parse_line('^done,stack=[frame={level="0"},frame={level="1"}]')
    assert [f["frame"]["level"] for f in r.data["stack"]] == ["0", "1"]
    r = parse_line('=library-loaded,id="C:\\\\x.dll",ranges=[{from="0x10",to="0x20"}]')
    assert r.data["id"] == "C:\\x.dll" and r.data["ranges"][0]["to"] == "0x20"


def test_parse_listing():
    lst = ("     1                                  bits 64\n"
           "     5 00000000 4883EC28                sub rsp, 40\n"
           "     6 00000004 E8(00000000)            call Render\n"
           "     7 00000009 48B8EFCDAB8967452301-   mov rax, 0x0123456789abcdef\n"
           "     7 00000012 00\n"
           "     9 00000000 ????????                resd 1\n")
    m = parse_listing(lst)
    assert m[5] == (0, 4) and m[6] == (4, 5) and m[7] == (9, 10) and m[9] == (0, 0)


def test_effective_address():
    regs = {"rsp": 0x1008, "rax": 3, "rbx": 0x2000}
    assert effective_address("movaps XMMWORD PTR [rsp+0x20],xmm0", regs) == 0x1028
    assert effective_address("mov eax, DWORD PTR [rbx+rax*4-0x8]", regs) == 0x2004


@pytest.fixture(scope="module")
def demo_exe(tmp_path_factory):
    out = tmp_path_factory.mktemp("crashdemo")
    return build.build(out / "bad"), build.build(out / "ok", fixed=True)


@needs_nasm
@needs_gdb
def test_session_explains_misaligned_call(demo_exe):
    from asmdbg.gdb.session import Session

    s = Session(demo_exe[0], config=ProjectConfig.load(DEMO / "asmdbg.toml"))
    try:
        stop = s.run()
        assert stop.crashed and stop.signal == "SIGSEGV"
        ex = explain(s, stop)
        assert ex.cause == "misaligned-sse"
        assert ex.instruction.startswith("movaps")
        assert [f.func for f in ex.frames[:4]] == ["Render", "Step", "GameLoop", "main"]
        assert ex.frames[1].asm.site.line == 36 and ex.frames[2].asm.site.line == 23
        assert [(f.id, f.location.line) for f in ex.related_findings] == [("STK001", 36)]
        assert any("ntdll.dll" in p.lower() for p in ex.libraries)
    finally:
        s.close()


@needs_nasm
@needs_gdb
def test_session_asm_breakpoint_and_state(demo_exe):
    from asmdbg.gdb.session import Session

    # o mapa .asm sai do fonte do build (o --fixed muda bytes: com o fonte do exemplo os breakpoints
    # seriam recusados por nao conferirem com o executavel)
    ok = demo_exe[1].parent
    config = ProjectConfig.from_dict({"sources": ["game.asm"], "entry_points": ["main"], "default_abi": "win64",
                                      "internal_abi": "win64", "c_sources": [str(DEMO / "main.c")]}, ok)
    s = Session(demo_exe[1], config=config)
    try:
        s.break_insert(str(ok / "game.asm") + ":22")
        s.start()
        stop = s.cont()
        assert stop.reason == "breakpoint-hit"
        line = s.asm_line(stop.addr)
        assert line is not None and line.site.line == 22 and line.text == "call Render"
        regs = s.registers()
        assert regs["rsp"] % 16 == 0  # GameLoop alinhado antes do call
        assert s.read_memory(regs["rsp"], 8) is not None
        s.stepi()  # entra em Render
        assert s.registers()["rsp"] % 16 == 8
        s.break_delete("2")
        stop = s.cont()
        assert stop.exited and stop.exit_code == 0
    finally:
        s.close()
