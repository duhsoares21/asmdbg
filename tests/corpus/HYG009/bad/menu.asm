bits 64
default rel

global MainMenu

section .bss
    count resd 1                        ; EXPECT: HYG009

section .text

MainMenu:
    mov dword [count], 30
    mov eax, [count]
    ret
