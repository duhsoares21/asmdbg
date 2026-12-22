# Spike FX2 — diário de escritas por instrumentação + captura da janela por frame (Brick Smash, x86-64 Windows)

## 1. Ambiente
- Windows 11, AMD Ryzen 7 5700G, GPU RTX 4060; máquina de uso normal (há ruído). Toolchain do asmdbg: nasm 3.02, mingw 16.2.0-r3 (gcc, nm, objdump). Python 3.14 + PIL.
- Jogo: cópia de `Brick Smash` (fontes em `bs/src`, binário de referência `bs/build/BrickSmash.exe`). Repos originais **não** foram escritos (`git -C "Brick Smash" status --short` = vazio ao final). Limitador próprio de 144 fps, sem vsync. Janela cliente 540x800.
- Código do jogo no binário original (`objdump`, 0x140001760–0x140004220). Registradores livres conferidos por objdump: r13, r14, r15 (xmm15 só no prólogo de `main`, salvo/restaurado).
- **Sessão sem janela em primeiro plano** (`GetForegroundWindow()==0`): SendInput não chegou ao jogo. Para entrar em jogo usei `PostMessage(WM_ACTIVATE/WM_SETFOCUS/WM_KEYDOWN/WM_KEYUP)` com scancode (Enter, Espaço); conferido `current_state==2` e a bola se movendo. Consequência: DXGI Desktop Duplication falha (ver §4).
- Build instrumentada: `instrument.py` reescreve `bs/src/*.asm` → `wj/src/` (cada instrução com destino em memória ganha uma macro `BW` logo depois); `build.py <modo>` monta com nasm e linka com gcc como no spike 1. Modos: **0** = sem nada; **1** = diário no ring (ring zerado a cada frame); **2** = modo 1 + cópia do ring do frame para um arquivo circular de 64 MB (o "consumo", feito por `bb_frame` no topo de `.main_loop`).

## 2. Diário de escritas

### 2.1 Método
- Registro de 16 B por escrita: `[0..7)` endereço (bits 0-55), byte 7 = tag (`tamanho | tipo<<5`, tipo 0 direto, 1 indireto, 2 rep); `[8..16)` **valor novo, relido da memória depois da instrução** (serve para RMW como `inc`/`add`). Escrita xmm de 16 B = 2 registros de 8 B. `rep stosb`: registro (rdi, rcx) + registro com o byte de preenchimento (rax), gravado **antes** da instrução; `BWREP`.
- Macro (`wj/includes/bbinc.inc`): `lea r14,[operando]` / `mov [r13],r14` / `mov byte [r13+7],tag` / `mov r14d,[r14]` (ou `movzx`/`mov r14,[r14]`) / `mov [r13+8],r14` / `lea r13,[r13+16]`. Para escrita direta o operando é o símbolo (rel); para indireta é o mesmo operando da instrução.
- **Reservado**: `r13` = ponteiro do ring (linear, reiniciado por frame em `bb_frame`), `r14` = scratch só dentro da macro, `xmm15` = scratch só para escritas de 16 B. Nenhuma instrução da macro altera RFLAGS (lea/mov/movzx/movups/movq/movhps) → sem pushf. `bb_frame` salva flags/regs que usa.
- Escritas na pilha (`[rsp..]`/`[rbp..]`), `push` e `call` **não** são registradas.
- `bb_frame` (1x por frame): conta bytes do frame, grava em histograma (4096 frames), copia o ring para o arquivo circular (modo 2), zera r13; verifica um pedido de pausa cooperativa (usado só na validação).

### 2.2 Contagem estática (código do jogo; `static_sites.json`)
Fonte `.asm` (instrument.py) **e** binário (objdump) dão os mesmos números.

| Tipo de escrita | Contagem estática | Observação |
|---|---|---|
| Direta em símbolo (`[rel sym]`) | **159** | mov4=69, mov8=27, movss=42, inc=17, dec=3, add=1 |
| Indireta por registrador (não rsp/rbp) | **62** | movss=37, mov4=18, mov1=6, mov8=1 |
| Pilha (rsp/rbp) | 13 (fora do diário) | 10 `movdqa [rsp+..],xmm6-15` no prólogo de `main` + 3 mov |
| Especiais | `rep stosb` = 1 (`ResetBalls`); SIMD de 16 B fora da pilha = 0 | `movdqa` só na pilha |
| **Instrumentadas (direta+indireta+rep)** | **222** | |

### 2.3 Dinâmico (menu e jogo; modo 2, janela de 120 frames, decodificado do arquivo)
| Cena | escritas/frame | direta | indireta | rep | tamanho 4 B / 8 B | bytes/frame | MB/s a 144 fps | MB/s sem teto (~4 k fps) |
|---|---|---|---|---|---|---|---|---|
| Menu | **110** (min 110, máx 110) | 110 | 0 | 0 | 108 / 2 | 1 760 | **0,253** | ~8,1 |
| Jogo (bola em movimento) | **~170** (168–180) | ~166 | ~4 | 0 | ~168 / 2 | ~2 725 | **0,39** | ~11 |

- Startup (antes do 1º frame): 5 920 B (370 registros). Pico por frame na entrada do nível: 11 632 B.
- `rep stosb` e escrita xmm de 16 B: **codificados e compilados, mas não exercitados em execução** (rep só roda em `ResetBalls`, não ocorreu na janela). Não validados.

### 2.4 Custo
**Microbenchmark** (`micro2/`, 256 escritas por iteração, 300 k iterações, melhor de 9, 3 execuções idênticas ±0,01 ns, thread fixada em um núcleo, cache quente). Tempo por escrita; coluna Δ = com macro − sem macro.

| Variante | ns/escrita sem diário | ns/escrita com diário | Δ ns |
|---|---|---|---|
| Direta 4 B (`mov [sym],eax`) | 0,128 | 0,675–0,680 | **+0,55** |
| Direta 4 B, valor tirado do registro (sem reler) | 0,128 | 0,549 | +0,42 |
| Direta 4 B + `pushfq/popfq` ao redor | 0,128 | 5,59 | **+5,46** (10x pior: evitar) |
| Indireta 4 B `[rbx+4*i]` | 0,128 | 0,659–0,665 | **+0,53** |
| Indireta com índice `[rbx+rcx+..]` | 0,128 | 0,670 | +0,54 |
| Direta 8 B | 0,129 | 0,680 | +0,55 |
| Indireta 1 B | 0,128 | 1,092 | +0,96 |
| xmm 16 B (`movups`) | 0,257 | 1,158 | +0,90 |

**Em execução** (`results_fps.jsonl`; fps por polling de `frame_start` via ReadProcessMemory, 5 s por rodada, 3–8 rodadas; "sem teto" = escrever `target_framerate=10 000 000` por WriteProcessMemory como no spike 1):

| Cena / teto | Modo 0 (base) | Modo 1 (diário) | Modo 2 (diário + arquivo) |
|---|---|---|---|
| Menu, 144 fps | 144,1 | 143,9 | 144,0 |
| Jogo, 144 fps | 144,1 | 144,0 | 143,9 |
| Menu, sem teto | 4 599 ±70 (n=3) | 4 628 ±52 | 4 579 ±58 |
| Jogo, sem teto | 4 127 ±51 (n=8) | 4 146 ±82 | **4 030 ±41** (−2,3%) |

- Com teto: **sem perda de fps** em nenhum modo. Sem teto: modo 1 indistinguível do base; modo 2 em jogo −2,3% (≈5,7 µs por frame de ~242 µs, ~2σ; inclui a cópia de ~2,7 KB/frame para o arquivo de 64 MB) — não separável de ruído com 8 rodadas. Estimativa pelo microbench: 170 escritas × 0,55 ns ≈ **0,09 µs/frame** (0,04% de um frame sem teto). O custo da instrumentação **no jogo real não foi medido isoladamente** (abaixo do ruído da máquina, ±1–2%).
- A contagem por polling foi conferida contra o contador exato do jogo (modos 1/2): diferença <0,05% mesmo a ~4 k fps.
- Banda real do ring (média das rodadas): menu 0,253 MB/s; jogo 0,392 MB/s (144 fps); sem teto 8,1 / 10,9–11,2 MB/s.
- Orçamento do ring de 256 MB só com diário: jogo ≈ 653 s (10,9 min); menu ≈ 1 012 s (16,9 min); sem teto ≈ 23 s.

### 2.5 Validação (o diário basta?) — `val.py`, `val_result.json`
Reconstrução: `.data` inicial do arquivo PE (com delta de ASLR nos ponteiros) + `.bss` zerado + **todos** os registros desde o início do processo (arquivo + ring parcial), comparado byte a byte com ReadProcessMemory de `.data` e `.bss` do jogo (35 648 B), com o jogo parado.
- **Pausa cooperativa** (no topo do frame, via `bb_pause_req`): 5 pausas, de 1 365 a 1 596 frames: **`balls[0]` (60 B) idêntico em 5/5**; `ball_counter` rec = real = 1; `balls[0].speed` rec = real = 300,0 (os dois são constantes na janela — teste fraco); `balls[0].x/y` mudam a cada frame e batem exatamente (ex.: x=447,478.., y=455,822..).
- **Pausa no meio do frame** (SuspendThread, só aceito se RIP está no código do jogo e r13 dentro do ring; 12 tentativas, ring parcial de 3 a 236 registros): `balls` idêntico em **12/12**.
- **Amostragem ao vivo**: ~203 mil leituras (x, y, speed, ball_counter + contador de frames antes/depois) sem pausar: 202 732 leituras com frame estável, **100%** dos valores lidos estavam no conjunto de valores que o diário reconstrói para aquele frame (2 496 valores distintos de x ao longo da corrida).
- **O que NÃO bateu** (83 bytes de 35 648; sempre os mesmos): escritas feitas fora do código instrumentado: `event` 36 B (SDL_PollEvent), `window`/`renderer` 6+6 B (saídas de SDL_CreateWindowAndRenderer), `argc/argv/envp/path/deregister_frame_fn` ~25 B (CRT do mingw antes de `main`), `scoreBuffer`/`HiScoreBuffer` 2–3 B cada (escritos por SDL/formatação), 4 B perto de `bottom_screen_limit`/`material_light_green` (rótulos mais próximos; não identifiquei o escritor — provável dado de wrapper/CRT), `bb_pause_req` (do próprio runtime). Ou seja: **toda divergência vem de DLLs/CRT, nenhuma do código do jogo.**
- Achado importante: **r13/r14 NÃO são confiáveis quando a thread está em código de terceiros** (SDL usa r13 como callee-saved e o valor visto num SuspendThread aleatório caiu fora do ring → um snapshot "no meio do frame" aleatório deu estado inconsistente numa primeira tentativa). O ponteiro do ring só vale com RIP no código do jogo; por isso a pausa cooperativa (em `bb_frame`) ou a regra "só aceitar RIP no jogo".

## 3. Captura da janela (processo separado, sem mexer no jogo) — `cap/cap.c`, `capdrv.py`
Janela cliente 540x800 (DPI-aware) = 1 728 000 B/frame bruto (BGRA). Cada captura inclui a cópia para memória do chamador. fps do jogo medido por polling em paralelo (base capturado: 144,5 com teto; ~4 015 sem teto).

| Método | ms/captura (média / mediana) | capturas/s alcançáveis | fps do jogo durante | imagem ok | MB/s bruto (a essa taxa) | comprimido (zlib-1, ~36 KB/frame jogo) |
|---|---|---|---|---|---|---|
| **PrintWindow `PW_CLIENTONLY|PW_RENDERFULLCONTENT`**, jogo, 144 fps | 11,27 / 13,36 (min 5,3 máx 19,5) | **88,7** | 144,25 (base 144,5) | **sim** (`cap/sample_pwfull.png`) | 153,3 | ~3,2 MB/s |
| idem, menu, 144 fps | 9,86 / 7,50 | 101,3 | 144,25 | **sim** (`cap/sample_pwfull_menu.png`) | 175 | ~4,3 MB/s (menu 42,9 KB) |
| idem, jogo, com taxa fixa 30/s | 11,28 / 11,11 | 30,1 | 144,00 | sim | 52 | ~1,1 MB/s |
| idem, jogo, taxa fixa 60/s | 10,91 / 10,92 | 60,1 | 144,00 | sim | 104 | ~2,2 MB/s |
| idem, jogo **sem teto**, máximo | 6,94 / 6,96 | 143,9 | **3 822** (base 4 015, **−4,8%**) | sim | 248 | ~5,2 MB/s |
| idem, jogo sem teto, 60/s | 6,98 / 6,93 | 60,1 | 4 101 (≈ base) | sim | 104 | — |
| PrintWindow só `PW_CLIENTONLY` (sem FULLCONTENT) | 3,48 / 3,35 | 287 | 144,0 | **NÃO (preta)** | — | — |
| BitBlt da DC da janela (`SRCCOPY|CAPTUREBLT`) | 0,61 / 0,59 | 1 623 | 144,25 | **NÃO (preta)** | — | — |
| DXGI Desktop Duplication | **falhou**: `DuplicateOutput` = 0x80070005 (E_ACCESSDENIED); sessão sem desktop interativo (`GetForegroundWindow()==0`) | — | — | — | — | — |
| Windows.Graphics.Capture | **não medido** (exige WinRT + interop D3D11 em COM; não coube) | — | — | — | — | — |

Observações: a imagem do PrintWindow com FULLCONTENT foi conferida visualmente (jogo: HUD "Score/Hi-Score", 5 fileiras de blocos com falhas, bola azul, paddle; menu: título "Brick Smash", blocos, bola). Os métodos "pretos" são porque o SDL renderiza em swapchain D3D; só o caminho que pede o conteúdo ao DWM enxerga. O custo de CPU da captura (no processo capturador) não foi medido em separado. Latência de 11–13 ms com teto contra ~7 ms sem teto sugere que PrintWindow espera um ciclo de composição do DWM (não investigado).

### 3.1 Tamanho / banda / compressão (60 frames consecutivos, `compress_result.json`; tempo = Python/zlib/PIL, uma thread)
| Representação | bytes/frame (jogo) | bytes/frame (menu) | ms/frame | MB/s a 30 / 60 / 144 capturas/s (jogo) | frames em 256 MB | tempo em 256 MB a 30 / 144 /s (jogo) |
|---|---|---|---|---|---|---|
| Bruto BGRA | 1 728 000 | 1 728 000 | 0 | 51,8 / 103,7 / 248,8 | 148 | 4,9 s / 1,0 s |
| zlib nível 1 do frame | 35 922 | 42 948 | 0,47 | 1,08 / 2,16 / 5,17 | 7 127 | 3,96 min / 49,5 s |
| zlib nível 6 do frame | 10 898 | 15 560 | 4,7 | 0,33 / 0,65 / 1,57 | 23 490 | 13,0 min / 2,7 min |
| PNG (PIL, nível 1) | 22 985 | 27 376 | 5,6 | 0,69 / 1,38 / 3,31 | 11 138 | 6,2 min / 77 s |
| XOR com frame anterior + zlib-1 | 16 719 | 16 709 | 5,9 (XOR em Python é o grosso; em C seria ~ms) | 0,50 / 1,00 / 2,41 | 15 311 | 8,5 min / 106 s |
| Só pixels diferentes (estimativa: 8 B/pixel alterado, 41 px/frame no jogo; 0 no menu) | ~330 (estimado, **não implementado**) | 0 | — | — | — | — |

- Quadro de jogo é quase todo fundo liso + grade: razão ~48:1 (zlib-1) a ~160:1 (zlib-6). O número de pixels alterados entre capturas consecutivas é minúsculo (~0,01%): um codec de diferença esparsa/tiles seria ~100x menor que zlib-1, mas não foi implementado nem medido.
- O XOR+zlib-1 não vence zlib-1 puro neste conteúdo (a máscara do XOR comprime menos que o fundo liso com zlib-1 e o custo do XOR em Python é alto).

### 3.2 Sincronização captura × diário — `syncexp.py`, `sync_result_c.json`
Método: lê o contador de frames do ring (`bb_frames`) via ReadProcessMemory imediatamente antes (`F_antes`) e depois (`F_depois`) de cada captura; depois acha a bola azul (62,164,219) em cada imagem (centroide) e compara com `balls[0].x/y` reconstruídos pelo diário ao fim de cada frame (offset constante calibrado: ≈ −4,1 px nos dois eixos; posição do jogo é o canto, não o centro). Cada imagem é atribuída ao frame do diário de menor erro.
- 90 capturas consecutivas (jogo, 144 fps, modo 2): bola detectada em 54 (as outras tinham bola fora da região analisada ou sobre bloco); janela `F_depois − F_antes` = **2 frames em 54/54**.
- Frame do diário que a imagem mostra, relativo a `F_antes`: **`F_antes − 1` em 43/54 (80%)**, `F_antes + 1` em 7 (13%), `F_antes − 2` em 2, `F_antes − 3` em 2. Erro residual mediano **0,45 px** (passo da bola ≈ 2,1 px/frame), máx 7,2 px (nos casos de borda).
- Em outras palavras: a imagem corresponde ao último frame **completo** no momento em que a captura começa (≈ 1 frame de defasagem em relação ao contador lido antes, 3 em relação ao lido depois). Não testado com teto removido (4 k fps ⇒ uma captura de 7 ms cobre ~28 frames, e o histograma do runtime guarda só 4096 frames).

## 4. Limitações
- Máquina de uso normal, 3–8 rodadas por célula, ruído ±1–2% (fps sem teto ±50–80). O custo real da instrumentação em jogo não aparece acima do ruído; os ns/escrita vêm do microbench (melhor caso, cache quente, sem dependências).
- Entrada por PostMessage (sem janela em primeiro plano nesta sessão). Medidas de captura usam esse mesmo estado (jogo rodando; janela provavelmente coberta/ sem foco, e `PrintWindow` funcionou assim mesmo).
- Só 1 thread de jogo instrumentada; anel único (r13 global). Multithread exigiria ring por thread. Thread de áudio do SDL não é coberta.
- Um único jogo, código pequeno (222 instruções instrumentadas); rep stos / SIMD 16 B fora da pilha não exercitados dinamicamente. O arquivo circular do modo 2 tem 64 MB (não 256) e o histograma só 4096 frames.
- Registros de 16 B fixos (sem compactar): é a escolha mais simples, 4–5x maior que o mínimo (~4 B de delta de endereço + valor). Não otimizado.
- Compressão medida em Python (zlib/PIL, 1 thread); XOR em Python é lento por construção. Windows.Graphics.Capture não medido; DXGI falhou por falta de desktop interativo (numa sessão interativa normal pode funcionar; não verificado).

## 5. Recomendação
**(i) Diário de escritas como regra geral do TimeFlow x86-64?** Viável **para código que o TimeFlow compila/monta e controla**, com custo baixo:
- ~**+0,55 ns por escrita** (+~1 ns para 1 B e 16 B), ~16 B/escrita; Brick Smash: 110–170 escritas/frame = 1,8–2,7 KB/frame = **0,25–0,4 MB/s a 144 fps** (256 MB ≈ 11–17 min só de diário); sem perda de fps com teto e <~2% sem teto. Requisitos: 2 GPRs reservados (aqui r13/r14; em C `-ffixed-r13 -ffixed-r14`), scratch xmm para 16 B; **nunca** salvar flags com pushf (10x mais caro) — use `lea` para andar o ponteiro e envolva o ring por frame.
- Fica de fora (precisa de outra técnica, ou o diário fica incompleto): (1) **escritas feitas por DLLs/CRT/syscalls na memória do jogo** — comprovado aqui: 83 B divergiram (event de SDL_PollEvent, saídas de SDL_CreateWindowAndRenderer, CRT, buffers de texto); mitigação: instrumentar também as chamadas externas conhecidas (gravar o intervalo de saída depois do `call`) ou keyframes por diff periódico de páginas conhecidas; (2) **pilha** (aqui só 13 estáticas, mas em código C a maioria das escritas é de pilha: incluí-las multiplica o volume); (3) **`rep stos/movs`, memcpy/memset de libc, SIMD largo (AVX 32/64 B), `lock`/atômicos, `xchg`, push/call** — só o intervalo ou nada (a macro de rep existe mas não foi exercitada); (4) **outras threads** (anel por thread); (5) **r13 só vale com RIP no código do jogo** — para ler o ring de fora use pausa cooperativa no limite do frame (`bb_pause_req`, 5/5 corretas) ou aceite o snapshot só com RIP no jogo (12/12), nunca um SuspendThread qualquer. Para binários sem fontes (sem reserva de registradores) isto não se aplica diretamente.
- O diário é suficiente para reconstruir o estado do jogo (ball, balls[0].x/y, speed, counter) a partir do `.data` inicial: exato em todas as pausas e em 100% das ~203 k amostras ao vivo; as únicas divergências são externas.

**(ii) Captura:** use **`PrintWindow(hwnd, dc, PW_CLIENTONLY|PW_RENDERFULLCONTENT)`** de outro processo — é o único método que deu imagem correta (BitBlt e PrintWindow sem FULLCONTENT retornam preto; DXGI falhou nesta sessão; WGC não medido). Custo ~11 ms/captura (6,9 ms sem teto), máx ~89–100 capturas/s, **sem queda de fps com teto** de 144; sem teto −4,8% no máximo e ~0% a 60/s. Portanto **não dá para capturar todo frame a 144 fps**: capture **a cada N=3 frames (~48/s)** ou a 30–60/s numa thread própria; guarde `F_antes` e `F_depois` com cada imagem e associe ao frame **`F_antes − 1`** (certo em 80% dos casos, ±1–2 nos demais, erro de posição <0,5 px mediano). Armazene comprimido: zlib-1 (0,5 ms, ~36 KB/frame) ou, melhor, tiles/diferença (≈0,3–17 KB/frame; diferença esparsa só estimada).
- **Orçamento de ring de 256 MB** (jogo, 144 fps): diário 0,39 MB/s + vídeo a 30/s zlib-1 (1,08 MB/s) = **1,47 MB/s ≈ 174 s (2,9 min)**; a 48/s (a cada 3 frames): 0,39 + 1,72 = 2,1 MB/s ≈ 122 s; com XOR+zlib-1 a 30/s: 0,39 + 0,50 = 0,89 MB/s ≈ 4,8 min. O vídeo domina o orçamento (3–4x o diário): para janelas longas reduza a taxa de vídeo ou use keyframes + diferença esparsa; o diário sozinho dá ~11 min.

## 6. Arquivos (em `C:/Users/edusc/AppData/Local/hermes/cache/scratch/fx-medicao2/`)
- `RELATORIO.md` (este), `instrument.py`, `build.py`, `static_sites.json` (todos os sítios com tipo), `game.dis` (disassembly do jogo).
- `wj/includes/bbinc.inc`, `wj/src/*.asm` (fontes instrumentadas), `wj/src/bb_rt.asm`, `wj/build_m{0,1,2}/BrickSmash.exe`.
- `h.py`, `meas.py`, `results_fps.jsonl`, `results_fps_menu_and_bad_game.jsonl` (rodadas "game" iniciais com `state_before=1` = entrada em jogo falhou; ignoradas), `meas*.log`.
- `val.py`, `val_result.json`; `micro2/bench.asm`, `micro2/main.c`, `micro2/bench_out.txt`.
- `cap/cap.c`, `capdrv.py`, `results_cap.jsonl`, `cap/*_sync.csv`, `cap/sample_pwfull.png` (jogo), `cap/sample_pwfull_menu.png`, `cap/sample_{pw,bitblt}.png` (pretas), `syncexp.py`, `sync_result_c.json`, `compress_result.json`.
- (Frames brutos `*.raw` apagados ao final: ~1 GB.)


---
Cópia no repositório: peças do spike em `docs/timeflow/spike2/` (instrumentação do diário, captura, sincronização, validação e uma amostra de captura). Os demais arquivos ficaram só na pasta de rascunho.
