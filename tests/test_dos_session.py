"""X2: depuracao de .COM pelo servidor (DosSession) e o disassembler 8086."""

from __future__ import annotations

import json
import re
import subprocess
import threading
from pathlib import Path

import pytest

from asmdbg.dos.disasm import decode
from asmdbg.toolchain import resolve

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(NASM is None, reason="precisa do nasm do asmdbg")

PROG = """bits 16
org 100h

start:
    mov ah, 09h
    mov dx, prompt
    int 21h
    mov ah, 0Ah
    mov dx, buf
    int 21h             ; le uma linha
    mov cx, 3
    xor ax, ax
.soma:
    call dobra
    loop .soma
    mov [total], ax
    mov bl, [buf+1]     ; quantos caracteres
    mov ax, 4C00h
    or al, bl
    int 21h

dobra:
    add ax, cx
    add ax, cx
    ret

divide:
    xor bl, bl
    div bl
    ret

prompt db 'Nome: $'
buf db 10, 0
    times 11 db 0
total dw 0
"""


def _line(text: str, needle: str) -> int:
    return next(i for i, ln in enumerate(text.splitlines(), 1) if needle in ln)


class Ev:
    """Saida do servidor: guarda os eventos."""

    def __init__(self):
        self.events: list[dict] = []
        self.lock = threading.Lock()
        self.cond = threading.Condition(self.lock)

    def write(self, s: str) -> None:
        for line in s.splitlines():
            if line.strip():
                obj = json.loads(line)
                with self.cond:
                    self.events.append(obj)
                    self.cond.notify_all()

    def flush(self) -> None:
        pass

    def wait(self, pred, timeout: float = 10.0) -> dict:
        with self.cond:
            ok = self.cond.wait_for(lambda: any(pred(e) for e in self.events), timeout)
            assert ok, f"evento nao chegou; eventos: {self.events[-10:]}"
            return next(e for e in self.events if pred(e))

    def output(self) -> str:
        return "".join(e["text"] for e in self.events if e.get("event") == "output")


def _project(tmp_path: Path, src: str = PROG) -> Path:
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "src" / "main.asm").write_text(src, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    (root / "build").mkdir()
    subprocess.run([NASM, "-f", "bin", "-o", str(root / "build" / "prog.com"), str(root / "src" / "main.asm")],
                   check=True)
    return root


def _server(tmp_path: Path, src: str = PROG):
    from asmdbg.ui.server import Server

    root = _project(tmp_path, src)
    ev = Ev()
    srv = Server(out=ev)
    info = srv.cmd_open(folder=str(root))
    assert info["target"] == "com" and info["program"].endswith("prog.com")
    return srv, ev, root / "src" / "main.asm"


def _in_thread(fn):
    res: dict = {}
    t = threading.Thread(target=lambda: res.setdefault("r", fn()), daemon=True)
    t.start()
    return t, res


def test_breakpoint_registers_steps_and_stack(tmp_path):
    srv, ev, src = _server(tmp_path)
    text = src.read_text()
    srv.cmd_break_set(str(src), _line(text, "mov cx, 3"))
    t, res = _in_thread(srv.cmd_run)
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    assert ev.output() == "Nome: "
    srv.cmd_dos_key(text="ana")
    srv.cmd_dos_key(key="enter")
    t.join(10)
    r = res["r"]
    assert r["reason"] == "breakpoint-hit" and not r["crashed"]
    st = r["state"]
    assert st["arch"] == "x86-16" and st["location"]["line"] == _line(text, "mov cx, 3")
    names = [x["name"] for x in st["registers"]]
    assert names == ["ax", "bx", "cx", "dx", "si", "di", "bp", "sp", "cs", "ds", "es", "ss", "ip", "flags"]
    regs = {x["name"]: x["value"] for x in st["registers"]}
    assert regs["cs"] == regs["ds"] == 0x0800 and st["cs_ip"] == f"0800:{regs['ip']:04X}"
    assert st["pc"] == 0x8000 + regs["ip"]
    cur = [d for d in st["disassembly"] if d["current"]]
    assert cur and cur[0]["text"] == "mov cx, 3" and cur[0]["src"] == f"main.asm:{_line(text, 'mov cx, 3')}"
    assert ev.output() == "Nome: ana\r"
    # passo por linha: cx muda e vem marcado
    r = srv.cmd_next()
    regs = {x["name"]: x for x in r["state"]["registers"]}
    assert regs["cx"]["value"] == 3 and regs["cx"]["changed"] and not regs["dx"]["changed"]
    srv.cmd_next()                                        # xor ax, ax
    r = srv.cmd_step()                                    # entra no call dobra
    st = r["state"]
    assert st["location"]["line"] == _line(text, "add ax, cx")
    fr = st["frames"]
    assert [f["func"] for f in fr[:2]] == ["dobra", "start.soma"] and fr[1]["line"] == _line(text, "call dobra")
    assert "DOS" in fr[-1]["func"]
    notes = [w["note"] for w in st["stack"]]
    assert notes[0].startswith("retorno para main.asm:") and "retorno ao DOS" in notes[1]
    assert st["sp"] == 0xFFFE - 2 and st["stack"][0]["seg_off"] == "0800:FFFC"
    r = srv.cmd_finish()                                  # sai da funcao: volta para o loop
    assert r["state"]["location"]["line"] == _line(text, "loop .soma")
    r = srv.cmd_next()                                    # loop volta ao call
    r = srv.cmd_next()                                    # call inteiro (next)
    assert r["state"]["location"]["line"] == _line(text, "loop .soma")
    regs = {x["name"]: x["value"] for x in r["state"]["registers"]}
    assert regs["ax"] == 3 * 2 + 2 * 2
    r = srv.cmd_cont()
    assert r["exited"] and r["exit_code"] == 3            # 3 caracteres digitados
    assert srv.cmd_state() == {"running": False}


def test_memory_symbol_and_evaluate(tmp_path):
    srv, ev, src = _server(tmp_path)
    srv.cmd_break_set(str(src), _line(src.read_text(), "mov cx, 3"))
    from asmdbg.dos.session import DosSession

    assert isinstance(srv._ensure_session(), DosSession)
    t, res = _in_thread(srv.cmd_run)
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    srv.cmd_dos_key(text="xy\n")
    t.join(10)
    sym = srv.cmd_symbol("prompt")
    assert bytes.fromhex(sym["hex"]).startswith(b"Nome: $")
    buf = srv.cmd_symbol("buf")
    assert bytes.fromhex(buf["hex"])[:5] == b"\x0a\x02xy\r"
    mem = srv.cmd_memory(sym["addr"], 4)
    assert bytes.fromhex(mem["hex"]) == b"Nome"
    assert srv.cmd_evaluate("ah")["value"] == "0x0a" and srv.cmd_evaluate("cs")["value"] == "0x0800"
    with pytest.raises(ValueError, match="DOS"):
        srv.cmd_console("info registers")
    srv.cmd_kill()


def test_fault_is_explained_on_the_line(tmp_path):
    src = PROG.replace("    mov cx, 3\n", "    call divide\n    mov cx, 3\n")
    srv, ev, path = _server(tmp_path, src)
    t, res = _in_thread(srv.cmd_run)
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    srv.cmd_dos_key(text="\n")
    t.join(10)
    r = res["r"]
    assert r["crashed"] and r["signal"] == "SIGFPE"
    assert r["state"]["location"]["line"] == _line(src, "div bl")
    ex = r["explanation"]
    assert ex["cause"] == "divide" and "div bl" in ex["text"] and "main.asm:" in ex["text"] and "DX" in ex["text"]
    assert [f["func"] for f in r["state"]["frames"][:2]] == ["divide", "start"]


def test_pause_running_program_and_screen(tmp_path):
    src = "bits 16\norg 100h\n    mov ax, 0B800h\n    mov es, ax\n    mov word [es:0], 1F48h\n.l: inc dx\n    jmp .l\n"
    srv, ev, path = _server(tmp_path, src)
    t, res = _in_thread(srv.cmd_run)
    ev.wait(lambda e: e.get("event") == "running")
    threading.Event().wait(0.2)
    srv.cmd_interrupt()
    t.join(10)
    r = res["r"]
    assert r["signal"] == "SIGINT" and not r["crashed"] and not r["exited"]
    assert r["state"]["location"]["line"] in (_line(src, "inc dx"), _line(src, "jmp .l"))
    scr = srv.cmd_dos_screen()
    assert scr["mode"] == 3 and scr["text"][0] == "H" and scr["cols"] == 80
    import base64

    assert base64.b64decode(scr["cells"])[:2] == b"H\x1f"
    srv.cmd_kill()


def test_run_without_debugger(tmp_path):
    srv, ev, src = _server(tmp_path)
    srv.cmd_break_set(str(src), _line(src.read_text(), "mov cx, 3"))      # sem depurar: ignorado
    r = srv.cmd_run_nodebug()
    assert r["dos"]
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    srv.cmd_dos_key(text="abcd\n")
    done = ev.wait(lambda e: e.get("event") == "program_exited")
    assert done["code"] == 4 and done["dos"]
    assert ev.output() == "Nome: abcd\r"
    # falta sem depurar: evento com a explicacao
    src2 = "bits 16\norg 100h\n    xor cx, cx\n    div cl\n"
    srv2, ev2, _p = _server(tmp_path / "b", src2)
    srv2.cmd_run_nodebug()
    done = ev2.wait(lambda e: e.get("event") == "program_exited")
    assert done["code"] is None and done["signal"] == "SIGFPE" and "div cl" in done["explanation"]


def test_breakpoint_on_line_without_code_is_logged(tmp_path):
    srv, ev, src = _server(tmp_path)
    srv.cmd_break_set(str(src), 1)                    # "bits 16"
    t, res = _in_thread(srv.cmd_run)
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    srv.cmd_dos_key(text="\n")
    t.join(10)
    assert res["r"]["exited"]
    assert any(e.get("event") == "log" and "nenhuma instrucao" in e["text"] for e in ev.events)


def test_protocol_end_to_end(tmp_path):
    """Pelo protocolo JSON: interrupt e dos_key sao atendidos na hora, com o run em andamento."""
    from asmdbg.ui.server import Server

    root = _project(tmp_path, "bits 16\norg 100h\n.l: mov ah, 1\n    int 21h\n    cmp al, 'q'\n    jne .l\n"
                              "    mov ax, 4C05h\n    int 21h\n")
    ev = Ev()
    srv = Server(out=ev)
    r_in, w_in = __import__("os").pipe()
    rf, wf = open(r_in, "r", encoding="utf-8"), open(w_in, "w", encoding="utf-8")  # noqa: SIM115
    th = threading.Thread(target=srv.serve, args=(rf,), daemon=True)
    th.start()

    def send(obj):
        wf.write(json.dumps(obj) + "\n")
        wf.flush()

    send({"id": 1, "cmd": "open", "args": {"folder": str(root)}})
    ev.wait(lambda e: e.get("id") == 1)
    send({"id": 2, "cmd": "run"})
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    send({"id": 3, "cmd": "dos_key", "args": {"text": "abq"}})
    done = ev.wait(lambda e: e.get("id") == 2)
    assert done["ok"] and done["result"]["exit_code"] == 5
    assert ev.output() == "abq"
    send({"id": 4, "cmd": "quit"})
    th.join(10)
    wf.close()


# ------------------------------------------------------------ disassembler
DIS = """bits 16
org 100h
add [bx+si], al
add ax, [bp+di-4]
adc word [1234h], 5
sub byte [es:di+300h], 7Fh
cmp ax, -2
mov al, [5]
mov [0FFFEh], ax
mov es, [bx]
mov [si+2], ds
lea di, [bp+si+10h]
les bx, [di]
xchg ax, dx
xchg [bx], cl
test byte [bx], 80h
test ax, 1
push word 1234h
push byte -3
imul cx, [si], 300
imul dx, ax, 7
shl word [bx], 4
rcr al, cl
sar dx, 1
rep movsb
repne scasb
es lodsw
call far [bx+4]
jmp far 1234h:5678h
call 0
jmp short $+2
loop $
jcxz $+5
int 21h
int3
in al, 60h
out dx, ax
enter 8, 0
retf 4
aam
aad 16
neg word [di]
div cl
idiv word [bp+2]
inc byte [bx]
dec si
pop word [bx]
xlatb
"""


def test_disassembler_lengths_match_nasm(tmp_path):
    src = tmp_path / "d.asm"
    src.write_text(DIS, encoding="utf-8")
    lst, out = tmp_path / "d.lst", tmp_path / "d.com"
    subprocess.run([NASM, "-f", "bin", "-l", str(lst), "-o", str(out), str(src)], check=True)
    data = out.read_bytes()
    rows = []
    for line in lst.read_text().splitlines():
        m = re.match(r"^\s*\d+\s+([0-9A-F]{8})\s+([0-9A-F]+)\s+(.*)$", line)
        if m:
            rows.append((int(m.group(1), 16), len(m.group(2)) // 2, m.group(3).strip()))
    texts = {}
    for off, size, srcline in rows:
        ins = decode(lambda o: data[(o - 0x100)] if 0 <= o - 0x100 < len(data) else 0, 0x100 + off)
        assert ins.size == size, (srcline, ins)
        texts[srcline] = ins.text
    assert texts["add ax, [bp+di-4]"] == "add ax, [bp+di-4]"
    assert texts["adc word [1234h], 5"] == "adc word [0x1234], 5"
    assert texts["sub byte [es:di+300h], 7Fh"] == "sub byte [es:di+0x300], 0x7f"
    assert texts["cmp ax, -2"] in ("cmp ax, -2", "cmp ax, 0xfffe")
    assert texts["rep movsb"] == "rep movsb" and texts["es lodsw"] == "es lodsw"
    assert texts["jmp far 1234h:5678h"] == "jmp 0x1234:0x5678"
    assert texts["call far [bx+4]"] == "call far [bx+4]"
    assert texts["int 21h"] == "int 0x21" and texts["imul cx, [si], 300"] == "imul cx, [si], 0x12c"
    assert texts["aad 16"] == "aad 0x10" and texts["aam"] == "aam"
    k = {decode(lambda o, b=bytes.fromhex(h): b[o] if o < len(b) else 0, 0).kind for h in ("e80000", "cd21", "c3")}
    assert k == {"call", "int", "ret"}


def test_server_protocol_doc_mentions_dos_commands():
    from asmdbg.ui import server

    assert "dos_key" in server.INLINE_CMDS and "dos_screen" in server.INLINE_CMDS
