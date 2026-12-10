bits 64
default rel

extern count
global MainMenu

section .bss
    menu_tmp resd 1

section .text

MainMenu:
    mov dword [menu_tmp], 3
    mov ecx, [menu_tmp]
    .loop:
        add dword [count], 10
        dec ecx
        jnz .loop
    ret
