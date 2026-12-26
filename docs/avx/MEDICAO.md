# CM8a: ler os YMM do programa parado

2026-12-26, Windows 11 build 26300, Ryzen 7 5700G (AVX2, sem AVX-512), gdb 18.1 do asmdbg. Só medição: **o código do asmdbg não mudou.**
Em `spike/`: `alvo.asm` + `alvo.c` (programa com valores conhecidos nos 16 YMM), `ler.c` (lê a thread de outro processo),
`medir.py` (compila, controla o gdb e confere). Repetir: `.venv/Scripts/python.exe docs/avx/spike/medir.py 300`.

## Resposta curta

- **Funciona.** Com o programa parado no gdb, outro processo lê os YMM direto do Windows. Os 16 registradores saíram certos em
  1.200 de 1.200 paradas, com valores diferentes a cada rodada.
- Custa 14 µs por leitura e não precisa de nada do gdb além do número da thread.
- **ZMM e K0–K7 não foram testados**: esta CPU não tem AVX-512.

## O que foi medido

| Pergunta | Resposta |
|---|---|
| O gdb 18.1 mostra? | Não: `$ymm9` = void |
| Valores certos em breakpoint? | Sim, 300 de 300, antes e depois de um `vpaddd` |
| Depois de `vzeroupper` e de `vzeroall`? | Sim, 300 de 300 cada: metade alta zero |
| Passo de instrução, acesso inválido (SIGSEGV) e Pausar? | Sim, nos três (um caso de cada) |
| Thread certa? | Sim: duas threads com valores diferentes, cada leitura trouxe os da sua |
| O programa fica mesmo parado durante a leitura? | Sim: depois de Pausar, nenhuma thread andou em 1 s. Não é preciso suspender nada |
| Atrapalha o programa? | Não: ele conferiu os próprios YMM depois de cada rodada, sem nenhum erro em 300 |
| Permissão | `OpenThread` só com `THREAD_GET_CONTEXT` |

## Como ler (para a CM8b)

1. `GetEnabledXStateFeatures()` diz o que esta máquina tem: AVX = bit 2; AVX-512 = bits 5, 6 e 7, os três juntos.
   **Não usar o retorno de `SetXStateFeaturesMask` para isso**: aqui ele aceitou AVX-512 sem a CPU ter.
2. `InitializeContext` com `CONTEXT_ALL | CONTEXT_XSTATE` (1.663 bytes aqui; perguntar o tamanho, nunca fixar), depois
   `SetXStateFeaturesMask` com o que está ligado, `OpenThread` e `GetThreadContext`.
3. `GetXStateFeaturesMask` na resposta: sem o bit 2, a parte alta dos YMM está no estado inicial e vale **zero**. Não é erro nem "indisponível".
4. YMM = parte alta (`XSTATE_AVX`, 16 bytes por registrador) + parte baixa (`XSTATE_LEGACY_SSE`, os XMM).
5. AVX-512, pela documentação da Intel e não medido: K0–K7 no bit 5 (8 bytes cada); metade alta de ZMM0–15 no bit 6 (32 bytes cada);
   ZMM16–31 inteiros no bit 7 (64 bytes cada).

A thread vem de `-thread-info`: `target-id="Thread PID.0xTID"` da `current-thread-id`.

## Cuidados

- **Não comparar o RIP lido com o do gdb.** Parado num breakpoint, o RIP do Windows está 1 byte à frente (o `int3` já executou); o gdb só
  corrige ao continuar. O XMM e o YMM não são afetados. Para o RIP, continua valendo o do gdb.
- O valor é o da thread agora, ou seja, do frame 0. Num frame acima na pilha, a metade alta não tem como ser recuperada.
- Uma thread parada dentro de uma chamada do sistema pode aparecer com a parte alta zerada, mesmo tendo usado YMM antes. É o valor real.

## Alternativa: esperar o gdb

O gdb está ganhando esse suporte: a série "Windows gdb: Implement AVX register support" (v5, 2026-11-04) cobre AVX e AVX-512 pelas mesmas funções do
Windows. Em 2026-12-23 o autor ainda pedia aprovação, e a 18.2 está prevista para a semana de 2027-01-11. Não há data para uma versão com ele.
Recomendação: **ler direto do Windows na CM8b.** Quando o gdb trouxer isso, serve para conferir os dois.

## Não verificado

- ZMM e K0–K7 com valores reais: precisa de uma máquina com AVX-512. A CM8b lê esses registradores conforme a documentação; só a montagem dos
  blocos foi testada, com dados fabricados. Para conferir: `tests/test_core_vectors.py` numa máquina dessas testa os 32 registradores
  até o bit 255 e a quantidade de máscaras; os valores dos bits 256–511 e de K0–K7 ainda precisam de um teste próprio.
- A leitura de dentro do pacote MSIX. (De dentro do servidor do asmdbg foi conferida na CM8b.)
- Outras versões do Windows e CPUs Intel.

Fontes: [Working with XState Context](https://learn.microsoft.com/en-us/windows/win32/debug/working-with-xstate-context),
[pedido de aprovação da série do gdb](https://sourceware.org/pipermail/gdb-patches/2026-December/232576.html),
[situação da 18.2](https://sourceware.org/pipermail/gdb-patches/2026-December/232573.html).
