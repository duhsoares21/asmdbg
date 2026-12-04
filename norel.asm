global main
extern puts
section .data
msg: db "ok",0
p: dq msg
section .text
main:
    push rbx
    mov rdi, [p]
    call puts wrt ..plt
    xor eax, eax
    pop rbx
    ret
section .note.GNU-stack noalloc noexec nowrite progbits
