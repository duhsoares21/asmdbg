bits 16
org 100h

start:
    mov ah, 09h
    mov dx, titulo
    int 21h                     ; EXPECT: DOS001
    mov dx, linha
    int 21h                     ; AH continua 09h depois do int 21h/09h
    mov ax, 4C00h
    int 21h

titulo: db "Sem terminador", 13, 10
linha:  db "Com terminador", 13, 10, "$"
