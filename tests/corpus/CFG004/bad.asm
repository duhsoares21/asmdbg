bits 64
default rel

global Pick

section .text

Pick:
    mov eax, edi
    jmp .done                           ; EXPECT: CFG004
    .done:
        ret
