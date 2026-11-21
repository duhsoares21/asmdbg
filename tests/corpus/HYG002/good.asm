; HYG002 (corrigido)
bits 64
default rel

global ShutdownText

%ifdef WIN32
    extern TTF_CloseFont_sysv
    extern TTF_Quit_sysv

    %define TTF_CloseFont   TTF_CloseFont_sysv
    %define TTF_Quit        TTF_Quit_sysv
%else
    extern TTF_CloseFont
    extern TTF_Quit
%endif

section .bss
    defaultFontFace resq 1

section .text

ShutdownText:
    sub rsp, 8
        mov rdi, [defaultFontFace]
        call TTF_CloseFont
        call TTF_Quit
    add rsp, 8
    ret
