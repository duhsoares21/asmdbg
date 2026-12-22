bits 64
default rel
global bb_init, bb_fini, bb_ring, bb_ring2
section .bss align=64
bb_ring_raw  resb 65536*2
bb_ring2_raw resb 65536*2
section .data
saved13 dq 0
saved14 dq 0
bb_ring  dq 0
bb_ring2 dq 0
section .text
bb_init:
%if BB_MODE >= 1
    mov [saved13],r13
    mov [saved14],r14
    lea r13,[bb_ring_raw+65535]
    and r13,-65536
    mov [bb_ring],r13
    lea r14,[bb_ring2_raw+65535]
    and r14,-65536
    mov [bb_ring2],r14
%endif
    ret
bb_fini:
%if BB_MODE >= 1
    mov r13,[saved13]
    mov r14,[saved14]
%endif
    ret
