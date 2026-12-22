; Exemplo do TimeFlow x86-64 com janela: o laco de frames. Cada frame conta em [frame],
; pinta a janela com a cor desse numero (window.c) e espera o tempo do frame. O marcador de
; frame do TimeFlow e o rotulo .frame.
bits 64
default rel

global run_frames
extern paint_frame
extern pump_messages
extern wait_frame

section .data
frame       dd 0
painted     dd 0

section .text
run_frames:                         ; ecx = quantos frames (0 = ate fechar a janela)
    push rbx
    push rsi
    push rdi
    sub rsp, 32
    mov ebx, ecx
.frame:
    inc dword [frame]
    mov ecx, [frame]
    call paint_frame
    mov [painted], eax
    call pump_messages
    test eax, eax
    jz .done
    call wait_frame
    test ebx, ebx
    jz .frame
    dec ebx
    jnz .frame
.done:
    add rsp, 32
    pop rdi
    pop rsi
    pop rbx
    ret
