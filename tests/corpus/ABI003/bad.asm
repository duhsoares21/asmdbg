bits 64
default rel

global CopyBack
global LeaveDirty
global TailDirty
extern consume

section .text

CopyBack:
    ; rdi = destino, rsi = origem, rdx = bytes
    sub rsp, 8
    std
    mov rcx, rdx
    rep movsb
    call consume                        ; EXPECT: ABI003
    add rsp, 8
    ret

LeaveDirty:
    std
    ret                                 ; EXPECT: ABI003

TailDirty:
    std
    jmp consume                         ; EXPECT: ABI003
