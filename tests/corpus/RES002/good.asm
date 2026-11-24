bits 64
default rel

global Make
global Get
global Release
extern Thing_Create
extern Thing_Destroy

section .bss
    thing resq 1

section .text

Make:
    sub rsp, 8
    mov edi, 4
    call Thing_Create
    add rsp, 8
    test rax, rax
    jz .done
    mov [thing], rax
    .done:
        ret

Get:
    mov rax, [thing]
    ret

Release:
    sub rsp, 8
    mov rdi, [thing]
    call Thing_Destroy
    add rsp, 8
    ret
