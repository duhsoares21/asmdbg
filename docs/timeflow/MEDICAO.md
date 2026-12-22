# Spike FX1 — custo de gravar o fluxo de execução (Brick Smash, SDL3, x86-64 Windows)

## 1. Ambiente
- Windows 11 (10.0.26300), AMD Ryzen 7 5700G (16 threads), GPU NVIDIA RTX 4060. Máquina de uso normal (não isolada): há ruído.
- Toolchain do asmdbg: mingw 16.2.0-r3 (gcc, gdb 18.1 com Python, objdump, nm), nasm 3.02.
- Jogo: `Brick Smash/cmake-build-asmdbg/BrickSmash.exe` (cópia em `fx-medicao/bs/`, original intocado; `git status --short` do Brick Smash vazio ao final). Imagem com ASLR (DYNAMIC_BASE); os depuradores re-basearam.
- Laço principal: `create_window.main_loop` (window.asm) = `0x140001a4b`. Limitador: `target_framerate = 144` + `SDL_DelayPrecise`. O código **não chama SDL_SetRenderVSync**: não há vsync do jogo; o fps é cravado em 144 pelo limitador próprio.
- Código do jogo (símbolos dos .asm): `0x140001760` (main) até `0x140004220` (antes de `SDL_Init_sysv`) = 2144 instruções, **623 blocos básicos** (líderes = entradas de função, alvos de jcc/jmp/call diretos, instrução após jcc/jmp/call/ret; sem jmp/call indireto; padding removido). Em `blocks.txt`.
- Estado do jogo lido por `current_state` (1 = menu, 2 = em jogo). "Em jogo" = Enter no menu e Espaço para soltar a bola, enviados por SendInput com a janela em primeiro plano (funcionou; confirmado `current_state==2`).

## 2. Método (resumo)
| Item | Como |
|---|---|
| Linha de base sem depurador | `cnt.exe`: polling de `frame_start` (muda 1x por frame) via ReadProcessMemory, contagem por segundo, 8 s. |
| Blocos/frame | depurador nativo B: passagens entre dois hits de `main_loop`; confirmado por Técnica C (ring em memória do processo). |
| A (gdb) | `gdbdrv.py`: 623 `break *addr` com `commands: silent / continue`; bp do laço conta frames; janela por nº de frames, tempo por `perf_counter`; passagens = soma de `hit_count`. |
| B / B2 / B3 | `dbg.c` (CreateProcess `DEBUG_ONLY_THIS_PROCESS`, int3 em cada bloco; hit: restaura byte, RIP, TF; no single-step rearma). B2 + `ReadProcessMemory` de 64 bytes (`balls`) por passagem; ambos gravam o endereço num ring no depurador. B3: bp removido no 1º hit (só o bp do laço fica, para contar frames). |
| C | `.asm` da cópia reescritos por script (`bsc/`): macro `BB id` no início de cada bloco (labels + instrução após jcc/jmp/call/ret) → 624 pontos (vs 623 do binário), recompilado com nasm e linkado com gcc contra os import libs/DLLs da build. Gravação: `r13` reservado como ponteiro do ring (callee-saved, não usado pelo jogo — conferido com objdump), `mov dword [r13], id+1 / lea r13w,[r13+4]` (16 bits ⇒ ring de 64 KB dá a volta sem tocar em flags). C2: + cópia de 64 bytes (4×`movups` via xmm15, livre) para segundo ring. Validado: o ring do processo mostra **362 blocos por frame no menu**, sequência idêntica em todos os frames (binário B: 361). |
| Microbenchmark C | `micro/`: 362 macros `BB` em sequência, 2 M iterações, melhor de 7. Melhor caso (cache quente, sem trabalho entre blocos). |
| Referência pior caso | `dbg.c` modos `ss`/`ss2`: trap flag em toda instrução. |

Frames sem teto (C): escrevi `target_framerate = 10 000 000` no processo (limitador desligado) para ver o custo real de CPU; e ciclos de CPU da thread principal via `QueryThreadCycleTime`.

## 3. Medições

### 3.0 Linha de base e blocos por frame
- **Sem depurador: 143,8 fps (menu, 8 s, 1151 frames) e ~144 fps em jogo** (cnt.exe, série por segundo 143–144). Limitado pelo próprio jogo (144), não por vsync. (Uma primeira leitura de 137 fps "em jogo" incluía a transição de carregamento de fase; descartada.)
- Com 1 int3 por frame (depurador nativo, `loop`): 140 fps (menu e jogo), 1 passagem/frame.
- **Blocos básicos executados por frame (código do jogo): menu parado = 361 (min 361, máx 480 em frames de transição); em jogo, bola em movimento ≈ 750 em média (700–800 por segundo; min 361, máx 950).** Blocos distintos tocados: **133 no menu, ~375 em jogo** (de 623). Portanto a 144 fps: ~52 mil passagens/s no menu, ~108 mil/s em jogo.
- Um frame inteiro de CPU do jogo (menu, sem teto) gasta ~470–530 mil ciclos da thread principal (~0,17 ms); a esmagadora maioria é SDL/driver (render), não o código do jogo.

### 3.1 Tabela principal
(passagens/s e µs/passagem = taxa estável medida na janela; fps = frames/s do jogo com a técnica ativa)

| Técnica | passagens/s | µs por passagem | fps menu | fps jogando | observações |
|---|---|---|---|---|---|
| Sem instrumentação (linha de base) | — | — | 143,8 | ~144 | limitador 144, sem vsync |
| 1 bp por frame (nativo) | 140 | 7142 (= período do frame; custo de 1 passagem não isolável) | 140 | 140 | ≈ −3% de fps |
| **A. gdb**, bp em 623 blocos, `silent/continue` | **28,4** | **~35 100–35 600** | **0,079** (3 frames em 38 s; 361 pass/frame) | **0,037** (2 frames em 54 s; ~767 pass/frame) | inviável. Com **1** bp no laço: 65 fps (15,3 ms por frame). Caro por parada, provavelmente por granularidade de timer/loop de eventos do gdb (não investigado). Frame de jogo leva ~27 s |
| **B. nativo (Debug API), int3 + TF + rearma**, grava endereço | **~8 270 (menu 8 215)** | **~121** | **22–23** (361 pass/frame) | **~11** (~750 pass/frame) | dominado pelos 2 round trips WaitForDebugEvent/ContinueDebugEvent por passagem (~60 µs cada). Sem FlushInstructionCache: sem diferença mensurável (~8 000/s) |
| **B2.** B + `ReadProcessMemory` 64 B por passagem | ~8 215 (menu) / ~8 325 (jogo) | ~120–122 | 23 | 11 | RPM de 64 B isolado = **0,80 µs** ⇒ +0,7% sobre B, dentro do ruído |
| **B3.** só cobertura (bp removido no 1º hit) | n/a (≈134 hits no total no menu, 374 em jogo, ≈120 µs cada ⇒ ~16–45 ms no total) | ~120 só nos primeiros hits | **140** | **140** | fps = o do bp único do laço; custo permanente ≈ 0 depois de cobrir. Só dá "quais blocos já rodaram", não a sequência |
| **C1.** instrumentação na build: id em ring (`BB`) | não medido em passagens/s (≈52 mil/s menu, ≈108 mil/s jogo, deduzido de 361/750 × 144) | **0,52 ns** (microbench, melhor caso) | **144** (143,7–144; ciclos/frame 470–525 k, indistinguível do controle) | **144** | custo esperado/frame ≈ 362 × 0,52 ns ≈ 0,19 µs (menu); ≈ 0,4 µs (jogo, estimado) ⇒ ~0,003–0,006% do período de 6,9 ms |
| **C2.** C1 + cópia de 64 B por passagem | idem | **1,15 ns** (microbench) | **144** (143,5–144) | **143–144** | ≈ 0,42 µs/frame menu; ≈ 0,9 µs/frame jogo (estimado). Sem teto de fps: ruído ±50% do sistema (ver §4) mascara a diferença |
| Single-step puro (trap flag) | 18 600 passos/s (13 600/s com bp de laço) | ~54–73 | 0 | 0 | em 25 s: 477 k instruções sem chegar ao 1º frame; em 240 s: 3,27 M instruções e **nem o 2º frame**. fps < 0,004. Instruções por frame de render real: **não medido** (>3,27 M) |

### 3.2 Detalhes importantes
- **B, rendimento previsível:** ~8,2–8,3 mil passagens/s ⇒ `fps ≈ 8 270 / blocos_por_frame` (22,9 no menu; 11 em jogo; ~8 com 950 blocos). Para chegar a 60 fps seriam necessárias ≤ 138 passagens/frame — o menu já tem 361.
- **C sem teto de fps** (limitador desligado, menu): mediana de 25 janelas de 1 s por variante: controle (mod. 0) 2 243 fps, C1 2 222, C2 2 253; p25/p75 e máximo equivalentes (máx. ~4 750–4 950 fps nos três). Há dois regimes (~2 200 e ~4 400 fps) alternando por razões do sistema/janela, **maior que qualquer efeito da instrumentação**. Por ciclos da thread principal (4 repetições, menu): controle 472–529 k/frame, C1 469–525 k, C2 458–530 k. Conclusão honesta: o custo de C no jogo real está abaixo da resolução do end-to-end (<1–2%); o número confiável é o do microbenchmark.
- Validação de C: leitura do ring do processo suspenso: 16 384 entradas, 62 ids distintos no trecho, `main_loop` a cada 362 entradas, 1 sequência de frame distinta.

## 4. Limitações
- Máquina não isolada; fps sem teto bimodal (2 200/4 400). Uma tecla (Enter) falhou em 1 rodada de C (descartada, `state` conferido); medições "jogando" têm deriva (menos tijolos ⇒ frame mais barato) e a bola pode mudar de estado; a cena "jogando" é não-determinística.
- gdb: só uma configuração (623 bps com `commands`); não testei `dprintf`, nem ajustes (`set debug`/timers) que talvez reduzam os ~35 ms. Rodadas de A curtas (2–3 frames) por causa do custo.
- B: sem otimizações (hash/bsearch simples; sem threads auxiliares; ring em RAM do depurador de 8 B/passagem). A única variável relevante (round trips de debug events) não é otimizável por software — só reduzindo passagens (B3) ou evitando o depurador.
- C: o `BB` foi inserido por script no nível de **fonte** (624 pontos vs 623 blocos do binário): equivalência verificada só no menu (362 vs 361). Reservei `r13`/`r14`/`xmm15` — válido neste jogo (não os usa), mas FX1 genérica precisa de estratégia para código que os usa (salvar/restaurar ⇒ ~+2 instruções por bloco, ou usar `gs:`/TLS). Ring sem sincronização entre threads (aqui só a thread principal executa código do jogo). Microbenchmark é melhor caso (cache quente, sem trabalho entre blocos); com cache frio/pressão real espere maior. Números de C em jogo (0,4/0,9 µs/frame) são **estimados** = 750 × microbench. Para C não medi passagens/s reais além da validação do ring.
- Não medi: gdb com `dprintf`; B com várias threads do jogo; C com valores de variáveis arbitrários (só 64 bytes fixos de `balls`); instruções/frame totais (incluindo SDL).
- O jogo foi rodado da cópia; o jogo original e o repo asmdbg não foram alterados.

## 5. Recomendação para a FX1 x86-64
1. **Fluxo (sequência de blocos) em tempo real: instrumentação na build (Técnica C).** É a única viável: custo ~0,5–1,2 ns por passagem (≈0,4–0,9 µs/frame num frame de 6,9 ms) contra ~121 µs (nativo) e ~35 ms (gdb) por passagem. O asmdbg já controla a compilação dos `.asm`, então a macro `BB id` (reservando um registrador callee-saved como ponteiro de ring de 64 KB, sem flags) é viável; ring + id de bloco bastam para reconstruir o caminho. Gravar valores curtos (≤64 B) na mesma macro custa +~0,6 ns/passagem (microbench) — também aceitável.
2. **Depurador nativo (B) só para o que não vale instrumentar:** ler o ring e variáveis do processo **por frame** (ou nos breakpoints/eventos que o usuário já usa), não por passagem. Ler 64 B custa ~0,8 µs por `ReadProcessMemory` — barato por frame, mas inviável multiplicar por passagem (cada passagem de B custa ~121 µs só pela mecânica de debug events).
3. **B3 (cobertura por int3 removido no 1º hit) é o modo "sem instrumentar"**: custo ≈ 0 depois de cobrir (140 fps mantidos), serve para "quais blocos executaram" e como fallback quando o usuário não quer recompilar/instrumentar. Não dá sequência nem valores.
4. **Evitar** gdb para gravação contínua (28 passagens/s) e single-step puro (<0,004 fps): só como depuração pontual.
5. Combinação sugerida: C (caminho + valores curtos por bloco, no ring) + depurador nativo lendo o ring a cada frame ou ao parar; B3 como modo leve de cobertura. Pendências antes de fechar o desenho: estratégia de registrador/scratch para código que usa r13/r14, threads, e medir C com cache pressionado e valores de tamanho variável.

## 6. Arquivos

O spike rodou na pasta de rascunho (temporária). Ficaram no repositório, em `docs/timeflow/spike/`,
só as peças que importam para a FX1 (código de experimento, não é produto nem entra no build):

- `bbinc.inc` — a macro `BB id` (modos 0/1/2) e `bb_rt.asm` — o runtime do ring (64 KB alinhado).
- `build.py` — como a cópia instrumentada foi montada e linkada contra as DLLs da build.
- `bench.asm` + `bench_main.c` — o microbenchmark da técnica C.
- `dbg.c` — o depurador nativo (Debug API) das técnicas B/B2/B3 e do single-step.
