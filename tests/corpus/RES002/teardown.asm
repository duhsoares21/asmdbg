bits 64
default rel

; MIX_Quit destroi MIX_Mixer, MIX_Track, MIX_Audio, MIX_Group e MIX_AudioDecoder
; (https://wiki.libsdl.org/SDL3_mixer/MIX_Quit): nao ha recurso sem liberacao.
global Open
global Shutdown
global Current
extern MIX_CreateMixerDevice
extern MIX_CreateTrack
extern MIX_Quit

section .bss
    mixer resq 1
    track resq 1

section .text

Open:
    sub rsp, 8
    mov edi, -1
    xor esi, esi
    call MIX_CreateMixerDevice
    test rax, rax
    jz .done
    mov [mixer], rax
    mov rdi, rax
    call MIX_CreateTrack
    test rax, rax
    jz .done
    mov [track], rax
    .done:
        add rsp, 8
        ret

Shutdown:
    sub rsp, 8
    call MIX_Quit
    add rsp, 8
    ret

Current:
    mov rax, [mixer]
    mov rdx, [track]
    ret
