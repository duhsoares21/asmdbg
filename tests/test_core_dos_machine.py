"""C core, phase C2 (core/dos/machine, bios, kernel, devices, history): the C DOS machine against the
Python one.

Each scenario is a DOS program (assembled with the toolchain's NASM, or linked into an .EXE by the
Python OMF linker) and a script: load it, feed keys and hardware key events, set breakpoints,
watchpoints and interrupt breakpoints, run, undo, dump the state. core/tests/dos_machine_tool runs
the script on the C machine (its header describes the script); PythonSide runs it on
asmdbg/dos/machine.py. Both must print exactly the same lines: every stop (reason, exit code, fault
kind and message), registers, FLAGS, instruction count, program output, the text screen, a CRC of
the whole megabyte of memory and of the palette, DOS memory blocks, keyboard and device state, and
the history length. Each side runs in its own folder, because the programs create and delete files.

The timer is off on both sides (IRQ0 depends on the host clock), so the runs are repeatable.
Skipped without the toolchain (asmdbg tools install).
"""
from __future__ import annotations

import subprocess
import zlib
from pathlib import Path

import pytest

from asmdbg.dos.machine import Machine
from asmdbg.toolchain import resolve
from tests.test_core_base import BUILD, CMAKE_BIN, built_core  # noqa: F401 (fixture)

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(not (CMAKE_BIN / "cmake.exe").exists() or NASM is None,
                                reason="asmdbg toolchain not installed")

DOS_MACHINE_TOOL = BUILD / "tests" / "dos_machine_tool.exe"
REASONS = ("breakpoint", "step", "exited", "fault", "int3", "interrupted", "input", "watch", "intbreak")


def hex_or_dash(data: bytes) -> str:
    return data.hex() if data else "-"


class PythonSide:
    """Runs a dos_machine_tool script on the Python machine and prints the same lines."""

    def __init__(self, folder: Path):
        self.m = Machine(folder, timer=False, blocking_input=False)
        self.watches: dict[int, tuple[int, int, str]] = {}
        self.int_breaks: list[tuple[int, int | None]] = []
        self.out: list[str] = []

    def run_script(self, script: list[str]) -> list[str]:
        for line in script:
            word, _, rest = line.partition(" ")
            getattr(self, "do_" + word)(rest)
        return self.out

    def do_load(self, rest: str) -> None:
        path_hex, args_hex = rest.split()
        args = "" if args_hex == "-" else bytes.fromhex(args_hex).decode()
        try:
            self.m.load_program_file(Path(bytes.fromhex(path_hex).decode()), args)
            self.out.append("loaded")
        except ValueError as e:
            self.out.append(f"error {e}")

    def do_history(self, rest: str) -> None:
        self.m.enable_history(int(rest))

    def do_text(self, rest: str) -> None:
        self.m.feed_text(bytes.fromhex(rest).decode())

    def do_key(self, rest: str) -> None:
        ascii_code, scan = map(int, rest.split())
        self.m.feed_key(ascii_code, scan)

    def do_event(self, rest: str) -> None:
        scan, down, extended = map(int, rest.split())
        self.m.key_event(scan, bool(down), bool(extended))

    def do_breakpoint(self, rest: str) -> None:
        self.m.breakpoints.add(int(rest))

    def do_watch(self, rest: str) -> None:
        wid, start, size, kind = map(int, rest.split())
        self.watches[wid] = (start, size, {1: "w", 2: "r", 3: "rw"}[kind])
        self.m.set_watches(self.watches)

    def do_intbreak(self, rest: str) -> None:
        number, ah = map(int, rest.split())
        self.int_breaks.append((number, None if ah < 0 else ah))
        self.m.int_breaks = list(self.int_breaks)

    def do_run(self, rest: str) -> None:
        limit, skip = map(int, rest.split())
        st = self.m.run(limit or None, bool(skip))
        code = st.code if st.code is not None else -1
        message = hex_or_dash((st.message or "").encode())
        self.out.append(f"stop {st.reason} {code} {st.kind or '-'} {message}")
        if st.reason == "watch":
            hit = self.m.watch_hit
            self.out.append(f"watchhit {hit['id']} {hit['addr']} {hit['access']} {hex_or_dash(hit['old'][:256])}")
        if st.reason == "intbreak":
            number, ah = self.m.int_hit
            self.out.append(f"inthit {number} {-1 if ah is None else ah}")

    def do_undo(self, rest: str) -> None:
        for _ in range(int(rest)):
            why = self.m.undo()
            if why is not None:
                self.out.append(f"refused {why}")
                break
        self.out.append("undone")

    def do_dump(self, _rest: str) -> None:
        m = self.m
        cpu = m.cpu
        out = self.out
        out.append("regs " + " ".join(f"{cpu.rh[k] << 16 | cpu.r[k]:08x}" for k in range(8)))
        out.append("segs " + " ".join(f"{cpu.s[k]:04x}" for k in range(6)))
        out.append(f"ip {cpu.ip:04x} flags {cpu.flags:04x} count {cpu.count}")
        out.append(f"exited {int(m.exited)} {-1 if m.exit_code is None else m.exit_code}")
        out.append("output " + hex_or_dash(m.output_text().encode()))
        row, col = m.cursor()
        out.append(f"video {m.video_mode} {m.columns} {m.rows} cursor {row} {col}")
        for text in m.screen_text():
            out.append("screen " + hex_or_dash(text.encode()))
        out.append(f"memory {zlib.crc32(bytes(m.mem)):08x}")
        out.append(f"palette {zlib.crc32(bytes(c for rgb in m.dac for c in rgb)):08x}")
        out.append("blocks" + "".join(f" {s:04x}:{p:04x}" for s, p in sorted(m.blocks.items())))
        history = len(m.history) if m.history is not None else 0
        line = len(m._line) if m._line is not None else -1
        pending = -1 if m._pending_scan is None else m._pending_scan
        out.append(f"history {history} keys {len(m.keys)} pending {pending} stdin {len(m._stdin_buf)} "
                   f"line {line}")
        out.append(f"devices mask {m.pic_mask:02x} isr {m._isr:02x} scan {m.last_scan:02x} "
                   f"full {int(m._p60_full)} p61 {m.port61:02x} dac {m._dac_w} {m._dac_r} {len(m._dac_comp)}")


def assemble(folder: Path, body: str, name: str = "prog") -> Path:
    src = folder / f"{name}.asm"
    src.write_text("bits 16\norg 100h\n" + body, encoding="utf-8")
    out = folder / f"{name}.com"
    r = subprocess.run([NASM, "-f", "bin", "-o", str(out), str(src)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return out


def link_exe(folder: Path, source: str, name: str = "prog") -> Path:
    from asmdbg.dos.omf import link_files

    src = folder / f"{name}.asm"
    src.write_text(source, encoding="utf-8")
    obj = folder / f"{name}.obj"
    r = subprocess.run([NASM, "-f", "obj", "-o", str(obj), str(src)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    exe = folder / f"{name}.exe"
    link_files([obj], exe)
    return exe


def compare(tmp_path: Path, program: bytes, script: list[str], name: str = "prog.com") -> list[str]:
    """Runs `script` (with "load" first) on both machines, each in its own folder; returns the lines."""
    outputs = []
    for side in ("py", "c"):
        folder = tmp_path / side
        folder.mkdir()
        path = folder / name
        path.write_bytes(program)
        full = [script[0].replace("PROGRAM", path.as_posix().encode().hex())] + script[1:]
        if side == "py":
            outputs.append(PythonSide(folder).run_script(full))
        else:
            r = subprocess.run([str(DOS_MACHINE_TOOL), str(folder)], input="\n".join(full) + "\n",
                               capture_output=True, text=True, timeout=300)
            assert r.returncode == 0, r.stderr
            outputs.append(r.stdout.splitlines())
    python_lines, c_lines = outputs
    for k, (p, c) in enumerate(zip(python_lines, c_lines)):
        assert c == p, f"line {k}: C differs from Python\n  python: {p}\n  c:      {c}"
    assert len(c_lines) == len(python_lines)
    return c_lines


def program_bytes(tmp_path: Path, body: str) -> bytes:
    build = tmp_path / "build"
    build.mkdir(exist_ok=True)
    return assemble(build, body).read_bytes()


LOAD = "load PROGRAM -"


def args_hex(text: str) -> str:
    return text.encode().hex()


# ------------------------------------------------------------------ console and keyboard
HELLO = r"""
    mov ah, 09h
    mov dx, msg
    int 21h
    mov ah, 02h
    mov dl, 'T'
    int 21h
    mov dl, 9                   ; TAB: to the next multiple of 8
    int 21h
    mov dl, 'U'
    int 21h
    mov dl, 7                   ; BEL
    int 21h
    mov dl, 8                   ; BS
    int 21h
    mov ax, 0E41h               ; INT 10h tty
    int 10h
    mov ax, 4C03h
    int 21h
msg db "ola, mundo", 13, 10, 0E9h, 0B0h, 0DBh, "$"
"""


def test_hello_output_screen_and_exit_code(tmp_path, built_core):
    lines = compare(tmp_path, program_bytes(tmp_path, HELLO), [f"load PROGRAM {args_hex('  a b')}",
                                                               "run 0 1", "dump"])
    assert lines[1] == "stop exited 3 - -"


INPUT = r"""
    mov ah, 01h                 ; 'x', with echo
    int 21h
    mov [c1], al
    mov ah, 07h                 ; 'Y'
    int 21h
    mov [c2], al
    mov ah, 08h                 ; extended key: 0, then the scan code
    int 21h
    mov [c3], al
    mov ah, 08h
    int 21h
    mov [c4], al
    mov ah, 0Bh                 ; a key is waiting
    int 21h
    mov [c5], al
    mov ah, 0Ah                 ; a line, with backspace and a beep when full
    mov dx, buf
    int 21h
    mov ah, 0Ah                 ; buffer of size 0: returns at once
    mov dx, buf0
    int 21h
    mov ah, 3Fh                 ; handle 0: a line, given out 3 bytes at a time
    xor bx, bx
    mov cx, 3
    mov dx, buf2
    int 21h
    mov [n1], ax
    mov ah, 3Fh
    mov cx, 10
    mov dx, buf2 + 3
    int 21h
    mov [n2], ax
    mov ah, 06h                 ; direct console input, without waiting
    mov dl, 0FFh
    int 21h
    mov [c6], al
    pushf
    pop word [f6]
    mov ax, 0C08h               ; flush, then wait for a key
    int 21h
    mov [c7], al
    mov ah, 06h                 ; nothing waiting now
    mov dl, 0FFh
    int 21h
    pushf
    pop word [f7]
    mov ah, 06h                 ; DL != FFh writes it
    mov dl, '#'
    int 21h
    mov ax, 4C00h
    int 21h
c1 db 0
c2 db 0
c3 db 0
c4 db 0
c5 db 0
c6 db 0
c7 db 0
n1 dw 0
n2 dw 0
f6 dw 0
f7 dw 0
buf db 6, 0
    times 8 db 0
buf0 db 0, 0
buf2 times 16 db 0
"""


def test_keyboard_input_waits_and_resumes(tmp_path, built_core):
    keys = "xY".encode().hex()
    line = "lin\bha 1234\nzz\nqrest".encode().hex()
    lines = compare(tmp_path, program_bytes(tmp_path, INPUT), [
        LOAD, f"text {keys}", "key 0 72", f"text {line}", "run 0 1", "dump",
        "text 6b", "run 0 1", "dump"])
    stops = [x for x in lines if x.startswith("stop")]
    assert stops == ["stop input -1 - -", "stop exited 0 - -"]


def test_waiting_for_a_line_keeps_what_was_typed(tmp_path, built_core):
    body = "mov ah, 0Ah\nmov dx, buf\nint 21h\nmov ax, 4C00h\nint 21h\nbuf db 10, 0\ntimes 12 db 0\n"
    compare(tmp_path, program_bytes(tmp_path, body), [
        LOAD, "run 0 1", "dump", f"text {'ab'.encode().hex()}", "run 0 1", "dump",
        f"text {'c'.encode().hex()}", "key 13 28", "run 0 1", "dump"])


def test_int16_and_bios_services(tmp_path, built_core):
    body = r"""
    mov ah, 01h                 ; empty buffer: ZF
    int 16h
    pushf
    pop word [r]
    mov ah, 05h                 ; put 'a' in the buffer
    mov cx, 1E61h
    int 16h
    mov ah, 11h
    int 16h
    mov [r + 2], ax
    pushf
    pop word [r + 4]
    mov ah, 10h
    int 16h
    mov [r + 6], ax
    mov ah, 02h
    int 16h
    mov [r + 8], al
    mov ah, 12h
    int 16h
    mov [r + 10], ax
    int 11h
    mov [r + 12], ax
    int 12h
    mov [r + 14], ax
    mov ah, 88h
    int 15h
    mov [r + 16], ax
    mov ah, 0C0h                ; not supported: AH = 86h, CF
    int 15h
    mov [r + 18], ax
    pushf
    pop word [r + 20]
    xor ax, ax
    int 33h
    mov [r + 22], ax
    mov al, 'Z'
    int 29h
    int 28h
    int 1Ch
    int 2Fh
    int 24h
    mov [r + 24], ax
    mov ah, 00h
    int 1Ah
    mov [r + 26], cx
    mov [r + 28], dx
    mov [r + 30], al
    mov ah, 30h
    int 21h
    mov [r + 32], ax
    mov ax, 3521h
    int 21h
    mov [r + 34], bx
    mov [r + 36], es
    mov ah, 2Fh
    int 21h
    mov [r + 38], bx
    mov ah, 1Ah
    mov dx, r + 100
    int 21h
    mov ah, 2Fh
    int 21h
    mov [r + 40], bx
    mov [r + 42], es
    mov ah, 19h
    int 21h
    mov [r + 44], al
    mov ah, 0Eh
    int 21h
    mov [r + 45], al
    mov ax, 3300h
    int 21h
    mov [r + 46], dl
    mov ah, 51h
    int 21h
    mov [r + 48], bx
    mov ah, 62h
    int 21h
    mov [r + 50], bx
    mov ax, 4400h
    mov bx, 1
    int 21h
    mov [r + 52], dx
    mov ax, 4400h
    mov bx, 7
    int 21h
    mov [r + 54], dx
    mov ax, 4401h               ; other IOCTL functions: error 1
    int 21h
    mov [r + 56], ax
    mov ah, 47h
    mov si, r + 60
    int 21h
    mov ax, 4C00h
    int 21h
r times 200 db 0FFh
"""
    compare(tmp_path, program_bytes(tmp_path, body), [LOAD, "run 0 1", "dump"])


def test_ports_dac_pic_keyboard_controller(tmp_path, built_core):
    body = r"""
    in al, 21h
    mov [r], al
    mov al, 0FCh
    out 21h, al
    in al, 21h
    mov [r + 1], al
    mov dx, 3DAh
    in al, dx
    mov [r + 2], al
    in al, dx
    mov [r + 3], al
    in al, 64h
    mov [r + 4], al
    in al, 60h
    mov [r + 5], al
    in ax, 0F0h                 ; nothing there: all ones
    mov [r + 6], ax
    in al, 0F1h
    mov [r + 8], al
    in al, 20h
    mov [r + 9], al
    mov dx, 3C8h                ; DAC entry 7, then one component of 8
    mov al, 7
    out dx, al
    inc dx
    mov al, 10
    out dx, al
    mov al, 20
    out dx, al
    mov al, 0FFh                ; 6 bits kept
    out dx, al
    mov al, 40
    out dx, al
    mov dx, 3C7h
    mov al, 7
    out dx, al
    mov dx, 3C9h
    in al, dx
    mov [r + 10], al
    in al, dx
    mov [r + 11], al
    in al, dx
    mov [r + 12], al
    in al, dx
    mov [r + 13], al
    mov al, 0B6h                ; PIT channel 2, low then high, mode 3
    out 43h, al
    mov al, 0A9h
    out 42h, al
    mov al, 04h
    out 42h, al
    mov al, 3                   ; speaker on
    out 61h, al
    mov al, 20h                 ; EOI with nothing in service
    out 20h, al
    mov al, 61h
    out 20h, al
    mov ax, 4C00h
    int 21h
r times 32 db 0
"""
    compare(tmp_path, program_bytes(tmp_path, body), [LOAD, "run 0 1", "dump"])


# ------------------------------------------------------------------ video
VIDEO_TEXT = r"""
    mov ax, 0001h               ; 40x25
    int 10h
    mov ax, 0E41h
    int 10h
    mov ax, 0003h
    int 10h
    mov cx, 30                  ; 30 lines: the screen scrolls
.line:
    push cx
    mov ah, 09h
    mov dx, msg
    int 21h
    pop cx
    loop .line
    mov ah, 02h
    xor bh, bh
    mov dx, 050Ah
    int 10h
    mov ah, 09h
    mov al, 'X'
    mov bl, 1Eh
    mov cx, 5
    int 10h
    mov ah, 0Ah
    mov al, 'y'
    mov cx, 3
    int 10h
    mov ah, 08h
    int 10h
    mov [r], ax
    mov ah, 03h
    int 10h
    mov [r + 2], dx
    mov [r + 4], cx
    mov ax, 0601h
    mov bh, 17h
    mov cx, 0202h
    mov dx, 0A28h
    int 10h
    mov ax, 0702h
    mov bh, 20h
    xor cx, cx
    mov dx, 184Fh
    int 10h
    mov ax, 0600h
    mov bh, 07h
    mov cx, 1000h
    mov dx, 12FFh               ; right edge clipped to the screen
    int 10h
    mov ah, 0Fh
    int 10h
    mov [r + 6], ax
    mov [r + 8], bx
    mov ah, 12h
    mov bl, 10h
    int 10h
    mov [r + 10], bx
    mov [r + 12], cx
    push ds
    pop es
    mov ax, 1300h
    mov bl, 4Fh
    mov cx, 5
    mov dx, 1400h
    mov bp, str1
    int 10h
    mov ax, 1303h
    mov cx, 3
    mov dx, 1500h
    mov bp, str2
    int 10h
    mov ax, 1A00h
    int 10h
    mov [r + 14], ax
    mov [r + 16], bx
    mov ah, 01h
    mov cx, 2000h
    int 10h
    mov ah, 05h
    int 10h
    mov ax, 1130h
    mov bh, 2
    int 10h
    mov [r + 18], es
    mov [r + 20], bp
    mov [r + 22], cx
    mov [r + 24], dx
    push ds
    pop es
    mov ah, 02h
    mov dx, 1846h               ; near the bottom right: tty wraps and scrolls
    xor bh, bh
    int 10h
    mov cx, 20
.tty:
    mov ax, 0E2Ah
    int 10h
    loop .tty
    mov ax, 4C05h
    int 21h
msg db "linha de texto", 13, 10, "$"
str1 db "abcde"
str2 db "A", 1Fh, "B", 2Fh, "C", 3Fh
r times 32 db 0
"""


def test_text_video_functions(tmp_path, built_core):
    compare(tmp_path, program_bytes(tmp_path, VIDEO_TEXT), [LOAD, "run 0 1", "dump"])


VIDEO_13 = r"""
    mov ax, 0013h
    int 10h
    mov ah, 0Ch
    mov al, 4
    mov cx, 10
    mov dx, 20
    int 10h
    mov ah, 0Dh
    int 10h
    mov [r], al
    mov ah, 0Ch                 ; outside the screen: ignored
    mov cx, 400
    int 10h
    mov ah, 0Eh
    mov al, 'H'
    mov bl, 0Ch
    int 10h
    mov al, 'i'
    int 10h
    mov ah, 09h
    mov al, '*'
    mov bl, 2
    mov cx, 50
    int 10h
    mov ax, 1010h
    mov bx, 5
    mov dh, 63
    mov ch, 32
    mov cl, 1
    int 10h
    push ds
    pop es
    mov ax, 1012h               ; 8 entries from 250: the index wraps
    mov bx, 250
    mov cx, 8
    mov dx, pal
    int 10h
    mov ax, 1015h
    mov bl, 5
    int 10h
    mov [r + 2], dx
    mov [r + 4], cx
    mov bh, 0
.fonts:
    mov ax, 1130h
    push bx
    int 10h
    pop bx
    mov di, bx
    shl di, 3
    mov [r + 8 + di], es
    mov [r + 10 + di], bp
    mov [r + 12 + di], cx
    mov [r + 14 + di], dx
    inc bh
    cmp bh, 8
    jne .fonts
    push ds
    pop es
    mov ax, 0602h
    mov bh, 3
    xor cx, cx
    mov dx, 0A14h
    int 10h
    mov ax, 0701h
    mov bh, 5
    mov cx, 0305h
    mov dx, 1830h
    int 10h
    mov cx, 26                  ; tty line feeds: the graphics screen scrolls
.lf:
    mov ax, 0E0Ah
    int 10h
    loop .lf
    mov ax, 0E41h
    int 10h
    mov ax, 0083h               ; text mode without clearing
    int 10h
    mov ax, 4C00h
    int 21h
pal db 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24
r times 128 db 0
"""


def test_mode13_video_and_palette(tmp_path, built_core):
    compare(tmp_path, program_bytes(tmp_path, VIDEO_13), [LOAD, "run 0 1", "dump"])


# ------------------------------------------------------------------ files and memory
FILES = r"""
    mov ah, 3Ch
    xor cx, cx
    mov dx, name1
    int 21h
    mov [h], ax
    mov bx, ax
    mov ah, 40h
    mov cx, 10
    mov dx, digits
    int 21h
    mov [r], ax
    mov ax, 4200h
    mov bx, [h]
    xor cx, cx
    mov dx, 2
    int 21h
    mov [r + 2], ax
    mov ah, 3Fh
    mov bx, [h]
    mov cx, 20
    mov dx, buf
    int 21h
    mov [r + 4], ax
    mov ax, 4202h               ; 3 bytes before the end (a signed move)
    mov bx, [h]
    mov cx, 0FFFFh
    mov dx, -3
    int 21h
    mov [r + 6], ax
    mov ah, 40h                 ; 0 bytes: cut the file here
    mov bx, [h]
    xor cx, cx
    int 21h
    mov ax, 4201h               ; before the start: error 1
    mov bx, [h]
    mov cx, 0FFFFh
    mov dx, -100
    int 21h
    mov [r + 8], ax
    mov ah, 3Eh
    mov bx, [h]
    int 21h
    mov ah, 3Eh                 ; closed twice: error 6
    int 21h
    mov [r + 10], ax
    mov ah, 3Eh                 ; a standard handle: fine
    mov bx, 2
    int 21h
    mov ax, 3D00h
    mov dx, name1
    int 21h
    mov [h], ax
    mov bx, ax
    mov ah, 3Fh
    mov cx, 100
    mov dx, buf2
    int 21h
    mov [r + 12], ax
    mov ah, 40h                 ; opened for reading: error 5
    mov bx, [h]
    mov cx, 1
    mov dx, digits
    int 21h
    mov [r + 14], ax
    mov ah, 3Eh
    mov bx, [h]
    int 21h
    mov ax, 3D00h
    mov dx, missing
    int 21h
    mov [r + 16], ax
    mov ax, 3D02h
    mov dx, missing_folder
    int 21h
    mov [r + 18], ax
    mov ax, 3D03h               ; invalid access mode
    mov dx, name1
    int 21h
    mov [r + 20], ax
    mov ax, 3D01h               ; write mode, then append through it
    mov dx, name1
    int 21h
    mov [h], ax
    mov ax, 4202h
    mov bx, [h]
    xor cx, cx
    xor dx, dx
    int 21h
    mov ah, 40h
    mov cx, 3
    mov dx, digits
    int 21h
    mov ah, 3Eh
    int 21h
    mov ah, 41h
    mov dx, name1
    int 21h
    mov ah, 41h                 ; deleted already: error 2
    mov dx, name1
    int 21h
    mov [r + 22], ax
    mov ah, 40h                 ; handle 0 is not for writing: error 6
    xor bx, bx
    mov cx, 2
    mov dx, digits
    int 21h
    mov [r + 24], ax
    mov ah, 40h                 ; handle 1: the screen
    mov bx, 1
    mov cx, 5
    mov dx, digits
    int 21h
    mov ah, 40h                 ; handle 4 swallows it
    mov bx, 4
    mov cx, 5
    int 21h
    mov ah, 3Fh                 ; a handle never opened: error 6
    mov bx, 9
    mov cx, 1
    mov dx, buf
    int 21h
    mov [r + 26], ax
    mov ah, 3Ch                 ; a folder in the way: access denied
    xor cx, cx
    mov dx, dot
    int 21h
    mov [r + 28], ax
    mov ax, 4C00h
    int 21h
name1 db " C:\TESTE.DAT ", 0
missing db "nada.txt", 0
missing_folder db "naoexiste\x.txt", 0
dot db ".", 0
digits db "0123456789"
h dw 0
r times 32 db 0
buf times 32 db 0
buf2 times 128 db 0
"""


def test_file_functions_and_errors(tmp_path, built_core):
    compare(tmp_path, program_bytes(tmp_path, FILES), [LOAD, "run 0 1", "dump"])


def test_memory_blocks(tmp_path, built_core):
    body = r"""
    mov ah, 48h                 ; all memory belongs to the program: fails, BX = 0
    mov bx, 10h
    int 21h
    mov [r], ax
    mov [r + 2], bx
    mov ah, 4Ah                 ; shrink the program to 1000h paragraphs
    mov bx, 1000h
    int 21h
    mov ah, 48h
    mov bx, 100h
    int 21h
    mov [r + 4], ax
    mov ah, 48h
    mov bx, 200h
    int 21h
    mov [r + 6], ax
    mov es, [r + 4]
    mov ah, 49h
    int 21h
    mov ah, 48h                 ; fits in the freed hole
    mov bx, 80h
    int 21h
    mov [r + 8], ax
    mov ah, 48h                 ; too large: BX = the largest free block
    mov bx, 0F000h
    int 21h
    mov [r + 10], ax
    mov [r + 12], bx
    mov es, [r + 8]             ; grow up to the next block: fails, BX = room
    mov ah, 4Ah
    mov bx, 0F0h
    int 21h
    mov [r + 14], ax
    mov [r + 16], bx
    mov ax, 1234h               ; not a block
    mov es, ax
    mov ah, 49h
    int 21h
    mov [r + 18], ax
    mov ah, 4Ah
    int 21h
    mov [r + 20], ax
    mov ax, 4C00h
    int 21h
r times 32 db 0
"""
    compare(tmp_path, program_bytes(tmp_path, body), [LOAD, "run 0 1", "dump"])


# ------------------------------------------------------------------ interrupts, faults, exits
def test_hooked_int21_chains_to_the_native_handler(tmp_path, built_core):
    body = r"""
    mov ax, 3521h
    int 21h
    mov [old], bx
    mov [old + 2], es
    mov ax, 2521h
    mov dx, handler
    int 21h
    mov ah, 09h
    mov dx, msg
    int 21h
    mov ah, 02h
    mov dl, '!'
    int 21h
    push ds
    lds dx, [old]
    mov ax, 2521h               ; through the handler too, while it is still installed
    int 21h
    pop ds
    mov al, [count]
    mov ah, 4Ch
    int 21h
handler:
    inc byte [cs:count]
    jmp far [cs:old]
old dw 0, 0
count db 0
msg db "pelo gancho$"
"""
    lines = compare(tmp_path, program_bytes(tmp_path, body), [LOAD, "run 0 1", "dump"])
    assert lines[1] == "stop exited 3 - -"            # 09h, 02h, 25h; the 4Ch is native


@pytest.mark.parametrize("body", [
    "xor bl, bl\nmov ax, 5\ndiv bl\n",                                  # divide error
    "mov al, 7Fh\nadd al, 1\ninto\n",                                   # INTO: no rewind
    "mov ax, 10\nbound ax, [lim]\nlim dw 0, 5\n",                       # BOUND
    "int 60h\n",                                                        # no handler
    "mov ah, 0FFh\nint 21h\n",                                          # unknown DOS function
    "mov ax, 0004h\nint 10h\n",                                         # unsupported video mode
    "mov ah, 0FFh\nint 10h\n",
    "mov ah, 0FFh\nint 16h\n",
    "mov ah, 0FFh\nint 1Ah\n",
    "mov ah, 09h\nmov dx, 200h\nint 21h\n",                             # no '$' in 64 KiB
    "db 0Fh, 0FFh\n",                                                   # invalid opcode
    "mov ax, 3100h\nint 21h\n",                                         # TSR
    "ret\n",                                                            # RET to PSP:0000
    "int 20h\n",
    "mov ah, 0\nint 21h\n",
    "int 3\nmov ax, 4C07h\nint 21h\n",                                  # INT 3, then on
])
def test_faults_traps_and_exits(tmp_path, built_core, body):
    compare(tmp_path, program_bytes(tmp_path, body), [LOAD, "run 0 1", "dump", "run 0 1", "dump"])


EXE = r"""
bits 16
segment code
..start:
    mov ax, data
    mov ds, ax
    mov ah, 09h
    mov dx, msg
    int 21h
    call far other
    mov ax, [table + 2]
    mov [copy], ax
    mov ax, seg other
    mov [copy + 2], ax
    mov al, [exit_how]
    cmp al, 1
    je .int20
    mov ax, 4C02h
    int 21h
.int20:
    int 20h                     ; from an .EXE: CS is not the PSP
segment code2
other:
    inc word [counter]
    retf
segment data
msg db "do exe$"
counter dw 0
table dw 0, other
copy dw 0, 0
exit_how db EXIT_HOW
segment stack stack
    resb 256
"""


@pytest.mark.parametrize("exit_how", [0, 1])
def test_exe_loading_and_relocations(tmp_path, built_core, exit_how):
    build = tmp_path / "build"
    build.mkdir()
    exe = link_exe(build, EXE.replace("EXIT_HOW", str(exit_how))).read_bytes()
    compare(tmp_path, exe, [f"load PROGRAM {args_hex('x')}", "dump", "run 0 1", "dump"], name="prog.exe")


def test_load_errors(tmp_path, built_core):
    lines = compare(tmp_path, b"\x90" * 0xFF00, [LOAD, "dump"])
    assert lines[0].startswith("error programa .COM grande demais")
    mz = bytearray(64)
    mz[0:2] = b"MZ"
    mz[2:4] = (64).to_bytes(2, "little")        # last page: 64 bytes
    mz[4:6] = (1).to_bytes(2, "little")
    mz[8:10] = (2).to_bytes(2, "little")        # header: 2 paragraphs
    mz[10:12] = (0xA000).to_bytes(2, "little")  # needs more than 640 KiB
    mz[24:26] = (28).to_bytes(2, "little")
    (tmp_path / "big").mkdir()
    lines = compare(tmp_path / "big", bytes(mz), [LOAD], name="big.exe")
    assert lines[0].startswith("error programa .EXE grande demais")


# ------------------------------------------------------------------ hardware keyboard
KBD_GAME = r"""
    cli
    mov ax, 2509h
    mov dx, kbd
    int 21h
    sti
.wait_a:
    cmp byte [held + 1Eh], 1
    jne .wait_a
.wait_release:
    cmp byte [held + 1Eh], 0
    jne .wait_release
.wait_up:
    cmp byte [held + 48h], 1
    jne .wait_up
    mov al, [seen]
    mov ah, 4Ch
    int 21h
kbd:
    push ax
    push bx
    in al, 60h
    cmp al, 0E0h
    jne .key
    inc byte [cs:seen]
    jmp .done
.key:
    mov bl, al
    and bx, 7Fh
    test al, 80h
    jnz .release
    mov byte [cs:held + bx], 1
    jmp .done
.release:
    mov byte [cs:held + bx], 0
.done:
    mov al, 20h
    out 20h, al
    pop bx
    pop ax
    iret
seen db 0
held times 128 db 0
"""


def test_hardware_keys_reach_the_program_handler(tmp_path, built_core):
    lines = compare(tmp_path, program_bytes(tmp_path, KBD_GAME), [
        LOAD, "run 20000 1", "event 30 1 0", "run 20000 1", "dump",
        "event 30 0 0", "event 72 1 1", "run 200000 1", "dump"])
    assert "stop exited 1 - -" in lines


def test_bios_keyboard_handler_and_polling(tmp_path, built_core):
    shift = r"""
.w: mov ah, 02h
    int 16h
    test al, 02h
    jz .w
    in al, 60h
    mov ah, 4Ch
    int 21h
"""
    compare(tmp_path, program_bytes(tmp_path, shift), [
        LOAD, "run 5000 1", "event 42 1 0", "event 42 1 1", "event 70 1 0", "event 70 0 0",
        "run 50000 1", "dump"])
    polling = r"""
    in al, 21h
    or al, 02h
    out 21h, al
.w: in al, 64h
    test al, 1
    jz .w
    in al, 60h
    mov ah, 4Ch
    int 21h
"""
    (tmp_path / "polling").mkdir()
    compare(tmp_path / "polling", program_bytes(tmp_path / "polling", polling), [
        LOAD, "run 5000 1", "event 57 0 0", "run 50000 1", "dump"])


# ------------------------------------------------------------------ debugging
DEBUGGEE = r"""
    mov word [var], 5           ; a write watch
    mov ax, [var2]              ; a read watch
    mov ah, 02h                 ; the BIOS writes the cursor at 0040:0050
    xor bh, bh
    mov dx, 0304h
    int 10h
    mov ax, 0601h               ; a block write over the second text row
    mov bh, 07h
    xor cx, cx
    mov dx, 184Fh
    int 10h
    mov ah, 09h
    mov dx, msg
    int 21h
    mov ah, 0
    int 16h
    mov [var], ax
    mov ah, 0Eh
    int 10h
    mov ax, 4C00h
    int 21h
msg db "depurando$"
    times 100h - ($ - $$) db 0
var dw 0                        ; at 0800:0200
var2 dw 1234h
"""


def test_watchpoints(tmp_path, built_core):
    var = (0x800 << 4) + 0x200
    lines = compare(tmp_path, program_bytes(tmp_path, DEBUGGEE), [
        LOAD, f"watch 1 {var} 2 1", f"watch 2 {var + 2} 2 2", "watch 3 1104 2 3",
        f"watch 4 {0xB8000 + 160} 4 1", "text 71",
        "run 0 1", "dump", "run 0 1", "run 0 1", "run 0 1", "run 0 1", "run 0 1", "dump"])
    assert sum(1 for x in lines if x.startswith("watchhit")) == 6


def test_breakpoints_and_interrupt_breakpoints(tmp_path, built_core):
    compare(tmp_path, program_bytes(tmp_path, DEBUGGEE), [
        LOAD, "breakpoint 33030", "intbreak 33 9", "intbreak 16 -1", "text 71",
        "run 0 0", "dump", "run 0 1", "run 0 1", "run 0 1", "run 0 1", "run 0 1", "run 0 1", "dump"])


def test_history_undo_restores_every_state(tmp_path, built_core):
    script = [LOAD, "history 100000", "text 71", "run 7 1", "dump"]
    for _ in range(7):
        script += ["undo 1", "dump"]
    script += ["undo 1", "run 0 1", "dump", "undo 5", "dump", "run 0 1", "dump"]
    lines = compare(tmp_path, program_bytes(tmp_path, DEBUGGEE), script)
    assert "refused o historico acabou: nao ha instrucao anterior guardada" in lines


def test_history_through_video_keys_and_palette(tmp_path, built_core):
    script = [LOAD, "history 100000", "run 40 1", "dump", "undo 40", "dump", "run 0 1", "dump",
              "undo 25", "dump", "undo 1000", "dump", "run 0 1", "dump"]
    compare(tmp_path, program_bytes(tmp_path, VIDEO_13), script)
    (tmp_path / "input").mkdir()
    line = "lin\bha 1234\nzz\nqrest".encode().hex()
    compare(tmp_path / "input", program_bytes(tmp_path / "input", INPUT), [
        LOAD, "history 100000", f"text {'xY'.encode().hex()}", "key 0 72", f"text {line}",
        "run 0 1", "dump", "undo 30", "dump", "undo 1000", "dump", "text 6b", "run 0 1", "dump"])


def test_history_through_hardware_keys(tmp_path, built_core):
    compare(tmp_path, program_bytes(tmp_path, KBD_GAME), [
        LOAD, "history 100000", "run 3000 1", "event 30 1 0", "event 30 0 0", "event 72 1 1",
        "run 600 1", "dump", "undo 600", "dump", "run 200000 1", "dump"])


def test_disk_effects_are_a_barrier(tmp_path, built_core):
    lines = compare(tmp_path, program_bytes(tmp_path, FILES), [
        LOAD, "history 1000", "run 5 1", "dump", "undo 3", "dump"])
    assert any(x.startswith("refused a instrucao anterior teve efeito no disco") for x in lines)
