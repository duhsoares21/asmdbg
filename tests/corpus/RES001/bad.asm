bits 64
default rel

global Run
global Leak
extern Thing_Create
extern Thing_Destroy
extern Thing_Use

section .text

Run:
    push rbx
    mov edi, 16
    call Thing_Create
    mov rbx, rax
    mov rdi, rax
    call Thing_Use                      ; EXPECT: RES001
    mov rdi, rbx
    call Thing_Destroy
    pop rbx
    ret

Leak:
    sub rsp, 8
    mov edi, 8
    call Thing_Create                   ; EXPECT: RES001
    add rsp, 8
    ret
