bits 64
default rel

global Tick
global Frames

section .data
    ticks dd 0
    frames dd 0

section .text

Tick:
    inc dword [frames]
    mov eax, [ticks]
    inc eax
    mov [ticks], eax
    ret

Frames:
    mov eax, [frames]
    ret
