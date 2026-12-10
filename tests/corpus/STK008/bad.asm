bits 64
default rel

global Spill
extern consume

section .text

Spill:
    sub rsp, 8
    mov qword [rsp - 4], 0              ; EXPECT: STK008
    mov qword [rsp - 16], 0             ; EXPECT: STK008
    call consume
    add rsp, 8
    ret
