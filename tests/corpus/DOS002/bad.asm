bits 16
org 100h

start:
    mov ah, 00h
    int 16h                     ; espera uma tecla
    mov dl, al
    int 21h                     ; EXPECT: DOS002
    mov ax, 3D00h
    mov dx, nome
    int 21h                     ; abre o arquivo: handle em AX
    mov bx, ax
    int 21h                     ; EXPECT: DOS002
    mov ax, 4C00h
    int 21h

nome: db "DADOS.TXT", 0
