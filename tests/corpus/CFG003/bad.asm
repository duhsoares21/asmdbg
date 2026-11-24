bits 64
default rel

global Pick

section .text

Pick:
    mov eax, edi
    jmp .done
    add eax, 1                          ; EXPECT: CFG003
    .done:
        ret
