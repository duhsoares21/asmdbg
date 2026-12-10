bits 64
default rel

global Load
global Start
extern log_error
extern open_thing

section .rodata
    name db "x", 0
    failed db "falhou", 0

section .text

Load:
    sub rsp, 8
    lea rdi, [name]
    call open_thing
    test rax, rax
    jz .error
    add rsp, 8
    ret
    .error:
        lea rdi, [failed]
        call log_error
        xor eax, eax                    ; falha: rax = 0
        add rsp, 8
        ret

Start:
    sub rsp, 8
    call Load
    add rsp, 8
    test rax, rax
    setnz al
    movzx eax, al
    ret
