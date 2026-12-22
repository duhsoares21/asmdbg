"""Gera bench.asm do spike 3 (FX3a): macro do TimeFlow sem registrador reservado.

Variantes (256 operacoes por iteracao): b = registro de bloco (4 B), w = registro de escrita
(16 B, endereco + valor relido). 0 = sem macro, 1 = r13/r14 reservados (spike 2), 2 = salva em
globais, 3 = salva em slots TLS do TEB (gs:), 4 = push/pop + ponteiro global, 5 = push/pop +
ponteiro TLS. Montar: nasm -f win64 bench.asm; gcc -O2 -o bench.exe main.c bench.o.
"""
N = 256
SP = 0x1480 + 8 * 61
S1 = 0x1480 + 8 * 62
S2 = 0x1480 + 8 * 63


def blk(v, i):
    if v == 0:
        return []
    if v == 1:
        return [f" mov dword [r13],{i+1}", " lea r13,[r13+4]"]
    save = {2: [" mov [tf_s1],rax"], 3: [f" mov [gs:{S1}],rax"], 4: [" push rax"], 5: [" push rax"]}[v]
    load = " mov rax,[tf_ptr]" if v in (2, 4) else f" mov rax,[gs:{SP}]"
    store = " mov [tf_ptr],rax" if v in (2, 4) else f" mov [gs:{SP}],rax"
    restore = {2: " mov rax,[tf_s1]", 3: f" mov rax,[gs:{S1}]", 4: " pop rax", 5: " pop rax"}[v]
    return save + [load, f" mov dword [rax],{i+1}", " lea rax,[rax+4]", store, restore]


def wr(v, i):
    op = f"g_dst+{i*4}"
    core = [f" lea rcx,[{op}]", " mov [rax],rcx", " mov byte [rax+7],4", " mov ecx,[rcx]",
            " mov [rax+8],rcx", " lea rax,[rax+16]"]
    if v == 0:
        return []
    if v == 1:
        return [f" lea r14,[{op}]", " mov [r13],r14", " mov byte [r13+7],4", " mov r14d,[r14]",
                " mov [r13+8],r14", " lea r13,[r13+16]"]
    save = {2: [" mov [tf_s1],rax", " mov [tf_s2],rcx"],
            3: [f" mov [gs:{S1}],rax", f" mov [gs:{S2}],rcx"],
            4: [" push rax", " push rcx"], 5: [" push rax", " push rcx"]}[v]
    load = " mov rax,[tf_ptr]" if v in (2, 4) else f" mov rax,[gs:{SP}]"
    store = " mov [tf_ptr],rax" if v in (2, 4) else f" mov [gs:{SP}],rax"
    restore = {2: [" mov rcx,[tf_s2]", " mov rax,[tf_s1]"],
               3: [f" mov rcx,[gs:{S2}]", f" mov rax,[gs:{S1}]"],
               4: [" pop rcx", " pop rax"], 5: [" pop rcx", " pop rax"]}[v]
    return save + [load] + core + [store] + restore


lines = ["bits 64", "default rel", "global tf_ptr,tf_s1,tf_s2,g_dst", "section .bss align=64",
         "g_dst resb 4096", "tf_s1 resq 1", "tf_s2 resq 1", "section .data", "tf_ptr dq 0",
         "section .text"]
for kind, fn in (("b", blk), ("w", wr)):
    for v in range(6):
        name = f"bench_{kind}{v}"
        lines += [f"global {name}", f"{name}:", " push rbx", " push r13", " push r14",
                  " mov rbx,rcx", " mov r13,rdx", " mov eax,7", ".l:"]
        for i in range(N):
            lines.append(f" mov dword [g_dst+{i*4}],eax")
            lines += fn(v, i)
        lines += [" dec rbx", " jnz .l", " mov rax,r13", " pop r14", " pop r13", " pop rbx", " ret"]
open("bench.asm", "w", newline="\n").write("\n".join(lines) + "\n")
