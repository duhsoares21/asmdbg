bits 16
org 100h

start:
    mov ax, 0B800h
    mov ds, ax
    mov byte [0], 'A'           ; primeiro caractere da tela
    inc word [contador]         ; EXPECT: DOS005
    push cs
    pop ds
    mov ax, 0A000h
    mov es, ax
    mov al, [es:cor]            ; EXPECT: DOS005
    mov [es:0], al
    cmp word [contador], 1
    jne .fim
    mov ah, 09h
    mov dx, msg
    int 21h
.fim:
    mov ax, 4C00h
    int 21h

contador: dw 0
cor:      db 4
msg:      db "ok$"
