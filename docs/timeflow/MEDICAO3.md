# Medição FX3a — macro do TimeFlow x86-64 sem registrador reservado

Máquina: Windows 11, AMD Ryzen 7 5700G (uso normal, há ruído). Toolchain do asmdbg: nasm 3.02,
mingw 16.2.0-r3. Fontes: `spike3/gen_bench.py` (gera `bench.asm`) e `spike3/main.c`.

## 1. Microbenchmark (256 operações por iteração, 300 mil iterações, melhor de 9, thread fixada)

O spike 2 reservava r13 (ponteiro do anel) e r14 (rascunho). A macro real não pode reservar
registradores. Variantes medidas, todas sem mexer nas flags (só `mov`/`lea`/`push`/`pop`):

| Variante | bloco (4 B), anel 1 MB | escrita (16 B), anel 1 MB | bloco, anel 64 MB | escrita, anel 64 MB |
|---|---|---|---|---|
| sem macro (base) | 0,130 ns | 0,131 ns | 0,131 ns | 0,130 ns |
| r13/r14 reservados (spike 2) | 0,542 | 0,782 | 0,599 | 1,728 |
| registradores salvos em globais | 2,060 | 2,117 | 2,057 | 2,283 |
| salvos em slots TLS do TEB (`mov [gs:0x14xx]`) | 2,004 | 2,119 | 1,986 | 2,294 |
| `push`/`pop` + ponteiro global | 1,971 | 1,966 | 1,961 | 2,176 |
| `push`/`pop` + ponteiro no TEB | 1,956 | 1,974 | 1,948 | 2,217 |

- Sem registrador reservado o custo sobe para ~2 ns por passagem (o ponteiro do anel é lido e
  gravado na memória a cada registro: a próxima macro depende da anterior). Ainda é pouco: no
  Brick Smash (~790 blocos e ~160 escritas por frame) dá ~2 µs por frame.
- Anel de 64 MB: com r13 reservado a escrita fica limitada pela banda de memória (1,7 ns); as
  variantes sem reserva quase não mudam.
- Fim do anel sem comparação (não pode mexer nas flags): página de guarda sem acesso depois de
  cada pedaço do anel + tratador de exceção vetorizado que move o registro cortado para o
  próximo pedaço. As rodadas acima já passam por ele (milhares de trocas de pedaço); 1 MB e
  64 MB dão o mesmo tempo, então o custo da troca não aparece.
- Escolha: **slots TLS do TEB** (60–63, tomados com TlsAlloc antes do código do programa). Mesmo
  custo das globais, mas cada thread tem o seu ponteiro, então outra thread que rode código do
  projeto escreve num buffer próprio descartado e nunca corrompe a gravação. `push`/`pop` foi
  descartado: escreve abaixo de rsp (quebra código que guarda dados lá, como funções-folha no
  estilo SysV).

## 2. Brick Smash (cópia em pasta de rascunho; o original não foi tocado)

Build de gravação (`asmdbg timeflow build`, marcador de frame em `src/window.asm:278`,
`.main_loop`): 2.122 instruções instrumentadas, 624 blocos, 221 escritas (as mesmas 159 diretas +
62 indiretas do spike 2), 13 na pilha (fora), 1 `rep stosb` (registro de preenchimento), 0 sem
cobertura.

| Medida | build normal (cmake-build-debug da cópia) | build de gravação |
|---|---|---|
| fps com o teto de 144, menu | — | 143,8 (contador de frames do anel, 5 s) |
| fps com o teto de 144, jogo | 143,7 / 143,7 | 143,7 / 143,4 (por delta_time); 143,6–143,8 pelo contador |
| fps sem teto, bola em movimento (média de delta_time, 5 s) | 3.367 / 3.984 | 3.644 / 3.108 |
| fps sem teto pelo contador de frames do anel | — | 3.787 / 3.538 |

Rodadas alternadas (normal, gravação, normal, gravação). A diferença entre as duas builds fica
dentro da variação entre rodadas da mesma build (±10%): o custo da gravação não aparece acima do
ruído.

Reconstrução (oráculo = ReadProcessMemory da memória gravável da imagem, 90.112 B, com o jogo
parado no marcador de frame):

- 10 pausas no jogo (estado 2, bola parada) e 6 pausas com a bola em movimento (y passou de
  486,8 a 41,1 e voltou a 70,4 entre pausas): `balls` (60 B) idêntico em 16/16.
- Diferenças: 129–134 bytes em todas as pausas, sempre nos mesmos nomes, todos escritos fora do
  código do projeto: `event` 36 B (SDL_PollEvent), `window` e `renderer` (saídas de
  SDL_CreateWindowAndRenderer), `scoreBuffer`/`HiScoreBuffer` (formatados fora do projeto),
  variáveis da CRT do mingw (`argc`, `argv`, `envp`, `path`, `__mingw*`, `the_secs`...) e
  `runtime` (o estado do próprio gravador). Nenhuma variável escrita pelo código do jogo diferiu.
- Anel de 256 MB que deu a volta (68 pedaços de 64 usados): leitura de 36,2 milhões de blocos,
  nenhum bloco desconhecido, nenhum salto de tick entre pedaços.
- Ler a gravação numa pausa leva 0,55–0,63 s com 2,4–2,7 milhões de blocos e cresce com a
  gravação (não otimizado).
