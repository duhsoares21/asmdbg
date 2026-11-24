bits 64
default rel

global Tick

section .data
    ticks dd 0
    frames dd 0                         ; EXPECT: HYG007

section .text

Tick:
    inc dword [frames]
    mov eax, [ticks]
    inc eax
    mov [ticks], eax
    ret
