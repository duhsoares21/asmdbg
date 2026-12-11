"""X6: DOS para jogos e tempo real (teclado de hardware, PIT, PIC, alto-falante, fonte da ROM, velocidade)."""

from __future__ import annotations

import io
import time

import pytest

from asmdbg.dos.machine import PIT_HZ, REF_IPS, Machine
from asmdbg.dos.romfont import font8x8, font8x16
from test_dos_cpu import _build, needs_nasm

# tratador de INT 9 de jogo: le a porta 60h, marca held[scan] = 1 (make) ou 0 (break), guarda o ultimo byte
# (inclusive o E0h das teclas estendidas) e manda o EOI ao PIC
KBD_GAME = """
    cli
    mov ax, 2509h
    mov dx, kbd
    int 21h
    sti
.espera_a:
    cmp byte [held + 1Eh], 1     ; 'A' apertada
    jne .espera_a
.espera_solta:
    cmp byte [held + 1Eh], 0
    jne .espera_solta
.espera_cima:
    cmp byte [held + 48h], 1     ; seta para cima (E0h 48h)
    jne .espera_cima
    mov al, [vistos]
    mov ah, 4Ch
    int 21h

kbd:
    push ax
    push bx
    in al, 60h
    cmp al, 0E0h
    jne .tecla
    inc byte [cs:vistos]
    jmp .fim
.tecla:
    mov bl, al
    and bx, 7Fh
    test al, 80h
    jnz .solta
    mov byte [cs:held + bx], 1
    jmp .fim
.solta:
    mov byte [cs:held + bx], 0
.fim:
    mov al, 20h
    out 20h, al
    pop bx
    pop ax
    iret

vistos db 0
held times 128 db 0
"""


def _machine(com, timer: bool = False) -> Machine:
    m = Machine(com.parent, timer=timer, blocking_input=False)
    m.load_com_file(com)
    return m


@needs_nasm
def test_int9_handler_sees_make_break_and_e0(tmp_path):
    m = _machine(_build(tmp_path, KBD_GAME))
    assert m.run(limit=20_000).reason == "step"          # parado esperando a tecla
    m.key_event(0x1E, True)
    assert m.run(limit=20_000).reason == "step"
    m.key_event(0x1E, False)
    m.key_event(0x48, True, extended=True)
    st = m.run(limit=200_000)
    assert st.reason == "exited" and st.code == 1        # um prefixo E0h visto pelo tratador
    assert m._isr == 0                                    # EOI do programa liberou o IRQ1


@needs_nasm
def test_bios_int9_shift_flags_and_port60(tmp_path):
    com = _build(tmp_path, """
.w: mov ah, 02h
    int 16h
    test al, 02h                 ; shift esquerdo
    jz .w
    in al, 60h                   ; ultimo byte do teclado: o make do shift
    mov ah, 4Ch
    int 21h
""")
    m = _machine(com)
    m.run(limit=5_000)
    m.key_event(0x2A, True)
    st = m.run(limit=50_000)
    assert st.reason == "exited" and st.code == 0x2A
    assert m.mem[0x417] & 0x02


@needs_nasm
def test_port60_polling_with_irq1_masked(tmp_path):
    com = _build(tmp_path, """
    in al, 21h
    or al, 02h                   ; mascara o IRQ1: o programa consulta o controlador
    out 21h, al
.w: in al, 64h
    test al, 1
    jz .w
    in al, 60h
    mov ah, 4Ch
    int 21h
""")
    m = _machine(com)
    m.run(limit=5_000)
    m.key_event(0x39, False)                              # espaco solto: B9h
    st = m.run(limit=50_000)
    assert st.reason == "exited" and st.code == 0xB9 and not m._p60_full


@needs_nasm
def test_pit_channel0_rate_drives_irq0(tmp_path):
    com = _build(tmp_path, """
    cli
    mov ax, 2508h
    mov dx, tick
    int 21h
    mov al, 36h                  ; canal 0, lo/hi, modo 3
    out 43h, al
    mov ax, 1193                 ; ~1000 Hz
    out 40h, al
    mov al, ah
    out 40h, al
    sti
.w: cmp word [n], 100
    jb .w
    mov ax, 4C00h
    int 21h
tick:
    inc word [cs:n]
    push ax
    mov al, 20h
    out 20h, al
    pop ax
    iret
n dw 0
""")
    m = _machine(com, timer=True)
    t0 = time.perf_counter()
    st = m.run(limit=20_000_000)
    took = time.perf_counter() - t0
    assert st.reason == "exited"
    assert m.pit_reload[0] == 1193 and m.pit_access[0] == 3 and m.pit_mode[0] == 3
    assert took < 2.0, took                              # a 18,2 Hz seriam mais de 5 s


@needs_nasm
def test_irq0_waits_for_eoi(tmp_path):
    """Tratador do programa sem EOI: o PIC nao entrega outro IRQ0 (como no hardware)."""
    com = _build(tmp_path, """
    cli
    mov ax, 2508h
    mov dx, tick
    int 21h
    mov al, 36h
    out 43h, al
    mov ax, 1193
    out 40h, al
    mov al, ah
    out 40h, al
    sti
    mov cx, 0
.w1: loop .w1
.w2: loop .w2
    mov al, [n]
    mov ah, 4Ch
    int 21h
tick:
    inc byte [cs:n]
    iret
n db 0
""")
    m = _machine(com, timer=True)
    st = m.run(limit=20_000_000)
    assert st.reason == "exited" and st.code == 1 and m._isr == 1


@needs_nasm
def test_pc_speaker_frequency(tmp_path):
    com = _build(tmp_path, """
    mov al, 0B6h                 ; canal 2, lo/hi, modo 3
    out 43h, al
    mov ax, 2712                 ; ~440 Hz
    out 42h, al
    mov al, ah
    out 42h, al
    in al, 61h
    or al, 3
    out 61h, al
    int3
    in al, 61h
    and al, 0FCh
    out 61h, al
    mov ax, 4C00h
    int 21h
""")
    m = _machine(com)
    seen: list[int] = []
    m.on_speaker = seen.append
    assert m.run().reason == "int3"
    assert m.speaker_freq() == round(PIT_HZ / 2712) == 440 and seen == [440]
    assert m.run().reason == "exited"
    assert m.speaker_freq() == 0 and seen == [440, 0]


@needs_nasm
def test_speed_limit_and_virtual_clock(tmp_path):
    com = _build(tmp_path, """
.w: jmp .w
""")
    m = _machine(com)
    m.set_speed(10)                                       # 40 mil instrucoes/s
    t0 = time.perf_counter()
    m.run(limit=12_000)
    took = time.perf_counter() - t0
    assert took >= 12_000 / (REF_IPS * 0.10) * 0.7, took
    assert m.vtime() == pytest.approx(took * 0.10, rel=0.5)
    m.set_speed(None)
    t0 = time.perf_counter()
    m.run(limit=12_000)
    assert time.perf_counter() - t0 < took
    with pytest.raises(ValueError):
        m.set_speed(0)


@needs_nasm
def test_undo_returns_hardware_key(tmp_path):
    m = Machine(tmp_path, timer=False, blocking_input=False)
    m.load_com_file(_build(tmp_path, KBD_GAME))
    m.enable_history()
    m.run(limit=5_000)
    m.key_event(0x1E, True)
    m.run(limit=300)                                     # IRQ1 entregue e tratador em andamento
    assert not m.hw_keys
    for _ in range(300):
        if m.undo() is not None or m.hw_keys:
            break
    assert list(m.hw_keys) == [0x1E]


@pytest.mark.skipif(font8x16() is None, reason="sem as fontes OEM do Windows")
def test_rom_fonts_and_int10_font_pointer(tmp_path):
    f16, f8 = font8x16(), font8x8()
    assert len(f16) == 4096 and len(f8) == 2048
    assert any(f16[0x41 * 16:0x42 * 16]) and any(f8[0x41 * 8:0x42 * 8])
    # moldura (CDh '═'): a celula de 16 linhas continua as linhas duplas
    m = Machine(tmp_path, timer=False)
    assert m.read(0xC0000, 4096) == f16 and m.read(0xC1000, 2048) == f8
    assert m.cpu.rw(0, 0x43 * 4 + 2) == 0xC000 and m.cpu.rw(0, 0x43 * 4) == 0x1000


@needs_nasm
@pytest.mark.skipif(font8x8() is None, reason="sem as fontes OEM do Windows")
def test_mode13_text_drawn_with_rom_font(tmp_path):
    com = _build(tmp_path, """
    mov ax, 13h
    int 10h
    mov ax, 1130h
    mov bh, 06h
    int 10h                      ; ES:BP = fonte 8x16
    mov [seg_], es
    mov [off_], bp
    mov ah, 0Eh
    mov al, 'A'
    mov bl, 4
    int 10h
    mov ax, 4C00h
    int 21h
seg_ dw 0
off_ dw 0
""")
    m = _machine(com)
    assert m.run().reason == "exited"
    f8 = font8x8()
    for y in range(8):
        row = m.read(0xA0000 + y * 320, 8)
        want = bytes(4 if f8[0x41 * 8 + y] & (0x80 >> x) else 0 for x in range(8))
        assert row == want, y
    assert m.cursor() == (0, 1)


def test_server_speed_font_and_keyevent_validation():
    from asmdbg.ui.server import Server

    srv = Server(out=io.StringIO())
    assert srv.cmd_dos_speed(speed=50) == {"speed": 50} and srv.dos_speed == 50
    assert srv.cmd_dos_speed() == {"speed": None}
    with pytest.raises(ValueError):
        srv.cmd_dos_speed(speed=5000)
    f = srv.cmd_dos_font()
    assert f["width"] == 8 and f["height"] == 16 and (f["font"] is None or len(f["font"]) > 5000)
    with pytest.raises(ValueError):
        srv.cmd_dos_keyevent(scan=0x1E)                  # nenhum programa DOS rodando
    with pytest.raises(ValueError):
        srv.cmd_dos_keyevent(scan=0x99)
