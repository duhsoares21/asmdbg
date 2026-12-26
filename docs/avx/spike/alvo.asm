; CM8a: valores conhecidos nos 16 YMM, com paradas em pontos conhecidos.
default rel
global carregar, parada, depois_da_soma, zerado, sem_avx
global girar, cair, queda
extern pronto, libera
section .text

%macro GUARDA 0
    sub rsp, 168
%assign i 0
%rep 10
    %assign r i+6
    movups [rsp+16*i], xmm %+ r
%assign i i+1
%endrep
%endmacro
%macro DEVOLVE 0
%assign i 0
%rep 10
    %assign r i+6
    movups xmm %+ r, [rsp+16*i]
%assign i i+1
%endrep
    add rsp, 168
%endmacro
%macro CARREGA 0
%assign i 0
%rep 16
    vmovdqu ymm %+ i, [rcx+32*i]
%assign i i+1
%endrep
%endmacro

; carregar(rcx = 512 bytes para os YMM, rdx = onde guardar os YMM depois das paradas)
carregar:
    GUARDA
    CARREGA
parada:
    vpaddd ymm3, ymm1, ymm2
depois_da_soma:
    nop
%assign i 0
%rep 16
    vmovdqu [rdx+32*i], ymm %+ i
%assign i i+1
%endrep
    vzeroupper
zerado:
    nop
    vzeroall
sem_avx:
    nop
    DEVOLVE
    ret

; girar(rcx = 512 bytes): carrega e gira ate `libera`, sem tocar nos YMM
girar:
    GUARDA
    CARREGA
    mov dword [pronto], 1
.volta:
    pause
    cmp dword [libera], 0
    je .volta
    vzeroupper
    DEVOLVE
    ret

; cair(rcx = 512 bytes): acesso desalinhado com os YMM carregados
cair:
    CARREGA
queda:
    vmovaps ymm0, [rcx+1]
    ret
