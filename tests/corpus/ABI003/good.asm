bits 64
default rel

global CopyBack
global RestoreFlags
global TailClean
extern consume

section .text

CopyBack:
    sub rsp, 8
    std
    mov rcx, rdx
    rep movsb
    cld
    call consume
    add rsp, 8
    ret

RestoreFlags:
    pushfq
    std
    popfq                               ; DF volta ao valor salvo
    ret

TailClean:
    jmp consume
