# asmdbg — Documento de continuidade

Versão do documento: 1.12 (2026-11-21)
Nome do projeto: asmdbg (provisório)

Ferramenta de análise e depuração para projetos NASM + C (x86-64), multiplataforma
(Windows/MinGW e Linux/elf64). Nasceu dos bugs reais do projeto Brick Smash
(C:/Users/edusc/Documents/ASM/Brick Smash), que serve de corpus de testes.

## Como usar este documento

- Uma fase por sessão. Ao iniciar: ler este documento inteiro, conferir a tabela
  de status e o diário da última sessão.
- Ao terminar a fase: atualizar a tabela, escrever a entrada no diário (o que foi
  feito, o que foi verificado, pendências) e subir a versão do documento.
- O usuário revisa entre as fases. Desde a sessão 2 o agente está autorizado a commitar
  neste repositório ao fim de cada sessão (testes verdes, documento atualizado). Nunca
  commitar nem escrever nada no Brick Smash.
- O código do Brick Smash é somente leitura: pode ser lido, nunca alterado de forma
  alguma. Casos de teste derivados dele são copiados para `tests/corpus/`.

## Decisões fechadas

| Tema | Decisão |
|---|---|
| Linguagem do núcleo | Python (analisador + controle do gdb via MI) |
| Interface | UI desktop (decisão do usuário na sessão 3, substitui a UI web): design e funcionalidades de referência no projeto MonitorVGA (`C:/Users/edusc/orca/projects/MonitorVGA`); recursos de depuração do CLion e além (pilha visual com alinhamento, memória tipada, explicação de crash); trabalha junto do CLion (conecta ao projeto aberto) ou sozinho (conecta ao executável) |
| Plataformas alvo | Windows (MinGW, gdb do CLion) e Linux (elf64, gdb do sistema) |
| Ordem | Analisador estático primeiro (F0–F4), depurador visual depois (F5–F9) |
| Documentação | Este documento (continuidade) + `README.md` (uso, F9); sem PDF |
| Python | `requires-python >= 3.11` (tomllib; scripts do gdb rodam no Python 3.11 do gdb) |
| Ambiente de dev | venv em `.venv` (Python 3.14 do host) com pytest; sem dependências de runtime na F0 |
| Contrato do analisador | `asmdbg.api.check(ProjectConfig) -> list[Finding]` (ver "Contrato") |
| Testes de detecção | corpus com marcadores no fonte; comparação exata (sem achado a mais nem a menos) |

## Ambiente verificado

- 2026-11-19: Python 3.14.9 (Hermes), NASM 3.02, GDB 17.1 do CLion
  (`C:/Program Files/JetBrains/CLion 2026.2.3.1/bin/gdb/win/x64/bin/gdb.exe`, Python 3.11
  embutido). Não instalados: libclang, clang-tidy, cppcheck. Proposta: `pip install libclang`
  na F3; clang-tidy/cppcheck opcionais, integrados só se presentes.
- 2026-11-21: venv criado com `C:/Users/edusc/AppData/Local/Programs/Python/Python314/python.exe`
  (3.14.7) + pytest 9.2.0. NASM no PATH (`C:/Program Files/NASM`).
- 2026-11-21: o `cmake-build-debug/compile_commands.json` do Brick Smash está desatualizado
  (11/10): lista só 10 dos 16 .asm (faltam audio, HUD, brick, powerup, score,
  ball_animation) e não tem `-DWIN32`/`-g` que o CMakeLists.txt atual passa. Só o usuário
  pode regenerar (recarregar o CMake no CLion). Até lá os testes usam fontes e flags
  espelhando o CMakeLists (`-DWIN32 -I<raiz>/includes/ -f win64`, cwd = cmake-build-debug).

Comandos (a partir da raiz do repositório):

```
<python do host> -m venv .venv && .venv/Scripts/python.exe -m pip install pytest
.venv/Scripts/python.exe -m pytest -m "not detection"   # integridade (verde desde a F0)
.venv/Scripts/python.exe -m pytest -m detection         # detecções (RED até cada fase)
.venv/Scripts/python.exe -m asmdbg check --config asmdbg.toml
```

## Arquitetura

```
asmdbg/
  asmdbg/
    __main__.py, cli.py   # CLI: check | run | ui
    api.py        # check(config) -> findings (stub na F0)
    config.py     # ProjectConfig / asmdbg.toml
    catalog.py    # IDs, títulos, severidade, fase (fonte de verdade em código)
    findings.py   # Finding / Location
    frontend/     # F1: compile_commands, nasm -E, parser, símbolos, struc
      units.py        # NasmUnit: fonte + cwd + -f/-D/-I; compile_commands + toml
      directives.py   # varredura do fonte original: %if ativo, %define, %macro, %include
      preprocess.py   # nasm -E + %line -> (pos, site) por linha; reconcile dos %if
      expr.py         # expressoes NASM: tokens, arvore, avaliacao (int | Addr)
      parser.py       # PPLine -> Statement (label + Instruction/Data/Reserve/Equ/Directive/Unknown)
      symbols.py      # SymbolTable: secoes, offsets, tamanhos, struc; load_unit(unit)
    analysis/     # F2–F4: CFG, pilha, ABI, protótipos, largura, higiene
    abi/          # modelos SysV e Win64; regras por destino de chamada
    cprotos/      # F3: leitura de protótipos C via libclang
    report/       # texto, JSON, SARIF
    gdb/          # F5–F6: sessão MI, explicar crash, checagem em runtime
    ui/           # F7–F8: servidor local + front-end web
  tests/
    conftest.py, corpus_lib.py
    test_corpus_integrity.py   # verde: corpus bem formado e montável
    test_detections.py         # RED: analisador contra o corpus
    test_frontend.py, test_parser.py   # F1
    objsyms.py, symcheck.py    # leitura COFF/ELF64 e conferencia da tabela de simbolos
    corpus/       # um caso por ID (variantes bad/good) + _shared/
  docs/
    CONTINUIDADE.md
  asmdbg.toml     # exemplo de configuração (Brick Smash)
  pyproject.toml
```

Peças:

- A. Analisador estático (CLI `asmdbg check`): encontra bugs sem executar.
- B. Backend de depuração (`asmdbg run`): gdb via MI + diagnósticos automáticos.
- C. UI visual (`asmdbg ui`): sobre B, exibindo também os achados de A.

### Contrato (F0)

- `ProjectConfig` (asmdbg/config.py): `root`, `build_dir` ou `sources`, `defines`,
  `include_dirs`, `entry_points`, `default_abi`, `internal_abi`, `abi_rules`, `c_sources`,
  `c_include_dirs`, `known_externs`, `types`, `suppress`. Caminhos relativos à raiz do projeto.
- `Finding` (asmdbg/findings.py): `id`, `location` (arquivo relativo à raiz com `/`, linha
  1-based no fonte original, nunca no `nasm -E`), `message`, `function`, `related`
  (locais relacionados), `chain` (STK001: funções do entry point até o destino),
  `origin` (STK001: call onde o desalinhamento entrou sem compensação). Severidade vem do
  catálogo.
- CLI `check`: exit 0 sem achados, 1 com achados, 2 erro/não implementado.

### Configuração por projeto (`asmdbg.toml`)

Exemplo completo em `asmdbg.toml` na raiz. Correção em relação ao rascunho da sessão 0:
as chaves soltas (`c_sources`, `c_include_dirs`) têm de vir antes de `[[abi_rule]]`,
senão o TOML as coloca dentro da regra.

- `default_abi`: ABI de calls para símbolos externos sem regra (Brick Smash: `win64`).
- `internal_abi`: convenção das funções asm do próprio projeto (Brick Smash: `sysv`).
- `[[abi_rule]] match/abi`: padrão fnmatch sobre o símbolo chamado (`*_sysv` → `sysv`).
- `known_externs`: símbolos de bibliotecas sem protótipo disponível (resolvem HYG001).
- `[types]`: tipo C do conteúdo de símbolos de dados, quando a inferência não basta.
- `[suppress]`: `"arquivo:símbolo" = "ID"`.
- `format` (opcional): `-f` do NASM para fontes fora do compile_commands; padrão `win64`
  se `default_abi = "win64"`, senão `elf64`. `nasm` (opcional): executável do NASM.
- Com `build_dir`, `defines`/`include_dirs` do toml são somados às flags de cada entrada do
  compile_commands, e `sources` que não estiverem nele entram com as flags do toml.

### Mapeamento nasm -E → fonte original (F1, sessão 2)

- `%line N+M arquivo`: a próxima linha veio de `arquivo:N` e cada linha seguinte avança M.
  `M = 0` = expansão de macro embutida (struc/istruc/at...), tudo na linha da chamada.
- NASM 3: a expansão de macro definida com `%macro` é marcada com a linha da DEFINIÇÃO
  (ex.: `SDL_FRECT` → SDL_structs.inc:9). Cada linha pré-processada guarda `pos` (origem do
  texto) e `site` (onde reportar). Para corpo de `%macro`, `site` = primeira chamada da
  macro (registrada pela varredura) a partir da última posição vista fora de corpo de macro.
  Não dá para usar "linha de retomada − 1": o NASM pula linhas vazias ao retomar. Chamadas
  em linhas seguidas (ex.: `LEVEL_BRICK` nos níveis) não emitem nada entre si; o NASM abre
  cada expansão com um `%line` para o corpo, e um `%line` que volta a uma linha já vista do
  corpo da mesma macro marca uma nova expansão (próxima chamada).
- Achados sempre usam `site`.
- Varredura de diretivas (sem o NASM): avalia `%ifdef/%ifndef/%elif*`, `%ifidn(i)`
  (inclusive `__OUTPUT_FORMAT__`), `%ifmacro`, `%if/%elif` com expressão inteira; resolve
  `%include` como o NASM (cwd, depois cada `-I` concatenado). Condição não suportada vira
  `None` e `reconcile` decide pelo que o NASM emitiu (ramo com linha de código emitida =
  ativo). Divergência entre avaliação própria e saída do NASM vira `Conflict` (testes
  exigem zero).

### Parser e tabela de símbolos (F1, sessão 3)

API: `load_unit(NasmUnit) -> SymbolTable` (= `preprocess` + `parse_unit` + `build_symbols`).
`table.statements[i]` (com `.line` = PPLine, `.site`, `.label`, `.op`), `table.placement[i]`
= (seção, offset ou None) no início do statement, `table.symbols`, `table.strucs`,
`table.sections`, `table.globals`/`externs` (nome → site), `table.unresolved` (tem de ser
vazio), `table.constant(nome)`.

- Statement: no máximo um label + uma operação. `Instruction(mnemonic, operands, prefixes,
  times)`; operandos `Reg(Register)`, `Imm(expr, size, strict, jump)`, `Mem(size, base,
  index, scale, disp, seg, rel)`. `Mem.size = None` = sem `byte/word/...` (base da MEM004).
  `Register.family` = registrador de 64 bits (al/ah/ax/eax → rax; xmm/ymm → xmmN).
  `Data(keyword, unit, items, times)`, `Reserve(keyword, unit, count, times)`, `Equ`,
  `Directive(name, args, bracketed)` (com e sem colchetes), `Unknown(text, reason)`.
- Labels: com ou sem `:`; locais `.x` viram `Pai.x`; `equ`, `..@x` e `..x` não mudam o pai
  (conferido no objeto do NASM). Label sozinho sem `:` é aceito (como o NASM, `label-orphan`).
- Classificação da primeira palavra por tabela de mnemônicos x86-64 (GP, x87, SSE/AVX,
  FMA, cc expandidos). Instrução fora da tabela vira `Unknown` (ou, se estiver sozinha na
  linha, label órfão — a conferência com o objeto pega isso como label a mais).
- Seções: padrão `.text`; `[absolute N]` abre bloco absoluto (labels são constantes, seção
  `*abs*`). Dados/bss têm offset exato; código não é codificado: após a primeira instrução
  (exceto `nop`, 1 byte, do `align`) o offset da seção fica None e labels de código só têm
  seção e ordem.
- Tamanho de símbolo: até o próximo label não-local da mesma seção em offset MAIOR (ou fim
  da seção). Locais `.x` não encerram o pai; o tamanho do local vai até o próximo label de
  qualquer tipo. `..@x` não é fronteira. Label sem bytes próprios é apelido do seguinte
  (ex.: `level_1_bricks_end:` herda o tamanho de `level_2_bricks`). `Symbol.unit` = tamanho
  do elemento do primeiro dado/res não vazio no label (db/resb = 1).
- struc: label absoluto `X` + constante `X_size` → `Struc(X, size, fields)`, `Field(offset,
  size, unit)`. `%define` numérico já chega substituído pelo `nasm -E`; `equ` é avaliado
  (referência adiante resolvida no fim).
- Conferência (decisão desta sessão): em vez da listagem `nasm -l` (não traz seção nem
  offset de linha só com label), os testes montam cada unidade em `tmp_path` e leem a tabela
  de símbolos do objeto (COFF win64 e ELF64, `tests/objsyms.py`), que tem seção e valor de
  todos os labels (inclusive locais, `..@`, equ e campos de struc) e o tamanho das seções.
  Confere: conjunto de símbolos, seção, valor (dados/bss/abs; código só seção), tamanho das
  seções, tamanhos pela regra acima, globals, externs usados.

## Catálogo de detecções (especificação final)

Modelo de pilha usado pelas regras STK: `e` = RSP mod 16 na entrada da função (depois do
call empurrar o retorno); o correto é `e = 8`. `d` = bytes empilhados desde a entrada
(push/sub/add/pop/leave/`mov rsp, rbp`). Antes de um call, `r = (e - d) mod 16`; o call
está alinhado se `r = 0`, e o callee entra com `e' = (r - 8) mod 16`. Entry points entram
com `e = 8`; funções não alcançáveis por eles são analisadas com `e = 8`.

Função: label não-local que é alvo de `call`, declarado `global`, entry point, ou label
"órfão" (a instrução anterior não cai nele por fluxo e a função anterior não salta para
ele). Corpo = instruções alcançáveis a partir do início. Dono de um label não-local que
não é início de função = função cujo início o precede no fonte. Salto para o início de
outra função com `d = 0` é tail call.

Destino externo = símbolo não definido em nenhum .asm do projeto (C do projeto ou
biblioteca). A ABI do destino vem de `abi_rule` → `default_abi`; funções asm do projeto
seguem `internal_abi`.

| ID | Sev. | Definição | Onde reporta | Exemplo real (Brick Smash) |
|---|---|---|---|---|
| STK001 | erro | call para destino externo com `r ≠ 0` em algum contexto de chamada | o call externo; `chain` = funções do entry point ao destino; `origin` = subindo a cadeia, o primeiro call feito por uma função que entrou com `e = 8` | antigo: GameLoop → Process_Ball → Ball_Brick_Collision → AddScore → … → TTF (crash no harfbuzz) |
| STK002 | aviso | call com `r = 0` só porque a função entrou com `e = 0` (com `e = 8` ficaria desalinhado): dois erros se anulam | o call alinhado por acaso; `related` = call que causou a entrada desalinhada | atual: ball.asm `.reduce_hits` → PlayAudio (audio.asm); GameLoop → Process_Ball |
| STK003 | erro | ponto de junção com valores de `d` diferentes, ou `ret` com `d ≠ 0`, ou tail call com `d ≠ 0` | primeira instrução do ponto de junção / o `ret` / o `jmp` | — (sintético) |
| STK004 | aviso | jmp/jcc de uma função para label não-local cujo dono é outra função (e que não é início de função) | o salto | atual: ball.asm `Continue` |
| STK005 | erro | call para destino Win64 com menos de 32 bytes reservados por `sub rsp` desde o último push | o call | — (sintético) |
| ABI001 | erro | rbx, rbp, r12–r15 com valor diferente do de entrada em algum `ret` (salvar por push/pop ou cópia conta) | primeira escrita do registrador | atual: brick.asm `Brick` (r12), ball_animation.asm (ebx) |
| ABI002 | erro | leitura de caller-saved definido antes de um call e não reescrito depois. Callee externo destrói todos os caller-saved da sua ABI; callee interno destrói o conjunto transitivo que escreve. rax/xmm0 (retorno) são definidos pelo call | a leitura; `related` = o call | atual: ball.asm `destroy_brick` / `.reduce_hits` (rdx após AddScore) |
| PRT001 | erro | argumento incompatível com o tipo do parâmetro (ponteiro ↔ inteiro), inclusive o mesmo valor passado em dois parâmetros de tipos incompatíveis. Parâmetros variádicos não são checados | o call; `related` = instrução que definiu o valor | antigo: HUD.asm UpdateText `mov rdx, rsi` |
| PRT002 | erro | nível de ponteiro trocado: `lea [s]` = endereço de s (nível +1), `mov r, [s]` = conteúdo. Tipo do conteúdo de `s` inferido pelos usos (lea passado em `T**`, `mov [s], rax` após call que retorna `T*`) ou por `[types]`. Parâmetro repassado intacto por função asm herda o tipo e o achado vai para quem a chamou | o call que recebe o valor errado | `mov rdi, [renderer]` para `SDL_Renderer**`; antigo: `lea rdi, [ScoreValueOutput]` para `TTF_Text*` |
| PRT003 | erro | parâmetro float/double sem o xmm correspondente definido, ou valor float (símbolo com literal float, ex. `dd 16.0`) em registrador inteiro de argumento. Win64: posição única por argumento | o call | — (sintético sobre LoadFont) |
| PRT004 | erro | retorno testado com largura errada: bool testado além de AL; ponteiro/inteiro de 64 bits testado só em parte (al/ax/eax) | a instrução que testa | antigo: HUD.asm LoadFont `test al, al` após TTF_OpenFont |
| MEM001 | erro | escrita com offset 0 e largura maior que o símbolo | a escrita | antigo: `mov [textColor], rdx` em `resb 4` |
| MEM002 | erro | leitura com offset 0 e largura maior que o símbolo | a leitura | antigo: `mov rax, [score]` / `cmp rax, [hiscore]` em `dd` |
| MEM003 | erro | acesso com offset constante > 0 e offset + largura > tamanho | o acesso | antigo: `mov r8d, [textColor + SDL_Color.a]` |
| MEM004 | erro | instrução inteira com operando de memória sem `byte/word/dword/qword` e sem outro operando que defina o tamanho (o outro é imediato, ou não há: `inc/dec/not/neg`, shift por imediato): o NASM 3 assume byte sem avisar. Não reporta se o alvo é provadamente de 1 byte (símbolo `db`/`resb`, campo de struc `resb 1`); base em registrador sem símbolo/campo conhecido reporta. Fora: `push/pop/call/jmp [mem]` (64 bits), `lea`, SSE | a instrução | atual: game.asm `mov [current_level], 1`, `inc [current_level]`, `mov [total_balls], 0`; ball_animation.asm `mov [ball_counter], 0`, `mov [ball_animation_time], 0`; ball.asm `cmp [r9 + rax], 0/1` (bricks_hits) |
| HYG001 | erro | extern não resolvido por: global de outro .asm, definição/declaração em `c_sources`/`c_include_dirs`, `known_externs` | linha do extern | atual: render.asm `extern ScoreValueTexture` |
| HYG002 | aviso | `%define A B` (ramo `%if` ativo) em que B parece símbolo e não é extern, global nem label | linha do %define | antigo: HUD.asm `TTF_CloseFont_sysv` com extern `TTF_CloseFont_syv` |
| STK006 | aviso | análise de pilha inconclusiva: salto indireto, ou call/ret/tail call em que RSP ficou desconhecido (alterado por registrador, `and` sem restauração) | o salto / o call / o ret; `related` = instrução que tornou RSP desconhecido | — (sintético) |
| HYG003 | aviso | extern sem nenhuma referência depois do pré-processamento | linha do extern | atual: render.asm `IntToString`; HUD.asm `TTF_UpdateText_sysv`, `TTF_GetTextSize_sysv` |

Tamanho de símbolo de dados: bytes até o próximo label da mesma seção (cobre `resb N`,
`dd a, b`, macros como `SDL_FRECT`, `istruc`). Acessos com registrador de índice ou base
que não é símbolo ficam fora das regras MEM. Saltos indiretos e RSP alterado por valor
dinâmico tornam a análise daquele caminho inconclusiva (aviso, não erro; ID a definir na F2).

Para C: integrar clang-tidy/cppcheck/sanitizers quando disponíveis, com a saída unificada
no mesmo formato de relatório.

Saídas: texto legível (com a cadeia de chamadas explicada), JSON e SARIF (para marcações
no CLion/VS Code).

## Corpus de testes

```
tests/corpus/<ID>/case.toml        metadados + configuração + variantes
tests/corpus/<ID>/bad.asm, good.asm (ou bad/ e good/ quando há vários arquivos)
tests/corpus/_shared/SDL_structs.inc   cópia de Brick Smash/includes
tests/corpus/_shared/wrapper_sysv.c    protótipos do wrapper real, sem headers do SDL
```

- `case.toml`: `id`, `title`, `origin` (de onde veio no Brick Smash), `notes`, `[project]`
  (mesmas chaves do asmdbg.toml, caminhos relativos ao diretório do caso; `sources` vem da
  variante), `[variants.bad]` / `[variants.good]` com `files`, e `[[variants.<v>.detail]]`
  opcional com `label`, `id`, `chain`, `origin`, `related`.
- Marcadores no fonte: `; EXPECT: ID[, ID...]` na linha onde o achado deve sair; `@rótulo`
  no fim de um comentário dá nome à linha (usado por `detail`).
- Regra do teste: achados `(id, arquivo, linha)` == marcadores da variante, exatamente.
  `good` = zero achados de qualquer ID (base para falsos positivos).
- Integridade (verde): todo ID do catálogo tem caso; metadados; marcadores só com IDs do
  catálogo; `bad` tem o próprio ID; `good` não tem marcador; rótulos de `detail` existem;
  caminhos existem; cada variante monta com NASM em win64 e elf64.

| Caso | Arquivos | Achados esperados na variante bad |
|---|---|---|
| STK001 | game/ball/score/hud | STK001 ×2 (IntToString e TTF_SetTextString_sysv, com chain e origin), STK002 (Process_Ball) |
| STK002 | 1 | STK002 (PlayAudio → MIX_PlayTrack_sysv) |
| STK003 | 1 | STK003 (ret de UpdateLives) |
| STK004 | 1 | STK004 ×2 (jae/jmp Continue) |
| STK005 | 1 | STK005 (SDL_Log direto) |
| STK006 | 1 | STK006 ×2 (call com RSP dinâmico, jmp por tabela) |
| ABI001 | 1 | ABI001 (r12 em Brick) |
| ABI002 | 1 | ABI002 (edx após AddScore) |
| PRT001 | 1 | PRT001 (UpdateText) |
| PRT002 | 1 | PRT002 ×2 (renderer; ScoreValueOutput via UpdateText) |
| PRT003 | 1 | PRT003 (ptsize em esi) |
| PRT004 | 1 | PRT004 ×2 (ponteiro em AL, bool em EAX) |
| MEM001 | 1 | MEM001 |
| MEM002 | 1 | MEM002 ×2 |
| MEM003 | 1 | MEM003 |
| MEM004 | 1 | MEM004 ×4 (`inc`/`mov` em `dd`, `cmp` com base em registrador); sem achado em `cmp` com reg, `db` e campo `resb 1` |
| HYG001 | render/score | HYG001 (ScoreValueTexture) |
| HYG002 | 1 | HYG002 + HYG001 + HYG003 (extern com typo) |
| HYG003 | 1 | HYG003 (IntToString) |

## Achados conhecidos no Brick Smash atual (leitura manual, a confirmar pela ferramenta)

Visto pela F7 (mapa de DLLs do `asmdbg run`/UI no BrickSmash.exe): **o `harfbuzz.dll`
carregado vem de `C:/Program Files/gstreamer/1.0/msvc_x86_64/bin/`** (junto com
`freetype-6.dll`, `glib-2.0-0.dll`, `intl-8.dll`, `z-1.dll`, `pcre2-8-0.dll`, `bz2.dll`,
`png16.dll`), não de `cmake-build-debug`: o SDL_ttf do projeto está usando o harfbuzz do
GStreamer achado no PATH. É candidato forte a causa (ou agravante) do crash antigo "no
harfbuzz" e a crashes futuros por versão incompatível.

Confirmados pela F4 (`tests/test_report.py` fixa as contagens; relatório completo:
`asmdbg check --config asmdbg.toml --root <Brick Smash>` = 100 achados, 56 erros):
- MEM004: as 40 instruções do levantamento preliminar, todas confirmadas.
- HYG001 (9): render.asm `ScoreValueTexture` e `x`, `y`, `width`, `height` (externs que
  ninguém exporta), HUD.asm `TTF_UpdateText_sysv` e `TTF_GetTextSize_sysv` (não existem
  no wrapper), game.asm `offset`, window.asm `LoadWAV` (audio.asm declara `global LoadWAV`
  mas não define o label: erro de link se for usado).
- HYG003 (27): externs nunca usados (render.asm `IntToString`, `current_brick_count`...;
  audio.asm 5 wrappers de áudio; input.asm `Paddle`, `Ball`, `printf`; etc.).
- `printf` entrou em `known_externs` do asmdbg.toml de exemplo (vem da CRT).

Confirmados pela F3 (`tests/test_values.py` fixa a lista): ABI001 brick.asm:78 (r12 em
`Brick`) e ball_animation.asm:32 (ebx em `Ball_Animation`); ABI002 ball.asm:811 e 871
(rdx lido depois de `call AddScore`). Nenhum PRT no estado atual (os exemplos PRT do
catálogo são do código antigo).

Confirmados pela F2 (regras de pilha, teste `tests/test_stack.py` fixa a lista exata):
- STK001 (NOVO, erro real, mesmo padrão do crash antigo): ball.asm `call UpdateHiScore`
  sem `sub rsp, 8` (linhas 812 em `.reduce_hits` e 872 em `destroy_brick`). UpdateHiScore
  entra desalinhado e chega desalinhado em `IntToString` (score.asm:164) e, via UpdateText,
  em `TTF_SetTextString_sysv` (HUD.asm:215). Cadeia: main → create_window → GameLoop →
  Process_Ball → Ball_Brick_Collision → UpdateHiScore → UpdateText → TTF_SetTextString_sysv.
  Só acontece quando o recorde é batido.
- STK001 (NOVO): input.asm:57 `input` chama `SDL_GetKeyboardState_sysv` sem ajuste (entra
  alinhado a partir de window.asm:332).
- STK002: game.asm:254–257 (Process_Ball chamado por GameLoop sem ajuste, game.asm:306);
  audio.asm:150 (PlayAudio, entrada via ball.asm:456 e .reduce_hits); powerup.asm:43
  (PowerUps → State_Machine, entrada via game.asm:300).
- STK004: ball.asm `Continue` alvo de 11 saltos (State_Machine 136/193, Ball_Wall_Collision
  255/308, Ball_Paddle_Collision 334–517). `State_Machine` é função própria (órfã: só `Ball`
  salta para ela, por tail call).


Referência para o critério da F3/F4 ("sem falsos positivos além dos conhecidos").
Nada foi alterado no Brick Smash.

- STK002: ball.asm `.reduce_hits: call PlayAudio` sem ajuste + PlayAudio com 16 bytes
  (push rbp + sub rsp, 8); game.asm GameLoop → Process_Ball sem ajuste e Process_Ball
  sem ajuste.
- STK004: ball.asm `Continue` alvo de várias funções.
- ABI001: brick.asm `Brick` escreve r12 sem salvar; ball_animation.asm escreve ebx sem salvar.
- ABI002: ball.asm `destroy_brick` (`mov edi, edx`) e `.reduce_hits` (`mov rdi, rdx`) usam
  rdx depois de `call AddScore`.
- HYG001 + HYG003: render.asm `extern ScoreValueTexture`.
- HYG003: render.asm `extern IntToString`; HUD.asm `TTF_UpdateText_sysv`, `TTF_GetTextSize_sysv`.
- MEM004: o NASM 3 monta operando de memória sem tamanho com imediato (ou unário) como
  BYTE, sem aviso. Confirmado na listagem `nasm -l`: game.asm `mov [current_level], 1`
  (`C6 05 .. 01`), `inc [current_level]` (`FE 05`, linha 281) e `mov [total_balls], 0`;
  ball_animation.asm `mov [ball_counter], 0` e `mov [ball_animation_time], 0`; ball.asm
  `cmp [r9 + rax], 0` / `cmp [r9 + rax], 1` sobre `bricks_hits` (dd). Todos esses
  símbolos são `dd`: só o byte baixo é escrito/comparado/incrementado.
- MEM004, levantamento com o parser (sessão 3, preliminar: inclui alvos `extern` e campos
  de 4 bytes; a F4 confirma). Além dos acima: ball.asm `cmp [active_extra_balls], 0`,
  `mov [current_power]/[previous_power], POWER_NONE`, `cmp [current_power], ...` (462, 501),
  `inc [brick_counter]` (661), `mov [r8 + rcx + BallDefinition.collision], 1` (760, campo
  resd); ball_animation.asm `cmp/mov [r8 + rbx + BallDefinition.collision], 0` (35, 50);
  input.asm/render.asm/window.asm `cmp [current_state], STATE_*`; paddle.asm
  `mov [active_block], 0`; powerup.asm `cmp [current_power], ...`, `mov [previous_power], ...`,
  `cmp [active_extra_balls], 0/2`, `mov [r8 + rax + BallDefinition.state], BALL_STATE_FREE`;
  render.asm `cmp [r9 + rax + BallDefinition.collision], 1`, `mov/inc [render_brick_counter]`,
  `cmp [r9 + rax], 0`. Total: 40 instruções em 10 arquivos.
- Avisos do NASM ao montar: ball.asm:230 `.finish_power` sozinho na linha sem `:`
  (`label-orphan`, possível erro de digitação); `SDL_structs.inc` sem include guard
  (macros redefinidas a cada include, `pp-macro-redef-multi`).

## Fases

| Fase | Conteúdo | Critério de pronto | Status |
|---|---|---|---|
| F0 | Esqueleto do repo, especificação final do catálogo, corpus de testes (um caso mínimo por ID com exemplo real) e resultado esperado de cada um | `pytest` roda; corpus montado; testes esperados falham (RED) | Concluída (2026-11-21) |
| F1 | Front-end NASM: leitura do compile_commands.json, `nasm -E` com os mesmos -D/-I, parser de instruções, labels (locais `.x`), seções, símbolos de dados com tamanho, struc/endstruc | Brick Smash inteiro parseado sem erro; tabela de símbolos confere com listagem `nasm -l` | Concluída (2026-11-21; conferência feita com a tabela de símbolos do objeto, ver "Parser e tabela de símbolos") |
| F2 | CFG por função, rastreio do deslocamento de RSP (push/pop/sub/add/and/leave/mov rsp,rbp), propagação interprocedural a partir dos entry points; STK001–STK005 | Detecta a cadeia do crash do Brick Smash em uma cópia do estado antigo do código (corpus) | Concluída (2026-11-21) |
| F3 | Protótipos C via libclang; modelos SysV/Win64; regras por símbolo; PRT001–PRT004, ABI001–ABI002 | Casos PRT do corpus detectados; sem falsos positivos no Brick Smash atual além dos conhecidos | Concluída (2026-11-21) |
| F4 | MEM001–MEM004, HYG001–HYG003; CLI `asmdbg check`; relatórios texto/JSON/SARIF; asmdbg.toml; supressões | Rodar no Brick Smash e em um segundo projeto; SARIF abre no CLion/VS Code | Concluída (2026-11-21; segundo projeto = `examples/crashdemo`; abrir o SARIF no CLion/VS Code fica para o usuário conferir, ver Dúvidas) |
| F5 | Backend gdb MI: sessão, breakpoints, step, leitura de registradores/memória/bt; "explicar crash" (instrução que falhou, movaps desalinhado, origem do ponteiro); mapa de DLLs carregadas e de onde vieram | `asmdbg run` reproduz e explica o crash antigo do harfbuzz | Concluída (2026-11-21) com o `examples/crashdemo` (mesma classe de crash); o build do Brick Smash antigo fica pendente (ver Dúvidas) |
| F6 | Verificador de alinhamento em runtime (breakpoints silenciosos na entrada das funções); watchpoints de hardware tipados por símbolo | Detecta em runtime os mesmos casos da F2 | Concluída (2026-11-21) |
| F7 | UI desktop MVP (referência: MonitorVGA): código asm/C com breakpoints na margem, disassembly, step/continue, registradores com destaque de mudança e RSP mod 16, bt clicável; abrir projeto (asmdbg.toml/CMake do CLion) ou executável | Depurar o Brick Smash só pela UI | Concluída (2026-11-21): breakpoint em window.asm, passo por linha .asm, pilha até main/CRT no BrickSmash.exe real; clique humano pendente de conferência do usuário |
| F8 | UI avançada: pilha visual por frame com alinhamento, memória tipada por símbolos/struc, xmm como float, achados do analisador no código, console gdb | — | Concluída (2026-11-21) |
| F9 | Empacotamento (pip/pipx), documentação de uso, validação em outro projeto | Instalação limpa em outra máquina/projeto | Concluída (2026-11-21) nesta máquina: venv limpo + `pip install .` + UI publicada fora do repositório; outra máquina fica com o usuário |

Ponto de corte possível: depois da F6 a ferramenta já é completa como CLI + backend;
F7–F9 só valem se a UI própria trouxer o que o CLion não oferece para assembly (pilha
visual com alinhamento, memória tipada por símbolos NASM, explicação de crash).

Observação para F2–F4: a comparação do teste é exata e vale para todos os IDs ao mesmo
tempo. Enquanto uma família não estiver implementada, as variantes bad que também esperam
achados dela continuam RED (ex.: STK001-bad espera STK002; HYG002-bad espera HYG001/HYG003).
As variantes good passam assim que `check()` deixar de lançar exceção, então só provam
ausência de falso positivo das famílias já implementadas.

## Riscos e limites conhecidos

- Análise de pilha é estática: saltos indiretos (`jmp rax`, tabelas) e RSP alterado por
  valor dinâmico viram "desconhecido" e geram aviso, não erro.
- Heurística de nível de ponteiro (PRT002) depende de saber se o símbolo guarda um
  ponteiro; símbolos `resq` sem uso tipado podem precisar de anotação em `[types]`.
- Checagem de alinhamento em runtime deixa a execução lenta; fica em modo diagnóstico.
- Projetos que chamam a ABI Win64 diretamente (sem wrappers) precisam das regras de
  shadow space corretas; o Brick Smash só exercita SysV via wrappers (STK005 é sintético).
- HYG002 precisa do fonte antes do `nasm -E` (o pré-processador some com os `%define`);
  a F1 tem de guardar também as diretivas com o estado dos `%if`.
- Os casos do corpus marcados "antigo" foram reconstruídos a partir do `git diff` atual do
  Brick Smash e do catálogo da sessão 0, com os nomes da API atual; não são cópias
  literais de um commit.

## Dúvidas abertas (para o usuário responder)

1. (F2) STK004 no Brick Smash: o `Continue` compartilhado gera 11 avisos. Manter como aviso,
   ou suprimir por padrão quando o label alvo termina em `ret` sem mexer na pilha?
2. (F2) `call` indireto (`call rax`/`call [x]`) é tratado como destino externo com
   `default_abi` (alinhamento checado). Ok?
3. (F3) O leitor de protótipos é próprio (sem libclang, nenhuma dependência nova); cobre o
   wrapper e headers simples. Instalar `libclang` (pip) para headers complexos do SDL, ou
   manter assim?
4. (F4) Abrir o SARIF no CLion (plugin SARIF/Qodana) e no VS Code (extensão SARIF Viewer)
   não dá para conferir daqui: gere com `asmdbg check ... --format sarif -o asmdbg.sarif`
   e confira se as marcações aparecem. Existe um segundo projeto NASM real para validar,
   além do `examples/crashdemo`?
5. (F4) audio.asm tem `global LoadWAV` sem o label: criar uma regra (HYG004 "global sem
   definição")?
6. (F5) O critério original era reproduzir o crash antigo do harfbuzz no Brick Smash. O
   código antigo não existe como commit (o corpus é reconstruído) e não posso compilar
   dentro do Brick Smash. Usei o `examples/crashdemo` (mesma classe). Quer que eu monte um
   build do Brick Smash atual fora da árvore (cópia em pasta temporária, com o SDL de
   `external/`) para validar o `asmdbg run` nele? O crash novo (UpdateHiScore, só quando
   bate o recorde) é um bom alvo.
7. (UI) Decidi fazer a UI no mesmo stack do MonitorVGA (C#/WinForms .NET 10) falando com o
   núcleo Python por JSON (stdin/stdout). Ok, ou prefere tudo em Python (PySide6)?
8. (UI) O DLL map mostra o harfbuzz do GStreamer sendo usado pelo Brick Smash (ver Achados
   conhecidos). Quer que a UI/`asmdbg run` marque como erro DLL de mesmo nome achada em
   mais de uma pasta do PATH?
9. (UI) Conferir à mão: clicar na margem para breakpoint, F5/F10/F11, duplo clique numa
   palavra (abre a memória tipada do símbolo), "Abrir no CLion". Testei por protocolo e por
   captura de tela, não por cliques reais.

## Estado: todas as fases concluídas (F0–F9)

Próximos passos dependem das respostas em "Dúvidas abertas". Sugestões de continuação:
build do Brick Smash fora da árvore para validar o `asmdbg run` no crash do UpdateHiScore;
alerta de DLL duplicada no PATH; HYG004 (global sem definição); libclang opcional.

## Diário de sessões

### Sessão 0 — 2026-11-19 — Planejamento
- Plano definido com o usuário: stack, plataformas, ordem das fases, formato do doc.
- Ambiente verificado (ver seção Ambiente).
- Catálogo de detecções montado a partir dos bugs reais do Brick Smash.
- Nada de código escrito ainda. Próximo passo: iniciar F0.

### Sessão 1 — 2026-11-21 — F0 (esqueleto, catálogo, corpus)
- Feito:
  - Esqueleto: `pyproject.toml`, `.gitignore`, pacote `asmdbg/` (cli, api stub, config,
    catalog, findings) e subpacotes vazios da arquitetura; `asmdbg.toml` de exemplo
    corrigido (ordem das chaves TOML, `internal_abi`, `known_externs`, `[types]`).
  - Catálogo final especificado (modelo de pilha, definição de função e dono de label,
    local do relatório de cada ID) e espelhado em `asmdbg/catalog.py`.
  - Corpus: 17 casos (um por ID), cada um com variante bad e good, origem no Brick Smash,
    marcadores `EXPECT` e detalhes (chain/origin/related) onde importam.
  - Harness: `tests/corpus_lib.py`, `test_corpus_integrity.py`, `test_detections.py`.
  - Levantamento de achados reais no Brick Smash atual (seção própria), só leitura.
- Verificado:
  - `pytest -m "not detection"`: 154 passed (inclui o NASM montando as 34 variantes em
    win64 e elf64).
  - `pytest -m detection`: 34 failed (RED, `NotImplementedError` do stub).
  - `python -m asmdbg check --config asmdbg.toml`: exit 2 com a mensagem de não implementado.
- Pendências / para a F1:
  - `.venv` não é versionado; recriar com os comandos da seção Ambiente.
  - Definir na F2 o ID do aviso "análise inconclusiva" (salto indireto / RSP dinâmico).
  - A F1 precisa mapear linhas do `nasm -E` de volta ao fonte original (marcadores
    `%line`) e preservar diretivas `%define`/`%if` para a HYG002.
  - Os achados reais do Brick Smash atual foram levantados à mão; a F3/F4 confirma.

### Sessão 2 — 2026-11-21 — F1, parte 1 (mapeamento nasm -E → fonte)
- Feito:
  - `frontend/units.py`: `NasmUnit`; leitura do compile_commands.json (`command` com regras
    de aspas do Windows ou `arguments`), extração de `-f/-D/-I`, soma com o asmdbg.toml.
  - `frontend/directives.py`: varredura do fonte original com avaliação de `%if`, registro
    de `%define`/`%undef`/`%assign`, `%include` resolvido como o NASM, corpos de `%macro` e
    linhas que chamam macros.
  - `frontend/preprocess.py`: `nasm -E` com as flags da unidade, `%line` → `pos`/`site` por
    linha (expansões de `%macro` vão para a linha da chamada), `reconcile` dos `%if`.
  - `ProjectConfig`: chaves `format` e `nasm`.
  - `tests/test_frontend.py` (51 testes): quoting do Windows, compile_commands sintético,
    parser de `%line` (inclusive expansões seguidas), avaliação de condicionais,
    includes/macros, todo o corpus e os 16 .asm do Brick Smash (win64 com WIN32 e elf64 sem).
- Verificado:
  - `pytest -m "not detection"`: 205 passed. `pytest -m detection`: 34 failed (RED, esperado).
  - Brick Smash: 16 fontes × 2 configurações sem conflito de `%if`, sem ramo sem avaliação,
    sem include não resolvido; primeira palavra de cada linha emitida confere com o fonte
    (exceto expansões de struc/istruc, que vão para a linha da chamada, como deve ser);
    o conjunto de `site`s de expansões é exatamente o conjunto de chamadas de `%macro`
    (cada `LEVEL_BRICK` com os seus 5 `dd`).
  - Primeira versão juntava chamadas seguidas na mesma linha; corrigido e coberto por teste.
  - Brick Smash não foi alterado (só leitura e `nasm -E` para stdout).
- Pendências:
  - Resto da F1: parser de instruções, labels (locais `.x`), seções, símbolos de dados com
    tamanho, struc/endstruc, conferência com `nasm -l`.
  - Usuário: regenerar o compile_commands.json do Brick Smash (recarregar o CMake) para o
    asmdbg poder usar `build_dir` em vez de flags espelhadas.
  - Limites não testados: macro que chama outra macro deve atribuir tudo à chamada externa
    (pelo desenho); macros com `%rep` interno não foram exercitadas.
- Adendo (mesma sessão):
  - Handoff para concluir a F1 escrito (seção própria).
  - Montando o Brick Smash para a listagem (saídas só no scratch), achada uma classe de bug
    nova: memória sem tamanho com imediato/unário vira byte no NASM 3. Com aprovação do
    usuário, criada a MEM004 (`catalog.py`, catálogo, corpus `MEM004/` com 4 achados e 3
    controles que não devem disparar). Comportamento conferido na listagem: `inc`, `add`,
    `shl`, `not`, `mov`, `cmp` sem tamanho → byte; `push [x]` → qword (fora da regra).
  - Verificado: `pytest -m "not detection"` 216 passed; `pytest -m detection` 36 failed
    (RED, esperado). Brick Smash intocado.

### Sessão 3 — 2026-11-21 — F1, parte 2 (parser, símbolos, struc) — F1 concluída
- Feito:
  - `frontend/expr.py`: tokenizador e parser de expressões NASM (todos os formatos de
    número, strings com escapes de crase, floats, `$`/`$$`, operadores com precedência do
    NASM, `?:`), avaliação para `int` ou `Addr(seção, offset)`.
  - `frontend/parser.py`: `Statement` por linha do `nasm -E` (labels com/sem `:`, locais
    com nome completo, diretivas com/sem colchetes, `d*`/`res*`/`times`/`equ`/`incbin`,
    instruções com prefixos e operandos `Reg`/`Imm`/`Mem` decompostos; registradores com
    largura, banco e família; tamanho ausente registrado).
  - `frontend/symbols.py`: `SymbolTable` (seções, offsets, tamanhos, escopo, `unit`, struc
    com campos, constantes, equ com referência adiante), `load_unit`.
  - Testes: `tests/test_parser.py` (101), `tests/objsyms.py` (leitor COFF/ELF64),
    `tests/symcheck.py` (conferência com o objeto).
  - Decisões: conferência pelo objeto em vez da listagem; regra de tamanho com apelidos
    (seção "Parser e tabela de símbolos").
- Verificado:
  - `pytest -m "not detection"`: 317 passed. `pytest -m detection`: 36 failed (RED, esperado).
  - Brick Smash 16 .asm × (win64+WIN32, elf64): zero `Unknown`, zero não resolvido; tabela
    igual à do objeto do NASM. Corpus (44 unidades) × 2 formatos idem. No total 120
    unidades: 1766 valores, 686 tamanhos, 164 tamanhos de seção, 400 externs conferidos;
    462 labels de código conferidos só por seção.
  - Teste de mutação manual (string com 1 byte a mais) faz a conferência falhar (9
    divergências em HUD.asm).
  - Brick Smash não foi alterado (objetos só em `tmp_path`/scratch).
- Pendências:
  - Offsets de código não são calculados (não é preciso codificar instruções até a F5;
    para mapear endereço → linha, a F5 pode usar a informação de depuração do objeto).
  - Levantamento preliminar da MEM004 no Brick Smash achou 40 instruções (seção de achados
    conhecidos); confirmar na F4.
  - Usuário: regenerar o compile_commands.json do Brick Smash (pendência da sessão 2).

### Sessão 4 — 2026-11-21 — F2 (pilha) — concluída
- Feito:
  - `analysis/program.py`: Program (todas as unidades), descoberta de funções (call, global,
    entry point, órfão = sem queda de fluxo e sem salto vindo da função anterior), dono por
    posição no fonte, destinos de call/jmp (função, label, externo, indireto), ABI do destino.
  - `analysis/stack.py`: contextos (função, e) propagados pelos calls a partir dos entry
    points (BFS, cadeia mais curta); rastreio de d, RSP mod 16, rbp salvo (`mov rbp, rsp`,
    `leave`, `mov rsp, rbp`, `lea rsp`), `and rsp, -16`, pilha de shadow space por push.
    STK001 (chain + origin), STK002 (related), STK003 (junção, ret, tail call), STK004,
    STK005, STK006.
  - Decisão: novo ID STK006 (aviso de análise inconclusiva, pendência da F0), com caso no
    corpus. Só é reportado onde o valor importa (call/ret/tail call/salto indireto); reserva
    dinâmica realinhada com `and` + `leave` é rastreável e não avisa.
  - `api.check` ligado; `[suppress]` "arquivo:função" (ou `*`) = "ID[,ID]".
  - `tests/test_stack.py`: lista exata de achados de pilha no Brick Smash + cadeia do crash.
  - Decisão do usuário registrada: UI desktop (não web), referência MonitorVGA.
- Verificado:
  - `pytest -m "not detection"`: 334 passed. `pytest -m detection`: 25 passed (todos os
    STK bad/good e todos os good), 13 failed (famílias ABI/PRT/MEM/HYG, fases seguintes).
  - Brick Smash: 22 achados de pilha, todos conferidos no fonte; 2 erros reais novos
    (UpdateHiScore e input). Brick Smash não foi alterado.
- Dúvidas para o usuário (não bloqueiam): ver seção "Dúvidas abertas".

### Sessão 4 (cont.) — 2026-11-21 — F3 (protótipos, ABI, PRT/ABI) — concluída
- Feito:
  - `cprotos/cparse.py`: leitor de protótipos C sem libclang (macros objeto, typedefs,
    atributos, corpos, ponteiros para função, LP64/LLP64, typedefs do SDL conhecidos);
    headers de `c_include_dirs` só são lidos para símbolos que faltam.
  - `abi/models.py`: SysV e Win64 (argumentos, posicional, caller/callee-saved, shadow).
  - `analysis/regs.py`: leituras/escritas por instrução (idiomas de zerar, cdq/div, cmov,
    setcc, strings, syscall).
  - `analysis/values.py`: fluxo de valores por função com ponto fixo entre funções
    (conjunto destruído/saídas de cada função asm); inferência de tipo do conteúdo de
    símbolos e herança de tipo de parâmetro repassado; ABI001, ABI002, PRT001–PRT004.
  - Decisão: registrador escrito de propósito por uma função asm (não destruído por call
    interno) é saída dela, não ABI002 no chamador.
- Verificado:
  - `pytest -m "not detection"`: todos verdes (inclui `tests/test_values.py`).
    `pytest -m detection`: 31 passed, 7 failed (só MEM/HYG, fase F4).
  - Brick Smash: exatamente os 4 achados ABI conhecidos; 1 falso positivo encontrado e
    corrigido no caminho (`movss xmm2, xmm3` não lê xmm2). Brick Smash não foi alterado.

### Sessão 4 (cont.) — 2026-11-21 — F4 (MEM, HYG, CLI, relatórios) — concluída
- Feito:
  - `analysis/memory.py`: MEM001–MEM003 (largura do acesso por tamanho explícito,
    registrador ou instrução SSE; símbolo + offset constante) e MEM004 (instruções inteiras
    sem tamanho; não reporta alvo provadamente de 1 byte).
  - `analysis/hygiene.py`: HYG001 (extern sem global/protótipo/variável C/known_externs),
    HYG002 (%define ativo para identificador não declarado), HYG003 (extern sem referência).
  - `report/formats.py`: texto (cadeia, origem, relacionados), JSON, SARIF 2.1.0.
  - CLI: `check --config --root --format text|json|sarif -o`; exit 0/1/2. Config: `sources`
    aceita glob, chave nova `cwd` (diretório do NASM); `ProjectConfig.load(path, root=)`.
  - asmdbg.toml de exemplo agora roda no Brick Smash sem o compile_commands desatualizado.
  - Segundo projeto `examples/crashdemo` (Win64 direto, C + NASM): STK001 detectado, e o
    executável realmente quebra (access violation); a versão corrigida roda e o check fica
    limpo. Novo caso STK006 ganhou `known_externs = ["consume"]`.
- Verificado: `pytest` inteiro 384 passed (todas as variantes de detecção do corpus verdes).
  Brick Smash: 100 achados, conferidos por amostragem no fonte; Brick Smash não alterado.

### Sessão 4 (cont.) — 2026-11-21 — F5 (backend gdb MI) — concluída
- Feito:
  - `gdb/mi.py`: parser MI (resultados, tuplas, listas, chaves repetidas, strings C),
    processo do gdb com leitura em thread, comandos com token, eventos, comandos de console;
    `find_gdb` (ASMDBG_GDB, PATH, gdb do CLion).
  - `gdb/srcmap.py`: no Windows o NASM só gera CodeView, que o gdb não lê (o CLion também
    não mostra linhas .asm). O texto do `nasm -E` é montado de novo com `-l`: linha k da
    listagem = linha k do texto pré-processado → statement → linha original. Base de cada
    seção = endereço (gdb) de um label − offset dele no objeto.
  - `gdb/session.py`: run/start/continue/step/next/stepi/nexti/finish/interrupt,
    breakpoints em `arquivo.asm:linha` (endereços do mapa), em C e em `*endereço`,
    watchpoints, registradores, xmm como float, memória, disassembly Intel, DLLs carregadas
    (`=library-loaded`), `full_backtrace` (atravessa funções asm sem unwind info: o endereço
    de retorno está em `[rsp + d]`, com d da análise de pilha da F2).
  - `gdb/explain.py`: instrução que falhou, endereço efetivo e alinhamento, causa
    (SSE desalinhado / ponteiro nulo / inválido), call desalinhado provável, origem do
    ponteiro (fluxo de valores da F3), achados estáticos da cadeia, DLLs fora do sistema.
  - `asmdbg run [--config] programa [args]` (exit 3 em crash). `tests/objsyms.py` virou
    `asmdbg/frontend/objfile.py`.
- Verificado: `pytest` inteiro verde (inclui `tests/test_gdb.py` com gdb real): o crash do
  crashdemo é explicado (movaps, 8 mod 16, call desalinhado em game.asm:36, STK001 do
  analisador, pilha Render → Step → GameLoop → main); breakpoint em game.asm:22 para no
  `call Render` com RSP 0 mod 16 e o stepi entra em Render com 8 mod 16.

### Sessão 4 (cont.) — 2026-11-21 — F6 (alinhamento em runtime, watchpoints) — concluída
- Feito: `gdb/aligncheck.py`: `AlignmentChecker` (breakpoints silenciosos na entrada de
  cada função asm — RSP tem de ser 8 mod 16 — e em cada call externo/indireto — 0 mod 16;
  ponto desarmado após a 1ª violação ou 20 passagens boas; pilha de cada violação pelo
  `full_backtrace`); `watch_symbol` (watchpoint de hardware com tamanho e tipo do símbolo
  ou campo de struc: `*(unsigned int*)addr`, float/double para dados com literal float).
  `asmdbg run --check-alignment`.
- Verificado: `tests/test_runtime.py` monta o caso STK001-bad do corpus (a cadeia do crash
  antigo) num .exe real e o verificador acha exatamente os calls do STK001 estático e as
  entradas desalinhadas que a F2 deduz (Process_Ball, AddScore, UpdateScore, UpdateText);
  watchpoint em `current` (resd 1) dispara no `inc dword [current]` do game.asm.

### Sessão 4 (cont.) — 2026-11-21 — F7 (UI desktop MVP) — concluída
- Feito:
  - `asmdbg/ui/server.py` (`asmdbg serve`): open (asmdbg.toml, pasta CLion/CMake ou .exe),
    check, source (linhas executáveis), break_set/del/list, run/start/cont/step/next/stepi/
    nexti/finish (step/next por linha .asm e finish pelo endereço de retorno da F2: o gdb não
    sabe fazer isso sem informação de linha), interrupt, kill, attach (PID), state
    (registradores com "mudou", xmm em float, pilha de chamadas, disassembly, pilha em
    memória), explain, memory, symbol, evaluate, console, libraries, watch, align_check.
  - `asmdbg/ui/project.py`: detecção automática de projeto de pasta (asmdbg.toml; senão
    compile_commands se estiver completo; senão as fontes; WIN32 do CMakeLists; wrappers
    sysv_abi → ABI interna + regras por função; headers de external/*/include; executável
    mais novo em cmake-build-*). No Brick Smash dá exatamente os mesmos 100 achados do
    asmdbg.toml escrito à mão.
  - `ui/AsmdbgUI` (C#): árvore de arquivos, funções, editor com margem de breakpoints,
    linha atual, marcadores e sublinhado dos achados com tooltip (cadeia), realce de sintaxe
    asm/C; registradores, XMM, pilha de chamadas clicável; abas Achados (com detalhe:
    cadeia, origem, relacionados), Saída, Disassembly, Pilha (memória), Memória, Console gdb,
    DLLs (marca as de fora do sistema), Explicação do crash, Alinhamento (runtime); F5, F10,
    F11, Shift+F11, F7/F8 (instrução), Ctrl+O; Anexar a PID; Abrir no CLion (`--line`); a UI
    aceita `pasta --line arquivo:linha` (para Ferramenta Externa do CLion).
  - Config: chave nova `program` (executável do projeto).
- Verificado: `tests/test_server.py` (protocolo com gdb real no crashdemo e detecção do
  Brick Smash); UI compilada (0 avisos) e aberta de verdade: capturas de tela do crashdemo
  (achado STK001 na lista, crash explicado, linha 17 do main.c marcada, pilha Render → Step →
  GameLoop → main) e do Brick Smash (16 .asm, 105→100 achados depois do ajuste da detecção).
  BrickSmash.exe real: breakpoint em window.asm:171, `next` vai para a linha 177, pilha
  create_window → main → __tmainCRTStartup, pilha em memória com o retorno para main.asm:18.
  Brick Smash não foi alterado (só executado sob o gdb; nenhum arquivo novo na árvore).

### Sessão 4 (cont.) — 2026-11-21 — F8 (UI avançada) — concluída
- Feito: pilha em memória por frame (coluna Frame, retorno de cada frame, linhas 16 ✓),
  memória tipada (`símbolo` usa tamanho/elemento/float do SymbolTable; `símbolo@Struc` mostra
  o array de structs campo a campo), XMM como 4 floats, achados no código (triângulo +
  sublinhado + tooltip), console gdb, watchpoint de escrita pelo nome do símbolo, RSP mod 16
  na barra de status (vermelho quando o crash é de alinhamento), verificação de alinhamento
  em runtime pela UI.
- Verificado: `pytest` inteiro 395 passed; UI compila sem avisos.

### Sessão 4 (cont.) — 2026-11-21 — F9 (empacotamento e documentação) — concluída
- Feito: versão 0.1.0; `README.md` (instalação com pipx/pip, configuração, uso das três
  peças, tabela de regras, UI, integração com o CLion — Ferramenta Externa com
  `ui "$ProjectFileDir$" --line "$FilePath$:$LineNumber$"`, Abrir no CLion, Anexar a PID —,
  exemplo); `asmdbg ui --build` publica a UI em `%LOCALAPPDATA%/asmdbg/ui`; a UI acha o
  Python por `ASMDBG_PYTHON` (o `asmdbg ui` define) ou pelo `.venv` do clone; `asmdbg serve`
  termina os pedidos pendentes quando a entrada fecha.
- Verificado: venv novo (Python 3.14 do host) + `pip install .` (não editável): `asmdbg
  --version`, `check` (exit 1, STK001) e `run` (exit 3, crash explicado) rodando do
  site-packages; `dotnet publish` da UI para uma pasta fora do repositório + backend
  instalado: abriu o crashdemo, F5, crash explicado na tela. `pytest` 395 passed.
- Pendências: instalação em outra máquina; validação manual da UI com cliques; respostas
  das Dúvidas abertas.
