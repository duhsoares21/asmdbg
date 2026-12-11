bits 16
org 100h

start:
    call mostra
    mov al, 1
    call testa
    mov ax, 4C00h
    int 21h

mostra:
    push ax
    push dx
    mov ah, 09h
    mov dx, msg
    int 21h
    pop dx
    ret                         ; EXPECT: DOS003

testa:
    push bx
    cmp al, 0
    je .fim
    pop bx
.fim:
    ret                         ; EXPECT: DOS003

msg: db "Ola", 13, 10, "$"
