bits 64
default rel
%include "bbinc.inc"
global bench, balls, bbring1, bbring2
section .bss align=64
bbring1 resb 131072
bbring2 resb 131072
section .data align=64
balls times 64 db 1
section .text
; rcx = iteracoes ; cada iteracao = 362 "blocos" (macro BB) separados por um add trivial que simula trabalho do bloco (NAO: sem trabalho, so o custo da instrumentacao + um nop)
bench:
    push r13
    push r14
    push rbx
    lea r13,[bbring1+65535]
    and r13,-65536
    lea r14,[bbring2+65535]
    and r14,-65536
    mov rbx,rcx
.it:
%assign i 0
%rep 362
    BB i
%assign i i+1
%endrep
    dec rbx
    jnz .it
    pop rbx
    pop r14
    pop r13
    ret
