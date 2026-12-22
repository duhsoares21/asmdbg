; instrumentacao TimeFlow FX1 (spike). BB_MODE: 0 = nada, 1 = id no ring, 2 = id + copia de 64 bytes (balls)
; r13 = ponteiro do ring de ids (reservado, como -ffixed-r13), r14 = ponteiro do ring de valores. Ambos callee-saved no Win64
; e NAO usados pelo codigo do jogo (conferido por objdump). xmm15 e scratch transiente (nao usado pelo jogo fora do prologue de main).
; lea r13w,[r13+4] (operando 16 bits) so troca os 16 bits baixos: ring de 64 KB alinhado em 64 KB => volta ao inicio sem tocar em flags.
%ifndef BB_MODE
%define BB_MODE 1
%endif
extern bb_init, bb_fini
extern balls
%macro BB 1
%if BB_MODE >= 1
    mov dword [r13], %1 + 1
    lea r13w, [r13 + 4]
%endif
%if BB_MODE >= 2
    movups xmm15, [rel balls]
    movups [r14], xmm15
    movups xmm15, [rel balls + 16]
    movups [r14 + 16], xmm15
    movups xmm15, [rel balls + 32]
    movups [r14 + 32], xmm15
    movups xmm15, [rel balls + 48]
    movups [r14 + 48], xmm15
    lea r14w, [r14 + 64]
%endif
%endmacro
