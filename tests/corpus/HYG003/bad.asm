; HYG003 (bug) - extern declarado e nunca usado.
bits 64
default rel

global Render
extern IntToString                      ; EXPECT: HYG003
extern SDL_RenderPresent_sysv

section .bss
    renderer resq 1

section .text

Render:
    sub rsp, 8
        mov rdi, [renderer]
        call SDL_RenderPresent_sysv
    add rsp, 8
    ret
