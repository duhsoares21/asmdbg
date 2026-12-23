; Exemplo do TimeFlow x86-64: variaveis globais escritas fora do codigo do projeto. Funcoes
; de DLL e da CRT recebem o endereco delas e escrevem la (o diario de escritas so ve o codigo
; do projeto), tambem atraves de uma funcao do projeto que repassa o endereco, e uma copia
; com rep movsb escreve sem registro. Na pausa o TimeFlow compara a
; memoria real com a gravacao e aponta quem pode ter escrito.
bits 64
default rel

global main
extern GetSystemTimeAsFileTime
extern QueryPerformanceCounter
extern sprintf
extern Sleep

section .data
fmt         db "frame %d", 0
limit       dd 100000
source      db "0123456789abcdef"

section .bss
counter     resd 1
filetime    resq 1
perf        resq 1
text        resb 32
copy        resb 16

section .text
read_counter:                       ; recebe o endereco em rdx e o passa adiante
    sub rsp, 40
    mov rcx, rdx
    call QueryPerformanceCounter    ; KERNEL32 escreve onde rdx apontava
    add rsp, 40
    ret

main:
    push rbx
    push rsi
    push rdi
    sub rsp, 32
    lea rbx, [perf]                 ; o endereco passa por rbx antes de chegar a rcx
.frame:
    inc dword [counter]
    lea rcx, [filetime]
    call GetSystemTimeAsFileTime    ; KERNEL32 escreve filetime
    mov rdx, rbx
    call read_counter               ; perf, pela funcao acima
    mov eax, [counter]
    test eax, 7
    jnz .no_text
    lea rcx, [text]
    lea rdx, [fmt]
    mov r8d, eax
    call sprintf                    ; a CRT escreve text a cada 8 frames
.no_text:
    mov eax, [counter]
    mov [source], al                ; registrado
    lea rsi, [source]
    lea rdi, [copy]
    mov ecx, 16
    rep movsb                       ; copy: escrita que o diario nao ve
    mov ecx, 1
    call Sleep
    mov eax, [counter]
    cmp eax, [limit]
    jb .frame
    add rsp, 32
    pop rdi
    pop rsi
    pop rbx
    xor eax, eax
    ret
