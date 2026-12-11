bits 16
org 100h

start:
    call mostra
    mov al, [tabela + 1]
    mov ah, 4Ch
    int 21h

mostra:
    mov ah, 09h
    mov dx, msg
    int 21h
    ret

msg:    db "Ola", 13, 10, "$"
tabela: db 1, 2, 3
