bits 16
org 100h

start:
    call mostra
    jmp tabela                  ; EXPECT: DOS006

mostra:
    mov ah, 09h
    mov dx, msg
    int 21h                     ; EXPECT: DOS006

msg:    db "Ola", 13, 10, "$"
tabela: db 1, 2, 3
