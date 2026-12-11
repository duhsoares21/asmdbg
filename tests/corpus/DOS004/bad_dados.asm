bits 16
org 100h

start:
    mov ah, 09h
    mov dx, msg
    int 21h                     ; EXPECT: DOS004

msg: db "Ola", 13, 10, "$"
