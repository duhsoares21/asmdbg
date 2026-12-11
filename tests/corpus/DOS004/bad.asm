bits 16
org 100h

start:
    call tecla
    cmp al, 1Bh
    jne .mostra
    ret                         ; Esc: volta ao DOS (ret com a pilha do inicio)
.mostra:
    mov ah, 09h
    mov dx, msg
    int 21h                     ; EXPECT: DOS004

tecla:
    mov ah, 08h
    int 21h
    ret

msg: db "Ola", 13, 10, "$"
