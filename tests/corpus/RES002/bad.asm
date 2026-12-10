bits 64
default rel

global Make
global Get
extern Thing_Create

section .bss
    thing resq 1

section .text

Make:
    sub rsp, 8
    mov edi, 4
    call Thing_Create                   ; EXPECT: RES002
    add rsp, 8
    test rax, rax
    jz .done
    mov [thing], rax
    .done:
        ret

Get:
    mov rax, [thing]
    ret
