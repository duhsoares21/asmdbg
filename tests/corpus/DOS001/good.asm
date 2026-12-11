bits 16
org 100h

start:
    mov ah, 09h
    mov dx, titulo
    int 21h
    mov dx, linha
    int 21h
    lea dx, [partes + 4]        ; meio da string: o '$' vem na linha de baixo
    int 21h
    mov ax, 4C00h
    int 21h

titulo: db "Com terminador", 13, 10, "$"
linha:  db "Outra linha", 13, 10, "$"
partes: db "xxx Fim", 13, 10
        db "$"
