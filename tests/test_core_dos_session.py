"""C core, phase C2 (core/dos/session): the C debugging session against the Python one.

A program is debugged on both sides with the same commands: breakpoints by line and by symbol,
watchpoints, a breakpoint on an interrupt, running, stepping (instruction and line, into and over),
leaving a function, going back in time (instruction, line, to the last writer), the stack, the
registers, expressions, the history, the disassembly, the explanation of a fault, and the error
messages of bad requests. core/tests/dos_session_tool runs them on the C session and
asmdbg/dos/session.py on the Python one; every printed line must match.

The Python session builds the address <-> line map from the project; its lines, bases, symbols
and symbol sizes are handed to the C side (which cannot build them before phase C3). The timer
is off on both sides, so the runs are repeatable. Skipped without the toolchain.
"""
from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.dos.session import DosSession
from asmdbg.toolchain import resolve
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 (fixture)

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

DOS_SESSION_TOOL = BUILD / "tests" / "dos_session_tool.exe"

COM = """org 100h
inicio:
    mov ah, 09h
    mov dx, msg
    int 21h
    call rotina
    call rotina             ; linha 7
    mov ah, 0
    int 16h
    mov [tecla], al
    mov bl, 0
    div bl
    mov ax, 4C00h
    int 21h

rotina:
    push bx
    inc word [contador]
    mov cx, 3
.volta:
    loop .volta
    pop bx
    ret

msg db "ola$"
contador dw 0
tecla db 0
tabela times 20 db 0
"""

COM_COMMANDS = [
    "break src/main.asm:7", "break rotina", "break nada", "break main.asm:7", "break *0x8100",
    "watch contador -", "watch tecla,1 access", "watch tabela -", "watch xyz -",
    "watch contador,0 -", "watch contador,abc -", "watch contador tipo", "watch 0800:0200h,2 write",
    "intbreak 22 -1", "intbreak 300 -1",
    "eval ax", "eval $AL", "eval pc", "eval contador", "eval 0x10", "eval 010", "eval 1_000",
    "eval nada", "keys x -", "keys - f1", "keys - nada",
    "cont", "backtrace", "stack", "regs",
    "cont", "cont", "next", "step", "finish", "nexti", "stepi",
    "rstepi", "rstep", "rcont", "rcont", "history 8",
    "delete 1,2,5", "unwatch 1", "unwatch 2", "unwatch 4", "unwatch 5",
    "cont", "regs", "cont", "explain", "disasm 33024 33060", "output",
]

MAIN = """bits 16
extern imprime
global msg

segment code
..start:
    mov ax, data
    mov ds, ax
    mov dx, msg
    call imprime
    call far longe
    mov ax, 4C00h
    int 21h

segment code2
longe:
    call perto
    retf
perto:
    ret

segment data
msg: db "oi do exe$"

segment stack stack
    resb 256
"""

LIB = """bits 16
global imprime
segment code
imprime:
    mov ah, 09h
    int 21h
    ret
"""

EXE_COMMANDS = [
    "break imprime", "break perto", "cont", "backtrace", "stack", "finish", "next",
    "cont", "backtrace", "stack", "step", "explain", "cont", "cont", "rstepi", "explain", "output",
]


def h(text: str) -> str:
    return text.encode("utf-8").hex() or "-"


def f(value) -> str:
    return "-" if value is None or value == "" else str(value)


class PythonSide:
    def __init__(self, session: DosSession):
        self.s = session
        self.out: list[str] = []
        self.text: list[str] = []
        session.on_event = lambda ev: self.text.append(ev["text"]) if ev["event"] == "output" else None

    def stop(self, st) -> None:
        raw = st.raw or {}
        self.out.append(f"stop {st.reason}|{f(st.signal)}|{f(st.meaning)}|{f(st.addr)}|{f(st.func)}|"
                        f"{f(st.exit_code)}|{f(st.bkpt)}|{int(bool(raw.get('reverse')))}|"
                        f"{f(raw.get('dos_fault'))}")
        w = raw.get("watch")
        if w and not w.get("reverse"):
            self.out.append(f"  watch {w['id']}|{w['expr']}|{w['addr']}|{w['access']}|{w['old']}|{w['new']}|"
                            f"{w['by']}|{f(w['instruction'])}|{w['text']}")
        elif w:
            self.out.append(f"  reverse watch {w['id']}|{w['expr']}|{w['by']}")
        ib = raw.get("intbreak")
        if ib:
            self.out.append(f"  intbreak {ib['int']}|{-1 if ib['ah'] is None else ib['ah']}|{ib['text']}")

    def run(self, command: str) -> None:
        word, *args = command.split(" ")
        s = self.s
        motions = {"cont": s.cont, "stepi": s.stepi, "nexti": s.nexti, "finish": s.finish,
                   "step": lambda: s.step_line(True), "next": lambda: s.step_line(False),
                   "rstepi": s.reverse_stepi, "rstep": s.reverse_step_line, "rcont": s.reverse_continue}
        try:
            if word in motions:
                self.stop(motions[word]())
            elif word == "start":
                self.stop(s.start())
            elif word == "break":
                self.out.append(f"break {s.break_insert(args[0])}")
            elif word == "delete":
                s.break_delete(args[0])
            elif word == "watch":
                self.out.append(f"watch {s.watch(args[0], args[1] if args[1] != '-' else 'write')}")
            elif word == "unwatch":
                s.watch_delete(args[0])
            elif word == "intbreak":
                n, ah = int(args[0]), int(args[1])
                self.out.append(f"intbreak {s.int_break(n, None if ah < 0 else ah)}")
            elif word == "keys":
                s.feed_keys("" if args[0] == "-" else args[0], None if args[1] == "-" else args[1])
            elif word == "eval":
                self.out.append(f"eval {s.evaluate(args[0])}")
            elif word == "regs":
                regs = s.registers()
                self.out.append("regs" + "".join(f" {n}={regs[n]}" for n in s.register_names()))
            elif word == "backtrace":
                for fr in s.full_backtrace():
                    self.out.append(f"frame {fr.level}|{fr.addr}|{f(fr.func)}|"
                                    f"{fr.asm.site.line if fr.asm is not None else '-'}")
            elif word == "stack":
                for w in s.stack_words():
                    self.out.append(f"word {w['addr']}|{w['seg_off']}|{w['value']}|{f(w['note'])}")
            elif word == "history":
                hist = s.history_list(int(args[0]))
                self.out.append(f"history {hist['size']} {hist['capacity']}")
                self.out += [f"  {i['addr']}|{i['seg_off']}|{i['text']}|{f(i['src'])}" for i in hist["items"]]
            elif word == "explain":
                e = s.explain()
                self.out.append(f"explain {e['cause']}|{e['address']}|{e['instruction']}")
                self.out += e["text"].split("\n")
            elif word == "disasm":
                self.out += [f"disasm {a} {t}" for a, t in s.disassemble(int(args[0]), int(args[1]))]
            elif word == "output":
                self.out.append(f"output {f(''.join(self.text))}")
        except ValueError as e:
            self.out.append(f"erro: {e}")


def c_command(command: str) -> str:
    """The command with its text fields in hex, for the C tool."""
    word, *args = command.split(" ")
    if word in ("break", "eval"):
        return f"{word} {h(args[0])}"
    if word == "delete":
        return f"delete {h(args[0])}"
    if word == "watch":
        return f"watch {h(args[0])} {h(args[1] if args[1] != '-' else 'write')}"
    if word == "keys":
        return f"keys {'-' if args[0] == '-' else h(args[0])} {'-' if args[1] == '-' else h(args[1])}"
    return command


def map_commands(session: DosSession) -> list[str]:
    smap = session.srcmap
    commands = [f"line {cl.unit} {cl.stmt} {h(cl.section)} {cl.offset} {cl.size} {h(str(cl.site.file))} "
                f"{cl.site.line} {h(cl.text)}" for um in smap.units for cl in um.lines]
    commands += [f"base {unit} {h(sec)} {a}" for (unit, sec), a in smap.bases.items()]
    commands += [f"symbol {h(n)} {a}" for n, a in smap.symbols.items()]
    for name in smap.symbols:
        size = session._symbol_size(name)
        if size:
            commands.append(f"size {h(name)} {size}")
    return [*commands, "reindex"]


def compare(tmp_path: Path, cfg: ProjectConfig, program: Path, commands: list[str]) -> list[str]:
    python = PythonSide(DosSession(program, config=cfg, timer=False))
    script = [*map_commands(python.s), f"session {h(str(program))} {h(str(cfg.root))}"]
    script += [c_command(c) for c in commands]
    for command in ["start", *commands]:
        python.run(command)
    python.s.close()
    path = tmp_path / "script.txt"
    path.write_text("\n".join(script) + "\n", encoding="utf-8")
    result = subprocess.run([str(DOS_SESSION_TOOL), str(path)], capture_output=True, timeout=120)
    c_out = result.stdout.decode("utf-8").replace("\r\n", "\n")
    assert c_out == "\n".join(python.out) + "\n"
    return python.out


def test_com_session(tmp_path):
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "src" / "main.asm").write_text(COM, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    (root / "build").mkdir()
    program = root / "build" / "prog.com"
    subprocess.run([NASM, "-f", "bin", "-o", str(program), str(root / "src" / "main.asm")], check=True)
    out = compare(tmp_path, ProjectConfig.load(root / "asmdbg.toml"), program, COM_COMMANDS)
    text = "\n".join(out)
    for expected in ("watchpoint-trigger", "SIGFPE", "intbreak 22", "reverse watch", "frame 1|",
                     "nenhuma instrucao", "tamanho invalido"):
        assert expected in text


def test_exe_session(tmp_path):
    from asmdbg.toolchain.combuild import build_dos

    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    for name, text in (("main", MAIN), ("lib", LIB)):
        (root / "src" / f"{name}.asm").write_text(text, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "exe"\nsources = ["src/main.asm", "src/lib.asm"]\n'
                                      'output = "build/prog.exe"\nentry_points = ["..start"]\n',
                                      encoding="utf-8")
    cfg = ProjectConfig.load(root / "asmdbg.toml")
    code, program = build_dos(cfg, NASM, out=lambda _line: None)
    assert code == 0
    out = compare(tmp_path, cfg, program, EXE_COMMANDS)
    text = "\n".join(out)
    assert "exited-normally" in text and "o programa terminou" in text


def test_missing_program(tmp_path):
    script = tmp_path / "script.txt"
    script.write_text(f"session {h(str(tmp_path / 'nada.com'))} -\n", encoding="utf-8")
    result = subprocess.run([str(DOS_SESSION_TOOL), str(script)], capture_output=True, timeout=60)
    with pytest.raises(ValueError) as python:
        DosSession(tmp_path / "nada.com")
    assert result.stdout.decode("utf-8").strip() == f"erro: {python.value}"
