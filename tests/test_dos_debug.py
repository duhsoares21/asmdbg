"""X4: depuracao DOS que so o emulador proprio permite: voltar no tempo, watchpoints, breakpoint em INT."""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

from asmdbg.config import ProjectConfig
from asmdbg.dos.machine import Machine
from asmdbg.dos.srcmap import com_source_map
from asmdbg.toolchain import resolve

NASM = resolve().get("nasm")
pytestmark = pytest.mark.skipif(NASM is None, reason="precisa do nasm do asmdbg")

PROG = """bits 16
org 100h

start:
    mov ax, 3           ; modo texto: limpa a tela (escrita em bloco do BIOS)
    int 10h
    mov ah, 0Eh
    mov al, 'A'
    int 10h             ; tty: B800 e cursor no BDA
    mov word [var], 1234h
    push word [var]
    pop bx
    mov ah, 0
    int 16h             ; le uma tecla
    mov [key], al
    mov ah, 09h
    mov dx, msg
    int 21h
    mov dx, 3C8h        ; paleta: cor 5 = branco
    mov al, 5
    out dx, al
    inc dx
    mov al, 63
    out dx, al
    out dx, al
    out dx, al
    inc word [var]
fim:
    mov ax, 4C00h
    int 21h

var dw 0
key db 0
msg db 'ok$'
"""

FILEPROG = """bits 16
org 100h

start:
    mov ah, 3Ch
    xor cx, cx
    mov dx, nome
    int 21h             ; cria SAIDA.TXT
    mov bx, ax
    mov ah, 3Eh
    int 21h             ; fecha
    mov ax, 1
    mov ax, 2
    mov ax, 4C00h
    int 21h

nome db 'SAIDA.TXT', 0
"""


def _build(tmp_path: Path, src: str) -> tuple[Path, ProjectConfig]:
    root = tmp_path / "prog"
    (root / "src").mkdir(parents=True)
    (root / "src" / "main.asm").write_text(src, encoding="utf-8", newline="\n")
    (root / "asmdbg.toml").write_text('target = "com"\nformat = "bin"\nsources = ["src/main.asm"]\n'
                                      'output = "build/prog.com"\n', encoding="utf-8")
    (root / "build").mkdir()
    com = root / "build" / "prog.com"
    subprocess.run([NASM, "-f", "bin", "-o", str(com), str(root / "src" / "main.asm")], check=True)
    return com, ProjectConfig.load(root / "asmdbg.toml")


def _machine(tmp_path: Path, src: str = PROG) -> tuple[Machine, object]:
    com, cfg = _build(tmp_path, src)
    m = Machine(com.parent, timer=False, blocking_input=False)
    m.load_com_file(com)
    srcmap, _table = com_source_map(cfg)
    return m, srcmap


def _snapshot(m: Machine) -> tuple:
    return (tuple(m.cpu.r), tuple(m.cpu.s), m.cpu.ip, m.cpu.flags, m.cpu.count, bytes(m.mem), tuple(m.keys),
            tuple(m.dac), len(m.output), m.cursor())


def test_undo_restores_every_step_exactly(tmp_path):
    m, srcmap = _machine(tmp_path)
    m.enable_history()
    m.feed_text("z")
    fim = srcmap.symbol_address("fim")
    states = [_snapshot(m)]
    while m.pc() != fim:
        assert m.run(limit=1).reason == "step"
        states.append(_snapshot(m))
    assert m.read(srcmap.symbol_address("key"), 1) == b"z" and not m.keys
    assert m.dac[5] == (63, 63, 63) and "".join(m.output).endswith("ok")
    assert m.recent(3)[-1] == (m.cpu.s[1], (states[-2][2]))
    for expected in reversed(states[:-1]):
        assert m.undo() is None
        assert _snapshot(m) == expected
    assert m.undo().startswith("o historico acabou")
    # de volta ao inicio: a tecla voltou para a fila e o programa refaz o mesmo caminho
    assert list(m.keys) == [(ord("z"), 0x2C)]
    while m.pc() != fim:
        m.run(limit=1)
    assert _snapshot(m)[:8] == states[-1][:8]


def test_history_is_bounded_and_off_costs_nothing(tmp_path):
    m, _ = _machine(tmp_path)
    assert "wb" not in m.cpu.__dict__          # sem historico nem watch: acesso direto a memoria
    m.enable_history(4)
    assert "wb" in m.cpu.__dict__ and "rb" not in m.cpu.__dict__
    m.feed_text("z")
    m.run(limit=10)
    assert len(m.history) == 4
    for _ in range(4):
        assert m.undo() is None
    assert m.undo().startswith("o historico acabou")
    m.enable_history(0)
    assert m.history is None and "wb" not in m.cpu.__dict__


def test_disk_effects_are_a_barrier(tmp_path):
    m, srcmap = _machine(tmp_path, FILEPROG)
    m.enable_history()
    while m.cpu.r[0] != 2:
        m.run(limit=1)
    assert (m.cwd / "SAIDA.TXT").exists()
    assert m.undo() is None                    # mov ax, 2
    assert m.undo() is None                    # mov ax, 1
    pc = m.pc()
    msg = m.undo()                             # o INT 21h/3Eh fechou o arquivo: nao volta
    assert msg and "INT 21h/3Eh (fechar arquivo)" in msg
    assert m.pc() == pc and srcmap.lookup(pc).text.strip() == "mov ax, 1"


def test_write_watch_stops_after_the_writer(tmp_path):
    m, srcmap = _machine(tmp_path)
    var = srcmap.symbol_address("var")
    m.set_watches({1: (var, 2, "w")})
    assert "wb" in m.cpu.__dict__ and "rb" not in m.cpu.__dict__
    m.feed_text("z")
    rs = m.run()
    assert rs.reason == "watch" and m.watch_hit["old"] == b"\0\0" and m.watch_hit["access"] == "w"
    assert m.read(var, 2) == b"\x34\x12"
    assert srcmap.lookup(m.pc()).text.strip().startswith("push word [var]")
    rs = m.run()                               # push/pop so leem; o proximo a escrever e o inc
    assert rs.reason == "watch" and m.watch_hit["old"] == b"\x34\x12" and m.read(var, 2) == b"\x35\x12"
    assert srcmap.lookup(m.pc()).text.strip().startswith("mov ax, 4C00h")


def test_read_watch_and_bios_writes(tmp_path):
    m, srcmap = _machine(tmp_path)
    var = srcmap.symbol_address("var")
    m.set_watches({1: (var, 2, "r")})
    m.feed_text("z")
    assert m.run().reason == "watch" and m.watch_hit["access"] == "r"
    assert srcmap.lookup(m.pc()).text.strip().startswith("pop bx")     # parou depois do push word [var]
    # a primeira celula da tela muda pelo BIOS (INT 10h): o watch ve a escrita da limpeza e a do tty
    m2, srcmap2 = _machine(tmp_path / "b")
    m2.set_watches({7: (0xB8000, 2, "w")})
    m2.feed_text("z")
    assert m2.run().reason == "watch" and m2.watch_hit["id"] == 7
    assert srcmap2.lookup(m2.pc()).text.strip().startswith("mov ah, 0Eh")
    assert m2.run().reason == "watch" and m2.read(0xB8000, 1) == b"A"


def test_interrupt_breakpoint_with_and_without_ah(tmp_path):
    m, srcmap = _machine(tmp_path)
    m.int_breaks = [(0x21, 0x09)]
    m.feed_text("z")
    rs = m.run()
    assert rs.reason == "intbreak" and m.int_hit == (0x21, 0x09)
    assert m.cpu.r[0] >> 8 == 0x09 and m.mem[m.pc()] == 0xCD          # parou antes do INT
    m.int_breaks = [(0x21, None)]
    assert m.run().reason == "intbreak" and m.cpu.r[0] == 0x4C00       # o proximo INT 21h e o de sair
    assert m.run().reason == "exited"


# ------------------------------------------------------------------ pelo servidor (o que a UI usa)
def _run_until_input(srv, ev, keys: str = "ana"):
    from test_dos_session import _in_thread

    t, res = _in_thread(srv.cmd_run)
    ev.wait(lambda e: e.get("event") == "dos_input" and e["waiting"])
    srv.cmd_dos_key(text=keys)
    srv.cmd_dos_key(key="enter")
    t.join(10)
    return res["r"]


def test_server_watch_back_line_and_back_cont(tmp_path):
    from test_dos_session import _line, _server

    srv, ev, src = _server(tmp_path)
    text = src.read_text()
    w = srv.cmd_watch("total")
    assert w["number"] and "total" in w["expr"] and "2 bytes" in w["expr"]
    r = _run_until_input(srv, ev)
    assert r["reason"] == "watchpoint-trigger" and not r["crashed"]
    assert r["watch"]["by"] == f"main.asm:{_line(text, 'mov [total], ax')}"
    assert "0000h -> 000Ch" in r["meaning"] and "mov [total], ax" in r["meaning"]
    assert r["state"]["location"]["line"] == _line(text, "mov bl, [buf+1]")
    # uma linha para tras: antes do mov [total], ax, com total ainda zerado
    b = srv.cmd_back("line")
    assert b["reason"] == "end-stepping-range" and b["reverse"]
    assert b["state"]["location"]["line"] == _line(text, "mov [total], ax")
    regs = {x["name"]: x["value"] for x in b["state"]["registers"]}
    assert regs["ax"] == 12 and srv.session.read_memory(srv.session.symbol_address("total"), 2) == b"\0\0"
    hist = srv.cmd_history(5)
    assert len(hist["items"]) == 5 and hist["items"][-1]["text"].startswith("loop")
    assert hist["size"] > 5 and hist["capacity"] >= 50_000
    # voltar ate o inicio (sem breakpoint antes) e andar de novo: as teclas voltaram para a fila
    b = srv.cmd_back("cont")
    assert b["state"]["location"]["line"] == _line(text, "mov ah, 09h")
    with pytest.raises(ValueError, match="historico acabou"):
        srv.cmd_back("stepi")
    r = srv.cmd_cont()
    assert r["reason"] == "watchpoint-trigger" and r["watch"]["by"] == f"main.asm:{_line(text, 'mov [total], ax')}"


def test_server_back_cont_stops_at_the_last_writer(tmp_path):
    from test_dos_session import _line, _server

    srv, ev, src = _server(tmp_path)
    text = src.read_text()
    srv.cmd_watch("total")
    r = _run_until_input(srv, ev)
    assert r["reason"] == "watchpoint-trigger"
    srv.cmd_stepi()
    srv.cmd_stepi()
    b = srv.cmd_back("cont")                   # volta ate antes da escrita em total
    assert b["reason"] == "watchpoint-trigger" and b["watch"]["reverse"]
    assert b["state"]["location"]["line"] == _line(text, "mov [total], ax")


def test_server_interrupt_breakpoint_and_persistence(tmp_path):
    from test_dos_session import _in_thread, _line, _server

    srv, ev, src = _server(tmp_path)
    b = srv.cmd_int_break(0x21, 0x0A)
    lst = srv.cmd_dos_debug_list()
    assert lst["int_breaks"] == [{"id": b["id"], "int": 0x21, "ah": 0x0A}]
    t, res = _in_thread(srv.cmd_run)
    t.join(10)
    r = res["r"]
    assert r["reason"] == "breakpoint-hit" and r["intbreak"]["text"] == "INT 21h com AH=0Ah"
    regs = {x["name"]: x["value"] for x in r["state"]["registers"]}
    assert regs["ax"] >> 8 == 0x0A
    # nova execucao: o breakpoint de INT continua valendo; removido, o programa vai ate pedir a linha
    t, res = _in_thread(srv.cmd_run)
    t.join(10)
    assert res["r"]["reason"] == "breakpoint-hit" and res["r"]["intbreak"]
    srv.cmd_int_break_del(b["id"])
    assert srv.cmd_dos_debug_list()["int_breaks"] == []
    srv.cmd_watch("buf", "12")
    w = srv.cmd_dos_debug_list()["watches"]
    assert len(w) == 1 and w[0]["expr"] == "buf,12" and "12 bytes" in w[0]["where"]
    r = _run_until_input(srv, ev, "x")         # o DOS (INT 21h/0Ah) escreve no buffer: o watch ve
    assert r["reason"] == "watchpoint-trigger" and r["meaning"].endswith("(int 21h)")
    assert r["watch"]["by"] == f"main.asm:{_line(src.read_text(), 'le uma linha')}"
    srv.cmd_watch_del(w[0]["id"])
    assert srv.cmd_dos_debug_list()["watches"] == []


def test_watch_errors(tmp_path):
    from test_dos_session import _server

    srv, _ev, _src = _server(tmp_path)
    with pytest.raises(ValueError, match="use um simbolo"):
        srv.cmd_watch("nao_existe")
    with pytest.raises(ValueError, match="de 1 a 65536"):
        srv.cmd_watch("total", "0")
    with pytest.raises(ValueError, match="so existe com um programa DOS parado"):
        srv.cmd_back("line")


def test_watch_and_int_break_before_the_first_build(tmp_path):
    """Pedidos feitos antes de compilar ficam guardados e valem no primeiro Executar."""
    from test_dos_session import _in_thread, _server

    srv, _ev, _src = _server(tmp_path)
    srv._close_session()
    com = srv.program
    built = com.with_suffix(".pronto")
    com.rename(built)
    w = srv.cmd_watch("total")
    assert "confere ao executar" in w["expr"]
    srv.cmd_int_break(0x21, 0x0A)
    lst = srv.cmd_dos_debug_list()
    assert lst["watches"][0]["where"] == "" and len(lst["int_breaks"]) == 1
    built.rename(com)                          # o build do Executar
    t, res = _in_thread(srv.cmd_run)
    t.join(10)
    assert res["r"]["reason"] == "breakpoint-hit" and res["r"]["intbreak"]["text"] == "INT 21h com AH=0Ah"
    assert "2 bytes" in srv.cmd_dos_debug_list()["watches"][0]["where"]
