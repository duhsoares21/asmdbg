bits 64
default rel

global Run
extern Thing_Create
extern Thing_Destroy
extern Thing_Use

section .text

Run:
    push rbx
    mov edi, 16
    call Thing_Create
    test rax, rax
    jz .done
    mov rbx, rax
    mov rdi, rax
    call Thing_Use
    mov rdi, rbx
    call Thing_Destroy
    .done:
        pop rbx
        ret
