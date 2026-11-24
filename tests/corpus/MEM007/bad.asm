bits 64
default rel
struc Record
    .value: resd 1
endstruc
global records
section .bss
records: resb Record_size * 4
section .text
global inspect
inspect:
    lea r9, [records]
    mov eax, 0
    imul eax, Record_size
    mov byte [r9 + rax + Record.value], 0 ; EXPECT: MEM007
    ret
