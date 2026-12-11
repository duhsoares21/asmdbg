bits 16
org 100h

start:
    mov ah, 00h
    int 16h
    mov dl, al
    mov ah, 02h
    int 21h
    mov dl, '!'
    int 21h                     ; 02h so muda AL: AH continua 02h
    mov ax, 3D00h
    mov dx, nome
    int 21h
    mov bx, ax
    mov ah, 3Eh
    int 21h
    mov ax, 4C00h
    int 21h

nome: db "DADOS.TXT", 0
