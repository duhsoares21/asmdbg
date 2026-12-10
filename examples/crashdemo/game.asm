; crashdemo - laco do jogo em NASM chamando C pela ABI Win64.
bits 64
default rel

global GameLoop
extern Render

section .bss
    frames resd 1
    current resd 1

section .text

; ecx = numero de quadros
GameLoop:
    push rbx
    sub rsp, 32                         ; push + 32 = 40: alinhado e com shadow space
    mov [frames], ecx
    mov dword [current], 0
    .loop:
        mov ecx, [current]
        call Render
        call Step
        inc dword [current]
        mov eax, [current]
        cmp eax, [frames]
        jl .loop
    add rsp, 32
    pop rbx
    ret

; quadro extra de animacao
Step:
    sub rsp, 32                         ; bug: devia ser 40 (entra com e = 8)
    mov ecx, 100
    call Render                         ; RSP desalinhado aqui
    add rsp, 32
    ret
