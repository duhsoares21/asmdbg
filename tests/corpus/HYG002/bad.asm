; HYG002 (bug) - alias para um extern que nao existe (typo no extern).
bits 64
default rel

global ShutdownText

%ifdef WIN32
    extern TTF_CloseFont_syv            ; EXPECT: HYG001, HYG003
    extern TTF_Quit_sysv

    %define TTF_CloseFont   TTF_CloseFont_sysv  ; EXPECT: HYG002
    %define TTF_Quit        TTF_Quit_sysv
%else
    extern TTF_CloseFont
    extern TTF_Quit
%endif

section .text

ShutdownText:
    sub rsp, 8
        call TTF_Quit
    add rsp, 8
    ret
