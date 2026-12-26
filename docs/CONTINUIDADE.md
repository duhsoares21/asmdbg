# asmdbg — Documento de continuidade

Versão do documento: 2.45 (2026-12-26)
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
| Sem bibliotecas de terceiros | Decisão do usuário (2026-12-04): o código do asmdbg não usa biblioteca de terceiros; só a biblioteca padrão do Python, o .NET/WinForms e a API do Windows (P/Invoke). Tudo que faltar (editor, autocompletar, leitor de erros, parser C, conversores da documentação, console) é escrito no projeto. Não entram: pacotes pip de runtime (o extra opcional `libclang` foi retirado do pyproject), pacotes NuGet, WebView, componentes de editor prontos. Fora da regra por não serem código do asmdbg: as ferramentas externas que ele executa (NASM, GCC/binutils, GDB, CMake, Ninja, baixadas com versão e SHA256 fixos na P1), as bibliotecas dos projetos do usuário (SDL3 da P3), o conteúdo da documentação (D1–D4) e o pytest, que só roda os testes e não vai no software |
| Ferramentas (P1) | asmdbg independente do CLion: por padrão usa ferramentas próprias (MinGW-w64/GCC, binutils, GDB, CMake, Ninja, NASM) baixadas na primeira vez que forem necessárias, de lançamentos oficiais com versão e SHA256 fixos, em `%LOCALAPPDATA%\asmdbg\toolchain`, com `licenses/` e link do fonte das versões GPL. Opção nas configurações "Usar as ferramentas do CLion" (só habilitada se o CLion for encontrado). Não copiar a pasta do CLion (o gdb dele é build da JetBrains) |
| Pasta de build (P1) | `cmake-build-debug`, a mesma do CLion; se ela já tem CMakeCache com outro compilador/ninja/nasm, o asmdbg usa `cmake-build-asmdbg` e não toca na do CLion (os dois não se reconfiguram). Provedor único: o build nunca usa ferramenta do PATH |
| Novo projeto (P2–P3) | O asmdbg é responsável pela configuração: projeto em branco recém-criado compila no Windows e no Linux sem intervenção do dev. Plataforma: Windows, Linux ou os dois. Linux = só o CMake pronto (elf64, PIE, `.note.GNU-stack`); compilar/rodar no Linux (WSL ou nativo) é do dev; o asmdbg não depura Linux e a UI continua só Windows |
| Opções do novo projeto | Caixas de seleção (decisão de implementação é do dev): tipo CLI ou GUI (SDL3), arquivo de wrapper C SysV (asm em SysV, wrapper só no Windows), `platform.inc` opcional com ⓘ explicando (o sample traz junto), sample (GUI: janela em branco com as funções SDL básicas no wrapper; sem sample = projeto em branco: só configuração de build e fontes vazios ligados no CMake, nenhum código; decisão do usuário 2026-12-09), main em C ou asm, git init, `asmdbg.toml` |
| Modelo do novo projeto (P2) | `src/` (GLOB_RECURSE CONFIGURE_DEPENDS), `includes/platform.inc` opcional (EXTCALL, ARG1-4/SHADOW sem wrapper, externs `_sysv` e ponte Win64->SysV com wrapper, `.note.GNU-stack`), `wrapper/wrapper_sysv.c` só no Windows, `LINKER_LANGUAGE C` (link pelo gcc mesmo só com .asm). Sem sample = fontes vazios (em branco). Windows sem `-Fcv8` (o gdb não lê CodeView e o NASM 3.02 já quebrou com ele, S1); Linux com `-g -Fdwarf` e `-z noexecstack` |
| Depuração de DOS .COM (X1–X3) | Decisão do usuário (2026-12-10, opção B): emulador próprio em Python (CPU 8086/80186 em modo real + BIOS/DOS mínimos), não DOSBox (sem protocolo de depuração remota; o depurador do DOSBox-X é só interativo) nem QEMU+FreeDOS+gdb (gdb não entende modo real, três peças externas). Respeita a regra sem bibliotecas de terceiros e não baixa nada. Mapa linha↔endereço pela listagem do NASM (-f bin) + `[map all]`. Fora do conjunto (386+, x87, INT/função DOS não implementada) a execução para explicando, nunca segue com resultado errado |
| Núcleo em C (C0–C8) | Decisão do usuário (2026-12-11): o núcleo Python (`asmdbg/`) será reescrito em **C puro (C23)**; a UI C# fica. Motivo: o usuário domina C e C#, não Python, e precisa entender o próprio sistema mesmo quando escrito por agentes. O C tem de ser legível e organizado como código escrito por uma pessoa para pessoas lerem (ver "Reescrita do núcleo em C"). **Código, nomes e comentários sempre em inglês.** Continua valendo a regra sem bibliotecas de terceiros (só biblioteca padrão do C e API do Windows). Início marcado para terça-feira, 2026-12-15 |
| Visual da UI | Aprovado pelo usuário na sessão 7: direção "E · Outrun+Vetor" do mockup `docs/design/asmdbg Synthwave Layouts v2.html` (synthwave retro-futurista). Pele Outrun (sol listrado animado, logo cromado com reflexo, grade em perspectiva sob o código, linha do horizonte com pulso, linha atual em gradiente magenta→ciano com rastro a cada passo) + registradores em blocos de 2 colunas e coluna própria "Pilha · RSP" em torre por frame, ambos vindos da direção Vetor. Sol reage ao estado (parado / executando / crash / sem processo). Decoração e movimento desligáveis. Implementado no WinForms na U1 (sessão 8) |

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
    analysis/     # F2–F4: CFG, pilha, ABI, protótipos, largura, higiene; flow_rules.py (FLAGS001-002, ABI003)
                  # X5: dos_rules.py (DOS001-006, só em projeto .COM)
                  # R2: cfg_rules.py (CFG001-004), liveness.py (REG001), resources.py (RES001-002)
    abi/          # modelos SysV e Win64; regras por destino de chamada
    cprotos/      # F3: leitura de protótipos C via libclang
    report/       # texto, JSON, SARIF
    gdb/          # F5–F6: sessão MI, explicar crash, checagem em runtime
    dos/          # X1: emulador para depurar .COM: cpu.py (8086/186), machine.py (memória, PSP, BIOS/DOS,
                  # tela B800, teclado, timer, laço com breakpoints), srcmap.py (listagem -f bin + map)
                  # X2: disasm.py (8086/186), session.py (DosSession: a interface da sessão do gdb)
    ui/           # F7–F8: servidor JSON (asmdbg serve), autodetect, launcher
  ui/AsmdbgUI/    # F7–F8 + U1: UI desktop C#/WinForms .NET 10 (visual synthwave)
    Theme.cs      # tokens do mockup, fontes embutidas, escala DPI, preferências, relógio das animações
    Controls.cs   # NeonScrollBar, Pane, NeonTabs, NeonButton, SideBySide
    Grid.cs       # NeonGrid (tabelas), FileTree
    Panels.cs     # RegisterView (blocos, flags, xmm, anel RSP; 16 bits no DOS), StackTower, DocView
    DosScreen.cs  # X3: Tela DOS (texto CP437/CGA, modo 13h, teclado -> dos_key); MainForm.Dos.cs: estado x86-16
    Chrome.cs     # TopBar (sol, logo, botões, estado), StatusView, Toast, BootOverlay, ShellLayout
    CodeView.cs, FindBar.cs, MainForm.cs, Backend.cs, Fonts/ (Orbitron, JetBrains Mono, OFL)
  ui/AsmdbgUI.Tests/  # E1: testes do editor (console C#, rodado por tests/test_ui_editor.py)
  tests/
    conftest.py, corpus_lib.py
    test_corpus_integrity.py   # verde: corpus bem formado e montável
    test_detections.py         # RED: analisador contra o corpus
    test_frontend.py, test_parser.py   # F1
    objsyms.py, symcheck.py    # leitura COFF/ELF64 e conferencia da tabela de simbolos
    corpus/       # um caso por ID (variantes bad/good) + _shared/
    fixtures/bricksmash_c524549/  # copia congelada do Brick Smash (base de regressao real)
    test_rule_hardening.py        # R1: supressao, agrupamento, deduplicacao, regressoes
    test_docs_sync.py             # REGRAS.md/README/corpus == catalog.py
  docs/
    CONTINUIDADE.md
    REGRAS.md     # especificacao das regras (fonte unica; ver secao "Catalogo")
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
- `[[abi_rule]] match/abi`: padrão fnmatch sobre o símbolo chamado (`*_sysv` → `sysv`) e, desde
  a R1, também sobre a definição de funções asm (`main` → `win64`: chamada pela CRT).
- `known_externs`: símbolos de bibliotecas sem protótipo disponível (resolvem HYG001; aceita
  curinga fnmatch desde a R1).
- `[types]`: tipo C do conteúdo de símbolos de dados, quando a inferência não basta.
- `[suppress]`: `"arquivo:alvo" = "ID[,ID]"`; alvo = `*`, linha, função ou objeto do achado
  (registrador, extern, label, campo); arquivo aceita glob. ID desconhecido = erro (R1).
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

## Catálogo de detecções

A especificação das regras (modelos de pilha/função/ABI/valores, definição de cada ID, onde
reporta, o que não reporta, supressão e tabela do corpus) está em `docs/REGRAS.md`, que é a fonte
única desde a R1. `tests/test_docs_sync.py` garante que `REGRAS.md`, o README e o corpus listam
exatamente os IDs, títulos e severidades de `asmdbg/catalog.py`; mudar uma regra exige atualizar
os quatro no mesmo commit (procedimento no topo do `REGRAS.md`).

Planos ainda abertos: integrar clang-tidy/cppcheck/sanitizers para C quando disponíveis, com a
saída unificada no mesmo formato de relatório.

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

A tabela de casos (achados esperados na variante bad e o que a good protege) está em
`docs/REGRAS.md`, seção "Corpus"; o teste de sincronia confere as contagens com os marcadores.

Base de regressão em projeto real: `tests/fixtures/bricksmash_c524549` (src, includes, wrapper e
CMakeLists do commit c524549 do Brick Smash, copiados com `git archive`, sem escrever nada no
Brick Smash). O Brick Smash vivo mudou e hoje não tem achados, então os testes de lista exata
(`test_stack.py`, `test_values.py`, `test_report.py`, mapeamento/parser) usam a cópia
(`ASMDBG_BRICKSMASH` troca a pasta); só o autodetect com executável usa o projeto vivo
(`ASMDBG_BRICKSMASH_LIVE`).

## Achados conhecidos no Brick Smash

R2 (2026-11-24): as regras novas foram derivadas de uma leitura completa do Brick Smash vivo,
mas o pedido do usuário foi transformar os problemas em regras genéricas, não listá-los aqui.
`asmdbg check --config asmdbg.toml --root <Brick Smash>` mostra o que a ferramenta acusa (62
achados no estado do dia, cada um com a orientação de correção).

Estado em 2026-11-24 (R1): o Brick Smash vivo (commit 0d7955b + alterações locais do usuário) dá
**0 achados** com o `asmdbg.toml` antigo; com a regra nova `main = win64` dá 2, ambos em
`src/main.asm:18` (`call create_window`): ABI001 (rsi, rdi) e ABI004 (xmm6–xmm15). `main` é
chamada pela CRT na ABI Win64, que exige preservar esses registradores, e o código SysV chamado
por ela os destrói. Correção sugerida ao usuário: salvar/restaurar rsi, rdi e xmm6–15 em `main`
(push/pop e movdqu em slots de pilha) antes de `call create_window`.

A cópia congelada (c524549) dá 114 achados, todos conferidos no fonte na R1 (lista fixada nos
testes). Além dos já conhecidos: HUD.asm:94 `xor rsi, rax` depois de SDL_GetError (deveria ser
`mov`; ABI002), HUD.asm:76 ponteiro de TTF_OpenFont testado em AL (PRT004), score.asm:16
`add [score], rdi` em `dd` (MEM001), HYG004 em audio.asm (LoadWAV/FreeWAV) e ball.asm
(`ball_active_collision`, definido só em game.asm), HYG005 em ball.asm:230.

Histórico abaixo: levantamentos das fases F2–F4 sobre o estado do Brick Smash daquela época
(números de linha daquele estado, não da cópia c524549).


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
| F2 | CFG por função, rastreio do deslocamento de RSP (push/pop/sub/add/and/leave/mov rsp,rbp), propagação interprocedural a partir dos entry points; STK001–STK007 | Detecta a cadeia do crash do Brick Smash em uma cópia do estado antigo do código (corpus) | Concluída (2026-11-21; STK007 acrescentada depois) |
| F3 | Protótipos C via libclang; modelos SysV/Win64; regras por símbolo; PRT001–PRT004, ABI001–ABI002 | Casos PRT do corpus detectados; sem falsos positivos no Brick Smash atual além dos conhecidos | Concluída (2026-11-21) |
| F4 | MEM001–MEM004, HYG001–HYG003; CLI `asmdbg check`; relatórios texto/JSON/SARIF; asmdbg.toml; supressões | Rodar no Brick Smash e em um segundo projeto; SARIF abre no CLion/VS Code | Concluída (2026-11-21; segundo projeto = `examples/crashdemo`; abrir o SARIF no CLion/VS Code fica para o usuário conferir, ver Dúvidas) |
| F5 | Backend gdb MI: sessão, breakpoints, step, leitura de registradores/memória/bt; "explicar crash" (instrução que falhou, movaps desalinhado, origem do ponteiro); mapa de DLLs carregadas e de onde vieram | `asmdbg run` reproduz e explica o crash antigo do harfbuzz | Concluída (2026-11-21) com o `examples/crashdemo` (mesma classe de crash); o build do Brick Smash antigo fica pendente (ver Dúvidas) |
| F6 | Verificador de alinhamento em runtime (breakpoints silenciosos na entrada das funções); watchpoints de hardware tipados por símbolo | Detecta em runtime os mesmos casos da F2 | Concluída (2026-11-21) |
| F7 | UI desktop MVP (referência: MonitorVGA): código asm/C com breakpoints na margem, disassembly, step/continue, registradores com destaque de mudança e RSP mod 16, bt clicável; abrir projeto (asmdbg.toml/CMake do CLion) ou executável | Depurar o Brick Smash só pela UI | Concluída (2026-11-21): breakpoint em window.asm, passo por linha .asm, pilha até main/CRT no BrickSmash.exe real; clique humano pendente de conferência do usuário |
| F8 | UI avançada: pilha visual por frame com alinhamento, memória tipada por símbolos/struc, xmm como float, achados do analisador no código, console gdb | — | Concluída (2026-11-21) |
| F9 | Empacotamento (pip/pipx), documentação de uso, validação em outro projeto | Instalação limpa em outra máquina/projeto | Concluída (2026-11-21) nesta máquina: venv limpo + `pip install .` + UI publicada fora do repositório; outra máquina fica com o usuário |
| R1 | Revisão das regras existentes (sem regras novas): falsos positivos/negativos, especificação única, corpus completo, base de regressão congelada | Todo ID com caso bad/good; FPs e FNs da revisão cobertos por teste; docs sincronizados por teste | Concluída (2026-11-24) |
| R2 | Regras novas genéricas a partir dos problemas reais do Brick Smash; orientação de correção em toda regra | Cada regra com caso bad/good; achados no Brick Smash vivo e na cópia conferidos no fonte, sem falso positivo conhecido | Concluída (2026-11-24) |
| U1 | Aplicar o visual aprovado ("E · Outrun+Vetor", ver Decisões fechadas) ao WinForms `ui/AsmdbgUI`: tokens de cor/fonte, controles com pintura própria, registradores em blocos, torre da pilha RSP, animações (timer) desligáveis | UI real fiel ao mockup v2 nas capturas, sem perder nenhuma função da F7/F8 | Concluída (2026-11-24; conferida por capturas e entrada simulada, clique humano pendente, ver Dúvidas 9) |
| P1 | Ferramentas: provedor único (próprias ou CLion), download na primeira vez com progresso e SHA256, tela "Ferramentas" (o que foi achado/falta), configure feito pelo asmdbg (`cmake -G Ninja -B cmake-build-debug` com os caminhos do provedor), sem exigir CMakeCache do CLion | Numa conta sem CLion no PATH: baixa, configura e depura o `examples/crashdemo`; com a opção CLion marcada usa as do CLion | Concluída (2026-12-04) |
| P2 | Novo projeto CLI: assistente (nome, pasta, plataformas, opções), modelos de CMakeLists com `file(GLOB ... CONFIGURE_DEPENDS)`, ramo Windows (win64, `-DWIN32`, wrapper SysV opcional) e Linux (elf64, PIE resolvido, `.note.GNU-stack`), `asmdbg.toml` coerente com a ABI | Cada combinação de opções: gerar, configurar, compilar, executar e parar num breakpoint `.asm` no Windows; o lado Linux compila e roda no WSL (archlinux) como verificação, teste pulado sem WSL | Concluída (2026-12-04) |
| P3 | Projeto GUI SDL3: obtenção do SDL que funcione sozinha (Windows: pacote mingw oficial via FetchContent com hash, DLL copiada ao lado do exe; Linux: SDL3 do sistema, senão FetchContent do fonte), wrapper SysV com o mínimo para a janela em branco, sample asm | Projeto GUI recém-criado abre a janela no Windows pela UI do asmdbg e compila/roda no WSL; sem sample, arquivos vazios compilam | Concluída (2026-12-04) |
| P4 | Arquivos na árvore: novo arquivo/pasta, renomear, apagar (com confirmação; editores abertos acompanham) | Testes do FileTree + conferência na UI real; arquivo novo entra no build sem editar o CMake | Feita antes da P1, como B1 (2026-11-25); "entra no build sem editar o CMake" depende do GLOB da P2 |
| B1 | Recursos base: aba Projeto (árvore do disco com criar/renomear/excluir, editores e breakpoints acompanham, recarga do projeto) e supressão pelo botão direito nos achados (`.asmdbg/suppress.toml`, mostrar/remover suprimidos) | Testes Python (servidor/config) e do harness (árvore, nomes, caminhos, alcances); fluxos conferidos na UI real numa cópia do crashdemo | Concluída (2026-11-25) |
| P5 | Distribuição: Python embutido, UI self-contained (runtime .NET dentro), instalador com atalho no Menu Iniciar; nenhum pré-requisito além do Windows | Instalação limpa numa conta/VM sem Python, .NET e CLion: cria projeto GUI e depura | Concluída (2026-12-04; VM limpa de verdade fica para o usuário, ver Dúvidas) |
| E1 | Editor básico no CodeView: seleção por teclado, Tab/Shift+Tab em linhas, operações de linha, comentar, buscar/substituir no arquivo, buscar no projeto, ir para linha | Atalhos cobertos por teste automatizado; busca conferida na UI real | Concluída (2026-11-24) |
| D1 | Documentação offline, infraestrutura + visualizador nativo + NASM: `asmdbg docs build` baixa as fontes com versão e SHA256 fixos para `%LOCALAPPDATA%\asmdbg\docs` (nada no repo), converte para um modelo único de página (biblioteca, título, tipo, assinatura, blocos: título, parágrafo, lista, tabela, código, link) e indexa em SQLite FTS5; servidor ganha `docs_search`/`docs_page`; aba Docs pintada à mão (sem WebView, controles e tokens do Theme): busca incremental, lista de resultados, voltar/avançar, links internos, blocos de código com destaque e cópia, página de licenças/atribuição; manual do NASM inteiro | Busca por diretiva/instrução/macro acha a página certa (teste do índice); F1 numa palavra do editor `.asm` abre a página; funciona sem rede depois do build; renderização conferida por captura | Concluída (2026-12-03) |
| D2 | Documentação C: importador do html-book do cppreference só com a parte C (linguagem + biblioteca padrão), mesmo modelo e índice | Busca por função/cabeçalho/palavra-chave; F1 num identificador em `.c` abre a página | Concluída (2026-12-04) |
| D3 | SDL3 + SDL3_ttf + SDL3_mixer + SDL3_image: importador do sdlwiki (markdown); exemplo C = o da página oficial quando existe, senão a chamada montada do protótipo; exemplo NASM = chamada mínima em SysV gerada do protótipo (parâmetros em rdi/rsi/rdx/rcx/r8/r9 e xmm0-7, `call`), sem comentários e sem exemplo novo; seletor C/NASM global (uma vez, todos os exemplos trocam na hora, salvo em ui-settings) | Todo exemplo NASM monta (elf64) em teste; o seletor troca todos os exemplos da página aberta e das seguintes | Concluída (2026-12-04) |
| D4 | Win32 básico de janelas e botões (MicrosoftDocs/sdk-api): RegisterClassExW, CreateWindowExW, ShowWindow, UpdateWindow, GetMessageW, TranslateMessage, DispatchMessageW, DefWindowProcW, PostQuitMessage, DestroyWindow, GetModuleHandleW, LoadCursorW, LoadIconW, BeginPaint/EndPaint, SendMessageW, SetWindowTextW, GetWindowTextW, MessageBoxW, estruturas (WNDCLASSEXW, MSG, PAINTSTRUCT, CREATESTRUCTW), mensagens (WM_CREATE, WM_COMMAND, WM_PAINT, WM_DESTROY, WM_CLOSE, BN_CLICKED, BM_*) e estilos de botão; exemplo C oficial (ou a chamada do protótipo) e exemplo NASM gerado do protótipo na ABI Win64 (única que o Win32 tem: rcx/rdx/r8/r9, xmm0-3, demais na pilha, shadow space de 32 bytes, rsp alinhado em 16 no call) | Todo exemplo NASM monta (win64) em teste; o seletor C/NASM vale igual à D3 | Concluída (2026-12-04) |
| E2 | Erros de compilação clicáveis: leitura própria das linhas `arquivo:linha[:coluna]: error/warning` do nasm, gcc e ld (e `undefined reference`, que não traz linha: vai para o arquivo-objeto/símbolo) na saída do build; aba "Erros" com tipo, arquivo, linha e mensagem; clique abre o arquivo na linha; marca vermelha/amarela na margem e sublinhado na linha do editor; a lista some no build seguinte que passar | Teste do leitor com saídas reais gravadas do nasm, gcc e ld (Windows e o formato do elf64); harness: clicar na linha do erro abre o editor na linha certa; build com erro proposital conferido na UI real | Concluída (2026-12-04) |
| E3 | Console do programa e "Executar sem depurar": o programa depurado ganha janela de console própria (gdb `set new-console on` no Windows), então `scanf`/`ReadConsoleW` recebem teclado e a saída não se mistura com a do gdb; Ctrl+F5 executa sem gdb (CreateProcess, console próprio, código de saída no log); argumentos e pasta de trabalho por projeto no `asmdbg.toml` e editáveis na UI | Programa de teste que lê uma linha e a ecoa: funciona depurando (com breakpoint depois da leitura) e sem depurar; argumentos e pasta chegam ao programa (teste lê `argv` e o diretório atual) | Concluída (2026-12-04) |
| E4 | Navegação no código: F12 vai para a definição (label, label local `.x` no escopo certo, `extern`/`global` até a unidade que define, `%define`/`%macro`, `struc` e campo, função C via tabela de protótipos), Shift+F12 lista os usos na aba Busca, Alt+← / Alt+→ voltam e avançam na navegação; vale entre `.asm` e `.c` do projeto | Testes no servidor (símbolos do crashdemo e do corpus: global entre unidades, local homônimo em outra função, campo de struc, macro); harness: F12/Shift+F12/Alt+← no editor | Concluída (2026-12-04) |
| E5 | Autocompletar e dica de assinatura: lista pintada à mão sob o cursor com símbolos do projeto (labels, globais, externs, struc/campos, macros), mnemônicos, registradores e diretivas NASM, e funções C/SDL/Win32 do índice da documentação (só as bibliotecas que o projeto usa); Tab/Enter aceita, Esc fecha; dentro de `call F`/`F(` mostra a assinatura e o parâmetro atual (ABI do projeto: registrador de cada argumento) | Testes do provedor (filtros por contexto: após `call`, após `[`, campo depois de `.`); harness: digitar, abrir lista, aceitar; tempo de resposta < 50 ms medido no projeto Brick Smash | Concluída (2026-12-04) |
| X1 | Depuração DOS, núcleo: CPU 8086/186 em Python, máquina DOS (PSP, IVT com stubs, INT 21h de console/arquivos/memória, INT 10h texto e 13h, INT 16h, INT 1Ah, timer com INT 8/1Ch, portas VGA/PIT), tela de texto em B800, teclado com espera bloqueante interrompível, laço com breakpoints/passo; mapa .asm↔endereço do .COM | ULA, shifts, mul/div conferidos contra a CPU real do host (oráculo em C); programas de teste cobrindo DOS/BIOS, ganchos de interrupção, faltas e breakpoint por linha | Concluída (2026-12-10) |
| X2 | Depuração DOS, sessão e servidor: `DosSession` com a interface que o `server.py` usa (start/cont/step_line/nexti/finish, breakpoints por linha, registradores, memória, pilha de 16 bits, disassembly 8086, explicação de falta); Executar/Depurar/Sem depurar em projeto .COM deixam de ser recusados; saída e teclado do programa pelo protocolo | Testes no servidor: parar em breakpoint de linha, passos, registradores mudando, entrada de teclado, falta explicada com a linha | Concluída (2026-12-10) |
| X3 | Depuração DOS, UI: painel de registradores de 16 bits (AX..DI, segmentos, IP, FLAGS de 16 bits), pilha SS:SP em words, janela "Tela DOS" (texto 80x25 com cores e modo 13h) que recebe o teclado | Harness C# + conferência por captura com um programa de texto e um de modo 13h | Concluída (2026-12-10) |
| X4 | Depuração DOS avançada (só possível com emulador próprio): watchpoints de memória (escrita/leitura, por símbolo, endereço ou faixa, ex.: B800), breakpoint em interrupção (`INT 21h` opcionalmente com `AH=09h`), histórico das últimas instruções executadas e passo para trás (voltar no tempo) | Testes da máquina/sessão/servidor (watch dispara na instrução certa, voltar reproduz registradores e memória exatos), harness C# da UI, conferência por captura | Concluída (2026-12-11) |
| X5 | Análise estática para 16 bits (projeto .COM): regras próprias de DOS (string sem `$` no AH=09h, função do INT 21h sem AH carregado, push/pop desequilibrado antes do ret, .COM sem INT 20h/4Ch no fim, segmento errado, código caindo nos dados) | Casos bad/good no corpus, catálogo/REGRAS/GUIA sincronizados | Concluída (2026-12-11) |
| X6 | DOS para jogos e tempo real: teclado por INT 9/porta 60h, timer programável (portas 40h–43h), PC speaker (API do Windows, opcional), fonte VGA 8x16 na Tela DOS, velocidade ajustável | Programa de teste com teclas seguradas e timer; captura | Concluída (2026-12-11) |
| X7 | Programas DOS .EXE (MZ): relocações, vários segmentos, pilha separada; nasm -f obj + linker OMF próprio (`asmdbg/dos/omf.py`, decisão do usuário: obj + linker) | Testes de link, carga e depuração (`tests/test_dos_exe.py`) | Concluída |
| X8 | 386 em modo real: registradores de 32 bits, FS/GS, movzx/movsx/setcc/bt*/shld/shrd, painel 16/32 bits | Oráculo diferencial contra a CPU real (como na X1): `tests/test_dos_386.py` | Concluída |
| E6 | Recursos menores: lista de projetos recentes (menu e tela inicial), configuração Debug/Release (pasta de build por configuração, flags vindas do CMake), análise ao digitar (o analisador roda no texto do editor ainda não salvo, com atraso após parar de digitar, só na unidade alterada) e recolher blocos (função/label global, `%macro`/`%endmacro`, `struc`, `section`, chaves no C) | Testes de cada item no servidor/harness; análise ao digitar sem travar a digitação (medida no Brick Smash) | Concluída (2026-12-04) |

Ponto de corte possível: depois da F6 a ferramenta já é completa como CLI + backend;
F7–F9 só valem se a UI própria trouxer o que o CLion não oferece para assembly (pilha
visual com alinhamento, memória tipada por símbolos NASM, explicação de crash).

Observação para F2–F4: a comparação do teste é exata e vale para todos os IDs ao mesmo
tempo. Enquanto uma família não estiver implementada, as variantes bad que também esperam
achados dela continuam RED (ex.: STK001-bad espera STK002; HYG002-bad espera HYG001/HYG003).
As variantes good passam assim que `check()` deixar de lançar exceção, então só provam
ausência de falso positivo das famílias já implementadas.

## Reescrita do núcleo em C (planejada, início 2026-12-15)

Referência da arquitetura atual: `docs/ARQUITETURA.md`. Estimativa dada ao usuário: 22–35 sessões, 6–10
semanas de calendário; o ritmo é o da leitura do usuário, não o do agente.

Princípios (viram o guia `docs/ESTILO_C.md` na C0, aprovado pelo usuário antes de qualquer código):

- C23 compilado com o GCC do toolchain do asmdbg (MinGW-w64); código, nomes e comentários em inglês.
- Pastas por conceito (`base/`, `nasm/`, `analysis/`, `dos/`, `gdb/`, `docs/`, `server/`, `toolchain/`);
  cada módulo = `.h` curto com a API pública documentada + `.c`. Abrir o `.h` basta para entender o módulo.
- Nomes claros com prefixo do módulo (`dos_cpu_step`, `nasm_parse_line`); abreviações só do domínio
  (`rsp`, `modrm`, `psp`). Funções curtas, uma coisa cada; CPU como `switch` legível, sem tabela gerada por macro.
- Comentários explicam o porquê: parágrafo no topo de cada arquivo (o que faz, como se encaixa), dentro das
  funções só onde a razão não é óbvia. Nada de comentário linha a linha.
- Um padrão só de memória (arenas; dono de cada ponteiro dito no `.h`) e de erro (`bool` + mensagem).
- Sem cara de código gerado: sem validação redundante, sem funções quase iguais, sem `helper`/`util`/`manager`,
  sem arquivos gigantes, sem generalidade especulativa, sem truques de macro.
- Commits pequenos, um conceito por commit, mensagem em português explicando a decisão.
- Mesmo protocolo JSON do `server.py`: a UI C# não percebe a troca. Os testes pytest continuam como cliente e
  comparam as saídas da versão C com a Python (corpus, exemplos, programas DOS) até a Python ser retirada.
- Busca da documentação: índice invertido próprio em vez de SQLite FTS5 (decidido na C7a, ver o diário 1.74).

Processo por fase: implementar → roteiro de leitura (por qual arquivo começar, que fluxo seguir) → o usuário
lê e aprova → próxima fase. Nada avança sem a aprovação da fase anterior.

| Fase | Conteúdo | Status |
|---|---|---|
| C0 | `docs/ESTILO_C.md` (guia de estilo) + estrutura de pastas e build (CMake + GCC do toolchain) | Concluída e aprovada (2026-12-15) |
| C1 | Base, módulo-amostra que define a "voz" do código: arena, string, vetor, tabela hash, arquivos, processos/pipes, JSON, TOML | Concluída e aprovada (2026-12-15) |
| C2 | Emulador DOS: CPU 8086/186/386, máquina (BIOS/DOS), disassembler, linker OMF, mapa de linhas, sessão; testes diferenciais + oráculo | Concluída e aprovada (2026-12-15); o que dependia do parser (linhas do mapa, tamanho dos símbolos) foi feito na C3 (`dos/program`) |
| C3 | Leitura do NASM: unidades, varredura de diretivas, `nasm -E` + `%line`, expressões, parser, tabela de símbolos | Concluída e aprovada (2026-12-15) |
| C4 | Análise estática: Program/CFG, pilha, valores/ABI, liveness, fluxo, memória, recursos, higiene, seções, DOS; catálogo e relatórios (texto/JSON/SARIF); corpus idêntico | Concluída e aprovada (2026-12-15) |
| C5 | gdb/MI: protocolo, sessão, mapa `.asm`, explicação de crash, alinhamento em runtime; `console_host` nativo | Concluída e aprovada (2026-12-15) |
| C6 | Servidor JSON + CLI + navegação + autocompletar (a UI passa a usar o executável C) | Concluída e aprovada (2026-12-15) |
| C7a | Documentação offline, parte 1: fontes fixas, download (WinHTTP + BCrypt), zip (inflate próprio), decisão do índice | Concluída e aprovada (2026-12-16) |
| C7b | Documentação offline, parte 2: índice de busca próprio (`docs.index`, tokenizador unicode61, bm25 e trecho do FTS5) e comandos `docs_*` no servidor C | Concluída e aprovada (2026-12-16) |
| C7c | Documentação offline, parte 3: modelo de página + conversor de HTML (entidades), importadores NASM e cppreference | Concluída e aprovada (2026-12-16) |
| C7d | Documentação offline, parte 4: gerador de exemplos de chamada (`callgen`: protótipos, tipos, System V e x64) e importador do SDL wiki (markdown) | Concluída e aprovada (2026-12-16) |
| C7e | Documentação offline, parte 5: importadores Win32 e DOS, `asmdbg-core docs build` gravando o `docs.index` (JSON compacto) | Concluída e aprovada (2026-12-16) |
| C8a | Toolchain: pacotes fixos (download + zip), conjunto de ferramentas, configure/build CMake, `rcwrap` nativo, build DOS; `asmdbg-core tools` e `tools_status` no servidor C | Concluída e aprovada (2026-12-16) |
| C8b | Novo projeto em C (`asmdbg-core new` e `new_project` no servidor), já preparado para o modo "só C" da C9 | Concluída e aprovada (2026-12-16) |
| C8c | Retirar o Python: fim da ponte (`docs_convert` incluso), executável com o nome final, instalador sem Python embutido, decisão sobre o pytest; desinstalador novo (pedido do usuário) | Concluída e aprovada (2026-12-16) |
| C9 | Projetos só em C (sem NASM): ver "Depois da migração" | Concluída e aprovada (2026-12-16) |
| C10a | C com o mesmo valor do asm, parte 1: achados do gcc (`-Wall -Wextra -fanalyzer`) e lista de funções do C | Concluída e aprovada (2026-12-16) |
| C10b | C, parte 2: painel de variáveis locais e argumentos no depurador e memória com os tipos do C (ambos pelas variáveis do gdb) | Concluída e aprovada (2026-12-16) |
| C10c | C, parte 3: explicação de crash em C e definição/usos dentro do projeto em C | Concluída e aprovada (2026-12-16) |
| FX1a | TimeFlow no DOS, parte 1: modelo de gravação no núcleo (blocos, frames, diário de escritas com valor novo, reconstrução de valores, última escrita) e comandos do serve | Concluída e aprovada (2026-12-22) |
| FX1b | TimeFlow no DOS, parte 2: formato `.tflow` autossuficiente (anel, telas, fatos estáticos, cópia das fontes, versão) — salvar e abrir | Concluída e aprovada (2026-12-22) |
| FX1c | TimeFlow no DOS, parte 3: `TimeFlow.exe` (janela da v3, uma gravação), "◉ Gravar" (F6) no asmdbg e abrir arquivo sozinho | Concluída e aprovada (2026-12-22) |
| FX2 | TimeFlow no DOS: comparar A × B (alinhamento, trechos, marcas, "só um executou") e relatório de divergência filtrado pelos fatos estáticos | Concluída e aprovada (2026-12-22) |
| FX3a | TimeFlow x86-64, parte 1: instrumentador (`build-timeflow/`, blocos + diário + marcador de frame, sem registrador reservado), anel em memória compartilhada e pausa cooperativa | Concluída e aprovada (2026-12-22) |
| FX3b | TimeFlow x86-64, parte 2: tela por PrintWindow a 30/60 por s, painel de dados para console, Gravar com opções, janela ao vivo e salvar | Concluída e aprovada (2026-12-22) |
| FX3c1 | TimeFlow x86-64, parte 3a: A × B e divergência em gravações x86-64 (fatos estáticos no `.tflow`, trechos pelo mapa de instruções, modo A × B do TimeFlow), testado no exemplo `restartdemo64` | Concluída e aprovada (2026-12-22) |
| FX3c2 | TimeFlow x86-64, parte 3b: validação nos casos reais do Brick Smash (caso 1 critério; caso 2 investigação) | Concluída e aprovada (2026-12-22) |
| FX4a | TimeFlow: projetos C (medição curta do caminho gcc → instrumentador, unidades .c no `build-timeflow`, fatos para o A × B, exemplo em C) | Concluída e aprovada (2026-12-22) |
| FX4b1 | TimeFlow: pendências da FX3c2 — Parar sem marcador lê o anel pelo TEB, relink do runtime novo, MB/s medidos por projeto na estimativa, sugestão do alinhamento pela escrita desviada (e C de biblioteca fora da gravação) | Concluída e aprovada (2026-12-23) |
| FX4b2 | TimeFlow: escritas externas (diferença real × reconstruída na pausa; "possível escritor" = chamada externa que recebeu o endereço) | Concluída e aprovada (2026-12-23) |
| FX4c | TimeFlow: instalador com `TimeFlow.exe`, associação `.tflow`, release e falha antiga do teste ao vivo do C# | Concluída e aprovada (2026-12-23) |
| FX4d | TimeFlow: correções pedidas pelo usuário (sair do A × B volta à gravação inteira; arquivo salvo depois de comparar reabre inteiro; clique nos nós do FLUXO) e A × B na gravação inteira com as duas passagens marcadas | Concluída e aprovada (2026-12-23; complemento 0.7.2 incluído) |
| FX4e | TimeFlow: seletor do marcador de frame no ▾ do Gravar (laços da análise + arquivo e linha manual) e overlay da tela (valores fixados e mudanças ao lado da captura, com linhas ligando ao objeto na tela) | Concluída e aprovada |
| FX5 | Regra preditiva de estado não restaurado (estática, sem gravar; a simulação foi descartada): FX5a medição, FX5b regra — ver "FX5" em FX — TimeFlow | Concluída e aprovada (2026-12-24; FX5a medição, FX5b regra LOOP001, release 0.8.0) |
| FX6 | TimeFlow: medição — captura da janela pelo Windows Graphics Capture, que informa a hora de cada imagem, para marcar o frame certo (`docs/timeflow/MEDICAO6.md`) | Concluída (2026-12-25; o usuário aprovou a troca, feita na FX6b) |
| FX6b | TimeFlow: captura da janela pelo Windows Graphics Capture (`PrintWindow` de reserva), hora da pintura publicada pelo gravador, imagem tratada como "do frame ou de um vizinho" na janela e nos testes | Concluída (aguardando aprovação) |
| CM1 | Comercial: correções — "Limpar e compilar" apaga a pasta de build e reconfigura; tela de registradores (valores reais dos XMM, um bloco vetorial só, sem a caixa "Uma arquitetura. Várias visões."); "Sobre o asmdbg" com a versão | Concluída (aprovada em 2026-12-24) |
| CM2 | Comercial: modo foco (só o código e a barra de ações; o mesmo botão devolve tudo) e abas de tamanho fixo com ‹ › e lista ▾ | Concluída (aprovada em 2026-12-24) |
| CM3a | Comercial: design (claude-design) da barra de ações e dos temas Light e Dark, sem código | Concluída (aprovada em 2026-12-24: barra C, Light e Dark): `docs/design/asmdbg Barra e Temas.html` |
| CM3b | Comercial: barra de ações com ícones vetoriais próprios, conforme o design aprovado (C: rótulo embaixo, menus ▾) | Concluída (aprovada em 2026-12-24) |
| CM4 | Comercial: temas Light e Dark (Synthwave padrão), tela de Configurações, troca vale ao reiniciar (com aviso) | Concluída (aprovada em 2026-12-24) |
| CM5a | Comercial: terminal, parte 1 — ConPTY + emulador VT próprio (núcleo testável) | Concluída (aprovada em 2026-12-24) |
| CM5b | Comercial: terminal, parte 2 — abas de terminais na parte de baixo, sempre na pasta do projeto (PowerShell 7, Windows PowerShell, CMD) | Concluída (aprovada em 2026-12-24) |
| CM6a | Comercial: Modo Editor — abrir qualquer pasta só para editar (sem compilar/depurar/analisar), cor de sintaxe genérica | Concluída (aprovada em 2026-12-24) |
| CM6b | Comercial: cliente LSP (autocompletar, erros, hover, definição) e registro de language servers (PATH + comando configurável; download só de binários únicos) | Concluída (aprovada em 2026-12-24) |
| CM6c | Comercial: botão "Abrir no navegador" no Modo Editor (URL por projeto ou o .html atual) | Feita, aguardando revisão (2026-12-24; o usuário mandou seguir para a CM6d) |
| CM6d | Comercial: aba Achados no Modo Editor com os lints dos language servers (filtro, supressão, correções rápidas, um segundo server de lint por linguagem) | Feita, aguardando revisão (2026-12-24) |
| CM7a | Comercial: medição — asmdbg empacotado em MSIX (download da toolchain, build, gdb, TimeFlow, terminal, associação `.tflow`) | Concluída e commitada (2026-12-25): `docs/msix/MEDICAO.md` |
| CM7a2 | Comercial: pasta de dados do asmdbg dentro de um pacote MSIX (caminho real, no núcleo e na UI) | Concluída e commitada (2026-12-25) |
| CM7b1 | Comercial: licença do canal do site — resposta assinada, avaliação, ativação, confirmação diária, bloqueio no núcleo, janela Licença, contrato da API | Concluída e commitada (`4928de0`): `docs/licenca/API.md` |
| CM7b2 | Comercial: canal Microsoft Store — licença da conta lida do Windows no núcleo, compra pela página da Store, pacote MSIX para envio | Feita, aguardando revisão (2026-12-26): `docs/msix/LOJA.md`; falta conferir avaliação e compra no app publicado |
| CM7c | Comercial: atualização automática no canal do site (manifesto assinado, instalador verificado); na Store a atualização é da própria Store | Feita, aguardando revisão (2026-12-26): `docs/licenca/ATUALIZACAO.md`; falta criar a chave e publicar uma versão de verdade |
| CM8a | Comercial: medição — ler os YMM (e ZMM/K0–K7, quando a CPU tem) do programa parado no gdb, direto do Windows (XSTATE) | Concluída e commitada (2026-12-26): `docs/avx/MEDICAO.md` |
| CM8b | Comercial: YMM/ZMM/K0–K7 com valores reais na tela de registradores, conforme a CM8a | Feita, aguardando revisão (2026-12-26); YMM conferido, ZMM/K0–K7 sem CPU para testar |

Itens encaixados nas fases da migração (pedido do usuário em 2026-12-15; a migração continua sendo a prioridade):

- **C5 (gdb), antes de reescrever a sessão — bug "estado de erro preso"**: durante a semana de 2026-12-08 o
  asmdbg ficou num estado em que o programa caía com segfault ao rodar; o mesmo código compilado e executado
  pela outra IDE rodava perfeito. Limpar e recompilar não resolvia; só fechar e abrir o asmdbg resolvia, ou
  seja, o estado estava no processo da UI/servidor, não no disco. Diagnosticar primeiro na versão Python
  (para a versão C não herdar a causa) e fechar com teste de regressão. Hipóteses a conferir (nenhuma
  confirmada): (a) breakpoints de linha `.asm` reinseridos com endereços de um mapa `.asm`↔endereço antigo
  (srcmap em cache depois de recompilar) — um int3 no meio de uma instrução ou em dados dá exatamente
  segfault que some ao reabrir; (b) sessão gdb/console_host anterior não encerrada segurando o executável ou
  as DLLs; (c) ambiente (PATH/DLLs) do processo do servidor diferente do da outra IDE, com DLL errada
  carregada (o evento `library` mostra de onde veio cada DLL). Regra de projeto para a C5/C6: todo estado
  derivado do build (mapa, endereços, breakpoints resolvidos) é invalidado quando o executável muda.
  **Resolvido na C5** (diário 1.72): causa confirmada (a), por dois caminhos; corrigido no Python e no C.
- **C8b**: o gerador de projetos em C já nasce preparado para o modo "só C" (a C9 só liga a opção).
  **Feito na C8b** (diário 1.80): `NEW_PROJECT_ONLY_C` gera, compila e roda; falta só oferecer na UI/CLI/protocolo.

## CM — asmdbg comercial (planejado em 2026-12-24)

Objetivo: o asmdbg vira software comercial. O nome definitivo é **asmdbg**. Tudo segue a regra "sem
bibliotecas de terceiros" (ConPTY, cliente LSP, licença e atualização são escritos no projeto sobre .NET e a
API do Windows; language servers são ferramentas externas, como o gcc).

Decisões do usuário (2026-12-24):

- **Limpar e compilar**: apaga a pasta de build resolvida pelo asmdbg (`cmake-build-*` do projeto, só ela e só
  dentro da raiz) e configura do zero. Causa do problema relatado: hoje é só `cmake --build --clean-first`
  (MainForm.cs `BuildAsync`, core/toolchain/cmake_build.c `cmake_build`), que não apaga CMakeCache.txt,
  CMakeFiles/ nem regras geradas; um caminho velho (script Python que não existe mais) continuava lá. Teste de
  regressão: projeto com script no CMake, script apagado, "Limpar e compilar" tem de passar. O caminho .COM
  (`tools build --clean`) segue a mesma regra.
- **Tela de registradores** (RegisterMap.cs): os dois blocos vetoriais A/B iguais viram um só com ◀ ▶; o
  core passa a mandar os 128 bits crus de cada XMM (hoje só `$xmmN.v4_float`, gdb/session.c), e a tela mostra
  hex + float/double/int32/int8; a caixa "UMA ARQUITETURA. VÁRIAS VISÕES." sai do cabeçalho. Campo novo do core
  é só do C: o teste diferencial filtra.
- **Registradores AVX (CM8, pedido em 2026-12-24)**: essencial para uma IDE de baixo nível. Fato medido: o gdb 18.1
  do asmdbg no Windows não mostra os YMM (`$ymm9` = void, "Invalid register"), embora a CPU tenha AVX2 e o valor
  esteja lá (xmm9 veio certo). Caminho a medir na CM8a, ainda não testado: o núcleo abrir a thread parada e pedir
  o estado estendido (`InitializeContext` + `SetXStateFeaturesMask` + `GetThreadContext` com `CONTEXT_XSTATE`,
  `LocateXStateFeature`); conferir com valores conhecidos, a thread certa e os recursos ligados
  (`GetEnabledXStateFeatures`). A CPU de desenvolvimento não tem AVX-512: ZMM e K0–K7 só podem ser conferidos em
  outra máquina ou num emulador. CM8b: YMM em hex, float, double e inteiros; o que a CPU não tem aparece como
  "não disponível nesta CPU".
- **Versão**: "Sobre o asmdbg" no menu ☰ (versão da UI e do core, ferramentas baixadas, licenças).
- **Modo foco**: botão (e atalho Shift+Alt+Enter; F11 já é "Entrar") esconde tudo menos o editor e a barra de
  ações; outro clique volta. A barra de status fica no Modo Editor (linha/coluna, linguagem, estado do language
  server); no modo de depuração, em foco, ela some.
- **Abas**: largura entre um mínimo e um máximo; se não cabem, setas ‹ › nas pontas + ▾ com a lista de abas;
  a ativa fica sempre visível.
- **Barra de ações**: só ela muda; ícones vetoriais próprios (GDI+, cor do tema), grade e alinhamento
  uniformes, grupos claros. O resto do visual não muda.
- **Temas**: Synthwave (padrão), Light e Dark clássicos; escolha numa tela de Configurações nova; a troca vale
  ao reiniciar, com aviso. Design com claude-design ANTES de implementar (CM3a cobre barra + temas). O TimeFlow
  usa o mesmo Theme e segue o tema. Implementação prevista: tokens do Theme deixam de ser `readonly` e são
  carregados na inicialização; decoração (sol/grade) desligada no Light e no Dark.
- **Terminal**: múltiplos, em abas como no VS Code; shells nesta ordem: PowerShell 7, Windows PowerShell, CMD;
  sempre na pasta do projeto. ConPTY + emulador VT próprio (não embutir a janela do conhost).
- **Modo Editor**: escolha explícita ao abrir, sem detecção de linguagem: abrir um projeto "no Modo Editor"
  abre só o editor (árvore, abas, terminal), sem compilar, depurar, analisar nem TimeFlow. O texto da opção tem
  de ser claro (evitar "abrir pasta como editor"); proposta a validar na CM6a: "Abrir no Modo Editor — qualquer
  linguagem, só edição (sem compilar nem depurar)". Recentes lembram o modo.
- **Language servers**: detectar no PATH + comando configurável por linguagem; o asmdbg baixa (versão e SHA256
  fixos, como a toolchain) só os que são binário único (clangd, rust-analyzer...). Servers que dependem de Node ou
  Python ficam por conta do usuário instalar.
- **Navegador**: botão só no Modo Editor (CM6c), URL configurada por projeto ou o .html atual.
- **Achados e lints no Modo Editor** (CM6d, pedido do usuário em 2026-12-24): os diagnósticos dos servers passam a aparecer na aba Achados,
  com filtro e supressão que funcionem sem o núcleo (hoje os dois dependem de projeto aberto). As regras do asmdbg são de Assembly e C e
  não valem para as outras linguagens; as de cada server continuam no arquivo de configuração dele. Lint de estilo costuma vir de outro
  server (ruff, ESLint), e hoje o cliente liga um por linguagem.
- **Depois do lançamento** (decisão do usuário em 2026-12-24): breakpoints no Modo Editor, numa atualização. Ideia: o GDB atual para C, C++,
  Rust e Zig com símbolos DWARF (Rust e Zig não testados) e um cliente DAP para as outras linguagens, começando por Python (debugpy).
- **Fora do plano**: TimeFlow no Modo Editor. Ele grava reescrevendo o Assembly do programa; as outras linguagens precisariam de um
  gravador próprio cada uma.
- **Distribuição**: dois canais. Microsoft Store (licença pela conta, atualização pela Store) e site próprio
  (licença por chave, atualização automática do asmdbg).

Fatos levantados sobre assinatura (Microsoft Learn, "Code signing options", atualizado 2026-11-10):

- Store com pacote **MSIX**: a Microsoft assina de graça depois da certificação; conta de desenvolvedor
  individual gratuita. Com instalador EXE/MSI na Store a assinatura é do publicador (certificado de CA do
  Trusted Root Program).
- Fora da Store: Azure Artifact Signing (~US$ 9,99/mês) só para organizações em EUA, Canadá, UE, Reino Unido e
  alguns outros países, e para pessoa física só EUA/Canadá: o Brasil não entra. Alternativa documentada:
  certificado OV de uma CA (DigiCert, Sectigo, Certum...), tipicamente US$ 150–300/ano, chave em token/HSM ou
  assinatura em nuvem da CA. A reputação no SmartScreen se constrói com o tempo (avisos iniciais esperados).
- Consequência para o plano: a Store em MSIX resolve assinatura, compra e atualização sem certificado; o canal
  do site precisa de um certificado OV para o instalador e para as atualizações. A CM7a mede se o asmdbg roda
  igual empacotado (AppData virtualizado, processos filhos, gdb, memória compartilhada do TimeFlow, associação
  `.tflow` pelo manifesto).
- Fora deste repositório: site de venda, emissão de chaves, pagamento e hospedagem das atualizações.

Licença (decisões do usuário, 2026-12-24, respondendo a Dúvida CM):

- **Modelo**: licença perpétua com atualizações até a próxima versão major; depois disso, upgrade de licença
  pago para a major nova (a versão comprada continua funcionando para sempre).
- **Avaliação**: 7 dias grátis.
- **Máquinas**: até 2 por chave (canal do site).
- **Offline/online**: o asmdbg funciona 100% offline. A ativação online acontece na primeira abertura depois de
  instalar. Se estiver offline nesse momento, aparece um aviso: em 3 dias será preciso ficar online para validar
  a licença. Licença validada vale 1 mês sem conexão; enquanto houver conexão, essa data é renovada todo dia.
- **Venda**: pessoa física (conta individual na Store; certificado OV emitido para pessoa física no canal do
  site).

Decisões do usuário na CM7b1 (2026-12-25):

- **A compra é vitalícia**; a checagem mensal existe só contra pirataria. Nenhum texto diz que a licença venceu ou expirou.
- O servidor pode emitir uma licença **permanente** (`check_by: null`): encerramento do serviço ou pedido do cliente.
- O repositório continua **público**: paga quem quer o programa pronto, as atualizações e o uso comercial. O build do fonte não pede licença.
- **Bloqueado** (corrigido pelo usuário em 2026-12-26, vale nos dois canais): abrir e editar continuam só para quem comprou e passou de 1 mês sem
  confirmar. Avaliação encerrada ou sem licença: o asmdbg não abre, só a janela da licença.
- **Linha de comando**: mesma licença, verificada no núcleo.
- Divisão: CM7b1 = site; CM7b2 = Store.

Implicações levantadas antes da CM7b (as da Store ficam para a CM7b2):

- Na Store a licença é da conta Microsoft (a Store limita os dispositivos, não a chave); "2 máquinas" vale só
  para o canal do site. Avaliação de 7 dias na Store = trial configurado no Partner Center e lido pela API de
  licença da Store. Upgrade de major na Store precisa de um desenho próprio (produto novo ou complemento pago).
- Canal do site: a licença local é um arquivo assinado pelo servidor (ECDSA via BCrypt, chave pública embutida)
  com chave, máquina, major coberta e validade; vincula a máquina por um identificador derivado do Windows;
  "Desativar esta máquina" libera a vaga para trocar de computador. Avaliação registrada no servidor na primeira
  abertura (offline: conta a partir da instalação), com proteção contra relógio voltado.
- Contrato da API do servidor de ativação (ativar, renovar, desativar, avaliação) definido na CM7b; o servidor
  em si fica fora deste repositório.

Ordem combinada: CM1 → CM2 → CM3a → CM3b → CM4 → CM5a → CM5b → CM6a → CM6b → CM6c → CM6d → CM7a → CM7a2 → FX6 e FX6b (captura do TimeFlow) → CM7b1 → CM7b2 → CM7c. A CM8a/CM8b (AVX) não depende das outras e pode ser adiantada.

## Depois da migração

### C9 — Projetos só em C (sem NASM)

Conferido em 2026-12-11 no 0.4.1: um projeto CMake só com `.c` compila com `asmdbg tools build` e depura bem
quando aberto pelo executável (breakpoint em `.c`, pilha, passos, avaliar variável), mas abrir a pasta falha
("nenhum fonte .asm encontrado", `frontend/units.py`) e o assistente Novo sempre gera um `.asm` e
`LANGUAGES C ASM_NASM`. A fazer: projeto sem `.asm` é válido (lista vazia de unidades); opção "só C" no
gerador e no assistente (asm / C + asm / só C; CLI e GUI SDL3); conferir os pontos que supõem `.asm`;
testes (gerar, compilar, parar em breakpoint `.c`, abrir pasta só C). Limite: sem análise estática para C
(as regras analisam o assembly). Esforço estimado: ~1 sessão. **Feito na C9** (diário 1.82).

### C10 — O C com o mesmo valor do asm (decidido em 2026-12-16, antes das FX)

Meta: não as mesmas regras (o gcc já garante pilha, ABI, flags...), mas uma experiência equivalente.
Nível 1 (esta fase, dividida): C10a = achados do próprio gcc (avisos, `-fanalyzer`, erros) e lista de
funções do C; C10b = painel de variáveis locais/argumentos e memória tipada com os tipos do C pelo gdb;
C10c = explicação de crash em C e ir para definição/usos de funções do projeto em C (a C10b original foi
dividida em b/c pelo usuário no início da sessão C10b). Nível 2 (regras próprias sobre
um leitor leve de C: RES para SDL, extern sem definição, fronteira C↔asm) só quando o usuário sentir
falta de uma regra. Nível 3 (análise própria completa de C) não recomendado; só importaria para a FX2
em projetos só C. **C10a feita** (diário 1.83). **C10b feita** (diário 1.84). **C10c feita** (diário 1.86).

### FX — TimeFlow: visão de fluxo (pedido do usuário em 2026-12-15; nome comercial em 2026-12-16)

Nome comercial: **TimeFlow**. Ideia do usuário: uma viagem no tempo pelo fluxo da aplicação, apresentada como
uma linha do tempo (timeline) onde se retrocede, avança e se entende o que mudou entre um ponto e outro.

Objetivo: uma tela no nível da de registradores para **acompanhar o fluxo da aplicação**. Não é um backtrace:
é o caminho exato de código percorrido, interativo, mostrando os trechos acessados.

- **FX1 — Fluxo gravado**: executar, pausar e voltar pelo caminho percorrido até ali: sequência de blocos
  básicos/funções executados, com contagem de passagens, ida e volta pelo tempo, clique leva ao código, trechos
  executados destacados no editor (e os não executados apagados). Lado DOS: o emulador já tem histórico de
  instruções (base pronta). Lado x86-64: **decidido em 2026-12-22 pela medição** (`docs/timeflow/MEDICAO.md`):
  **instrumentação na build** — o asmdbg compila uma variante "gravando" do projeto com uma macro no início de
  cada bloco básico que grava o id do bloco (e valores curtos, até 64 bytes) num ring em memória do próprio
  processo. Medido no Brick Smash (cópia): ~0,5 ns por passagem (id) e ~1,2 ns (id + 64 bytes), 144 fps mantidos
  (361 blocos/frame no menu, ~750 em jogo). O depurador nativo (Debug API) só lê o ring e variáveis nas pausas e
  eventos, nunca por passagem (~121 µs por passagem = 11–23 fps). Modo leve opcional sem recompilar: cobertura
  por int3 removido no 1º hit (sem sequência nem valores). Descartados para gravação: gdb (~35 ms por passagem,
  0,04–0,08 fps) e passo a passo por instrução. Pendências técnicas: a macro do spike reservou r13/r14/xmm15
  (livres neste jogo); a versão real precisa salvar/restaurar o que usar (ou TLS), tratar threads e medir com
  cache pressionado e valores de tamanho variável. Ordem: começar pelo DOS (emulador, já tem histórico) e
  validar lá; depois x86-64. Os valores por passagem são essenciais (decisão do usuário: é ferramenta de debug).
  **Valores = diário de escritas (decidido em 2026-12-22, spike 2, `docs/timeflow/MEDICAO2.md`)**: não há lista de
  variáveis escolhida por projeto; cada instrução do código do projeto que escreve em memória fora da pilha grava
  endereço + tamanho + valor novo (16 B) no anel, e o valor de qualquer global (ou dado por ponteiro) em qualquer
  ponto é reconstruído de `.data` + diário — o mesmo modelo do histórico do DOS. Medido no Brick Smash (cópia):
  159 escritas diretas, 62 indiretas, 13 na pilha (fora); ~110 escritas/frame no menu e ~170 em jogo; ~0,55 ns por
  escrita; fps igual à base; 0,25–0,39 MB/s a 144 fps; reconstrução validada contra a memória real (pausas no
  topo e no meio do frame e ~203 mil leituras ao vivo). Fica de fora e a UI marca como "mudou fora do código do
  projeto": escritas de DLLs/SDL/CRT/sistema (83 de 35.648 B no teste), pilha, `rep`/memcpy, SIMD largo, atômicos,
  outras threads. Pendências: a macro do spike reservou r13/r14/xmm15 (versão real não pode reservar; custo não
  medido); nunca salvar flags por escrita (10x mais caro); ler o anel só com pausa cooperativa no topo do frame ou
  RIP no código do projeto (SDL usa r13).
  **Painel da esquerda (decisão do usuário, alternativa C)**: se o programa tem tela, mostra a tela; se é console,
  mostra dados. DOS: tela do emulador (já existe). x86-64 com janela: `PrintWindow(PW_CLIENTONLY|
  PW_RENDERFULLCONTENT)` de fora do processo (único método com imagem correta; ~11 ms por captura, até ~89–100/s,
  sem impacto a 144 fps; BitBlt e PrintWindow simples dão preto; DXGI falhou com acesso negado; Graphics Capture
  medido na FX6 e em uso desde a FX6b, com o `PrintWindow` de reserva: `MEDICAO6.md`). **Taxa de captura: 30 ou 60 por segundo, opção do usuário**, independente do fps do programa: cada
  captura guarda o número do frame da gravação lido no momento (associar ao frame anterior: 80% exato no teste);
  se o programa roda abaixo da taxa, capturas sem frame novo são descartadas (sem duplicata); se roda acima, os
  frames intermediários mostram a captura mais próxima anterior com a defasagem indicada. Sem marcador de frame,
  as capturas ficam só no tempo. zlib-1 ~36 KB por frame (≈1,1 MB/s a 30/s; ≈2,2 MB/s a 60/s). Anel de 256 MB em
  jogo (~750 blocos/frame a 144 fps): ids dos blocos ≈ 0,43 MB/s + diário ≈ 0,39 MB/s = 0,82 MB/s ≈ 5 min sem
  tela; + tela a 30/s ≈ 1,9 MB/s ≈ 2,2 min; + tela a 60/s ≈ 3,0 MB/s ≈ 1,4 min (o tamanho do anel é configurável).
  **Design aprovado (2026-12-22)**: revisão em `docs/design/asmdbg TimeFlow v3.html` (composição da v1: tela/dados
  à esquerda, fluxo e código no centro, estado + última escrita + divergências à direita, linha do tempo embaixo;
  fonte x86-64 com janela, x86-64 console e DOS; A × B alinhados por uma função) e início da gravação em
  `... antes.html`. O TimeFlow é **janela própria**. Início: botão "◉ Gravar" (F6, livre na janela principal)
  ao lado de Executar, com ▾ para as opções lembradas por projeto (marcador de frame sugerido pela análise —
  laço que chama SDL_RenderPresent e volta a si — trocável por ⧗ na margem ou "nenhum" = só tempo; tela 30/s,
  60/s ou sem tela; anel 128 MB–1 GB com estimativa). x86-64: compila a variante gravando em `build-timeflow/`
  (build normal intacto) e roda **sem gdb** (breakpoints/passos ficam no Executar normal; combinar não foi
  medido). DOS: não compila, o histórico do emulador já grava. Ao vivo: tela, trechos automáticos (cada entrada
  na função de alinhamento, trocável), marcas ("⚑ Marcar", atalho global Ctrl+Alt+M com o programa em foco),
  "Pausar e revisar" (pausa cooperativa no topo do frame) e "Parar"; pausado: escolher A e B → revisão.
  Botão "⧗ TimeFlow" ao lado de Registradores abre a janela sem gravar.
  **Arquivo e executável próprio (pedido do usuário, 2026-12-22)**: a gravação pode ser **salva em arquivo**
  ("⤓ Salvar…"; proposta de extensão `.tflow`) para avaliar depois, e o **TimeFlow é um executável separado**
  (proposta: `TimeFlow.exe`), chamado pelo asmdbg ou aberto sozinho com um arquivo. Consequência para o formato:
  o arquivo precisa ser autossuficiente — anel (ids dos blocos + diário), capturas, mapa bloco → linhas,
  símbolos/structs para traduzir endereços, valores iniciais do `.data`, marcas/trechos e **cópia das fontes
  gravadas** (o código pode mudar depois) — e as divergências filtradas pela análise estática precisam ou ser
  calculadas e guardadas ao salvar, ou o TimeFlow sozinho precisa do núcleo de análise do asmdbg (a decidir na
  divisão das fases).
- **FX2 — Fluxo simulado (sem executar)**: o usuário indica um ponto de partida (e opcionalmente um estado: valores
  de variáveis/registradores, ou o estado capturado numa pausa real) e o asmdbg mostra o que aconteceria a partir
  dali: caminhos possíveis, condições de cada desvio, o que é lido e escrito em cada símbolo. Reaproveita o
  Program/CFG e o fluxo de valores da análise estática (interpretação abstrata/simbólica). Serve para achar
  problemas de fluxo que nenhuma regra isolada pega.
- **FX3 — Cenários e previsão**: erros que dependem de uma ação anterior e não acontecem sempre (sequências de
  eventos: perder → reiniciar → lançar). Comparar fluxos (primeira partida × depois de reiniciar), apontar estado
  que um caminho inicializa e outro não restaura, e avaliar se vira regra genérica (candidata: "variável escrita
  na inicialização, lida depois, e não restaurada no caminho de reinício").
- **Relatório de divergência (proposta do usuário, 2026-12-16)**: o TimeFlow compara as passagens pelo MESMO
  ponto do fluxo e aponta variáveis com valores diferentes entre elas (ex.: na primeira chamada de `LoadLevel`
  `ball_counter` = 0, na segunda = 1). A regra não é "qualquer valor diferente": a análise estática decide quais
  divergências podem causar erro (a variável é usada depois como índice/ponteiro/contador sem ser reescrita no
  caminho, um caminho a inicializa e outro não etc.) e só essas viram relatório. Junta FX1 (valores gravados por
  passagem) + FX2/análise (o que é lido depois) + FX3 (caminhos que diferem: vencer × perder).
- **Revista em 2026-12-23 (diário 2.06)**: o usuário esclareceu que o propósito desta decisão era evitar falsos
  positivos e que, sendo o asmdbg um produto comercial, valem as práticas de análise estática, não a regra dele ao
  pé da letra. Leitura atual: continua valendo que variável em memória não é achado por si só e que o asmdbg não
  sugere trocar por registrador/pilha/`extern` (estilo); a divergência que justifica um achado pode ser provada
  pela gravação **ou** por dois caminhos estáticos possíveis com valores diferentes (FX5), desde que o achado
  mostre os caminhos, os valores e o uso que pode causar dano. Texto original abaixo.
- **Decisão do usuário (2026-12-16)**: contador/variável em memória (local ao arquivo ou global) NÃO é
  erro nem aviso por si só, e o asmdbg não sugere trocar por registrador/pilha/`extern`. Só vira relatório quando
  há de fato valores divergentes no mesmo ponto do fluxo que levam a um problema (ex.: índice usado com valor
  herdado de outra passagem). Sem divergência, sem achado. Vale para o TimeFlow e para qualquer regra estática
  futura derivada dele (FX3).

**Divisão das FX (aprovada pelo usuário em 2026-12-22; substitui a FX1–FX3 original)**. Arquitetura: o
`TimeFlow.exe` é uma UI WinForms com o tema do asmdbg que usa o mesmo `asmdbg.exe` (núcleo, `serve`) ao lado
dele; "sozinho" = sem a IDE, não sem o núcleo. O motor (ler arquivo, reconstruir valores, alinhar A × B,
divergências) fica no núcleo e serve aos dois executáveis. **Arquivo autossuficiente com fatos estáticos**
(decidido): ao gravar, o núcleo guarda no `.tflow` o que a análise sabe do programa gravado (símbolos lidos e
escritos por instrução, uso como índice/ponteiro/condição de laço, mapa bloco → linhas, símbolos e structs) e
o motor combina com a diferença dinâmica ao abrir. Não se guarda relatório pronto (A e B são escolhidos
depois) e não se reanalisa ao abrir (as fontes podem ter mudado ou faltar). O formato tem versão.
- FX1a — modelo de gravação no núcleo sobre o histórico do emulador DOS: blocos executados, frames, diário de
  escritas com valor novo, reconstrução de qualquer símbolo em qualquer ponto, última escrita exata; comandos no
  `serve`; testes. Critério: num exemplo DOS, última escrita e valores reconstruídos batem com a execução real.
  **Feito (diário 1.94)**: motor genérico `core/timeflow/` (anel de trechos + diário de escritas com valor
  novo; base que absorve o que o anel descarta) usado pelo DOS via `core/dos/flow.c`; comandos `flow_*`.
- FX1b — formato `.tflow` (salvar/abrir): anel, telas, fatos estáticos, cópia das fontes, versão. Critério:
  salvar, fechar, abrir noutra pasta sem o projeto e obter os mesmos valores.
  **Feito (diário 1.95)**: `core/timeflow/tflow` (arquivo em pedaços com versão + `TfInfo`: linhas, símbolos,
  fontes, fatos), fatos estáticos em `core/analysis/facts`, paleta do DOS gravada junto da memória (tela de
  qualquer tick sai da gravação); comandos `flow_save/open/close/screen/sources/source/symbols/facts`.
- FX1c — `TimeFlow.exe` com uma gravação (janela da v3: tela, fluxo, código com passagens, estado, última
  escrita, linha do tempo); "◉ Gravar" (F6) para DOS no asmdbg; "Abrir gravação…" sozinho. Critério:
  percorrer uma gravação DOS por passo, frame e reprodução, pelo asmdbg e sozinho.
  **Feito (diário 1.96)**: `ui/TimeFlow` (TimeFlow.exe, tema e controles do AsmdbgUI por referência de projeto,
  o mesmo `asmdbg.exe` por `serve`); índice da gravação no núcleo (`core/timeflow/index`: pontos de controle da
  memória + marcas dos trechos) e comandos `flow_at`, `flow_loops` (marcador de frame sugerido = laço mais
  externo que rodou mais de uma vez), `flow_changes`; "◉ Gravar" (F6) e "⧗ TimeFlow" no asmdbg.
- FX2 — comparar e divergência (DOS): alinhamento A × B por função, trechos automáticos, marcas, "só um
  executou", passagens A/B por linha, relatório de divergência filtrado pelos fatos estáticos (sem divergência
  real, sem achado). Validação: exemplo `.COM` novo em `examples/` com o padrão do `ball_counter` (contador só
  zerado na primeira entrada). Critério: o TimeFlow aponta a variável, os dois valores e a última escrita.
  **Feito (diário 1.97)**: motor `core/timeflow/align` + `compare` (A e B = trechos da mesma gravação; blocos
  canônicos; divergência = valor diferente na leitura alinhada + uso como índice/endereço/condição na função +
  valor herdado de antes do trecho em A ou B); comandos `flow_segments/compare/compare_at/mark/unmark/marks`;
  marcas no `.tflow` (pedaço MARK); modo "⇄ A × B" e "⚑ Marcar" no TimeFlow; exemplo `examples/restartdemo`.
- FX3a — instrumentador x86-64 (`build-timeflow/`; blocos, diário, marcador de frame) **sem reservar
  registradores**: a fase começa com uma medição curta da solução (ex.: ponteiro do anel num slot de TLS) e para
  com alternativas se falhar. Anel em memória compartilhada: o asmdbg lê sem depurador e "Pausar e revisar" é
  uma flag conferida no marcador de frame (sem gdb nem Debug API). Critério: Brick Smash (cópia) a 144 fps e
  reconstrução validada como no spike 2.
  **Feito (diário 1.98)**: medição `docs/timeflow/MEDICAO3.md` (sem reserva: ~2 ns por registro, registradores
  salvos em slots TLS do TEB, fim de pedaço por página de guarda); instrumentador `core/timeflow/x64_instrument`
  (sobre `nasm -E`), runtime `core/timeflow/target/tf_runtime.c` (callback TLS, memória compartilhada, base mantida
  ao reusar pedaço, pausa no marcador), build `asmdbg timeflow build` em `build-timeflow/` (regra NASM pelo
  `asmdbg tf-nasm`), leitura `core/timeflow/x64_ring` → TfRecording; comandos `flow_x64_start/status/pause/
  resume/stop`; exemplo `examples/timeflow64`.
- FX3b — tela (PrintWindow 30/60 por s, sincronizada por frame) e painel de dados para console; Gravar F6 com
  opções, janela ao vivo e salvar `.tflow`. Critério: programa mais rápido e mais lento que a taxa sem erro e um
  programa de console mostrando dados.
  **Feito (diário 1.99)**: captura `base/window_capture` + `timeflow/screens` (pedaço SCRN), painel de dados,
  `flow_x64_start {screen}`, `flow_x64_live/mark/suggest`, TimeFlow `--live`, opções do Gravar no asmdbg.
- FX3c — validação nos casos reais: caso 1 com o critério abaixo; caso 2 como investigação (relatório do que se
  viu, não critério de aprovação). **Dividida pelo usuário em 2026-12-22** (o A × B ainda recusava x86-64):
  FX3c1 = A × B e divergência em x86-64 testados num exemplo com o padrão do contador; FX3c2 = Brick Smash.
  **FX3c1 feita (diário 2.00)**: fatos estáticos x86-64 (`server/timeflow_x64_facts`), nomes repetidos entre
  unidades como `nome@unidade`, rótulos de código no endereço da instrução, `flow_segments/compare/compare_at`
  para x86-64, A × B no TimeFlow (capturas A e B lado a lado; console: painel de dados do lado ativo),
  exemplo `examples/restartdemo64`.
  **FX3c2 feita (diário 2.01)**: caso 1 numa cópia do Brick Smash gravado de ponta a ponta (derrota, reinício,
  lançamento) e encontrado pelo A × B alinhado por `GameStart`; para chegar lá foram corrigidos o marcador de
  frame relativo (resolvido no projeto; arquivo inexistente ou linha sem instrução = erro), a detecção automática
  que lia as cópias instrumentadas de `build-timeflow/` (quase nenhum fato no x86-64 sem asmdbg.toml), e o A × B
  ganhou a **escrita desviada** (`moved`: a mesma instrução, com o endereço vindo da variável divergente, escreveu
  em lugares diferentes em A e B). Caso 2: o próprio A × B apontou `destroyed_bricks` herdado da partida perdida;
  confirmado numa gravação (vitória com 5 tijolos de pé).
- FX4 — projetos C (gcc -S → mesmo instrumentador; medição curta antes, alternativa registrada se não der),
  escritas de DLLs ("possível escritor" pelas chamadas que recebem o endereço; leitura exata na pausa),
  instalador com `TimeFlow.exe`, associação `.tflow` e release. **Dividida pelo usuário em 2026-12-22**: FX4a =
  projetos C; FX4b = escritas externas + pendências da FX3c2; FX4c = instalador, associação, release.
  **FX4a feita (diário 2.02)**: medição `docs/timeflow/MEDICAO4.md`; regra `asmdbg tf-gcc` no `build-timeflow`
  (`gcc -S -masm=intel -g`, texto do gcc instrumentado no lugar e montado pelo GNU as, mesmos registros e mesmo
  `.tfmap` do NASM via `timeflow/x64_emit`), texto NASM de cada unidade C para os fatos, exemplo
  `examples/restartdemoc` (C + NASM).
  **FX4b1 feita (diário 2.03)**: as quatro pendências da FX3c2. **FX4b2 feita (diário 2.04)**: em cada pausa ao
  vivo o núcleo compara a memória real do programa com a reconstruída; cada diferença vira uma escrita "fora do
  código do projeto" no ponto pausado (valor exato dali em diante) com o intervalo em que aconteceu, e o "possível
  escritor" = chamadas para fora do projeto que receberam o endereço (fato estático PASSED, também através de
  funções do projeto que repassam o endereço, como os wrappers SysV) e instruções que o diário não vê, executadas
  no intervalo, com a DLL pelo import do executável.
  **FX4c feita (diário 2.05)**: instalador 0.7.0 com o `TimeFlow.exe` na pasta do programa, `.tflow` associado a ele
  (desinstalador remove a associação da própria instalação) e a falha antiga do teste ao vivo resolvida (harness
  fora de um laço de mensagens).
- FX4d — **pedida pelo usuário em 2026-12-23 (diário 2.07), antes da FX5a**. Relato dele, com o x86-64 ao vivo:
  gravou, "Pausar e revisar", fechou o programa (a gravação parou sozinha e abriu a revisão), comparou A × B,
  saiu pelo ⇄ e salvou; fechou o TimeFlow e reabriu o arquivo (mesma sessão do asmdbg).
  1. Ao sair do A × B pelo ⇄ (sai "tecnicamente"), a janela fica presa na função atual: não volta a mostrar a
     gravação inteira. Além de corrigir, a saída tem de ser visível ("✕ Gravação completa" no topo, Esc, e
     "gravação inteira" no menu dos cartões A/B; hoje só o mesmo ⇄ sai, sem dizer).
  2. O arquivo salvo depois disso reabriu como se estivesse comparando, só com um trecho. Medido nesta conversa: o
     núcleo não corta (abrir → flow_compare → flow_save → reabrir dá base 0 e o fim original, sem marcas, num .tflow
     de arquivo); falta reproduzir pelo caminho dele (gravação ao vivo pausada e depois terminada, A × B, sair,
     salvar) — suspeitas: o que o núcleo salva de uma gravação ao vivo depois de pausar/continuar/terminar, ou
     estado da janela que vai para o arquivo (marcas/trechos automáticos).
  3. Clicar nos quadradinhos do FLUXO não faz nada (o código tem `FlowLanes.RunClicked` → `MoveTo(r.Tick)`;
     descobrir por que não move — tick do nó, alvo do clique ou o painel atualizando por cima).
  4. A × B pela forma (b), escolhida pelo usuário: **uma faixa com a gravação inteira** e as passagens pela
     função de alinhamento marcadas nela; dentro de uma passagem, A e B alinhados como hoje; fora delas, o fluxo
     segue normal (quem joga, perde e reinicia vê a função chamada duas vezes na sequência real). O corte de
     500 mil pedaços por trecho deixa de esconder o resto (hoje só um aviso no Estado).
  Critério: cada um dos quatro com teste no harness C# (e no núcleo quando a causa estiver lá), reproduzindo o
  caminho do usuário com um exemplo x86-64 ao vivo; capturas da janela conferidas.
  **FX4d feita (diário 2.08)**: exemplo `examples/restartlive64` (o defeito do restartdemo64 em N rodadas com
  `Sleep` por frame: dá tempo de pausar, continuar e ver o programa terminar). (1) saída visível: botão
  "✕ Gravação completa" (Esc; nunca perde o rótulo no topo), "✕ Gravação inteira" no menu dos cartões A/B, C
  comparando sai; a mensagem do A × B não fica mais na linha do tempo depois de sair. (2) núcleo conferido pelo
  caminho dele (ao vivo → pausa → continua → fim → A × B → sair → salvar → reabrir = mesma base/fim, sem
  comparação); a causa visível era o modo Gravação rotulado como "A" (cartão "A · programa", "A" grande na linha
  do tempo, coluna "A" no Estado, "A  " na última escrita, "passagens · A"): parecia um A × B com um lado só.
  Agora só aparece A/B comparando; o cartão e o título passam ao arquivo depois de Salvar. (3) defeito real: com
  nós juntos as margens de clique se sobrepõem e o primeiro da lista vencia, então o clique ia ao nó ANTERIOR e
  o fluxo recentrava (num laço repetido o desenho voltava igual); agora vale o nó de centro mais próximo e o nó
  clicado vira o atual sob o mouse (também no fluxo do A × B). (4) A × B = uma linha do tempo com a gravação
  inteira: as passagens pela função de alinhamento (ou trechos entre marcas) marcadas "1ª, 2ª…"; o cursor anda
  pela gravação toda; dentro da parte alinhada de A ou B o fluxo, as telas e o Estado mostram A e B; fora deles
  e depois do corte de 500 mil pedaços (listrado), o fluxo normal e B = "—". Núcleo: `flow_compare` devolve
  `aligned {a,b: {from,to}}` e aceita `max_runs` (testes); `tf_compare_build_with`, `TfSide.aligned_to`.
- FX4e — **pedida pelo usuário em 2026-12-23 (diário 2.10), antes da FX5a**.
  1. **Seletor do marcador** no ▾ do Gravar (hoje só ⧗ Sugerido, ↦ Linha do cursor e ∅ Nenhum): lista dos laços
     que a análise acha (o sugerido primeiro, marcando os que chamam a função que mostra o frame, ex.
     `SDL_RenderPresent_sysv`) e uma opção manual de **arquivo + linha** (escolher o arquivo do projeto e a
     linha), além de linha do cursor e nenhum. Núcleo: `flow_x64_suggest` passa a devolver os candidatos
     (hoje devolve só o melhor de `frame_marker_suggest`).
  2. **Overlay da tela**: estava no mockup v3 aprovado (`docs/design/asmdbg TimeFlow v3.html`: chips "valores
     fixados", "mudanças", "rastro", "fantasma de B" sobre a captura) e não foi implementado por nenhuma fase nem
     registrado como pendência. **Forma escolhida pelo usuário**: genérica, para qualquer projeto — **sem
     posicionar por coordenadas** (o asmdbg não sabe quais variáveis são x/y); os valores (fixados no Estado e os
     que mudaram no frame) ficam **ao lado da tela, com linhas ligando ao objeto a que se referem na imagem**
     ("tudo de bola aponta para a bola"): referência, não posição. **Decidido (2026-12-23, diário 2.11)**: o
     objeto da imagem é indicado pelo usuário clicando no ponto da captura para cada grupo de valores (ex.
     `balls`); o ponto fica fixo na tela, não segue o objeto. Rastro sem coordenadas = a série do valor ao
     longo do tempo; fantasma de B = o valor de B ao lado do de A. O overlay deixa claro quando a imagem é de
     uma captura anterior ao ponto (valores do tick exato, imagem da captura mais próxima). A decidir na
     abertura: só o agrupamento (por símbolo/struct) e onde o ponto clicado fica guardado (por projeto e no
     `.tflow`).
  Critério (proposto): seletor com teste no harness (laços, manual, salvo por projeto, Gravar usa a linha
  escolhida); overlay com teste no harness numa gravação com janela (examples/timeflowgui) e capturas
  conferidas; nada específico do Brick Smash.
  **Decidido na abertura (2026-12-23, diário 2.12)**: tudo numa sessão; um grupo por símbolo fixado, com
  "juntar ao ponto de…" para pôr outros fixados no mesmo grupo; o estado da janela (fixados, grupos e pontos,
  camadas) vai no `.tflow` (pedaço `VIEW`, sem trocar a versão) e fica lembrado por programa
  (`timeflow-views.json` ao lado das preferências), para a próxima gravação do mesmo programa já abrir com ele; o
  do arquivo tem prioridade.
  **FX4e feita (diário 2.12)**: núcleo `frame_marker_candidates` (um por rótulo, o que mostra o frame primeiro,
  depois o mais largo) e `flow_x64_suggest` com `candidates` (o melhor continua no topo); `flow_save {view}`,
  `flow_open`/`flow_view` devolvem `view`. Gravar ▾: ⧗ Sugerido, ☰ Laços (N) ▾, ✎ Arquivo e linha… (arquivos do
  projeto + linha conferida), ↦ Linha do cursor, ∅ Nenhum. TimeFlow: coluna de caixas ao lado da captura, linha
  tracejada até o ponto clicado, chips valores fixados / mudanças / rastro / fantasma de B, "mudou neste frame"
  para o que não está em grupo, aviso de captura anterior. Só nas capturas x86-64: a tela DOS (DosScreenView, do
  AsmdbgUI) não tem overlay.
- FX5 — **redefinida em 2026-12-23 (diário 2.06)**: só a regra preditiva. A simulação sem executar (fluxo
  simulado e "e se" a partir de um ponto gravado) foi **descartada**: o gravado já responde com valores reais o
  que ela responderia, e num jogo os desvios dependem de entrada, tempo e bibliotecas, que a simulação teria de
  tratar como desconhecidos. A regra preditiva é a única parte que nenhuma gravação faz (avisa antes de o erro
  ser visto) e fica no catálogo estático do asmdbg (REGRAS.md + corpus), não no TimeFlow.
  **A regra (proposta)**: uma variável global usada como índice, endereço ou condição de laço numa função, cujo
  valor na entrada dessa função difere entre dois caminhos possíveis do programa que chegam até ela (ex.:
  inicialização → partida × derrota → reinício → partida), sem ser reescrita no caminho antes do uso. O achado
  mostra os dois caminhos (cadeia de chamadas e desvios), o valor em cada um, a escrita que define cada valor e o
  uso. Categoria mais próxima nos catálogos públicos: inicialização imprópria (CWE-665), com o índice como
  consequência (CWE-129); confirmar na FX5b. Validação: caso 1 do Brick Smash numa cópia sem
  `mov dword [ball_counter], 0` (achado esperado) e o Brick Smash atual (nenhum achado).
  **Limite conhecido**: a análise de valores atual (`analysis/values`) é por função, só registradores, sem
  contexto de chamada; os fatos (`analysis/facts`) já dizem uso como índice/endereço/condição por instrução. Falta
  saber o valor de uma global na entrada de uma função por caminho de chamada — é o que a FX5a mede.
  - FX5a — medição curta, só leitura de código + protótipo descartável fora de `core/` (como MEDICAO4): no caso 1,
    dá para obter, com o grafo de chamadas e as escritas de constantes em globais, "ball_counter = 0 por este
    caminho, 1 por aquele" na entrada do laço? Quanto custa no Brick Smash inteiro e quantos achados (verdadeiros e
    falsos) sairiam no fixture `bricksmash_c524549` e no vivo? Como o caminho de reinício aparece no código (chamada
    direta, máquina de estados por variável, ponteiro de função)? Resultado em `docs/timeflow/MEDICAO5.md` com a
    decisão: seguir para a FX5b como está, reduzir o escopo, ou parar.
    **Resultado (2026-12-24, `docs/timeflow/MEDICAO5.md`)**: dá para obter os dois caminhos e valores no caso 1;
    recomendação = seguir com escopo reduzido (versão N5: só contador de laço em memória "puro" que chega ao laço
    com a sobra de outra passagem). A regra como proposta acima (qualquer índice/condição com valor diferente)
    dá 3 falsos no Brick Smash vivo e foi descartada na medição.
  - **FX5b concluída e aprovada (2026-12-24)**: regra LOOP001, `core/analysis/loop_counter` (ver REGRAS.md e o diário).
  - FX5b — a regra no núcleo (ID novo no catálogo, REGRAS.md, corpus bad/good, teste de sincronia, explicação no
    relatório e na UI), se a FX5a indicar que vale.

Casos reais de teste para FX (Brick Smash vivo, somente leitura; não corrigir nada no Brick Smash, só entender
a causa e usar como validação):

1. **Bola sem velocidade depois de perder e reiniciar**: tudo parece normal, mas ao apertar espaço para lançar a
   bola ela muda de estado e não se move. Na FX: gravar a primeira partida e a partida reiniciada, comparar os
   fluxos até o lançamento e mostrar qual escrita da velocidade acontece na primeira e falta na segunda; na FX2,
   simular a partir do reinício e mostrar a velocidade lida no lançamento. Critério: o asmdbg leva o usuário à
   causa sem depurar à mão.
   **Causa conhecida (o usuário achou e corrigiu em 2026-12-16)**: faltava `mov dword [ball_counter], 0` em
   `src/game.asm` (hoje linha 107, antes do laço que usa `ball_counter`). Só no fluxo de derrota `ball_counter`
   chegava ali valendo 1, e a velocidade era gravada na bola errada; vencendo a partida o erro não ocorria. Para
   validar a FX use uma CÓPIA do Brick Smash numa pasta bem longe do original (nunca dentro de
   `Documents/ASM/Brick Smash`) e retire a linha só na cópia; o critério vira: o TimeFlow mostra `ball_counter`
   0 × 1 no mesmo ponto e liga isso à escrita da velocidade no lugar errado.
2. **Erro aleatório ainda não entendido**: o Brick Smash às vezes falha sem padrão aparente. Investigar com
   FX1/FX3 (gravações de execuções com e sem o erro, comparação de fluxos) e avaliar uma regra ou cenário que
   preveja esse tipo de falha (ex.: depende de uma ação anterior, mas nem sempre).

Decisões ainda abertas: ordem C2/C3 pode trocar se o usuário preferir começar pela análise. O pytest foi
decidido na C8c (diário 1.81): fica como harness só de desenvolvimento, com a versão Python congelada como
oráculo dos testes diferenciais.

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
- (P3, resolvido) SDL3 no Linux compilado do fonte só tem vídeo com os headers de X11/Wayland:
  o CMakeLists gerado avisa no configure (SDL_X11 e SDL_WAYLAND desligados) com os pacotes de
  Debian/Ubuntu e Arch. No WSL archlinux o fonte compilou com X11 e o sample rodou.
- (P1, medido) Toolchain próprio: ~320 MB baixados, ~830 MB instalados (WinLibs sem LLVM 263 MB ->
  773 MB sem cmake/ninja/nasm/doxygen/cppcheck/docs; CMake 54 MB; Ninja e NASM < 3 MB). No CLion
  eram ~1,1 GB.
- (X7) Linker OMF próprio: cobre o que o NASM gera (LEDATA/LIDATA, FIXUPP com threads, grupos, COMDEF,
  públicos/externos); sem bibliotecas .LIB, overlays nem segmentos absolutos (`segment x absolute=`).
- (X1) Emulador DOS: .COM e (X7) .EXE; 8086/80186 e (X8) 386 em modo real (sem 486+, sem modo protegido, sem
  x87, sem modos EGA/VGA planares); programas
  que dependem disso param com a explicação. Teclado de hardware (INT 9), PIT, PIC e alto-falante desde a X6. Velocidade
  medida ~750 mil instruções/s (Python 3.14): texto e laços curtos rodam na hora, jogos em modo 13h
  com muito trabalho por quadro ficam lentos.
- Os casos do corpus marcados "antigo" foram reconstruídos a partir do `git diff` atual do
  Brick Smash e do catálogo da sessão 0, com os nomes da API atual; não são cópias
  literais de um commit.

## Dúvidas abertas (para o usuário responder)

0. (P5) Instalar `dist/asmdbg-setup-0.8.0.exe` numa conta ou VM limpa (sem Python, .NET e CLion) e
   conferir: criar projeto GUI pelo botão Novo, Executar (baixa as ferramentas) e depurar. Aqui foi
   simulado com PATH só do Windows, sem variáveis do Python/.NET e sem CLion.

1. (F2, resolvida na R1) STK004 do `Continue` compartilhado: continua aviso (um por salto); o
   objeto do achado é o label, então `"src/ball.asm:Continue" = "STK004"` suprime os 11 de uma vez.
2. (F2) `call` indireto (`call rax`/`call [x]`) é tratado como destino externo com
   `default_abi` (alinhamento checado). Ok?
3. (F3) O leitor de protótipos é próprio (sem libclang, nenhuma dependência nova); cobre o
   wrapper e headers simples. Instalar `libclang` (pip) para headers complexos do SDL, ou
   manter assim?
4. (F4) Abrir o SARIF no CLion (plugin SARIF/Qodana) e no VS Code (extensão SARIF Viewer)
   não dá para conferir daqui: gere com `asmdbg check ... --format sarif -o asmdbg.sarif`
   e confira se as marcações aparecem. Existe um segundo projeto NASM real para validar,
   além do `examples/crashdemo`?
5. (F4, resolvida) HYG004 "global sem definição" existe e acusa `global LoadWAV`.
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

10–14. (D1–D4, resolvidas em 2026-11-30 pelo usuário) Visualizador pintado à mão, sem WebView,
    tudo nativo. Exemplos só mostram como chamar a função: C = exemplo da doc oficial (ou a chamada
    do protótipo quando a página não tem), NASM = chamada mínima gerada do protótipo; nada de
    exemplo novo, sem comentários, sem exemplo executável. NASM em SysV, sem wrappers, exceto Win32,
    que só existe na ABI Win64 e por isso usa Win64. Win32 só o básico de janelas/botões. SDL3 +
    ttf + mixer + image. Todo o texto da doc em inglês (a interface do app continua em português).
    Fontes e licenças conferidas: manual do NASM (BSD-2), cppreference (CC-BY-SA 3.0 / GFDL,
    html-book oficial), sdlwiki (CC-BY 4.0), MicrosoftDocs/sdk-api (texto CC-BY 4.0, código MIT);
    todas exigem atribuição (página de licenças da D1). SQLite do venv tem FTS5 (3.50.4).

15. (X5–X8, sessão autônoma de 2026-12-11) Decisões tomadas sem perguntar, para confirmar:
    a) X7 "obj + linker": o linker OMF foi escrito no projeto (`asmdbg/dos/omf.py`), sem baixar linker de
       terceiros (nada a baixar, mapa exato dos segmentos para o depurador). Se preferir um linker externo
       (ALINK/WLINK), dá para trocar só o passo de link do `build_exe`.
    b) X6: a fonte 8x16 vem da 8x12 OEM do Windows (`vgaoem.fon`) centrada; Windows sem página 437 OEM
       (ex.: instalação em outro idioma) mostra a fonte de tela. Conferir na sua máquina a Tela DOS.
    c) X6: velocidade 100% = 400 mil instruções/s (8086 de 4,77 MHz). Hoje o emulador faz ~750 mil/s.
    d) X8: o painel troca para EAX…ESP + FS/GS automaticamente na primeira instrução de 32 bits/FS/GS;
       não há botão para forçar 16/32.
    e) Conferir à mão (não testável daqui): som do alto-falante (`♪ Som`), teclas de hardware num jogo
       real, Novo projeto → DOS .EXE → Executar e o painel 386.

## Estado: fases F0–F9, revisões R1–R2, U1 (visual synthwave), E1 (editor básico), D1–D4 (docs offline: NASM, C, SDL3 e Win32), P1 (ferramentas próprias), P2 (novo projeto CLI), E3 (console do programa), E2 (erros clicáveis), E4 (navegação), P3 (projeto GUI SDL3), E5 (autocompletar), E6 (recursos menores), P5 (instalador), X1–X4 (depuração de DOS .COM no emulador próprio, com voltar no tempo), X5 (regras de DOS), X6 (DOS em tempo real), X7 (DOS .EXE), X8 (386 em modo real) concluídas

Próximas fases planejadas: X4–X8 (DOS avançado; plano aprovado em 2026-12-10, ordem X4 → X5 → X6, depois X7 e X8).
Outras sugestões de continuação: build do Brick Smash fora da árvore para validar o `asmdbg run`
no crash do UpdateHiScore; alerta de DLL duplicada no PATH; HYG004 (global sem definição).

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

### Sessão 5 — 2026-11-24 — R1 (revisão das regras existentes) — concluída
- Pedido do usuário: análise das regras existentes (sem regras novas) e depois todas as
  correções, com especificação sempre atualizada.
- Feito (base):
  - `Finding.subject` (objeto do achado) e `dedup_key()`: dois registradores na mesma linha são
    dois achados; supressão por nome.
  - `[suppress]`: alvo = `*`, linha, função ou objeto; arquivo com glob; chave sem `:` ou ID
    desconhecido = erro. `load_units` sem fontes = erro (antes dava "0 achados" com caminho errado).
  - `Program.function_abi`: `[[abi_rule]]` vale para a definição de funções (main = win64);
    asmdbg.toml de exemplo e autodetect da UI ganharam a regra de `main`.
  - `Program.jump_targets` e `MemoryRules.window`: heurísticas de array só olham o bloco que
    domina o acesso (para em label alvo de salto, jmp, call, ret).
- Feito (regras):
  - STK001: tail call indireto (`jmp rax`/`jmp [ptr]` com pilha vazia) checado como externo;
    mensagem conta as outras cadeias que chegam ao mesmo call (antes só a primeira aparecia).
  - STK002: um achado por função (antes um por call), `related` = causa + outros calls.
  - STK004: inclui label local de outra função (`Outra.x`) e outra unidade; objeto = label.
  - STK006: só tabela de saltos ou salto indireto com pilha não vazia.
  - STK007/STK008: escrita classificada por `writes_memory`; STK008 acusa escrita que cruza RSP.
  - FLAGS001: comparação consumida (Jcc/setcc/cmovcc/adc) não gera achado em `dec; jnz`
    seguinte (falso positivo confirmado); inc/dec preservam CF; lista de escritores completa
    (bsf/popcnt/shld/xadd/cmpxchg/BMI/ptest...); `related` = instrução intermediária.
  - ABI001/ABI004: salvar/restaurar por `mov`/`movdqu` em slot de pilha conta (falsos
    positivos confirmados no prólogo Win64 e em todo save de xmm6); callee de outra ABI que
    destrói callee-saved da função é acusado no call; um achado por local, com os registradores.
  - ABI003: tail call; `popf` deixa DF desconhecido; call limpa DF.
  - PRT003: xmm de parâmetro float nunca definido (e que não é argumento da função).
  - PRT004: retorno copiado para outro registrador (inclusive cópia de 32 bits); int32 testado
    em 64 bits.
  - Fluxo de valores: função sem ponto fixo não gera achados (antes: resultado parcial em silêncio).
  - MEM: larguras SSE/AVX por tabela + registrador vetorial (ymm = 32); MEM008 com tabela única
    (legacy SSE de 128 bits exceto os não alinhados; VEX vmovaps/vmovdqa/vmovnt*); MEM006 com
    offset dentro do campo (`[r + S.campo + 12]`); MEM007 compara com o elemento do campo
    (campo-array `resb 16` não é parcial) e só com tamanho explícito (como o plano previa);
    MEM003 com offset negativo; leitura/escrita por `writes_memory` (mul/div [mem] = leitura,
    xchg = escrita); MEM010 reconhece escala por shl/lea; `equality_only_index_guard` (código
    morto sem ID) removido.
  - HYG: known_externs com curinga; HYG004 também para global + extern do mesmo nome.
  - Catálogo: títulos com acentuação, fase "pós-F9" nas regras criadas depois da F9.
- Feito (testes e documentação):
  - Corpus para STK007, STK008, FLAGS001, ABI003, ABI004, MEM008, MEM010 (o teste "toda regra
    tem caso" estava vermelho) e regressões em STK004, STK006, PRT004; marcador `EXPECT` aceita
    IDs com mais de 3 letras (FLAGS001).
  - `tests/test_rule_hardening.py` (11 testes), `tests/test_docs_sync.py` (3).
  - Cópia congelada do Brick Smash c524549 em `tests/fixtures/`; listas de achados refixadas e
    conferidas no fonte (114 achados).
  - `docs/REGRAS.md` = especificação única; README com tabela completa (30 regras) e sintaxe
    nova de `[suppress]`.
- Verificado: `pytest` inteiro verde (599 passed); `asmdbg check` no Brick Smash vivo
  (2 achados reais em main.asm, ver "Achados conhecidos") e no crashdemo. Brick Smash não foi
  alterado (só leitura e `git archive` para stdout).
- Pendências: usuário decidir a correção de `main` no Brick Smash; MEM008 para símbolos de dados
  exigiria modelar o alinhamento de seção (não feito); ABI002 continua tratando registrador
  escrito por função asm interna como saída dela (decisão da F3 mantida; anotação explícita de
  saídas seria funcionalidade nova).

### Sessão 6 — 2026-11-24 — R2 (regras novas a partir do Brick Smash real) — concluída
- Pedido do usuário: analisar o Brick Smash vivo inteiro e transformar os problemas encontrados
  em regras genéricas que orientem a solução (sem corrigir o jogo e sem listar os problemas).
- Levantamento: montagem com `nasm -w+all` (saída só no scratch) e leitura completa em 4
  frentes paralelas (subagentes só leitura); cada classe aproveitada foi conferida no fonte.
  Ficaram de fora, por não serem detectáveis com confiança ou por não serem do asm: comentário
  que diverge do código, constante de contagem vs número de casos, laço que termina por
  igualdade, problemas de CMakeLists e de C (sprintf sem limite, wrapper variádico fixo),
  struct com tamanho não múltiplo de 4 (legal no x86), call desalinhado para função interna
  folha (não é erro pelo modelo da F2).
- Regras novas (16): CFG001-CFG004 (fluxo de controle), FLAGS002 (Jcc decidido), REG001
  (liveness interprocedural), RET001 (retorno indefinido), RES001-RES002 (recursos), MEM011
  (índice sem limites), DIV001 (divisor sem teste), HYG006-HYG008 (dado/wrapper sem uso),
  INC001-INC002 (includes). ABI002 estendida: argumento de call destruído por call anterior;
  call `void` deixa rax/xmm0 como lixo.
- Orientação de correção: `Rule.hint` para as 50 regras; sai no texto ("como corrigir"), no
  JSON (`hint`) e no SARIF (`help`); `REGRAS.md` e README ganharam a coluna "Como corrigir"
  (conferida por `test_docs_sync.py`).
- Correções de frontend achadas no caminho: linhas dos protótipos C (cparse contava as quebras
  de linha iniciais duas vezes); `reconcile` dava conflito de `%if` para include com guarda
  incluído duas vezes; `Directive.target` guarda o arquivo de cada `%include`.
- Corpus: 16 casos novos; `corpus_lib` aceita `markers` (.inc/.c) e `c_sources` por variante e
  `// EXPECT:` em C; o wrapper de `_shared` é tratado como biblioteca (HYG008 suprimido);
  artefatos de recorte dos casos antigos (dado/argumento/recurso que o trecho não usa) ficam em
  `[project.suppress]` de cada caso, pelo nome, todos conferidos como verdadeiros.
- Verificado: `pytest` inteiro verde (877 passed); crashdemo continua só com o STK001 esperado;
  cópia congelada c524549 com a lista nova fixada em `test_report.py`/`test_values.py`; Brick
  Smash vivo: 62 achados, os das regras novas revistos um a um no fonte (2 falsos positivos
  sistemáticos achados e corrigidos antes do fim: campos de `struc` contados como dados no
  INC002; REG001 duplicando ABI002 quando um call destrói o argumento). Brick Smash não foi
  alterado (só leitura; o `main.asm` foi corrigido pelo usuário durante a sessão).
- Pendências: RES002 sugere o nome do destrutor por analogia (ex.: Create→Destroy), sem
  conferir nos headers; RES001 não segue o ponteiro entre funções; MEM011 olha só o bloco que
  domina o acesso.

### Sessão 7 — 2026-11-24 — Design do visual da UI (só mockup, sem código de produção)
- Pedido do usuário: sugestões de layout 80/90 synthwave retro-terminal que deem vontade de
  usar a ferramenta, sem atrapalhar o uso; elementos puramente decorativos permitidos.
- Feito: `docs/design/asmdbg Synthwave Layouts.html` com 4 direções clicáveis (A Outrun,
  B Fósforo/CRT, C Vetor/HUD, D Turbo '89) sobre os painéis reais do MainForm, com código real
  do `ball.asm` da cópia congelada (valores de registradores e achados ilustrativos); depois
  `... v2.html` com a direção E (Outrun + registradores em blocos e torre de pilha RSP da Vetor)
  e as animações (sol com faixas descendo e brilho pulsando, reagindo ao estado; reflexo no
  logo cromado; pulso na linha do horizonte; rastro na linha atual a cada passo).
- Decisão do usuário: direção E aprovada (registrada em Decisões fechadas). Não implementar
  ainda; a aplicação no WinForms fica como fase U1.
- Verificado: mockups abertos no navegador (1600×900) sem erros de console; passo, F5 até o
  breakpoint, análise e crash simulados funcionam; capturas revisadas para sobreposição,
  contraste e cortes.
- Notas para a U1: fontes do mockup (Orbitron, JetBrains Mono) são OFL e precisam ir embutidas
  (PrivateFontCollection); ListView/TreeView com pintura própria; animações por timer, com
  opção de desligar; mapear cada token CSS para uma cor do tema C#.

### Sessão 8 — 2026-11-24 — U1 (visual synthwave no WinForms) — concluída
- Pedido do usuário: "Iniciar Fase U1" (aplicar a direção E aprovada na sessão 7).
- Feito (só `ui/AsmdbgUI`, nenhum código Python mudou):
  - `Theme.cs`: tokens do CSS do mockup (bg/panel/ink/mut/dim/line/acc/acc2/ok/warn/err, cur/sel),
    escala por DPI (todos os tamanhos em px do mockup passam por `Theme.S`), fontes OFL embutidas
    como recurso (Orbitron Bold/Black da League of Moveable Type, JetBrains Mono 2.304; carregadas
    com `PrivateFontCollection` + `AddFontMemResourceEx` para GDI+ e TextRenderer), preferências
    `decoração`/`movimento` e tamanhos dos painéis em `%LOCALAPPDATA%/asmdbg/ui-settings.json`,
    um único timer de 30 fps para todas as animações (parado com movimento desligado ou janela
    minimizada).
  - Controles com pintura própria no lugar de ToolStrip/TabControl/ListView/TreeView/SplitContainer:
    barra superior (sol listrado com faixas descendo e brilho pulsando conforme o estado, logo
    cromado com reflexo a cada 7 s, grupos de botões que viram só ícone quando falta largura,
    pílula PARADO/EXECUTANDO/CRASH/SEM PROCESSO, horizonte com pulso), painéis arredondados com
    cabeçalho Orbitron, abas com contador e barra de varredura durante a análise, tabelas,
    árvore de arquivos com selo de achados, registradores em blocos de 2 colunas (flash ao mudar),
    flags, XMM, anel RSP mod 16, torre "Pilha · RSP" por frame, detalhe do achado com "Como
    corrigir", explicação do crash com título, aviso passageiro (BREAKPOINT / ANÁLISE COMPLETA /
    CRASH), tremida no crash, tela de abertura, barra de status com os dois interruptores.
  - Editor: grade em perspectiva no rodapé, linha atual em gradiente com rastro a cada passo,
    clarão no breakpoint, valores dos registradores citados na linha atual e na anterior
    (`ecx = 0`), realce de sintaxe com as cores do mockup; edição, desfazer, salvar inalterados.
  - Layout da direção E: 4 colunas com vãos de 8 px arrastáveis (lateral, código, direita, torre;
    altura das abas de baixo; divisão registradores/pilha de chamadas).
  - Funções da F7/F8 todas mantidas; "Executar/Continuar" virou um botão só (F5) e "Reiniciar"
    ficou como botão de ícone (antes eram "Executar" e "Continuar").
- Verificado (UI compilada sem avisos e executada de verdade, entrada simulada por mensagens do
  Windows e capturas com PrintWindow revisadas): crashdemo aberto (achado STK001 na lista, selo
  na árvore, detalhe com "Como corrigir"), clique na margem cria breakpoint, F5 para nele com o
  aviso BREAKPOINT, F10/F11 andam e mostram `ecx = 0`, F5 até o crash (pílula CRASH, sol vermelho,
  explicação, pilha Render → Step → GameLoop → main, torre com os retornos), disassembly, pilha
  em memória, memória tipada (`current`), console gdb (`info registers rsp`), DLLs, verificação
  de alinhamento (1 violação), duplo clique no achado abre game.asm:36, aba Funções, arraste do
  vão salvo, janela 1280×760 (rótulos encolhem sem sobrepor), Brick Smash aberto pela pasta
  (62 achados, 16 .asm). Tela de abertura capturada. CPU com animações: ≈ 5 % de um núcleo sem
  processo e ≈ 10 % parado (sol animado); com movimento desligado, 0 %. `pytest` inteiro verde
  (877 passed). Brick Smash
  não foi alterado (só lido e aberto pela UI).
- Pendências: clique humano de conferência (Dúvidas 9); comentário de bloco `/* */` em C não é
  reconhecido pelo realce (já era assim antes da U1); textos vindos do backend (explain.py,
  mensagens das regras) continuam sem acento.

### Sessão 9 — 2026-11-24 — E1 (editor básico) — concluída
- Pedido do usuário: recursos básicos de edição (Shift+Tab, buscar, buscar no projeto, selecionar
  linhas pelo teclado e apagar, Tab/Shift+Tab na seleção), sem nada avançado (sem autocomplete).
- Feito (só `ui/AsmdbgUI`; nenhum código Python de produção mudou):
  - `CodeView`: colunas visuais com tab (parada de 4; cursor, seleção e clique certos em arquivos
    com tab), Shift + setas/Home/End/PgUp/PgDn, Ctrl+←/→ por palavra, Home inteligente,
    Ctrl+Home/End, Ctrl+L, Tab/Shift+Tab em linhas (espaços ou tab conforme o arquivo), Enter com
    indentação, Backspace até a parada de tab, Ctrl+Backspace/Delete, Ctrl+D, Ctrl+Shift+K,
    Alt+↑/↓, Ctrl+/ (`;` ou `//`; também a tecla `/` do ABNT2), Ctrl+C/X sem seleção = linha,
    Esc limpa a seleção, Shift+roda rola na horizontal, arrastar para fora rola, rolagem mínima
    para o cursor (vertical e horizontal), coluna lembrada ao subir/descer, undo limitado.
    API de busca: `FindNext`, `MatchInfo`, `ReplaceCurrent`, `ReplaceAll` (um Ctrl+Z desfaz),
    `SetSearch` (destaca todas as ocorrências; a atual com borda forte), `Select`, `GoToLine`.
  - Correção: editar e salvar acrescentava uma linha vazia no fim do arquivo (o texto era
    re-dividido mantendo a quebra final como linha extra). Também o cálculo da seleção por linha
    deixou de ser O(n) por linha pintada.
  - `FindBar.cs`: barra BUSCAR/TROCAR no topo do painel de código (Ctrl+F, Ctrl+H, F3/Shift+F3,
    contador "n de m", Aa, Substituir/Todos, Esc). Aba "Busca" (Ctrl+Shift+F) busca em todos os
    arquivos do projeto (os abertos com o texto não salvo), destaca o trecho e abre na ocorrência.
    Ctrl+G vai para a linha. `NeonButton.Active` (botão de alternância).
  - Testes: `ui/AsmdbgUI.Tests` (20 testes que dirigem o CodeView pelas teclas com os
    modificadores no KeyData, sem área de transferência) + `tests/test_ui_editor.py` (pula sem SDK
    .NET).
- Verificado: `pytest` inteiro 878 passed (inclui os 20 do editor); UI real no crashdemo: Ctrl+F
  abre a barra, "current" dá "4 de 5" com todas destacadas e F3 avança; no Brick Smash a busca
  "UpdateHiScore" dá 5 ocorrências em 2 arquivos e o duplo clique abre ball.asm:14 com a
  ocorrência selecionada. Atalhos com Ctrl/Shift/Alt foram conferidos pelos testes (teclas reais
  exigiriam a janela em primeiro plano). Brick Smash não foi alterado.
- Pendências: conferência manual dos atalhos pelo usuário; comentário de bloco `/* */` em C
  continua sem realce.
- Adendo (mesma sessão): ícone da aplicação `ui/AsmdbgUI/asmdbg.ico` (sol synthwave listrado,
  horizonte ciano e grade magenta; 16 a 256 px), gerado por `ui/make_icon.ps1`
  (`powershell -File ui/make_icon.ps1 -OutIco ui/AsmdbgUI/asmdbg.ico`). Vai no .exe
  (`ApplicationIcon`) e na janela (recurso embutido). Conferido: ícone na barra de título e no
  executável.

### Sessão 9 (cont.) — 2026-11-24 — correção: Parar/Pausar com o programa rodando
- Relato do usuário: executando o jogo sem breakpoint, "Parar" não funcionava e o jogo continuava.
- Causa (reproduzida com um programa em laço): o gdb rodava em modo síncrono, então com o alvo
  rodando não lia o `-exec-interrupt` (30 s sem resposta); o `kill` ficava na fila atrás do `run`
  pendente e nunca executava. Segundo problema no mesmo caminho: `cont` tinha timeout de 120 s,
  depois disso a UI mostrava "parado: timeout" com o jogo ainda rodando.
- Correção:
  - `gdb/session.py`: `-gdb-set mi-async on`; PID do programa guardado (`thread-group-started`);
    `terminate_inferior()` (TerminateProcess pelo sistema).
  - `gdb/mi.py`: `wait_event(timeout=None)` = sem limite (volta também se o gdb sair).
  - `ui/server.py`: executar/continuar pela UI sem limite de tempo; `kill` com o alvo rodando pede
    interrupção na hora e, se o alvo não parar em 1 s, encerra o processo pelo PID, destravando o
    `run` pendente.
  - UI: crash só quando o backend diz `crashed` (o SIGINT do Pausar aparece como "pausado", sem
    explicação de crash); Shift+F5 funciona com o programa rodando; a parada que o interrupt
    provoca no meio do Parar é ignorada; ao encerrar, registradores, pilha, torre, disassembly e
    local voltam a "sem processo".
- Verificado: `tests/test_server_stop.py` (2 testes com gdb real: pausar e depois parar; parar sem
  pausar) — falhavam antes da correção pelo mesmo motivo do relato; `pytest` inteiro 880 passed
  (os testes de gdb existentes continuam verdes com o modo assíncrono); UI real com o programa em
  laço: F5, Pausar → PARADO "pausado" (sol normal), F5, Parar → SEM PROCESSO e o processo some.

### Sessão 9 (cont.) — Executar compila antes, como o Debug do CLion
- Pedido do usuário: "Executar" ia direto para o .exe; deve compilar antes se algo mudou.
- Feito: `RunWithBuild` (Executar, Reiniciar, F5 sem programa parado) salva os editores
  alterados, encerra a sessão em curso (o .exe em depuração fica travado para o linker), roda
  `cmake --build <pasta>` (incremental) e só executa se a compilação passar; falha → aba Saída
  e aviso "BUILD FALHOU". Sem pasta CMake configurada executa direto. `Compilar` usa o mesmo
  `BuildAsync` com `--clean-first`. Continuar (programa parado) não compila.
- Correções achadas no teste: (1) projeto aberto antes do primeiro build: o .exe criado depois
  não chegava ao backend → comando novo `set_program` (troca o executável mantendo os
  breakpoints); (2) `autodetect` no Windows escolhia `.ninja_log` como executável quando a pasta
  de build ainda não tinha .exe (fallback de binário sem extensão, pensado para Linux).
- Verificado: 2 testes novos em `tests/test_server.py` (o do autodetect falha sem a correção);
  UI real num projeto CMake + NASM de teste: erro de compilação → não executa; F5 → compila e
  executa; `.asm` alterado → recompila só ele e executa a versão nova; sem mudanças → "ninja: no
  work to do" e executa.

### Sessão 9 (cont.) — cursor de redimensionar preso; filtro e ordenação nos achados
- Cursor: a moldura (`ShellLayout`) e o divisor dos achados (`SideBySide`) trocavam o próprio
  cursor para VSplit/HSplit nos vãos; os filhos sem cursor próprio herdam o do pai e, ao entrar
  num painel, a moldura não recebia mais MouseMove para voltar à seta. Correção: `NeonControl` e
  `Pane` com `Cursor = Default` explícito (não herdam) e as duas moldagens voltam à seta no
  MouseLeave/MouseUp.
- Achados: barra "Mostrar:" com um botão liga/desliga por severidade presente (contagem; montada
  a partir dos achados, então severidade nova aparece sozinha; hoje o catálogo só tem
  erro/aviso), selo da aba "mostrados/total"; ordenação pelo cabeçalho em qualquer coluna
  (severidade erro→aviso→demais, ID, arquivo e linha numérica, função, mensagem; clique de novo
  inverte; estável; a seleção acompanha). `NeonGrid` ganhou ordenação genérica
  (`AddColumn(..., sort:)`, `SortBy`, seta ▲/▼).
- Verificado: 4 testes novos em `ui/AsmdbgUI.Tests` (ordenação, clique no cabeçalho, nomes de
  severidade, filho não herda o cursor) e suíte inteira verde; UI real com o Brick Smash: SEV. ▲
  põe os 3 erros primeiro, desligar "aviso (59)" deixa 3/62, arquivo:linha ▼ ordena.

### Sessão 10 — 2026-11-25 — RES002 com MIX_Quit, fechar abas, plano P1–P5
- RES002: falso positivo relatado pelo usuário (MIX_CreateMixerDevice com MIX_Quit no Quit).
  A wiki do SDL3_mixer diz que MIX_Quit destrói MIX_Mixer/Track/Audio/Group/AudioDecoder;
  nova tabela `_TEARDOWN` em `analysis/resources.py` (só funções com documentação explícita;
  TTF_Quit diz que NÃO fecha fontes, então TTF_Font continua sendo acusado). Corpus:
  variante `good_teardown` do RES002 (RED antes da correção). Cópia congelada: RES002 4 → 1
  (sobra TTF_Font em HUD.asm:73); Brick Smash vivo: 0.
- Abas do editor: `NeonTabs.Closable` (X na aba, clique do meio fecha, clique direito com
  Fechar esta/outras/à direita/à esquerda/todas, opções sem alvo desabilitadas);
  `MainForm.CloseEditors` pergunta uma vez se houver alteração não salva. Menu escuro
  centralizado em `Theme.MakeMenu()`. Corrigida corrida antiga: duplo clique na árvore abria
  duas abas do mesmo arquivo (`_opening` com TCS de continuação assíncrona).
- INC001: dica e mensagem reescritas a pedido do usuário (não ficava claro qual arquivo editar,
  onde vai o %ifndef nem para que serve o %define). Agora dizem que a correção é no próprio .inc
  (não no .asm do %include), que a guarda envolve todo o conteúdo (comentários podem ficar acima),
  que o nome só marca "já incluído" e a mensagem aponta a 1ª inclusão (também em `related`).
  Teste em `tests/test_rule_hardening.py`.
- Plano decidido com o usuário (ver Decisões fechadas e fases P1–P5): asmdbg independente do
  CLion com ferramentas baixadas na primeira vez, opção CLion nas configurações, novo projeto
  com CMake pronto para Windows e Linux (Linux só compilação, responsabilidade do dev rodar),
  wrapper SysV e sample SDL como opções.
- Verificado: suíte Python 890 ok; `ui/AsmdbgUI.Tests` 30 ok (6 novos de abas); UI real no
  crashdemo: duplo clique abre uma aba, menu com 5 opções e "à esquerda" desabilitado na
  primeira aba, clique do meio e X fecham. Não conferido na UI real: a pergunta de arquivo não
  salvo e o clique nas opções do menu (cobertos só pelo teste do harness).

### Sessão 10 (cont.) — 2026-11-25 — B1 (aba Projeto e supressão pela UI) — concluída
- Pedido do usuário antes da P1: acesso a toda a estrutura do projeto com operações de arquivo e
  suprimir/remover supressão pelos achados. A aba Arquivos continua só com código.
- Backend: `.asmdbg/suppress.toml` (constante `SUPPRESS_FILE` em `config.py`) somado ao
  `[suppress]` do asmdbg.toml (`ProjectConfig.suppress` efetiva, `suppress_config`,
  `suppress_local`); `api.check(..., keep_suppressed=True)` marca `Finding.suppressed` com a chave;
  servidor: `check` devolve também os suprimidos (`suppressed`, `suppressed_local`),
  `suppress(key, rule, remove)` edita o arquivo (recusa ID inexistente, chave sem `:` e remover o que
  está no asmdbg.toml) e `reload` refaz a detecção mantendo sessão, breakpoints e executável.
- UI: `ProjectTree.cs` (árvore lida sob demanda, edição de nome na linha, F2/Del, menu) e `PathOps`
  (Remap, FnEscape, LooksLikeText); `MainForm.Files.cs` (criar/renomear/excluir para a Lixeira,
  editores/breakpoints/estado remapeados, recarga + reanálise, aviso de CMakeLists/asmdbg.toml que
  ainda cita o caminho antigo); `MainForm.Findings.cs` (menu do achado com 5 alcances de supressão,
  copiar, mostrar suprimidos, remover supressão). `MainForm` virou partial. `NeonTabs.TabPadding`
  (a lateral usa 6 para caber Arquivos/Funções/Projeto sem cortar). Na aba Arquivos o botão direito
  não abre mais o arquivo.
- Achados na conferência: a linha provisória de "novo arquivo" ficava na árvore depois de criar
  (corrigido, coberto por teste); menu sem margem de ícone não desenha "checked" (o item virou
  "Mostrar/Esconder suprimidos"); renomear `main.c` no crashdemo deixou o asmdbg.toml citando o nome
  antigo (o aviso passou a olhar também o asmdbg.toml).
- `tests/test_server.py::test_autodetect_clion_project` fixava 16 .asm no Brick Smash vivo; o usuário
  criou `src/materials.asm` e o teste quebrou. Agora compara com os .asm que existem.
- Verificado: pytest 898 ok (7 novos em `tests/test_suppress_ui.py`); harness 39 ok (9 novos). UI
  real numa cópia do crashdemo no scratch: aba Projeto, F2 + nome na linha renomeia (aba do editor
  acompanha, reanálise roda), menu da raiz com Renomear/Excluir desabilitados, Novo arquivo cria e
  abre, Del + "Sim" manda para a Lixeira e fecha o editor, suprimir pela linha grava a chave e zera a
  lista, "suprimidos (1)" mostra o esmaecido e "Remover supressão" volta o achado. Não conferido na
  UI real: renomear pasta com arquivos abertos e com breakpoints (coberto só pelo Remap testado).

### Sessão 10 (cont.) — mapa interativo de registradores
- Pedido: botão que abre `docs/register-map.jpeg` como área interativa dentro do app, com todo o
  conteúdo da imagem. Feito: `RegisterCatalog.cs` (dados: 68 nomes de GPR, ZMM/YMM/XMM 0–31, K0–K7,
  MXCSR, RIP, RFLAGS, segmentos, CR, DR, ST(0)–ST(7); bits dentro do pai, família, notas, ABI
  Win64/SysV, nome do valor no gdb) e `RegisterMap.cs` (`RegisterMapView` pintado em bitmap com
  áreas clicáveis, `RegisterBits` com a família alinhada por bit, bytes do valor atual e células de
  RFLAGS/MXCSR, `RegisterMapForm` com "Ir para"). Botão `Registradores` na barra; a janela é única e
  recebe os registradores a cada parada (`SetValues`).
- Textos da imagem traduzidos para português (a UI é toda em português). O "Vector Register 1" da
  imagem diz ZMM0/YMM0/XMM1 (erro da imagem); no mapa os dois registradores vetoriais têm seletor e
  os três nomes seguem o número escolhido.
- Revisão dos fatos antes de fixar: R8L é a notação da Intel; R8–R15 também por VEX/EVEX; no MinGW o
  long double é o de 80 bits do x87 (MSVC: = double); SIL sem REX = DH (DIL = BH, BPL = CH, SPL = AH).
- Achado na conferência: o TextRenderer ignora `TranslateTransform`; com rolagem as caixas andavam e
  os textos não. O mapa passou a pintar o conteúdo num bitmap e copiar o trecho visível.
- Verificado: harness 41 ok (2 novos: catálogo/fatias/família/ABI e "todo nome tem área clicável",
  seletor vetorial, layout estreito sem área fora da largura). UI real no crashdemo parado no crash:
  RAX = 8 com bytes 00…08, AH destaca o byte 15–8 e mostra 0x00, RFLAGS = 0x10216 com IF/AF/PF
  acesos; rolagem, legendas dos cartões e "Outros" sem vazamento.
- Desempenho (pedido do usuário: "ficou um pouco lento"). Medido no harness: ~450 ms por hover e
  ~540 ms na primeira pintura. Causa: o buffer era um Bitmap, e cada chamada do TextRenderer sobre
  Graphics de Bitmap converte a imagem inteira para HDC (~1,3 ms por texto; 300 textos = 383 ms;
  as pílulas custam 8 ms). Correção: buffer em `BufferedGraphics` (DIB do GDI, os mesmos 300 textos
  em 8 ms) copiado com BitBlt deslocado pela rolagem, e duas camadas: a base é pintada sem estado e
  só é refeita quando muda o tamanho ou o número do registrador vetorial; família, hover, seleção e
  botões ◀ ▶ são desenhados por cima, só nos itens afetados. Resultado: primeira pintura ~50 ms,
  hover ~1 ms. Testes novos: `TestRegisterMapPaintIsFast` (limites 300/40 ms) e
  `TestRegisterMapHoverAndSelectionPaintOverBase` (pixels: hover acende RBX e EBX, RCX não muda;
  XMM5 troca o vetorial da base). Na UI real: seleção alinhada antes e depois de rolar. O hover
  não dá para conferir por mensagem sintética (o WinForms recebe WM_MOUSELEAVE porque o cursor real
  não está em cima); ficou coberto pelo teste de pixels.

### Sessão 11 — 2026-11-30 — S1 (seções e montagem real: SEC001, SEC002, BLD001)
- Pedido: incluir `level_1.inc` em `main_menu.asm` quebrava a compilação sem mensagem, e o asmdbg
  não acusava nada. Causa (reproduzida numa cópia no scratch e reduzida por delta): o NASM 3.02
  monta a unidade com `-f win64`, mas com as flags do CMakeLists (`-g -Fcv8`) cai com 0xC0000005
  sem mensagem. Condições: `level_1.inc` não declara seção e é incluído antes de qualquer
  `section`, então `level_1_bricks` cai na `.text`; e `section .rodata` não existe no COFF: o NASM
  a cria com flags de código (0x60500020). Duas seções executáveis com linhas de arquivos
  diferentes derrubam o gerador CodeView. Trocar `.rodata` por `.rdata` OU pôr `section .data` no
  include resolve, cada um sozinho (conferido). O asmdbg não via porque só roda `nasm -E` e não
  conhecia as flags de debug (compile_commands desatualizado, autodetect sem flags).
- Feito: `NasmUnit.build_flags` (`-g`, `-F`, `-O` lidos do compile_commands; `nasm_flags` no
  asmdbg.toml; autodetect via `cmake_nasm_flags` no CMakeLists) e `build_args()`. Regras novas em
  `asmdbg/analysis/sections.py`: BLD001 (erro: monta cada unidade com as flags do build num
  temporário; erro do NASM na linha indicada; queda na linha 1, com nova montagem sem `-g/-F` para
  separar a geração de debug e as seções executáveis da unidade na mensagem), SEC001 (aviso: nome
  de seção desconhecido no COFF, só com dados), SEC002 (aviso: dados na `.text` antes de qualquer
  `section` escrita ou vindos de include sem seção; o `[section .text]` do `endstruc` é expansão e
  não conta). Corpus SEC001/SEC002/BLD001 (o BLD001 bad cai de verdade com o NASM 3.02); STK005 e
  PRT002 suprimem SEC001 pelo nome (`.rodata` é artefato do recorte). `asmdbg.toml` do repo ganhou
  `nasm_flags = ["-g", "-Fcv8"]`.
- Brick Smash vivo (só leitura): BLD001 em main_menu.asm:1, SEC001 ×5 (`.rodata` em audio, HUD,
  main_menu, score, window), SEC002 ×4 (level_1..4.inc:15; level_1 em main_menu e game). Cópia
  congelada: SEC001 ×6 fixados em test_report; sem SEC002 porque lá `materials.inc` declara
  `section .data` antes dos levels.
- Verificado: pytest 971 ok. `asmdbg check --config asmdbg.toml --root <Brick Smash>` mostra o
  BLD001. Brick Smash sem nenhuma escrita (`find -newer`).
- Pendências: o caso BLD001 depende da queda do NASM 3.02; se um NASM novo corrigir o `-F cv8`, a
  variante bad precisa de outro gatilho (anotado no case.toml). A condição exata da queda não foi
  isolada (depende da ordem de seções/arquivos); a mensagem só descreve a unidade.

### Sessão 11 (cont.) — 2026-11-30 — S2 (HYG009: label local que esconde um global)
- Pedido: `.draw_bricks_menu` (render.asm) não desenhava nada. Causa (lida no fonte): main_menu.asm
  definia `level_brick_count`/`current_brick_count`/`current_brick_index` em `.bss` sem `global`;
  game.asm exporta os três e render.asm faz `extern level_brick_count`. O MainMenu gravava a cópia
  local, e o Render lia a de game.asm, que só o LoadLevel (estado IN_GAME) preenche: 0 tijolos. O
  usuário corrigiu (extern no main_menu). Nenhuma regra acusava: o dado local é lido e escrito.
- Feito: HYG009 (aviso) em `hygiene.py::shadowed_globals`: label (dado ou código) sem
  global/extern na unidade, com o mesmo nome de um global de outra unidade; `related` = definição
  global + externs das outras unidades. HYG001 ganhou dica quando o nome existe sem `global` em
  alguma unidade ("falta global X lá"). Corpus HYG009; 3 testes em test_rule_hardening.
- Verificado: pytest 991 ok. Na cópia de antes da correção (scratch) sai HYG009 em
  main_menu.asm:23-25; no Brick Smash atual (já corrigido) nenhum HYG009.

### Sessão 11 (cont.) — 2026-11-30 — Planejamento D1–D5 (documentação offline no app)
- Pedido: docs offline interativas com busca de NASM, C, SDL e Win32. SDL e Win32 com exemplos em
  NASM e C e um seletor único que troca todos os exemplos na hora.
- Feito: fontes e licenças conferidas, plano D1–D5 na tabela de fases, decisões em Dúvidas
  10–14, respondidas pelo usuário (visualizador nativo, exemplos só de chamada, NASM em SysV e
  Win32 em Win64, Win32 básico de janelas/botões, SDL3 + ttf + mixer + image). A fase de exemplos
  completos saiu do plano; Win32 virou D4.
- Sem código. Próximo passo: D1 numa sessão nova.

### Sessão 12 — 2026-12-03 — D1 (documentação offline: infraestrutura, visualizador nativo, NASM)
- Feito (Python, `asmdbg/docs/`): `sources.py` (fonte com versão, URL, SHA256, licença e atribuição
  fixas; `fetch` baixa para `<docs>/downloads`, aceita só o SHA256 fixado, refaz arquivo local
  diferente e recusa em `--offline`; pasta `%LOCALAPPDATA%\asmdbg\docs` ou `ASMDBG_DOCS_DIR`),
  `model.py` (modelo único de página + conversor de HTML simples para blocos h/p/list/table/code e
  spans texto/código/itálico/negrito/link), `nasm.py` (manual do NASM 3.02, `nasm-3.02-xdoc.zip`,
  BSD-2: uma página por capítulo/apêndice e por seção h3, e por subseção h4 no apêndice F; links
  internos viram `pagina#ancora`; termos exatos vêm dos `<code>` dos títulos, com peso maior quando
  o título define o termo ("`TIMES`: ..."), do índice remissivo e dos mnemônicos do apêndice F),
  `index.py` (SQLite: `pages`, `terms`, FTS5 unicode61; busca = termo exato, depois prefixo, depois
  bm25 com prefixo na última palavra; `lookup` só com termo exato para o F1), `build.py` (orquestra
  e gera a página `about/licenses` com fonte, licença, URL, SHA256 e atribuição). CLI `asmdbg docs
  build|search|page`. Servidor: `docs_status/docs_search/docs_page/docs_lookup`, atendidos na thread
  de leitura (não esperam o gdb, funcionam com o programa rodando).
- Feito (UI): `Docs.cs` com `DocPageView` (layout próprio por palavra, fontes Segoe UI para texto e
  JetBrains Mono para código, código em linha na mesma linha de base, listas, tabelas, blocos com
  destaque do editor via `CodeView.Colorize` e botão "Copiar", âncoras, links com hover) e
  `DocsPanel` (busca incremental com debounce, resultados, voltar/avançar com rolagem lembrada,
  Alt+←/→ e botões laterais do mouse, Licenças, estado "não instalada" com botão que roda
  `asmdbg docs build`). Aba "Docs" entre os editores (botão `Docs` na barra; fechar mantém
  histórico). F1 no editor: `CodeView.WordAtCaret` (inclui o `%`), `docs_lookup` na biblioteca do
  arquivo; sem termo exato abre o primeiro resultado da busca.
- Verificado: pytest 1026 ok (35 novos em tests/test_docs.py: conversor sintético, índice, SHA256
  e modo offline com `file://`, servidor, CLI e 24 buscas no manual real com o `urlopen` bloqueado,
  mais todos os links internos do manual real apontando para página e âncora existentes); harness
  C# 47 ok (layout/âncoras/links/cópia da página, histórico, busca/F1 com servidor falso,
  `WordAtCaret`). UI real (crashdemo): F1 em `mov` abriu F.1.3 com a busca preenchida; `%macro`,
  `bits` e a página de licenças renderizados sem sobreposição (capturas conferidas).
- Pendências: clique real nos botões `NeonButton` da aba (◀ ▶ ⌂ Licenças) não foi testado: o driver
  manda mensagens e o WinForms só dispara Click com o cursor real sobre o botão (a lógica está
  coberta pelo harness). Código em linha dentro de títulos sai com a fonte de código menor que a do
  título. O índice é refeito inteiro a cada `build` (D2–D4 entram no mesmo arquivo).

### Sessão 12 (cont.) — 2026-12-04 — D2 (documentação C: cppreference)
- Pergunta do usuário (sem código): exemplos do manual do NASM sem `bits` — são trechos; no
  `-f bin` o padrão é 16 bits (seção 8.1), e o `BITS` muda a codificação (conferido montando com
  e sem `bits 16`/`bits 32`).
- Fonte: html-book 20250209 do fork PeterFeicht/cppreference-doc (é o que a página Archives do
  cppreference indica como atualizado; o "oficial" parou em 2019), `.tar.xz` de 6,3 MB lido com
  `tarfile`, SHA256 fixado, CC-BY-SA 3.0 / GFDL. Só páginas `c` e `c/...` (sem `c/experimental`):
  618 páginas; build total (NASM + C) ~10 s, índice 12 MB.
- Feito: `asmdbg/docs/cppref.py` (árvore HTML própria e conversão direta para blocos: t-dcl vira
  "Defined in header" + tabela [declaração, marca, número]; t-par com nome em código; t-dsc com
  nomes empilhados e marcas por linha; t-rev com a marca no fim do parágrafo; t-sdsc; t-li vira
  lista com rótulos "1)", "5-8)"; dl/dd vira recuo; mjax só o texto alternativo; exemplo e saída
  como código c/text; navbar, "Run this code" e links vermelhos fora; links para C++ e páginas
  fora do pacote viram URL do site; âncora inexistente cai na página). Termos: nomes do título,
  nomes das declarações, palavras em negrito da sintaxe (`#include`, `for` nas páginas de
  linguagem com peso menor que a página da palavra-chave) e os nomes das listas t-dsc e do índice
  de símbolos. Cada página termina com o link para o original e a licença. Modelo: listas com
  `labels`, quebra de linha forçada (`<br>`) nos spans, `split_keyword` (o `#` inicial é do termo,
  âncora só depois). Página `about/index` (início da aba Docs: bibliotecas instaladas + licenças).
- Correção: o índice agora é lido para a memória (`deserialize`); antes a UI mantinha o arquivo
  aberto e o `docs build` (botão Instalar) não conseguia substituí-lo no Windows (achado com a UI
  do usuário aberta). O `write` tenta de novo por 3 s e explica se outro programa segura o arquivo.
- UI: F1 em `.c`/`.h` busca na biblioteca `c`; `WordAtCaret` em C junta o `#` da diretiva (aceita
  `#  define`); rótulos de lista pintados na margem.
- Verificado: pytest 1057 ok (31 novos em tests/test_docs_c.py: conversor sintético cobrindo cada
  estrutura, termos, índice, substituir o arquivo com o índice aberto, 23 buscas na referência
  real e a tabela de declarações do printf; os testes da D1 agora montam o índice real com todas
  as fontes baixadas e checam todos os links internos, NASM e C); harness C# 49 ok (rótulos de
  lista, `WordAtCaret` em C). UI real (cópia do exe com outro nome, para não tocar na UI aberta do
  usuário): F1 em `printf` no main.c abriu c/io/fprintf; strcpy com tabela de declarações e rótulos
  alinhados (capturas conferidas).
- Pendências: o índice do usuário em `%LOCALAPPDATA%\asmdbg\docs` ainda é só NASM (o zip do C já
  está em `downloads`): fechar a UI antiga e rodar `asmdbg docs build --offline` (ou reinstalar a
  UI com `asmdbg ui --build` e usar o botão Instalar). EOF/SIZE_MAX não têm página própria no
  cppreference e caem na página da lista (c/io, c/types/limits).

### Sessão 12 (cont.) — 2026-12-04 — D3 (SDL Wiki: SDL3, ttf, image, mixer; exemplos C/NASM)
- Fonte: repositório libsdl-org/sdlwiki (markdown) no commit 5428770519c6, zip do codeload do GitHub
  (5,5 MB) com SHA256 fixado; CC-BY 4.0, código dos exemplos em domínio público (SDL3/FAQLicensing).
  Só as pastas SDL3, SDL3_ttf, SDL3_image e SDL3_mixer: 5023 páginas (1670 funções). Build total
  (NASM + C + SDL) ~21 s, índice 39 MB.
- Feito: `asmdbg/docs/sdlwiki.py` (markdown próprio: títulos, parágrafos, listas aninhadas, listas
  numeradas separadas das com marcador, tabelas com `\|`, cercas de código, código/negrito/itálico
  sem quebrar `snake_case`, links por nome de página resolvidos na mesma biblioteca e depois nas
  outras, URL do wiki vira página interna, comentários HTML fora, rodapé de categorias com links);
  termos: nome da página, `#define` dos tipos e membros de enum (`@`). `asmdbg/docs/callgen.py`:
  leitura de protótipos e de typedef/struct/union/enum dos próprios blocos de sintaxe do wiki,
  layout de struct (alinhamento, arrays, aninhadas, unions), classificação System V por eightbyte e
  gerador NASM (inteiros/ponteiros em rdi..r9 com movzx/movsx para 1-2 bytes, float/double em xmm0-7,
  struct até 16 bytes em GPR/xmm por eightbyte, maior na pilha em qwords, 7º argumento em diante na
  pilha com `sub rsp, 8` quando ímpar, retorno em rax/rdx/xmm0/xmm1 ou ponteiro oculto em rdi,
  variádica com al, `call X wrt ..plt`; labels que colidem com palavras do NASM ganham `$`, lista em
  `nasm_reserved.txt` gerada do apêndice F; `result` vira `result_` se houver parâmetro com o nome).
  Também `nasm_win64` e `c_call` (o Win64 é para a D4, ainda sem teste). Bloco novo `example` no
  modelo (variantes C/NASM, `official`, `missing`); páginas de função: C oficial no lugar do bloco
  de "Code Examples" (46 páginas) ou a chamada do protótipo num "Example" logo depois da sintaxe.
  Funções `SDL_FORCE_INLINE` (16) ficam sem NASM com o motivo (não há símbolo para o call).
- UI: abas C/NASM no bloco de exemplo; a escolha é global (`Theme.DocsExampleLang`, evento
  `ExampleLangChanged`, salva em ui-settings), todas as páginas abertas trocam na hora; variante
  ausente mostra a outra com nota. F1 busca em `nasm,sdl3*` nos `.asm` e `c,sdl3*` nos `.c/.h`
  (filtro de biblioteca aceita lista e prefixo com `*`). Página inicial lista SDL3/ttf/image/mixer.
  Blocos de código quebram linhas longas (antes vazavam da caixa) e o "Copiar" dos blocos comuns só
  aparece com o mouse sobre o bloco (antes cobria o fim da primeira linha). Testes C# usam um
  ui-settings temporário (`ASMDBG_UI_SETTINGS`).
- Verificado: pytest 1081 ok (24 novos em tests/test_docs_sdl.py: layout/classificação, texto exato
  do SDL_CreateWindow, escalares, structs por valor em GPR/SSE/pilha, pilha com alinhamento,
  retornos, variádica, nomes reservados, markdown, exemplos, filtro de biblioteca e o critério da
  fase: os 1654 exemplos NASM do wiki real montam com `nasm -f elf64` sem aviso). O fixture do
  índice real foi para o conftest (escopo de sessão: um build por execução). Harness C# 50 ok
  (seletor global: clique na aba, outra página aberta, página nova, nota da variante ausente,
  arquivo de preferências). UI real (exe copiado com outro nome, ui-settings temporário):
  TTF_RenderText_Solid com sintaxe quebrada dentro da caixa, clique em NASM trocou o exemplo e a
  página seguinte (SDL_Quit) já abriu em NASM.
- Pendências: o zip do codeload do GitHub pode mudar de bytes se o GitHub refizer o arquivo; aí o
  SHA256 não confere e o build avisa (trocar a fonte por um release fixo, se acontecer). Exemplos
  NASM não foram linkados nem executados (critério é montar); a ABI foi conferida à mão em casos
  representativos (struct 16 bytes float/int, >16 na pilha, 9 argumentos, retorno em rax:rdx).

### Sessão 12 (cont.) — 2026-12-04 — D3: notas nos exemplos NASM
- Pergunta do usuário: o `wrt ..plt` é mesmo necessário, se no Linux tudo funciona sem ele? Conferido
  no WSL (Arch, NASM 3.02, binutils 2.47, gcc 16) com `call puts`: sem `wrt ..plt` o ld recusa em PIE
  (padrão do gcc) e em `-shared` (`R_X86_64_PC32 ... recompile with -fPIE`) e funciona com
  `-no-pie`, onde o ld cria a entrada da PLT sozinho; o Brick Smash linka com `-no-pie`
  (CMakeLists.txt:98), por isso funciona lá. Mesmo caso para `[label]` sem `default rel`
  (`R_X86_64_32S` recusado em PIE; NASM 3 avisa `implicit-abs-deprecated`).
- Feito, a pedido: notas por variante nos blocos de exemplo (`"notes": {"nasm": [[spans]]}`),
  geradas por `callgen.sysv_notes` conforme o que o exemplo usa: `wrt ..plt` (obrigatório em PIE e
  .so, opcional com `-no-pie`, link para NASM 9.10.3), `default rel` (idem, NASM 8.2), `movzx/movsx`
  (parece opcional pelo texto da ABI, mas código do clang depende: manter), `al` da variádica (não
  é opcional) e os labels de `.bss` (só representam os argumentos). Texto em inglês como o resto da
  doc. A UI pinta as notas dentro da caixa, abaixo do código, só na variante escolhida; trechos
  curtos de código não quebram no meio da linha.
- Verificado: pytest 1082 ok (teste novo das notas + notas no exemplo do importador), harness C#
  50 ok (nota só em NASM, link da nota, altura da caixa), captura do SDL_Init em NASM com as três
  notas dentro da caixa.
- Para a D4: escrever `win64_notes` no mesmo formato (ex.: `call [rel __imp_X]` versus `call X`
  com biblioteca de importação, shadow space que não é opcional).

### Sessão 12 (cont.) — 2026-12-04 — D4 (Win32 básico: janelas e botões, NASM Win64)
- Fonte: os repositórios MicrosoftDocs/sdk-api (1,1 GB) e MicrosoftDocs/win32 (420 MB) são grandes
  demais para baixar inteiros: `Source.files` novo = arquivos soltos pelo raw do GitHub em commits
  fixos (sdk-api 656e9656bfae, win32 bc82a65f74ef), cada um com SHA256; `fetch` baixa só o que
  falta e confere um a um. 43 páginas: as 19 funções do plano, WNDCLASSEXW, MSG, PAINTSTRUCT,
  CREATESTRUCTW, POINT, RECT, WNDPROC, WM_CREATE/COMMAND/PAINT/DESTROY/CLOSE, BN_CLICKED, os 9
  BM_*, Button Styles e Window Styles; mais a página índice `win32/index`. Mensagens e estilos
  vêm do repositório win32 (o sdk-api só tem funções e estruturas). CC-BY 4.0, código MIT.
- As páginas do sdk-api não têm o bloco de sintaxe (o site gera do header): as declarações estão em
  `asmdbg/docs/win32docs.py` (PROTOS com os nomes de parâmetro das páginas, STRUCTS, CONSTANTS) e
  um teste confere tipos, campos e valores com o `winuser.h`/`windef.h`/`libloaderapi.h` do
  mingw-w64. O teste achou que `MSG.lPrivate` só existe com `_MAC`: removido (a página lista o
  campo sem tipo); MSG continua com 48 bytes.
- Feito: conversor markdown + HTML embutido -> HTML -> blocos reusando `cppref._Conv` (títulos
  `-param`/`-field` viram "nome [in]", `-returns`/`-remarks`/`-see-also` com nome legível, `> [!NOTE]`,
  `<dl>` como recuo, tabelas markdown e HTML, links do Learn: página do pacote vira interna, versão A
  cai na W, `.md` relativo resolve na pasta, o resto vai para learn.microsoft.com). Página de função:
  Syntax gerado + "Example" (C oficial só se for C de verdade; o do CreateWindowExW é C++ e fica
  como bloco de código; senão a chamada do protótipo) com NASM Win64. Estrutura: "Definition" com a
  struct C e a `struc` NASM (preenchimento de alinhamento explícito em `resb`). Mensagem: o
  `#define` oficial (ou montado) e `equ`. Termos: nome, apelidos sem W (`CreateWindowEx`,
  `WNDCLASSEX`), constantes das tabelas (`BS_*`, `WS_*`, `SW_*`, `MB_*`) com `@`.
- `callgen.nasm_win64` revisto: inteiro menor que 8 na pilha vai por `mov eax`/`mov [rsp+n], rax` (a
  .bss mostra o tamanho real). Notas Win64 (`win64_notes`): `call [rel __imp_X]` x `call X` com
  biblioteca de importação, shadow space obrigatório, alinhamento de 16 antes do bloco (40 no
  prólogo), `default rel` (conferido: sem ele o ld do mingw recusa com
  `IMAGE_REL_AMD64_ADDR32` na base padrão e aceita com `--image-base=0x400000`), `movzx/movsx`
  dispensáveis no Win64, float duplicado no registrador inteiro na variádica; nota de `struc` e de
  `equ`. A nota de alinhamento entrou também no SysV. F1 busca `nasm,sdl3*,win32` / `c,sdl3*,win32`.
- Verificado: pytest 1106 ok (24 novos em tests/test_docs_win32.py: declarações x mingw, tamanhos,
  exato do CreateWindowExW, casos Win64 (struct por ponteiro, retorno oculto, variádica, 5º
  argumento float), notas, struc, critério da fase (todo exemplo NASM das funções, structs e
  constantes monta com `nasm -f win64` sem aviso), o exemplo do GetModuleHandleW linkado com o
  mingw e executado (handle != 0), conversor, download por arquivo e 12 buscas reais). Harness C#
  50 ok. UI real: WNDCLASSEXW com a `struc` na aba NASM.
- Pendências: o plano D1–D4 terminou. Exemplos Win64 só foram executados no caso do
  GetModuleHandleW (os outros abrem janelas ou dependem de estado). Ideia possível: `struc` NASM
  também para as structs do SDL (mesmo gerador), se o usuário quiser.

### Sessão 12 (cont.) — 2026-12-04 — análise: o que falta para usar o asmdbg sozinho (sem código)
- Pedido do usuário: o que falta para escrever e compilar projetos assembly/C só com o asmdbg.
  Achados no código: o build exige `CMakeCache.txt` configurado pelo CLion (`MainForm.cs`, "Abra/
  configure o projeto no CLion primeiro") e as ferramentas do CLion (P1); não há novo projeto (P2,
  P3) nem instalador (P5). Fora do plano: a saída do build é só texto na aba Saída
  (`ForwardBuildOutput`), sem lista de erros; o gdb não dá console próprio ao programa (sem
  `new-console`/`inferior-tty`), então um programa que lê o teclado não recebe entrada — não
  conferido na UI, a E3 começa reproduzindo; não há ir para definição, autocompletar, projetos
  recentes, Debug/Release, análise ao digitar nem recolher blocos.
- O usuário aprovou incluir tudo: fases E2–E6 na tabela, ordem nova em "Estado".
- Regra nova (Decisões fechadas): sem bibliotecas de terceiros no código, só a API do Windows e o
  que é nativo (stdlib do Python, .NET/WinForms). Conferido: runtime já sem dependências
  (`dependencies = []`, nenhum PackageReference nos .csproj, nenhum import fora da stdlib); o extra
  opcional `c = ["libclang>=18"]` do pyproject, que nenhum código usa (o leitor de protótipos é
  próprio), foi retirado.

### Sessão 13 — 2026-12-04 — P1 (ferramentas próprias, sem depender do CLion)
- Pacotes (asmdbg/toolchain/packages.py), cada um com URL, versão, tamanho e SHA256 fixos, baixados
  com urllib e extraídos com zipfile (só stdlib): WinLibs MinGW-w64 UCRT r3 (GCC 16.2.0, binutils
  2.47, GDB 18.1; sem LLVM; o zip também traz cmake/ninja/nasm/doxygen/cppcheck, que não são
  extraídos), CMake 4.5.1, Ninja 1.13.2 e NASM 3.02 dos lançamentos oficiais. Extração numa pasta
  `.part` com proteção contra caminho fora da pasta, marcador `.asmdbg-package.json` com o SHA256,
  zip apagado no fim, `licenses/README.txt` com licença e fonte de cada componente (GPL com link do
  fonte; texto da licença do CMake copiado). Pasta: `%LOCALAPPDATA%\asmdbg\toolchain`
  (`ASMDBG_TOOLCHAIN_DIR`).
- Provedor (toolset.py): `asmdbg` (padrão) ou `clion` (`settings.json` na pasta das ferramentas; só
  aceito se o CLion for achado em Program Files, %LOCALAPPDATA%\Programs ou Toolbox, o mais novo
  com MinGW; `ASMDBG_CLION_HOME` força/desliga). Com o CLion: gcc/gdb/cmake/ninja dele e NASM do
  asmdbg. Nada do PATH no conjunto. O gdb do servidor (`find_gdb`) e o NASM do analisador usam o
  provedor primeiro; o gdb roda com as pastas do toolchain na frente do PATH (dlls).
- Configure/build (cmakebuild.py): `cmake -S -B -G Ninja -DCMAKE_BUILD_TYPE=Debug` com
  CMAKE_C_COMPILER/MAKE_PROGRAM/ASM_NASM_COMPILER do provedor e compile_commands; escolha da pasta
  de build (ver Decisões). CLI `asmdbg tools status|install|use|configure|build`; servidor
  `tools_status`/`tools_provider` (inline). Sem NASM o projeto abre mesmo assim (fontes listadas,
  nota "NASM nao encontrado: baixe as ferramentas...").
- UI: botão e aba "Ferramentas" (provedor, tabela ferramenta/origem/versão/estado/caminho, baixar o
  que falta com progresso, pasta de build do projeto, licenças). Executar/Compilar: tools_status ->
  se faltar, abre a aba e pergunta se baixa -> `asmdbg tools configure` na primeira vez -> `cmake
  --build` com o PATH do provedor -> troca o executável para o que saiu da pasta de build
  (`PickBuiltExe`). Saiu a busca de cmake.exe no PATH/registro/CLion e a mensagem "configure no
  CLion primeiro". Executar fica habilitado num projeto CMake ainda sem executável.
- `examples/crashdemo` ganhou CMakeLists.txt (o build.py continua para os testes).
- Verificado: download real pela rede dos 4 pacotes (`asmdbg tools install`, SHA256 conferido);
  pytest 1116 ok com o gdb 18.1 do WinLibs no lugar do gdb do CLion (11 novos em
  tests/test_toolchain.py: catálogo, instalação/rejeição de SHA errado, zip-slip e pacote
  incompleto, provedor CLion falso, escolha do CLion mais novo, pasta de build, CLI/servidor, open
  sem NASM; critério real: PATH só com o Windows e sem CLion -> configura, compila e depura o
  crashdemo até o crash explicado com STK001; com as ferramentas do CLion compila e a pasta passa a
  ser dele). Harness C# 53 ok (aba Ferramentas, troca de provedor, PickBuiltExe). UI real (PATH
  limpo, sem CLion, NASM faltando): Executar abriu a aba Ferramentas, perguntou, baixou o NASM da
  rede, configurou, compilou e parou no crash (CRASH, main.c:16, explicação com game.asm:36).
- Pendências: escolha Debug/Release fica para a E6. Atualização de versão das ferramentas = trocar
  o catálogo (a versão nova vai para outra pasta; a antiga pode ser apagada à mão).

### Sessão 13 (cont.) — 2026-12-04 — P2 (novo projeto CLI)
- `asmdbg/newproject.py`: opções nome, pasta mãe, plataformas (Windows/Linux/as duas), main em asm
  ou C, wrapper SysV, sample, git init, asmdbg.toml. Gera CMakeLists (formato do NASM antes do
  `project()`, GLOB_RECURSE CONFIGURE_DEPENDS em src/, `-I includes/`, ramo WIN32 com `-DWIN32` e o
  wrapper, ramo Linux com DWARF e `-z noexecstack`; projeto de uma plataforma só para com
  FATAL_ERROR na outra), `includes/platform.inc`, o .asm (main.asm, ou `<nome>.asm` com `asm_main`
  quando o main é C), main.c, wrapper e asmdbg.toml com a ABI coerente (sem wrapper: interna =
  plataforma; com wrapper: interna sysv + regras main=win64 e *_sysv=sysv). CLI `asmdbg new`;
  servidor `new_project`; UI: botão "Novo" (Ctrl+N) com o assistente `NewProjectDialog` (campos e
  caixas pintados com o Theme, prévia do caminho/ABI, erro do servidor na própria janela, Enter
  cria, última pasta salva em ui-settings) que abre o projeto e o main.
- Achado e corrigido: com só .asm o CMake linkava pelo `ld` direto (sem CRT); agora `LINKER_LANGUAGE
  C`. Achado e corrigido no depurador: breakpoint na 1a instrução do `main` (onde o start para) era
  pulado ao continuar (o gdb passa por cima do breakpoint no pc atual); `Session.breakpoint_stop`
  transforma essa parada em breakpoint-hit (Session.run e servidor).
- Verificado: as 16 combinações com Windows (plataformas × main × wrapper × sample, metade sem
  asmdbg.toml para cair na autodetecção) geram, configuram e compilam com as ferramentas do asmdbg,
  rodam (saída e código 0), o analisador dá 0 achados e o servidor para no breakpoint do .asm e
  termina com 0; as 16 com Linux compilam no WSL archlinux sem aviso, rodam, saem PIE e com
  GNU_STACK RW (teste pulado sem WSL); todo .asm gerado monta em win64 e elf64 sem aviso. pytest
  1139 ok (225 s) e harness C# 55 ok. UI real: Novo -> nome + Enter -> projeto aberto com
  main.asm -> Executar configurou, compilou e terminou com código 0.
- Pendências: a UI real não teve o clique nas caixas do assistente (NeonButton não recebe clique
  sintético; coberto pelo harness). Projeto GUI (SDL3) é a P3.

### Sessão 13 (cont.) — 2026-12-04 — E3 (console do programa, executar sem depurar, argumentos)
- Reproduzido antes da correção: um programa que lê uma linha (`fgets`) ficava preso sob o
  depurador, porque herdava os pipes do gdb (stdin = comandos MI) e a saída dele chegava misturada
  pelo stream `@` do MI.
- Feito: `Session(new_console=True)` liga `set new-console on` (o programa ganha janela de console
  própria); padrão no servidor, `ASMDBG_NEW_CONSOLE=0` desliga (o conftest desliga para a suíte não
  abrir janelas; os testes da E3 religam). `run_nodebug` (inline): CreateProcess com
  CREATE_NEW_CONSOLE e o PATH do toolchain, evento `program_exited` com o código (e hex para códigos
  de exceção). Argumentos e pasta: `args`/`workdir` no asmdbg.toml e `.asmdbg/run.toml` (gravado
  pela UI, vale por cima), comando `run_settings` (ler/gravar, recusa pasta inexistente, fecha a
  sessão parada para a próxima execução já usar). UI: botões "Sem depurar" (Ctrl+F5, compila antes)
  e "Execução" (janela `RunSettingsDialog` com `ArgLine` split/join no estilo do terminal).
- Achado e corrigido: o `exit-code` do MI vem em octal ("011" = 9); o asmdbg lia em decimal
  (`_exit_code`).
- Verificado: pytest 1142 ok; tests/test_console.py (3): run.toml por cima do asmdbg.toml; programa depurado com
  breakpoint depois do `fgets`: teclas escritas no console dele (WriteConsoleInputW pelo
  AttachConsole) chegam, para no breakpoint, termina com código 9, argv/pasta certos e nada da
  saída dele no protocolo; sem depurar com argumentos salvos: código 3, argv e pasta certos. Harness
  C# 57 ok (ArgLine, janela de execução). UI real: "Sem depurar" abriu o console, a linha digitada
  chegou ("terminou com código 6"); "Executar" (com gdb) também ("terminou (código 9)").

### Sessão 13 (cont.) — 2026-12-04 — E2 (erros de compilação clicáveis)
- `ui/AsmdbgUI/BuildDiagnostics.cs` (leitor próprio, regex): `arquivo:linha[:coluna]: error|warning|
  note|fatal error:` (nasm e gcc; nota do gcc vai para o erro anterior), ld com linha
  (`arquivo:linha:(.text+0x..): undefined reference`), ld sem linha (objeto
  `CMakeFiles/alvo.dir/src/x.asm.obj` -> `src/x.asm`; só o nome `main.c:(.text+..)` -> busca no
  projeto), aviso do ld sobre objeto, `ld|collect2: error|warning:` sem arquivo. Caminhos C:/,
  /mnt/c/ (WSL) e relativos (pasta de build, depois raiz). `SymbolLine`: para o ld sem linha, a
  linha do `call`/uso do símbolo (pula extern/global/comentário). Duplicados (nasm repete por passo)
  saem.
- UI: aba "Erros" (selo com a contagem, vermelho se há erro), Enter/duplo clique abre na linha e
  coluna; `CodeView.BuildErrors` = marca na margem (junto dos achados) + sublinhado ondulado +
  texto no tooltip; build com erro mostra a aba Erros ("BUILD FALHOU · VER ERROS"); a lista é
  refeita a cada build (configure incluído).
- Verificado: harness C# 61 ok (4 novos com saídas reais gravadas: nasm 3.02 + gcc 16 + ld 2.47 do
  WinLibs no Windows e nasm/gcc/ld do Arch no WSL, com erro de instrução, símbolo não definido,
  avisos de overflow, undefined reference com e sem linha, DT_TEXTREL, collect2; ruído do ninja/
  cmake ignorado). UI real: build com 3 erros e 2 avisos -> aba Erros com 5 linhas, errs.asm com
  marca e sublinhado nas linhas 17 (erro) e 18 (aviso); Enter na linha de main.c:8 abriu main.c com
  o cursor na linha 8; build corrigido -> lista e marcas somem.
- Observado (anterior à E2, não mexido): arquivo aberto no editor e alterado fora do asmdbg não é
  recarregado sozinho; fica para a E6 (recarregar quando o arquivo muda no disco).

### Sessão 13 (cont.) — 2026-12-04 — E4 (navegação: definição, usos, histórico)
- `asmdbg/navigate.py`: índice a partir das tabelas do analisador (labels, locais com nome
  completo `Funcao.x`, equ, dados, struc e campos — o campo que o NASM também cria como label local
  fica só como campo —, global/extern com a linha original depois do %include), das diretivas
  (%define/%xdefine/%idefine/%assign..., %macro) e de uma leitura de texto dos .c/.h do projeto
  (função com corpo, #define, struct/union/enum/typedef; fora de external/ e cmake-build-*).
  `definition`: label local resolve pelo label não local que contém a linha; mesmo arquivo antes de
  global antes do resto; `Struc.campo`; %idefine sem diferenciar maiúsculas; no C só definições em
  C; só `extern` = externo. `references`: palavra inteira, sem comentário (`;` no asm, `//` no C,
  fora de string), label local só no trecho da função; marca a definição. Servidor `definition`/
  `references` com o índice em cache refeito quando muda o mtime de um arquivo ou a lista de fontes
  (~1 s para indexar o Brick Smash, consultas em ~2 ms).
- UI: F12 (pula e seleciona o nome; várias definições -> aba Busca), Shift+F12 (usos na aba Busca,
  definição destacada), Alt+←/Alt+→ (`NavHistory`: origem e destino de cada pulo, pulo novo
  descarta o que estava à frente, limite 100).
- Verificado: pytest 1147 ok (5 novos em tests/test_navigate.py: projeto de duas unidades + C com
  global entre unidades, `.loop` em três funções, campo de struc, %macro, %define, %idefine, função
  C chamada do asm, extern só declarado, usos com coluna/tamanho, comentário ignorado, lado C sem
  macros do NASM, índice refeito depois de editar). Harness C# 62 ok (NavHistory). No Brick Smash
  (só leitura): create_window -> window.asm:153, SDL_Init (asm) -> o %define do ramo WIN32,
  SDL_Init_sysv -> wrapper_sysv.c, current_state -> main.asm:10, `.sticky` -> State_Machine.sticky,
  SDL_Color.r -> SDL_structs.inc. UI real: F12 em `call Update` abriu game.asm com `Update`
  selecionado na linha 7 e a barra "Update: label em game.asm:7". Alt+←/→ e Shift+F12 não foram
  acionados na UI real (o driver não manda tecla com Alt/Shift); cobertos pelo harness e pelos
  testes do servidor.

### Sessão 13 (cont.) — 2026-12-04 — P3 (projeto GUI SDL3)
- `newproject`: tipo `gui` (CLI `asmdbg new --gui`, servidor `kind`, assistente com "Tipo: CLI /
  GUI (SDL3)"). CMakeLists (mínimo 3.24): Windows = `FetchContent` do SDL3-devel-3.4.22-mingw.zip
  oficial (URL + SHA256 fixos, DOWNLOAD_EXTRACT_TIMESTAMP), `find_package(SDL3 CONFIG PATHS
  <pacote>/cmake NO_DEFAULT_PATH)`, `SDL3.dll` copiada para o lado do exe (POST_BUILD); Linux =
  `find_package(SDL3 CONFIG QUIET)` e, sem ele, o fonte oficial 3.4.22 (SHA256) com aviso se ficou
  sem X11 e sem Wayland. `includes/sdl.inc`: constantes (SDL_INIT_VIDEO, SDL_EVENT_QUIT, tamanho do
  SDL_Event) e externs (com wrapper, `*_sysv` + %define no ramo WIN32; sem sample a lista fica
  comentada, para não dar HYG001/HYG003). Sem wrapper: `SET_ARG5`/`SET_ARG6` em platform.inc
  (pilha [rsp+32]/[rsp+40] na Win64, r8/r9 no SysV) e quadro `SHADOW + 24`. Wrapper GUI: uma
  função `*_sysv` por função do SDL usada. Sample: janela "asmdbg + SDL3" 800x600, laço
  PollEvent até SDL_EVENT_QUIT, cor de fundo, RenderClear/Present, SDL_Delay(16), destruir e Quit.
- Corrigido nos testes da P2: o lado Linux lia `run=$?` depois de uma substituição de comando (o
  status era o do `tr`/`grep`, não o do programa); agora guarda o código antes.
- Verificado: pytest 1158 ok (5 novos: arquivos GUI, todo .asm GUI monta em win64 e elf64 sem
  aviso (32), as 8 combinações main×wrapper×sample no Windows baixam o SDL3, compilam, a DLL vai
  para o lado do exe, o sample abre a janela (EnumWindows pelo título), WM_CLOSE -> sai com 0, sem
  sample sai com 0, analisador sem achados; no WSL as 8 compilam sem aviso com o SDL3 do sistema e
  o sample fica no laço até o SIGTERM e sai com 0). Conferido à mão no WSL o caminho do fonte
  (`-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON`): baixou, compilou o SDL com X11 e o sample rodou ligado
  ao libSDL3.so da pasta de build. Harness C# 62 ok. UI real: projeto GUI aberto -> Executar
  compilou (download do SDL), rodou sob o gdb com a janela aberta (EXECUTANDO); fechar a janela ->
  "terminou (código 0)".

### Sessão 13 (cont.) — 2026-12-04 — E5 (autocompletar e dica de assinatura)
- `asmdbg/complete.py`: contextos asm (início da linha, também depois de `label:` -> instruções e
  diretivas da lista do NASM 3.02 + %diretivas + macros do projeto; alvo de call/jmp/jcc/loop ->
  labels, locais da função como `.x`, funções, externs e, no `call`, as funções das bibliotecas;
  `[...]` -> registradores, dados, equ, define, campos; `Struc.` -> campos; demais operandos ->
  registradores, tamanhos e símbolos) e C (palavras-chave, definições C do projeto, funções/
  macros/tipos das bibliotecas). Ordenação: começa igual com a mesma caixa, sem caixa, contém (3+
  letras); depois tipo e tamanho. `LibCatalog` lê as páginas da documentação (nomes do título; no
  C os nomes listados juntos, ex. printf/fprintf) e decide as bibliotecas do projeto pelo texto
  (SDL, TTF_/MIX_/IMG_, nome Win32 inclusive `__imp_X`, user32). `signature`: protótipo da
  definição C do projeto ou da documentação; `arg_locations` por ABI (SysV com contadores int/xmm
  separados e pilha; Win64 posicional, 5+ em [rsp+32+8k]); notas de shadow space e variádica.
  Servidor `completions`/`signature` (inline) com o índice da E4 e o catálogo em cache.
- UI: `CodeView` ganhou `CaretColumn`, `CaretLineText`, `CaretPoint`, `LineHeight`,
  `KeyInterceptor`, `CharTyped` e `ReplaceBeforeCaret`; `Completion.cs`: `CompletionPopup` (lista
  pintada, tag colorida por tipo, até 10 linhas, abre para cima sem espaço), `SignatureTip`
  (assinatura, parâmetro atual sublinhado, registrador por argumento, notas) e
  `CompletionController` (atraso de 120 ms, filtro local enquanto o prefixo cresce, Ctrl+Espaço,
  Ctrl+Shift+Espaço, Enter/Tab/Esc/setas; C: `(` abre, `,` avança, `)` fecha).
- Verificado: pytest 1163 ok (5 novos em tests/test_complete.py: contextos, tempo < 50 ms por
  pedido no projeto de teste, ABI dos argumentos, assinatura do projeto e da documentação, catálogo
  da documentação real). No Brick Smash (só leitura): primeiro pedido ~1,1 s (índice + catálogo),
  depois 2,7–9,6 ms; bibliotecas detectadas c, sdl3, sdl3_ttf, sdl3_mixer; SDL_RenderLine na Win64
  -> rcx, xmm1, xmm2, xmm3, [rsp+32]. Harness C# 66 ok (4 novos: digitar/filtrar/aceitar, setas/
  Esc/Ctrl+Espaço/Enter sem quebrar linha, call + assinatura com registrador, C com vírgula e
  parêntese). UI real: digitar `mo` abriu a lista de instruções; `call hel` + Tab completou
  `helper_c` e mostrou "int helper_c(int x) / rcx int x / ABI Win64 · helper.c:3 / shadow space".

### Sessão 13 (cont.) — 2026-12-04 — E6 (recentes, Debug/Release, análise ao digitar, recolher blocos)
- Projetos recentes: `Theme.RecentProjects` (até 12, em ui-settings), gravado a cada projeto aberto;
  `StartPanel` (aba "Início", botão ☰): lista (os que sumiram aparecem apagados e o clique oferece
  tirar da lista), Novo projeto e Abrir pasta; abre sozinha quando a UI começa sem alvo.
- Debug/Release: `cmakebuild.dir_names` (Debug mantém cmake-build-debug/cmake-build-asmdbg; Release
  usa cmake-build-release/cmake-build-asmdbg-release), `matches` confere também CMAKE_BUILD_TYPE,
  configure/build com `build_type`; `ProjectConfig.build_type` (asmdbg.toml ou `.asmdbg/run.toml`,
  gravado só quando não é Debug); servidor `build_type` e `tools_status` com a configuração; CLI
  `--release`; botão ◆ na barra alterna e o próximo Executar configura/compila na pasta dela.
- Análise ao digitar: `asmdbg/frontend/overlay.py` (texto do editor por cima do disco: leitura das
  diretivas e da higiene usa o texto; `nasm -E` e a montagem do BLD001 recebem uma cópia temporária
  com o mesmo nome e a pasta original no -I, e os caminhos da cópia na saída voltam a ser os do
  original); `check(texts=...)`. UI: 1 s depois de parar de digitar analisa com o texto dos editores
  .asm alterados (não roda com o programa executando). Decisão: analisa o projeto inteiro (as regras
  entre unidades precisam de todas), não só a unidade alterada; roda fora da thread da UI.
- Recolher blocos: `CodeView.Folding.cs` (linha visual x linha do arquivo: rolagem, cliques, setas e
  desenho passam pela tabela de linhas visíveis). Blocos asm: função (label global até o próximo,
  sem as linhas vazias/comentários do fim), %macro/%endmacro, struc/endstruc, section; %macro/struc
  no nível do arquivo encerram a função e a section abertas. C: chaves (ignora strings e
  comentários; bloco com `{` sozinho começa na linha de cima). Clique na coluna do marcador,
  Ctrl+Shift+- / Ctrl+Shift++, triângulo na margem e "⋯ N linhas"; ir para uma linha escondida
  (Select, ScrollTo, parada do depurador, cursor) abre o bloco.
- Extra (observado na E2): arquivo aberto alterado fora do asmdbg (FileSystemWatcher da pasta) é
  recarregado se o editor não tem alteração; com alteração, a barra avisa.
- Verificado: pytest 1166 ok (novos: pasta por configuração, build_type persistido sem perder os
  argumentos, análise com texto não salvo — STK001 na linha do editor, disco intacto, BLD001 com o
  caminho original). Harness C# 69 ok (3 de recolher: regiões asm/C, setas pulando o bloco, ir para
  linha escondida abre, recolher/abrir tudo, teclado, edição). UI real: tela Início com e4 e um
  projeto que sumiu (apagado), Enter abriu o projeto e a aba Início saiu; ◆ trocou para Release
  (run.toml com build_type); clique no marcador recolheu `Update:` ("⋯ 5 linhas"); digitar
  `push rax` sem salvar -> 1 s depois STK003 em game.asm:9 e :13 com o disco intacto; main.asm
  alterado fora -> "recarregado (mudou no disco)".

### Sessão 13 (cont.) — 2026-12-04 — P5 (distribuição: instalador sem pré-requisitos)
- `tools/build_dist.py`: `dotnet publish` da UI self-contained (win-x64, runtime do .NET dentro),
  Python 3.14.11 embutido oficial da python.org (URL + SHA256 fixos, cache em build/dist-cache) em
  `python\` com o pacote asmdbg dentro (o `python314._pth` já põe a pasta no sys.path),
  THIRD-PARTY.txt, `payload.zip` e o instalador `ui/AsmdbgSetup` publicado em um arquivo só
  (self-contained, compactado, payload como recurso embutido) -> `dist/asmdbg-setup-0.1.0.exe`
  (111 MB; instalado ~260 MB, 235 arquivos).
- `ui/AsmdbgSetup` (só .NET/WinForms + API do Windows): instala por usuário em
  `%LOCALAPPDATA%\Programs\asmdbg` sem administrador (manifest asInvoker), proteção contra caminho
  fora da pasta no zip, atalho no Menu Iniciar por IShellLinkW (COM), entrada em Aplicativos (HKCU
  Uninstall com DisplayIcon, tamanho e QuietUninstallString), cópia de si como uninstall.exe; janela
  escura (barra de título pelo DWM) com pasta, atalho, abrir ao terminar e progresso; desinstalação
  remove atalho, registro e pasta (o uninstall.exe em execução se apaga por um cmd que espera ele
  sair), `/purge` apaga também `%LOCALAPPDATA%\asmdbg`. Modos silenciosos /S, /D=, /noshortcut.
- UI: `Backend` acha `python\python.exe` e `python\asmdbg` ao lado do AsmdbgUI.exe (instalado)
  antes do .venv/PATH.
- Verificado: instalação silenciosa em pasta de rascunho (registro conferido); com PATH só do
  Windows, sem variáveis de Python/.NET e sem CLion: o Python embutido criou um projeto GUI
  (`asmdbg new jogo --gui`), o AsmdbgUI.exe instalado abriu o projeto, Executar compilou com as
  ferramentas do asmdbg, a janela do SDL abriu sob o gdb e fechar deu "terminou (código 0)";
  desinstalação silenciosa removeu pasta e registro. tests/test_dist.py (copy_package, Python
  fixado e, com ASMDBG_TEST_INSTALLER=1, instalar/rodar/desinstalar) 3 ok. Janela do instalador
  conferida por captura. pytest 1168 ok + 1 pulado (o opt-in do instalador), harness C# 69 ok. Falta só a
  VM/conta limpa de verdade (Dúvida 0).

### Sessão 14 — 2026-12-09 — ajuste do Novo projeto + instalador 0.1.1
- Novo projeto: o botão "Wrapper SysV (padrão Brick Smash)" virou "Wrapper C SysV" (o app vai ser
  distribuído; nada de referência ao Brick Smash na UI) e ganhou um botão ⓘ ao lado: passar o mouse
  ou clicar mostra o que é o wrapper (Win64 x SysV, asm em SysV nos dois sistemas, funções `*_sysv`
  em wrapper/wrapper_sysv.c só compiladas no Windows, sem wrapper = ABI de cada plataforma).
  Texto em `NewProjectDialog.WrapperInfo`.
- Versão 0.1.1 (pyproject, `__init__`, csproj da UI e do instalador, Installer.cs, build_dist,
  README) e instalador regerado para o usuário atualizar a instalação.
- Verificado: harness C# (teste do Novo projeto confere ⓘ e ausência de "Brick") ok.
- Ajuste (0.1.2): a info do ⓘ não fechava ao clicar fora. Agora o clique no ⓘ alterna, e ela fecha
  em qualquer clique fora dele (filtro de mensagens enquanto aberta), na barra de título, com Esc,
  ao mover a janela ou ao trocar de janela. Harness confere abrir/fechar por clique, clique fora,
  barra de título e Esc. Instalador 0.1.2 regerado.
- Ajuste (0.1.3, decisão do usuário): projeto sem exemplo agora é em branco de verdade. Gera só a
  configuração de build (CMakeLists, .gitignore, asmdbg.toml com `known_externs = []`) e os fontes
  vazios já ligados no CMake (`src/main.asm`, ou `src/main.c` + `src/<nome>.asm`, e
  `wrapper/wrapper_sysv.c` vazio com wrapper); GUI sem exemplo não gera mais `sdl.inc`. O
  `includes/platform.inc` virou opcional (`platform_inc` em NewProjectOptions/servidor,
  `--platform-inc` na CLI, botão "platform.inc" + ⓘ no Novo projeto); o exemplo usa as macros, então
  com Exemplo marcado ele vem junto (botão travado ligado). Em branco + platform.inc: o `.asm` vem
  só com o `%include`. Ramos "sem sample" mortos dos geradores removidos.
- Verificado: tests/test_newproject.py 42 ok (todas as combinações agora incluem em branco com e
  sem platform.inc: 24 Windows compilam, rodam e param no breakpoint do .asm depois de
  `_fill_blank` escrever o main mínimo que o dev escreveria; 24 Linux no WSL archlinux compilam sem
  aviso, PIE e pilha não executável; 8 GUI no Windows e 8 no WSL). Harness C# (platform.inc travado
  pelo exemplo, prévia "em branco", troca entre os dois ⓘ) ok.
- Ajuste (0.1.4): programa de console abria e fechava (o Windows fecha o console quando o último
  processo ligado a ele sai). Novo `asmdbg/console_host.py` (só biblioteca padrão): no `Sem
  depurar` ele é o dono do console (CREATE_NEW_CONSOLE), roda o programa com CONIN$/CONOUT$ e avisa
  o servidor por pipe (`pid N`, `exit N`: o program_exited chega na hora, antes da tecla); depurando,
  `Session.start` (parado no main, antes de o programa rodar) liga um `console_host attach PID`
  (DETACHED_PROCESS + AttachConsole). Nos dois casos, ao terminar: "O programa terminou com código N
  (0x...). Pressione uma tecla para fechar esta janela..." (teclas digitadas antes são descartadas;
  Ctrl+C fica com o programa). Parar/Executar de novo (`Session.close`) fecha o console antigo. O host
  roda no Python base (`sys._base_executable`): o python.exe do venv é um redirecionador e o pid dele
  não é o do processo que faz o AttachConsole.
- Verificado: tests/test_console_host.py (consoles escondidos; tela lida por ReadConsoleOutputCharacter
  e tecla injetada por WriteConsoleInput: run/attach seguram o console e fecham com a tecla, pid morto
  dá "fail") 3 ok; test_console estendido (depurando: holder vivo após a saída, tela com o código 9,
  close fecha; sem depurar: código 3 na tela, tecla fecha) ok; suíte 1137 ok + 1 pulado.
- Ajuste (0.1.5): erro de compilação corrigido e salvo continuava na aba Erros e na margem até o
  próximo build (a lista só era refeita pelo build; o analisador já tirava o BLD001 ao salvar,
  conferido no servidor). Agora salvar (Ctrl+S, fechar com salvar, salvar tudo antes do build) ou
  recarregar um arquivo alterado no disco tira os diagnósticos de build daquele arquivo
  (`BuildDiagnostics.WithoutFile`; se não sobra nenhum com arquivo, sai junto o geral "ld returned 1").
  Limite: erro de C que continuar só volta no próximo build (o analisador não compila C).
- Verificado: harness C# (TestBuildDiagnosticsForgetSavedFile) ok; suíte 1136 ok + 1 pulado; test_console
  (depurando, teclado) falhou 1 vez na suíte com código 10 em vez de 9 (uma tecla a mais no console
  visível do teste) e passou 4 vezes seguidas sozinho: instável, não ligado a esta mudança.
- Ajuste (0.1.6): projeto GUI com exemplo, sem wrapper e sem asmdbg.toml abria com 10 HYG001 no
  sdl.inc (compilava e rodava). A autodetecção (`ui/project.py`) só aceitava uma lista fixa da libc;
  as funções do SDL estão na biblioteca, não em .asm/.c do projeto (com toml, `known_externs` já as
  listava; com wrapper, o .c as declara). Agora `cmake_lib_externs` lê as bibliotecas ligadas no
  CMakeLists (target_link_libraries/find_package/link_libraries; hoje SDL3 -> `SDL_*`) e as soma ao
  known_externs, com nota "bibliotecas do CMakeLists (SDL3)". Limite: com o curinga, nome errado com
  prefixo SDL_ não é acusado pelo HYG001 (o link acusa).
- Verificado: test_new_projects_open_without_findings (CLI e GUI x main x wrapper x exemplo, com e sem
  toml: nenhum achado; sem a correção falha com os 10 HYG001) e test_autodetect_accepts_only_libraries
  (extern inexistente continua HYG001); projeto HelloGui64 do usuário abre sem achados.
- Ajuste (0.1.7, decisão do usuário: o app é independente): removida a ligação com o CLion. UI: sem o
  botão "CLion" (abrir arquivo/linha no CLion) e, na aba Ferramentas, sem a escolha de provedor
  ("Ferramentas do asmdbg/do CLion"), sem a coluna Origem e sem a linha "CLion encontrado"; a aba
  fica com a lista das ferramentas do asmdbg, Atualizar e Baixar o que falta. Backend: fim do
  provedor (`toolset.resolve()` só monta as ferramentas do asmdbg; sem `find_clion`,
  `get/set_provider`, `CLION_TOOLS`, `ASMDBG_CLION_HOME`; settings.json antigo com
  provider=clion é ignorado), sem `asmdbg tools use`, sem o comando `tools_provider` do servidor,
  sem o gdb do CLion como alternativa no `find_gdb`; o crashdemo/build.py e o teste de docs Win32
  usam o MinGW do asmdbg em vez do do CLion. A proteção da pasta de build configurada por outro
  compilador (cmake-build-asmdbg) continua, agora descrita como "outra IDE". README sem CLion
  (seção "Junto do CLion" virou "Abrir de fora e anexar"). Pergunta sobre o escopo expirou sem
  resposta: aplicada a opção recomendada (aba fica, só sem o CLion; remoção também no backend).
- Achado ao tirar o CLion: tests/test_runtime.py (verificador de alinhamento x análise estática no
  STK001-bad) montava com o gcc 15.2 do CLion. Com o MinGW 16.2 do asmdbg (UCRT) o sprintf do
  IntToString usa SSE alinhado e o programa cai no primeiro call desalinhado (score.asm:31), antes
  de chegar ao hud.asm:14. É o comportamento real; o teste agora exige igualdade quando o programa
  termina e, se cair, que tudo o que o runtime viu (e o call do crash) esteja entre os achados
  estáticos. Passa com os dois gcc.
- Verificado: suíte sem test_newproject 1133 ok + 1 pulado (a falha era o test_runtime acima, já
  ajustado: 2 ok com o gcc do asmdbg e com o do CLion via ASMDBG_GCC); test_newproject 45 ok; harness
  C# ok (aba Ferramentas só com Atualizar/Baixar); `asmdbg tools status` lista só as do asmdbg e
  `asmdbg tools use` não existe mais.

### Sessão 14 (cont.) — 2026-12-09 — DOS .COM (16 bits) + documentação do MS-DOS (0.2.0)
- Decisão do usuário: suporte a DOS mínimo. Tipo de projeto "DOS .COM" só cria e compila; executar,
  autocompletar e regras continuam focados em x86-64. Na documentação offline entram o MS-DOS, as
  interrupções e as chamadas de sistema.
- Projeto: `newproject` kind "com" (CLI `asmdbg new --com`; Novo projeto: Tipo "DOS .COM" + ⓘ
  `NewProjectDialog.ComInfo`, que desliga plataformas, main, wrapper, platform.inc e força o
  asmdbg.toml). Arquivos: src/main.asm (exemplo: bits 16, org 100h, INT 21h/09h e 4Ch; sem exemplo:
  vazio), .gitignore e asmdbg.toml com `target = "com"`, `format = "bin"`, `output`.
  `ProjectConfig.target/output/is_com` (TARGETS validado).
- Build: `toolchain/combuild.py` (`nasm -f bin -o output sources[0]`, -D/-I do toml, apaga o .COM
  parcial se falhar); `asmdbg tools build` usa ele quando o toml é .COM (configure só avisa). UI:
  Executar, Sem depurar e Compilar chamam `BuildComAsync` (salva, oferece baixar só o NASM, roda
  `tools build`, erros na aba Erros, status "compilado: build/x.com (N bytes) · ... DOSBox").
  Servidor: `_project_info` devolve target/output, program = None, e run/run_nodebug recusam
  ("emulador de DOS").
- Análise: `api.check` com `is_com` só roda higiene/includes e BLD001 (montagem real, agora com -f
  bin); pilha/ABI/fluxo/memória desligados (davam STK005 e CFG002 falsos no exemplo).
- Docs: `docs/dosdocs.py`. Fonte `msdos` (MIT, raw files do microsoft/MS-DOS no commit 2d04cac, um
  SHA256 por arquivo): SYSCALL.DOC dividido por chamada (36, número AH do DOSSYM.ASM; mapa de nomes
  `SYSCALL_EQU`), mais INT24/DEVDRIV/ANSI/CONFIG/UTILITY/INCOMP como texto pré-formatado. Fonte
  `rbil` (Ralf Brown's Interrupt List r61, inter61a-d.zip originais com SHA256; o autor pede
  redistribuição sem modificação: os zips ficam intactos na pasta de downloads, a conversão é só
  para exibir): só categorias D/B/C, V no INT 10h e M no INT 33h (984 páginas), "SeeAlso" e tabelas
  "#nnnnn" viram links (0 quebrados). Bibliotecas "dos" e "dosint"; kinds "syscall"/"interrupt" (não
  "function", para o autocompletar de C/SDL/Win32 não pegar). Índices por interrupção em lista (a
  tabela quebrava palavras no painel estreito). F1 em projeto .COM procura "nasm,dos*".
  `docs_status.missing_sources` + Docs.cs: índice antigo sem as fontes novas mostra o botão de
  instalar com dica do que falta.
- Verificado: test_newproject (+3: projeto .COM com e sem exemplo: arquivos, bytes do binário, abre sem
  achados, run recusado, erro de sintaxe vira BLD001 -f bin e linha certa na saída do build; CLI) 48
  ok; tests/test_docs_dos.py 6 ok (36 chamadas numeradas, páginas do RBIL, todos os links, busca/F1
  no índice real, missing_sources); suíte 1140 ok + 1 pulado; harness C# (TestNewProjectDosCom) ok.
  UI de dev (AsmdbgUIDev, docs em pasta de rascunho): projeto .COM aberto sem achados, Executar
  compilou (status com o tamanho), página inicial das docs com as duas fontes novas, índice de
  interrupções e página de entrada legíveis.
- Pendência: os arquivos baixados do MS-DOS e do RBIL já estão em %LOCALAPPDATA%\asmdbg\docs\downloads;
  o índice instalado do usuário só ganha as páginas quando ele clicar em "Instalar documentação".
- Ajuste (0.2.1): projeto .COM do usuário sem `section` (dados depois do código, como é normal num
  .COM) dava SEC002 "dados caem na .text". SEC001/SEC002 descrevem seções de objeto win64/elf64; no
  .COM só BLD001 fica de `check_sections` (`api.COM_SECTION_RULES`). Teste com o fonte no estilo do
  usuário (sem section, `int 0x21`, call/push/pop) abre sem achados; falha sem a correção.

### Sessão 15 — 2026-12-10 — X1 (emulador DOS para depurar .COM: núcleo) — concluída
- Decisão do usuário: depurar os .COM dentro do asmdbg com um emulador próprio (opção B; DOSBox
  não tem como ser controlado de fora e QEMU+FreeDOS+gdb sofre com o modo real). Plano em 3 fases
  (X1 núcleo, X2 sessão/servidor, X3 UI), ver tabela.
- `asmdbg/dos/cpu.py`: 8086 inteiro + 186 (push imm, imul 3 operandos, shifts com imediato,
  pusha/popa, enter/leave, bound, ins/outs), detalhes de 286+ em modo real como o DOSBox (contagem
  de shift em 5 bits, push sp antigo, divisão por zero com CS:IP na própria divisão). 0Fh, 66h,
  67h, FS/GS, x87 e opcode inválido viram `CpuFault` com a explicação (CS:IP volta para a instrução).
- `asmdbg/dos/machine.py`: 1 MiB; IVT com stubs em F000:1000+n: vetor ainda no stub é tratado em
  Python dentro da própria INT (o passo a passo não entra no BIOS); vetor instalado pelo programa
  desvia de verdade; encadear para o vetor antigo cai no stub e o tratador nativo roda ali (flags
  aritméticos do tratador voltam ao programa). PSP como o DOS (INT 20h em PSP:0, cauda de comando,
  ambiente, FCBs), registradores iniciais como o DOSBox. INT 21h: console (01/02/06/07/08/09/0A/0B/0C,
  TAB expandido), arquivos (3C/3D/3E/3F/40/41/42/44, stdin/stdout por handle), memória (48/49/4A),
  vetores (25/35), data/hora, versão 5.0, PSP, saída (00/4C/31). INT 10h: modos 00–03 e 13h, cursor,
  rolagem, 08/09/0A/0E/13, pixel, DAC. INT 16h, INT 1Ah, INT 33h (sem mouse), INT 11/12/15/29. Timer
  (opcional) com INT 8 -> contador do BIOS -> INT 1Ch do programa. Portas 3DAh (retraço alternando),
  DAC 3C7/3C8/3C9, PIT, 60h/61h. A tela é a memória B800 (`screen_text`), e todo caractere do DOS/BIOS
  também vai para `output`/`on_output`. Teclado: `feed_key`/`feed_text`; sem tecla, `run` espera
  (interrompível por `interrupt()` de outra thread, com a instrução refeita depois) ou, com
  `blocking_input` falso, volta com "input". A linha do 0Ah guarda o estado entre interrupções.
  `run(limit)` para em breakpoint (endereços lineares; não no CS:IP inicial), fim, falta, int3,
  interrupção ou após `limit` instruções.
- `asmdbg/dos/srcmap.py`: `ComSourceMap` monta de novo o texto do `nasm -E` com `-f bin -l` e um
  `[map all]` no fim (não muda a numeração); vstart de cada seção e labels vêm do map; endereços
  lineares (PSP*16 + offset). `gdb/srcmap.py` ganhou `code_lines` e `reindex` (extraídos, sem mudar
  o comportamento) para os dois mapas usarem o mesmo código.
- Verificado: tests/test_dos_cpu.py 24 ok. Teste diferencial: `tests/dos_oracle.c` (compilado com o
  gcc do asmdbg) executa add/or/adc/sbb/and/sub/xor/cmp/inc/dec/neg, os 7 shifts/rotates (contagens
  0–255) e mul/imul/div/idiv de 8 e 16 bits na CPU real; ~9 mil casos por largura com os mesmos
  resultados e flags (só os flags que a Intel define). Programas montados com o NASM: hello com
  código de saída e tela, RET para o PSP, estado inicial, teclado (01/08/0Ah com backspace e linha
  cheia, INT 16h com scancode), espera de tecla não bloqueante e bloqueante com Parar de outra
  thread, divisão por zero e overflow parando no div, INT 0 do próprio programa, instruções/funções
  não suportadas com mensagem, strings/pilha/endereçamento/186, INT 21h encadeado no original,
  rolagem e funções do INT 10h, arquivos, breakpoint e passo, int3, timer com INT 1Ch, modo 13h e
  DAC, mapa .asm (labels, .data alinhada, linha no meio da instrução, breakpoint por linha).
  Velocidade ~750 mil instruções/s. Suíte (sem test_newproject) 1164 ok + 1 pulado.
- Pendente (X2): o servidor continua recusando executar projeto .COM; a UI ainda não mostra nada
  disso.

### Sessão 15 (cont.) — 2026-12-10 — X2 (sessão de depuração DOS no servidor) — concluída
- `asmdbg/dos/disasm.py`: disassembler 8086/186 (sintaxe NASM, números 0x..), com o tipo da instrução
  (call/int/ret/jmp/jcc/loop/string) para o "passar por cima".
- `asmdbg/dos/session.py`: `DosSession` com a interface da `Session` do gdb que o servidor usa. Paradas no
  mesmo `Stop` (breakpoint-hit, end-stepping-range, exited*, signal-received: SIGFPE na divisão,
  SIGILL nas outras faltas, SIGTRAP no int3, SIGINT no Pausar). Breakpoint por arquivo:linha (linha sem
  instrução = erro, como no gdb), `*endereço` ou label. `nexti` executa call/int inteiros (até a
  instrução seguinte com SP de volta); `finish` roda até um ret/retf/iret que deixe SP acima do atual
  (`Machine.run(until=...)`, `Cpu.last_op`); passo por linha do .asm. Pilha de chamadas: palavras da
  pilha que são retorno de um `call` mapeado, mais o frame "DOS" do 0000 inicial; `stack_words` com
  SS:SP e papel de cada palavra. `explain` com a linha, a instrução e uma dica por tipo de falta.
  Saída do programa em eventos `output` (por linha, 512 caracteres ou a cada 0,1 s rodando) e
  `dos_input` (esperando tecla ou não).
- Servidor: projeto .COM agora tem `program` = saída do build; `_ensure_session` cria a `DosSession`;
  `state` devolve `arch: "x86-16"`, os 14 registradores (ax..di, sp, cs/ds/es/ss, ip, flags), `cs_ip`,
  `sp` e a pilha em words (`rsp` nulo); `explain` usa a da sessão DOS; Executar sem depurar roda o
  emulador numa thread (`program_started`/`program_exited` com `dos: true`; falta vem com a
  explicação). Comandos novos atendidos na hora: `dos_key` (texto, Enter = \n, ou tecla especial
  up/down/f1/esc...) e `dos_screen` (texto + células base64 do B800, cursor; no modo 13h, pixels e
  paleta com `pixels: true`). Console do gdb, alinhamento e anexar recusam com mensagem.
- A UI ainda trata projeto .COM como "só compila" (X3).
- Verificado: tests/test_dos_session.py 9 ok (breakpoint de linha com teclado digitado durante o run,
  registradores e "changed", disassembly com a linha atual, step para dentro do call, pilha com frames e
  notas, finish, next por cima do call, saída com o código; símbolo/memória/evaluate; divisão por zero
  explicada na linha com frames; Pausar num laço e tela B800; sem depurar com teclado e com falta; linha
  sem código no log; protocolo JSON de ponta a ponta com `dos_key` durante o `run`; tamanhos do
  disassembler iguais à listagem do NASM em 47 formas de instrução e textos). test_newproject: o
  projeto .COM (com e sem exemplo) agora executa pelo servidor. Suíte inteira 1221 ok + 1 pulado.

### Sessão 15 (cont.) — 2026-12-10 — X3 (UI da depuração DOS) — concluída
- Executar (F5) num projeto .COM: compila (`nasm -f bin`) e depura no emulador; Sem depurar roda no
  emulador sem breakpoints; Compilar só compila. A mensagem do build perdeu o "teste no DOSBox" e o
  ⓘ do Novo projeto/README explicam a depuração (DOSBox fica só para o que o emulador não cobre).
- `DosScreen.cs`: `DosScreenView` pinta a memória B800 (página de código 437 em Unicode, 16 cores do
  CGA, bit 7 do atributo = fundo claro, cursor piscando, proporção 4:3) ou o modo 13h (bitmap
  320x200 da paleta do DAC de 6 bits, ampliado sem suavizar); `DosScreenForm` (janela "Tela DOS",
  owned pela principal, abre sozinha ao executar e pelo botão novo "Tela DOS"): texto digitado e
  setas/F1–F10/Esc/Enter/Backspace/Tab/Home/End/PgUp/PgDn/Ins/Del vão por `dos_key`; rodapé com o
  estado (executando / parado no breakpoint / terminou), "esperando tecla" e o modo de vídeo. A tela é
  lida por `dos_screen` a cada 100 ms enquanto o programa roda e uma vez em cada parada/fim.
- `MainForm.Dos.cs`: estado `arch = x86-16`: blocos de 16 bits (4 algarismos; IP e FLAGS largos; CS/DS/
  ES/SS com a base linear; IP com arquivo:linha), chips de flags, coluna "Pilha · SP" com SS:SP e
  "sp+N", grade da pilha com `SSSS:OOOO`, pilha de chamadas e disassembly em `CS:offset`, status com
  SS:SP; o editor mostra os valores (ax/al/ah... vêm das famílias rax... preenchidas com os 16 bits).
  "Sem depurar" de .COM: evento `program_exited` com `dos` mostra código ou a falta (com a explicação
  na aba). `RegisterView.Reg` ganhou `Digits`; `StackTower.SpName`; `ShowLocation` saiu do `ShowState`
  para os dois caminhos.
- Verificado: harness C# 75 ok (+4: CP437/cores, texto e teclas da Tela DOS, bitmap do modo 13h e
  estado no rodapé, painel de 16 bits e `SegOff`). UI real (exe de Release com o .venv, janelas reais,
  teclas por PostMessage, capturas com PrintWindow): programa de texto (título colorido por INT 10h/13h
  com caracteres de moldura do CP437, nome digitado na Tela DOS, "Ola, Eduardo", parada no `int3` com os
  registradores de 16 bits, `ax = 0xc` no editor, pilha SS:SP com o retorno ao DOS, F10 andando com AX
  e IP destacados) e programa de modo 13h (degradê com a paleta programada nas portas do DAC, tecla
  encerra com código 0). Ajustado depois das capturas: extras dos blocos cortados (base do segmento
  só `08000h`, IP só arquivo:linha) e o rodapé da Tela DOS acompanhando as paradas. Suíte 1221 ok + 1
  pulado.
- Não feito: versão do app e instalador não foram regerados (continua 0.2.1).

### Sessão 16 — 2026-12-11 — X4 (depuração DOS avançada) — concluída
- Máquina (`asmdbg/dos/machine.py`): diário de desfazer (deque de 50.000 entradas; cada uma guarda
  CS:IP, FLAGS, registradores, contador e as escritas da instrução: bytes antigos da memória, tecla
  consumida, estado do BIOS/DOS fora da memória e barreira de disco). Toda escrita direta do BIOS/DOS
  (BDA, limpar tela, rolagem, teletipo, INT 10h 09h/0Ah/0Ch, DAC) passa por `_poke`/`_poke_block`
  para entrar no diário e nos watchpoints. Portas com estado (DAC, PIT, 61h, 3DAh) e funções do INT
  21h guardam o estado anterior. O timer é por relógio, por isso voltar é desfazer e não reexecutar.
  Barreira: INT 21h 39h/3Ah/3Bh/3Ch/3Dh/3Eh/41h/56h/5Ah/5Bh e 40h num arquivo de verdade; `undo()`
  recusa com o nome da operação. Watchpoints por byte (escrita/leitura/acesso) com ganchos de
  instância nos acessos da CPU (custo zero sem watch); parada `RunStop("watch")` depois da instrução.
  Breakpoint de INT (`CD n`, opcional AH) conferido antes do passo. Histórico ligado só na depuração:
  ~440 mil instruções/s contra ~730 mil sem (Sem depurar segue sem custo).
- Sessão (`asmdbg/dos/session.py`): `watch("loc[,tamanho]", kind)` (símbolo com o tamanho dele,
  número linear ou `SSSS:OOOO`), `int_break(n, ah)`, `reverse_stepi`, `reverse_step_line` (começo da
  linha anterior executada), `reverse_continue` (até o breakpoint ou até desfazer a escrita num watch
  de escrita), `history_list`. A mensagem do watch traz expr, endereço, valor antigo -> novo e a linha
  do fonte que escreveu (ou "int 21h" quando foi o DOS).
- Servidor: `watch` de projeto .COM vai para a sessão DOS; `watch_del`, `int_break`, `int_break_del`,
  `dos_debug_list`, `back` (stepi/line/cont) e `history`. Watchpoints e breakpoints de INT ficam no
  servidor e são reaplicados a cada Executar; feitos antes do primeiro build ficam guardados e são
  conferidos ao executar (achado na conferência pela UI: antes dava "compile o projeto primeiro").
  O resultado da parada leva `watch`/`intbreak`/`reverse`.
- UI: botões `Voltar` (Shift+F10; Shift+F7 uma instrução) e `Voltar até` (Ctrl+Shift+F5), só com
  programa DOS parado; aba "DOS" com o histórico (duplo clique abre a linha), campo de interrupção
  (`21h`, `21h 09h`, `INT 10h`, `21/9`), campo de watch com Escrita/Leitura/Remover e a lista; aba
  Memória ganhou "Leitura". Paradas dizem "parado antes do INT 21h com AH=09h", "voltou no tempo",
  "voltou até a última escrita", e a mensagem do watch vai para o log.
- Verificado: `tests/test_dos_debug.py` (11: desfazer exato de cada passo comparando registradores,
  memória, teclas, DAC, saída e cursor; limite do histórico; barreira de disco; watch de escrita,
  de leitura e escrita do BIOS em B800; breakpoint de INT com e sem AH; pelo servidor: watch + voltar
  linha + histórico + voltar até o início e reexecutar com as teclas de volta na fila; voltar até a
  última escrita; persistência e remoção; erros; pedidos antes do build). Harness C# 77 ok (+2:
  leitura de `21h 09h` e afins, aba DOS com lista/histórico/título e botões desabilitados fora de
  DOS). UI real: watch em `total` e INT 21h/09h criados antes de compilar, F5 parou depois de
  `mov [total], ax` com o histórico na aba, `Voltar` levou à linha 9 com o IP destacado. Suíte 1232
  ok + 1 pulado.
- Não feito: versão do app/instalador e repositório público não foram atualizados (aguardando revisão).

### Sessão 17 — 2026-12-11 — X5 (análise estática para DOS .COM) — concluída
- Sessão autônoma (usuário dormindo, pediu X5 → X8 em sequência, commit por fase e testes só no fim).
- `asmdbg/analysis/dos_rules.py`: interpretação abstrata de 16 bits por caminho, dentro de cada rotina
  (constantes de AX..BP, endereço de label, estado de AH, profundidade da pilha, DS/ES/SS e pilha simbólica).
  O programa principal começa na primeira instrução da imagem (DS=ES=SS do programa, AH sem função); as
  rotinas chamadas/órfãs começam com AH e segmentos desconhecidos (não acusam). Seis regras novas (erro):
  DOS001 string do INT 21h/09h sem `$`; DOS002 INT 21h com AH destruído (início do programa, INT 16h/
  INT 21h 3Dh..., mul/div/cbw/lodsw/in ax); DOS003 push/pop desequilibrado (ret com profundidade ≠ 0 ou
  junção com profundidades diferentes); DOS004 programa principal que cai nos dados/fim/sub-rotina sem
  INT 21h/4Ch ou INT 20h; DOS005 variável do programa acessada com DS/ES/SS constante (B800h, A000h...)
  e INT 21h/09h com DS constante; DOS006 salto para dados ou sub-rotina que cai nos dados.
- `api.check` roda `check_dos` em projeto .COM. Corpus `tests/corpus/DOS001..DOS006` (DOS004 com a
  variante extra `bad_dados`); `test_assembles` monta caso .COM só com `-f bin`. Catálogo, REGRAS.md
  (modelo + tabela + corpus), GUIA.md (tabela, contagem 56, Novo projeto), README (56 regras), ⓘ do
  Novo projeto e o asmdbg.toml gerado atualizados.
- Verificado: nada nesta fase (decisão do usuário: suíte só depois da X8). Fica para a conferência final.

### Sessão 17 (cont.) — 2026-12-11 — X6 (DOS para jogos e tempo real) — concluída
- Máquina: relógio virtual (`vtime`: parado fora do `run`, escalado pela velocidade); PIT 8253 com recarga,
  modo e acesso lo/hi por canal, trava de contador (`out 43h` com acesso 0) e leitura em dois bytes; IRQ0 na
  taxa do canal 0 (`_irq_poll` a cada 256 instruções, sem rajada quando atrasa); PIC com máscara (21h) e
  IRQ em atendimento até o EOI (20h; não específico e específico); tratador nativo (stub) faz o EOI.
  Teclado de hardware: `key_event(scan, down, extended)` enfileira make/break (E0h antes das estendidas),
  entregues pelo IRQ1 com o byte na porta 60h; INT 9 nativo atualiza as teclas de estado (0040:0017, lidas
  pelo INT 16h/02h e 12h); IRQ1 mascarado = consulta pela porta 64h (bit 0) e 60h. O buffer do BIOS continua
  vindo do texto (`dos_key`), para não duplicar teclas. Alto-falante: frequência do canal 2 com os bits 0–1
  da 61h (`on_speaker`); porta 61h lida com o bit 4 do refresh alternando e o bit 5 da saída do canal 2.
  INT 15h/86h espera de verdade (interrompível). Velocidade `set_speed(%)` sobre REF_IPS = 400 mil
  instruções/s (8086 de 4,77 MHz), com o relógio junto. Voltar no tempo guarda o estado novo (PIT/PIC/
  teclado) e devolve os bytes de teclado consumidos (entrada -4 do diário).
- Fontes: `asmdbg/dos/romfont.py` lê as fontes OEM de mapa de bits do Windows (.FON NE/FNT): 8x8 de
  `cga80woa.fon` e 8x16 a partir da 8x12 de `vgaoem.fon` (centrada; moldura/blocos B0h–DFh esticados para
  ligar). Ficam na ROM do VGA emulado (C000:0000 8x16, C000:1000 8x8; INT 43h/1Fh; INT 10h AX=1130h) e o
  modo 13h desenha o texto do INT 10h/0Eh, 09h e 0Ah com a 8x8 (cor em BL), com rolagem em pixels.
  Nenhum glifo é distribuído com o asmdbg; sem as fontes, a Tela DOS usa a fonte de tela como antes.
- Servidor: `dos_keyevent`, `dos_speed` (vale na hora e nas próximas execuções), `dos_font`; evento
  `dos_speaker`; `dos_screen` traz `speaker` e `speed`.
- UI: Tela DOS com barra de velocidade (Máx/200/100/50/25/10%, salva em ui-settings) e `♪ Som`; teclas de
  hardware pelo `PreProcessMessage` (scancode e bit de estendida do lParam), soltas ao perder o foco;
  texto em bitmap 8x16 ampliado sem suavizar (`RenderText`); `PcSpeaker` com waveOut (winmm, onda
  quadrada de 22 kHz em blocos de 20 ms). Tela lida a cada 50 ms.
- Testes escritos (rodam no fim): `tests/test_dos_realtime.py` (INT 9 de jogo com make/break/E0h e EOI,
  INT 9 do BIOS e teclas de estado, porta 60h por consulta com IRQ1 mascarado, PIT a 1000 Hz, IRQ0 sem EOI
  não repete, alto-falante a 440 Hz, velocidade 10% e relógio virtual, voltar devolve a tecla de hardware,
  fontes e ponteiro do AX=1130h, texto no modo 13h, comandos do servidor) e harness C#
  (`TestDosBitmapFontRender`, `TestDosHardwareKeysAndSpeed`, `TestPcSpeakerWave`).

### Sessão 17 (cont.) — 2026-12-11 — X7 (DOS .EXE com nasm -f obj + linker) — concluída
- Decisão (usuário: "obj + linker"): linker OMF escrito no projeto (`asmdbg/dos/omf.py`), sem baixar
  linker de terceiros. Lê THEADR/LNAMES/SEGDEF/GRPDEF/EXTDEF/COMDEF/PUBDEF/LEDATA/LIDATA/FIXUPP (com
  THREAD)/MODEND, de 16 e 32 bits; junta segmentos públicos de mesmo nome+classe (alinhamento de cada
  contribuição), comum sobrepõe, privado separado; ordem por classe, pilha e BSS por último; quadro = parágrafo
  de início do segmento (grupo: do primeiro); correções offset/byte/base/ptr16:16/offset32, relativas ao
  segmento ou ao próprio; base vira relocação MZ; entrada do MODEND (`..start`), pilha do segmento `stack`.
  Gera o MZ (bytes BSS finais viram minalloc) e um .map.
- Build: `target = "exe"` (`is_exe`, `is_dos`; `nasm_format` = obj), `build_dos` monta cada fonte em
  `build/obj/` e liga em `build/NOME.exe`. CLI `asmdbg new --exe`, `asmdbg tools build` despacha.
- Máquina: `load_exe` (imagem em PSP+10h, relocações, CS:IP/SS:SP, DS=ES=PSP), `load_program_file` decide
  pelo cabeçalho MZ; `stack_top` limita a pilha mostrada; INT 20h/INT 21h-00h com CS ≠ PSP param explicando.
- Mapa do fonte: `ExeSourceMap` remonta cada unidade (`-f obj -l`) e liga pelo mesmo linker: base de
  cada (unidade, segmento) = contribuição + carga; símbolos de públicos e labels de cada unidade.
  Sessão: backtrace reconhece retorno de `call far` (IP e CS na pilha).
- Regras DOS no .EXE: caminho principal a partir de `..start` com DS=ES=PSP; DOS005 para variável/INT
  21h/09h com DS ainda no PSP; DOS004 para `ret` no principal e `int 20h`/`int 21h`-00h.
- UI: tipo "DOS .EXE" no Novo projeto (ⓘ explica), `IsComProject` vale para com/exe, status do .EXE.
- Testes escritos (rodam no fim): `tests/test_dos_exe.py`.

### Sessão 17 (cont.) — 2026-12-11 — X8 (386 em modo real) — concluída
- CPU: `r` continua com os 16 bits baixos e `rh` guarda a metade alta (escrita de 16 bits preserva a alta,
  como no 386; o código da máquina que lê `cpu.r` não mudou). `s` com 6 segmentos (FS, GS). Prefixos num
  só passo (`_PREFIXES`): 64h/65h, 66h (troca para a tabela `ops32`), 67h (`_modrm32` com SIB; offset acima
  de FFFFh é #GP, menos no `lea`). Caminho sem prefixo igual ao de antes (sem custo para o 8086).
- `asmdbg/dos/cpu386.py`: tabela com 66h (ALU, inc/dec/push/pop, pushad/popad, imul, grp1/2/3/5, mov,
  lea, xchg, cwde/cdq, pushfd/popfd, ret/retf/iretd/call/jmp de 32, lxs 16:32, enter/leave, in/out de 32),
  mapa 0Fh (jcc near, setcc, push/pop fs/gs, bt/bts/btr/btc com índice de registrador que anda na memória,
  grp8 com imediato, shld/shrd, imul r, r/m, lss/lfs/lgs, movzx/movsx, bsf/bsr; 486+ e instruções de sistema
  param explicando) e strings com dword/ESI/EDI/ECX. `loop`/`jcxz`/`xlat` com 67h usam ECX/EBX. FLAGS do 386
  (IOPL/NT graváveis no modo real; a detecção clássica vê um 386).
- Máquina: diário de desfazer guarda `rh` e FS/GS; `registers()` traz eax…esp, fs, gs. Sessão:
  `register_names()` passa para EAX…ESP + FS/GS quando `cpu.used32`; servidor usa a lista; UI mostra 8 dígitos.
- Disassembler: 66h/67h (SIB), FS/GS e o mapa 0Fh.
- Oráculo (`tests/dos_oracle.c`): 32 bits (ALU, shifts, mul/div com EDX:EAX) e bt*/bsf/bsr/imul2/shld/shrd
  em 16 e 32 bits; linha de entrada aceita a contagem do shld/shrd.
- Testes escritos (rodam no fim): `tests/test_dos_386.py`; `test_dos_cpu.py` atualizado (386 não para mais;
  486/sistema param; FLAGS 7FD7h; registradores de 32 bits no `registers()`).

### Sessão 17 (cont.) — 2026-12-11 — conferência final das fases X5–X8
- Suíte inteira rodada só agora (decisão do usuário): 1332 passaram, 40 pulados; harness C# 80 ok.
- Corrigido o que a suíte achou: `parse_number` lia `0B800h` como binário (prefixo `0b`) e a instrução
  virava "Unknown" (DOS005 perdia o caso com DS = B800h): o sufixo `h` agora vence, como no NASM;
  `test_corpus_symbols_match_object` pula os casos DOS (16 bits/org não montam como win64/elf64); pilha do
  .COM volta a mostrar a word 0000 de FFFEh (`stack_top` = 10000h); teste do IRQ0 sem EOI tinha um laço
  infinito (`loop .w` duas vezes no mesmo label); `MainForm.Dos.cs` chamava `SetFont` no form em vez do
  `View`; teste da fonte bitmap deixava a célula do cursor sem atributo.

### Sessão 18 — 2026-12-11 — manual do linker
- `docs/LINKER.md`: manual do linker OMF (uso no projeto, comando, diretivas do NASM, junção/ordem dos
  segmentos, quadros, grupos, `common`, entrada/pilha, correções, formato MZ, mapa, mensagens, carga e
  depuração, limites, receitas). Referência no GUIA.
- Novo comando `asmdbg link OBJ... [-o] [--map|--no-map]` e `asmdbg link --info` (`describe_obj`/`describe_mz`).
- Linker: `common` entra no DGROUP quando ele existe (como o LINK da Microsoft); segmento absoluto vira
  erro claro (antes era posto na imagem como se fosse normal); o segmento de saída usa o maior
  alinhamento entre as contribuições (antes só o da primeira); mapa com a seção de grupos.
- Testes: grupos/`common`/`seg` entre objetos, segmento absoluto, CLI `link`/`--info`, receita do manual.

### Sessão 18 (cont.) — 2026-12-11 — 0.4.1: build CMake com SDL_ttf e caminhos com espaço
- Projeto de referência falhava no configure com as ferramentas do asmdbg: o SDL_ttf procurava um FreeType
  instalado no sistema (o build da outra IDE usava o do vcpkg). Agora `SDLTTF_VENDORED=ON` quando as fontes
  do FreeType estão em `external/` (`cmakebuild.vendored_sdl_ttf`).
- Depois disso, os `.rc` (version.rc do SDL/FreeType) falhavam: o CMakeLists fixava o windres de outra IDE,
  e qualquer windres quebra `-I` com espaço (chama o cpp por shell sem aspas). O configure passa
  `CMAKE_CXX_COMPILER`/`CMAKE_RC_COMPILER` do toolchain e um `CMAKE_USER_MAKE_RULES_OVERRIDE`
  (`asmdbg-rules.cmake`, na pasta de build) que troca a regra de .rc pelo `rcwrap.py` (pré-processa com
  gcc sem shell; windres roda no arquivo pré-processado). Por `-D` não funciona: o módulo de plataforma
  Windows-windres redefine `CMAKE_RC_COMPILE_OBJECT`. `matches()` exige o override quando o cache tem RC.
- Conferido: o projeto de referência configura e compila inteiro (404 passos, exe + DLLs do SDL) numa pasta
  de build temporária. Testes: parse do rcwrap, detecção do vendored, projeto real com .rc em pasta com espaço.
- Versão 0.4.1.

### Sessão 19 — 2026-12-11 — documentação de arquitetura e plano da reescrita em C
- `docs/ARQUITETURA.md`: arquitetura, mapa de arquivos (Python e C#), protocolo do servidor, fluxos e receitas
  para implementar à mão.
- Estimativa de migração do Python para C/C++ discutida com o usuário. Decisão: núcleo em C puro (C23),
  legível como código humano, código e comentários em inglês; plano C0–C8 em "Reescrita do núcleo em C".
- Início marcado para terça-feira, 2026-12-15, pela C0 (guia de estilo para aprovação).

### Sessão 20 — 2026-12-15 — planejamento: itens encaixados na migração para C
- Pedido do usuário (a migração para C continua prioridade): projetos só em C viram a C9 (depois da C8);
  visão de fluxo (gravado, simulado e cenários) vira FX1–FX3 depois da C9, com dois casos reais do Brick Smash
  como teste (bola sem velocidade após reiniciar; erro aleatório); o bug "estado de erro preso até reabrir o
  asmdbg" entra no início da C5, diagnosticado na versão Python antes da reescrita.
- Nenhum código alterado. Próximo passo: C0 (guia de estilo `docs/ESTILO_C.md` para aprovação).

### Sessão 21 — 2026-12-15 — C0 (guia de estilo do C e build do núcleo)
- `docs/ESTILO_C.md`: guia para aprovação. C23 com o GCC 16.2 do toolchain; recursos do C23 usados e
  evitados; pastas por conceito em `core/` (cada uma nasce na sua fase) e dependência só "para baixo";
  nomes (`modulo_verbo` para funções, `PascalCase` com prefixo para tipos); formatação K&R, 4 espaços,
  100 colunas; comentários de topo, de `.h` e de porquê; memória só por arenas com quatro tempos de vida
  (programa, sessão, análise, pedido) e `Str` (ponteiro + tamanho, UTF-8, UTF-16 só na fronteira com o
  Windows); erros por `bool` + `Error *` no último parâmetro, `assert` para erro de programação, aborto
  só na falta de memória; lista do que não fazer; testes (pytest diferencial + um executável C por
  módulo no CTest, sem framework); exemplo de `.h` (arena).
- Build: `core/CMakeLists.txt` (C23, avisos, `-Werror` no Debug), `core/CMakePresets.json` (debug/release
  com gcc e ninja do toolchain via `$env{LOCALAPPDATA}`, saída em `build/core-<preset>`), `core/main.c`
  (só `--version`), `.editorconfig`. Executável `asmdbg-core` até a C8.
- Conferido: `cmake --preset debug|release` + build compilam sem aviso; `asmdbg-core --version` imprime
  `asmdbg-core 0.0.0` (saída 0) e sem argumento mostra o uso (saída 2). `test_docs_sync` verde.
- Decisões tomadas para confirmar na revisão: nome `asmdbg-core`; `#pragma once` em vez de include
  guard; `-Wconversion` fora (forçaria casts demais e pioraria a leitura; casts que perdem dados ficam
  explícitos por regra); caminho do toolchain com a versão fixa no preset (muda junto quando o
  toolchain for atualizado).
- Próximo passo: o usuário lê e aprova (ou ajusta) o `docs/ESTILO_C.md`; depois C1 (base).

### Sessão 21 (cont.) — 2026-12-15 — C1 (base do núcleo em C)
- Guia aprovado pelo usuário ("estilo perfeito e aprovado").
- `core/base/`: `error` (mensagem em buffer fixo, `error_set`/`error_prefix`), `arena` (blocos, `arena_grow`
  cresce no lugar quando é a última alocação), `str` (`Str` ponteiro+tamanho, `StrBuilder`, UTF-8),
  `vec` (vetor genérico por tamanho de item, dentro da arena), `map` (Str -> ponteiro, endereçamento aberto,
  mantém a ordem de inserção como os dicts do Python), `value` (árvore comum a JSON e TOML; inteiro com
  `is_unsigned` para valores de registrador acima de INT64_MAX), `json` (parser estrito RFC 8259 com
  linha/coluna nos erros; escrita idêntica a `json.dumps(ensure_ascii=False)`, com e sem indent, floats no
  formato do `repr`), `toml` (TOML 1.0 sem datas; CRLF normalizado como o tomllib; recusa chave repetida,
  tabela definida duas vezes, valor reaberto como tabela), `win32` (UTF-8<->UTF-16, mensagem do
  GetLastError), `file` (ler/escrever arquivo inteiro, existe), `process` (`process_run` com stdout/stderr
  separados, timeout e stdin NUL; `process_start/write/read/wait/kill/close` para o gdb; aspas da linha de
  comando pelas regras do CRT da Microsoft; sem janela de console).
- Testes: `core/tests/` com `check.h` (CHECK, CHECK_STR) e um executável por módulo no CTest (9);
  `process_child` confere argumentos (espaço, aspas, barras finais, vazio, acentos), pasta, ambiente, código
  de saída, os dois fluxos com 1 MB cada (sem travar), timeout e conversa por pipe; `value_tool` +
  `tests/test_core_base.py`: compila o núcleo, roda o CTest e compara byte a byte com o Python os 60 `.toml`
  do repositório (tomllib) e documentos JSON (protocolo, aninhados, 3000 floats aleatórios incluindo
  subnormais, inteiros nos limites de 64 bits) com indent nenhum/1/2.
- Conferido: Debug (`-Werror`) e Release compilam sem aviso; CTest 9/9 nas duas; `test_core_base.py` 72/72.
- Emendas ao guia (para aprovação junto com a C1): (a) `[[gnu::format(gnu_printf, ...)]]` permitido nas
  funções no estilo printf (o compilador confere o formato; `gnu_printf` porque no MinGW `printf` é o
  formato antigo da Microsoft, sem `%zu`); (b) `malloc` só em `arena.c`: vetor, StrBuilder e mapa crescem
  dentro da arena (`arena_grow`), em vez de o vetor usar `realloc` próprio — um padrão de memória só;
  (c) `CHECK_STR` junto do `CHECK` nos testes.
- Roteiro de leitura da C1: `error.h` → `arena.h`/`arena.c` → `str.h` → `vec.h` → `map.h`/`map.c` →
  `value.h` → `json.h`/`json.c` (parser de cima para baixo, depois a escrita e `write_float`) → `toml.c`
  (topo explica o modelo; ler `toml_parse` no fim e descer) → `win32.h` → `file.c` → `process.h`/`process.c`
  (comentário do topo, `append_quoted_argument`, `collect_until_exit`) → `tests/check.h` e um teste qualquer.
- Próximo passo: o usuário lê e aprova a C1 (e as emendas); depois C2 (emulador DOS) ou C3, conforme a ordem
  que o usuário preferir (dúvida já registrada em "Decisões ainda abertas").

### Sessão 22 — 2026-12-15 — C2a (ULA e CPU do emulador DOS em C)
- C1 e emendas ao guia aprovadas pelo usuário ("pode iniciar a C2").
- A C2 é grande demais para uma sessão (~5.500 linhas de Python); dividida em partes, cada uma com seus
  commits e roteiro de leitura: **C2a** ULA + CPU (feita); **C2b** disassembler; **C2c** máquina (memória,
  carga de .COM/.EXE, BIOS/DOS, teclado, PIT/PIC, vídeo, histórico e watchpoints); **C2d** linker OMF;
  **C2e** mapa de linhas; **C2f** sessão (thread, eventos, paradas). A leitura pode ser por parte ou no fim
  da C2, como o usuário preferir.
- `core/dos/alu.{h,c}`: resultados e FLAGS de ADD...CMP, INC/DEC, shifts/rotates, SHLD/SHRD, condições;
  sem registradores nem memória; tamanho do operando em bytes (1/2/4). Sem `<stdbit.h>` no MinGW: paridade,
  bsf e bsr escritos à mão.
- `core/dos/cpu.{h,c}`: o mesmo conjunto e os mesmos detalhes do `cpu.py` + `cpu386.py`. Um `switch` por
  opcode (faixas antes dele), mapa 0Fh em `execute_0f`, uma função por instrução para as formas de 16 e
  32 bits (`word_size()`); `regs[]` com 32 bits. A CPU fala com o resto do PC por um `DosBus` (interrupção →
  DELIVER/HANDLED/STOP, portas, e `before_read`/`before_write` opcionais por byte para histórico e
  watchpoints; nulos = custo zero). Falta = `bool` que sobe até `dos_cpu_step`, tipo e mensagem idênticos aos
  do Python; em falta a CPU volta o CS:IP sozinha; `DOS_STEP_STOPPED` quando o barramento pediu parada.
- Teste diferencial `tests/test_core_dos_cpu.py` + `core/tests/dos_cpu_tool.c`: 96 mil casos aleatórios
  (8 sementes) nas duas CPUs, estado final idêntico byte a byte (registradores, FLAGS indefinidos inclusive,
  contagem, falta e mensagem, bytes escritos, escritas em porta). Numa semente todo opcode válido de um byte
  e do mapa 0Fh executa. Testes em C: `test_dos_alu.c`, `test_dos_cpu.c` (casos à mão).
- **Bug achado no Python e corrigido** (`cpu386.py`): `jmp rel32` (66h E9) somava o deslocamento ao IP de
  antes de lê-lo (destino 4 bytes antes). Regressão em `test_dos_386.py`.
- Conferido: Debug e Release sem aviso; CTest 11/11 nas duas; pytest dos testes C e DOS 147/147.
- Roteiro de leitura da C2a: `dos/alu.h` → `dos/alu.c` (`dos_alu_arithmetic`, depois `rotate` e
  `dos_alu_shift`) → `dos/cpu.h` (comentário do topo, `DosBus`, `DosCpu`) → `dos/cpu.c` de cima para baixo
  pelas seções: faltas, memória e pilha, bytes da instrução, registradores, ModR/M (`decode_modrm`),
  interrupções, multiplicação/divisão, strings (`string_instruction`), grupos, mapa 0Fh, `execute` e por
  fim `dos_cpu_step` → `tests/test_dos_cpu.c` (como se dirige a CPU) → `tests/test_core_dos_cpu.py`.
- Próximo passo: C2b (disassembler), salvo se o usuário quiser ler a C2a antes.

### Sessão 22 (cont.) — 2026-12-15 — C2b–C2f (emulador DOS em C completo)
- Pedido do usuário: concluir a C2 inteira antes de qualquer leitura, com um roteiro único no fim.
- **C2b** `dos/disasm`: o disassembler do `disasm.py`, kind (call/int/ret/jmp/jcc/loop/string) incluso.
- **Base**: `base/thread` (Mutex/Condition sobre SRWLOCK, Thread sem malloc), `base/clock` (relógio,
  sono, hora local) e, em `base/file`, arquivos abertos (`FileHandle`: abrir, ler, gravar, posicionar,
  truncar, apagar) e `file_full_path` (o `resolve()` dos breakpoints `arquivo:linha`).
- **C2c** máquina: folhas `dos/cp437`, `dos/mz`, `dos/font` (fontes OEM do Windows como ROM do VGA),
  `dos/devices` (PIT, PIC, controlador de teclado, porta 61h, DAC), `dos/history` (anel de entradas +
  diário circular de registros de tamanho variável); `dos/machine` (carga, laço, IRQs, teclado entre
  threads, relógio virtual, breakpoints/watchpoints/breakpoints de INT, desfazer), `dos/bios` (INT 10h/15h/
  16h/1Ah, IRQ0/IRQ1) e `dos/kernel` (INT 21h). Um tratador que não termina grava o motivo em
  `machine->halt` e devolve false até o run (o lugar das exceções do Python). Diferencial
  `tests/test_core_dos_machine.py` (37 cenários; CRC do megabyte de memória e da paleta).
- **C2d** `dos/omf` (linker OMF → MZ, `.map`, `--info`) + montagem e resumo do cabeçalho em `dos/mz`.
  Diferencial `tests/test_core_dos_omf.py` (13 cenários; `.EXE` e `.map` byte a byte, erros, resumos).
- **C2e** `dos/srcmap`: listagem e `[map all]` do NASM, índice endereço ↔ linha, layout de .COM (map) e
  .EXE (link). Escolher quais linhas são instruções e onde ficam labels sem offset precisa do parser:
  fica para a C3 (quem chama acrescenta as linhas). Diferencial `tests/test_core_dos_srcmap.py`.
- **C2f** `dos/session`: a sessão inteira (paradas com os motivos do gdb, passos por instrução e linha,
  finish, breakpoints, watchpoints, INT, voltar no tempo, histórico, pilha, registradores, expressões,
  desmontagem, explicação). O tamanho dos símbolos de dados vem por callback (C3). Diferencial
  `tests/test_core_dos_session.py` (um .COM e um .EXE, cada linha impressa idêntica).
- Testes C por módulo: dos_devices, dos_cp437, dos_history, dos_mz, dos_font, dos_machine, dos_omf,
  dos_srcmap, dos_session (sem NASM). CTest 21/21 em Debug e Release, sem aviso; pytest do núcleo + DOS
  170/170.
- Diferenças deliberadas em relação ao Python (só em entradas inválidas): objeto OMF truncado, índice
  inválido ou dados fora do segmento viram mensagem de erro (o Python soltava exceção); endereços de
  watch/breakpoint negativos ou acima de 1 MiB são recusados; o watch guarda no máximo 256 bytes do valor
  antigo; nomes OMF em Latin-1 têm maiúsculas para ASCII e À–Þ, mas ß/µ/ÿ ficam como estão.
- Bug achado e corrigido no C durante os testes: quando uma instrução sozinha não cabia no diário, o
  histórico inteiro era descartado; agora só a entrada dela.
- Achado no Python, **não corrigido** (o C repete, para ficar idêntico): a regex da listagem
  (`gdb/srcmap.py`) exige espaço depois dos dados, e as linhas de continuação (sem texto do fonte) não
  casam; uma linha que ocupa mais de uma linha da listagem fica com o tamanho só da primeira (9 bytes).
  Afeta dados longos e instruções de 386 com mais de 9 bytes. Decidir na C3.
- Roteiro de leitura da C2 inteira (mais curto primeiro, cada módulo é `.h` → `.c`):
  1. base: `thread`, `clock`, a parte de arquivos abertos de `file` e `file_full_path`;
  2. C2a: `dos/alu` → `dos/cpu` (roteiro da sessão 22 acima);
  3. `dos/disasm` (tabelas no topo, `decode_modrm`, depois `dos_disasm_decode`);
  4. folhas: `dos/cp437`, `dos/mz`, `dos/font`;
  5. `dos/devices` (PIT pela contagem no tempo virtual; PIC; teclado; DAC);
  6. `dos/history` (comentário do topo: anel + diário; `dos_history_record`, percorrer para trás);
  7. `dos/machine.h` (layout, `DosMachine`, API e a seção de serviços dos tratadores) → `dos/machine.c`
     pelas seções: registros do histórico e desfazer, watchpoints, teclado, relógio e velocidade, portas,
     interrupções nativas e o stub, IRQs, `init_bios`, carga (`setup_psp`, `load_com`, `load_exe`), laço
     (`run_loop`, `dos_machine_run`), API de depuração;
  8. `dos/bios.c` (`int10` e funções) → `dos/kernel.c` (INT 21h: console, linha, arquivos, blocos);
  9. `dos/omf.h` (regras de ligação no topo) → `dos/omf.c`: leitura dos registros, `dos_omf_describe`,
     depois `dos_omf_link` e as etapas na ordem em que ele as chama, e o `.map`;
  10. `dos/srcmap`;
  11. `dos/session.h` (mapa das paradas no topo) → `dos/session.c`: saída e descarregador, paradas
      (`stop_from`, `watch_info`), `run` e os passos, breakpoints, watchpoints, voltar no tempo, estado,
      pilha, `dos_session_explain`;
  12. testes: `test_dos_machine.c`, `test_dos_session.c` e um diferencial (`test_core_dos_session.py`).
- Próximo passo: o usuário lê e aprova a C2; depois a C3 (leitura do NASM).

### Sessão 23 — 2026-12-15 — C3 (leitura do NASM em C)
- Pedido do usuário: "C2 Aprovada. Pode iniciar a C3". C3 inteira feita antes da leitura, roteiro único no fim.
- **Base**: `file_is_absolute`, `file_name_of`, `file_join`, `file_same_path` (antes `nasm_same_file`),
  `file_make_temp_folder`/`file_remove_temp_folder` e `process_find_program` (o `shutil.which`).
- **C3a** folhas de `nasm/`: `text` (comentário, nomes, strings com escapes de crase, linhas pelas regras
  do `splitlines`, continuação com `\`), `registers` (registrador decodificado pela forma do nome, sem
  tabela gigante), `expr` (tokens + árvore + texto de volta) e `eval` (valor com endereço/seção; três
  resultados: ok, não resolvido, inválido).
- **C3b** `nasm/unit` (estrutura, argumentos, `compile_commands.json` com as regras do
  `CommandLineToArgvW`, soma com as configurações do projeto) e `nasm/directives` (varredura do fonte
  original: `%define`, `%if` com três estados, `%macro`, `%include` até 32 níveis, chamadas de macro).
- **C3c** `nasm/preprocess`: `nasm -E`, rastreio de `%line` (corpo de macro do NASM 3 volta para a
  chamada) e reconcile dos ramos com o que o NASM emitiu.
- **C3d** `nasm/keywords` (mnemônicos gerados das famílias), `nasm/parser` (statement por linha; falha vira
  `unknown` sem perder o label) e `nasm/symbols` (seções, offsets, equ adiados, tamanhos, strucs).
- **C3e** `dos/program` (pendência da C2): monta de novo o texto do `nasm -E` com listagem, escolhe as
  linhas de instrução pelo parser, põe os labels de .EXE sem offset na primeira linha listada da mesma
  seção e dá à sessão o tamanho dos símbolos (`dos_program_symbol_size`). **Emenda do guia a confirmar
  na leitura**: `dos` passa a incluir `nasm` (antes só `base`); `nasm` nunca inclui `dos`, sem ciclo.
  Se preferir outra pasta (ex.: só em `server`, na C6), é mover um módulo.
- Testes C: nasm_text, nasm_registers, nasm_expr, nasm_directives (varredura + rastreio sem NASM),
  nasm_parser (statements + tabela), nasm_unit; base ganhou casos em file e process. CTest 27/27 em
  Debug e Release, sem aviso.
- Diferenciais: `tests/test_core_nasm.py` (palavras-chave e registradores; ~3100 expressões com texto,
  símbolos e valor; linhas difíceis do parser; front-end inteiro por unidade — varredura, linhas com
  posição e site, statements, tabela de símbolos — em todo o corpus, nos exemplos e no Brick Smash win64 e
  elf64; unidades do projeto e um `compile_commands` com aspas). `test_core_dos_srcmap.py` e
  `test_core_dos_session.py` agora montam o mapa só pelo lado C (antes recebiam as linhas do Python),
  e os programas DOS do corpus e dos exemplos entram na comparação. pytest do núcleo + front-end:
  752 passaram, 26 pulados (casos DOS de `test_parser.py`, que só monta win64/elf64, como antes).
- Bugs achados no C pelos diferenciais e corrigidos: item de pilha lido depois de diminuir a contagem
  (`%endmacro`/`%endif`); pai do `%if` lido depois de empilhar o ramo novo.
- Diferenças deliberadas em relação ao Python:
  - valores com 64 bits e volta no estouro (o NASM faz o mesmo); o Python usa inteiros sem limite (um
    número com mais de 64 bits fica de fora do diferencial por isso);
  - deslocamento negativo dá "deslocamento negativo" (o Python soltava ValueError sem tratar);
  - o `%if` da varredura usa o mesmo avaliador das expressões (precedência do NASM, `/` e `%` sem sinal);
    o Python tinha um avaliador próprio, com outra precedência e divisão de float. O reconcile com a saída
    do `nasm -E` decide os ramos de qualquer jeito;
  - fontes lidos como bytes (o Python decodificava com `errors="replace"`, e strings em Latin-1/CP437
    ficavam com tamanho errado);
  - `\u` com hex inválido consome só os dígitos hex; nome vazio antes de `:` em `global` é pulado (o Python
    dava IndexError); falha ao ler um arquivo vira erro em vez de exceção;
  - o executável do NASM das unidades usa `SearchPathW` (como o `shutil.which`, sem PATHEXT inteiro).
- Adiados: `overlay.py` (texto do editor não salvo) para a C6 (checagem ao vivo); `objfile.py` (leitor
  COFF/ELF) para a C5 (usado pelo gdb e pelo mapa .asm); leitor do `asmdbg.toml` em C para a C4 (contrato
  da análise) — até lá `nasm_load_units` recebe os campos já lidos (`NasmProjectSources`).
- **Pendência da listagem (C2), decidida**: fica como está, idêntica ao Python. Conferido com o NASM 3:
  uma instrução tem no máximo 15 bytes, ou seja, duas linhas na listagem, e as duas casam (a primeira tem o
  texto do fonte depois, a última tem espaços de preenchimento): o tamanho sai certo (ex.: 14 bytes). Só
  dados com 3 ou mais linhas ficam curtos, e dados não entram no mapa. Se algum consumidor precisar do
  tamanho de dados pela listagem, corrigir nos dois lados.
- Roteiro de leitura da C3 inteira (cada módulo é `.h` → `.c`):
  1. base: `file_join`/`file_same_path`/pasta temporária em `base/file`, `process_find_program`;
  2. `nasm/text` (a "gramática" de baixo: nomes, strings, linhas lógicas);
  3. `nasm/registers` (`nasm_register_find`: forma do nome → banco, largura, família);
  4. `nasm/expr.h` (a árvore `NasmNode`) → `expr.c`: tokenizador, depois os níveis de precedência de cima
     para baixo, `nasm_node_text`; em seguida `nasm/eval` (`apply_binary`, `apply_on_address` para os
     endereços);
  5. `nasm/unit` (estrutura → argumentos → linha de comando → `compile_commands` → `nasm_load_units`);
  6. `nasm/directives.h` (o que a varredura guarda e por quê, no topo) → `directives.c`: expansão de
     `%define`, condições, `scan_file`;
  7. `nasm/preprocess.h` (pos × site) → `preprocess.c`: `nasm_trace_lines` (o `Tracer`), depois
     `nasm_reconcile`;
  8. `nasm/keywords` (só o começo: como as famílias geram os mnemônicos);
  9. `nasm/parser.h` (os tipos do statement) → `parser.c`: `nasm_parse_line`, operandos, memória, dados;
  10. `nasm/symbols.h` → `symbols.c`: o `Builder` na ordem do laço (`define_label`, `handle_equ`, `emit`),
      depois `finish` (`size_labels_of`, `build_struc`);
  11. `dos/program` (o fecho da C2) e a emenda de pastas em `docs/ESTILO_C.md` §2;
  12. testes: `test_nasm_parser.c`, `test_nasm_directives.c` e o diferencial `tests/test_core_nasm.py`.
- Próximo passo: o usuário lê e aprova a C3 (e a C2, ainda aguardando); depois a C4 (análise estática).
- **Aprovação (2026-12-15)**: o usuário leu e aprovou a C2 e a C3, incluindo a emenda do guia (`dos` inclui
  `nasm`) e a decisão de manter a leitura da listagem igual à do Python. Próxima fase: C4.

### Sessão 24 — 2026-12-15 — C4 (análise estática em C)
- Pedido do usuário: "Pode avançar para a C4". C4 inteira feita antes da leitura, roteiro único no fim.
- **Base**: `glob` (padrões `*`, `?`, `[...]`, com e sem caixa), `file_list_folder`, `file_relative_path`
  (o `os.path.relpath`) e, no fim, os testes de caractere que estavam repetidos em quatro módulos:
  `str_is_space`, `str_is_word_char`, `str_is_word_boundary`, `str_lower`/`str_upper`.
- **C4a–C4c** fundação: `analysis/catalog` (as regras, iguais ao catálogo Python), `finding` (lista com a
  chave de duplicata e `finding_sort` estável), `regset` (48 famílias num `uint64`), `abi`, `project`
  (o `asmdbg.toml` inteiro, `.asmdbg/` incluído), `suppress`, `report` (texto/JSON/SARIF) e
  `prototypes` (leitor de C dos `c_sources` e headers, sem regex).
- **C4d** `mnemonics`, `effects` (leitura/escrita de registradores), `access` (largura e escrita de
  memória, alinhamento SIMD) e `program` (unidades, funções, alvos, donos, `program_finding`).
- **C4e** `stack` (STK001–008, MEM008), `flow` (FLAGS001/002, ABI003) e `cfg` (CFG001–004).
- **C4f** `values` (ABI001/002/004, PRT001–004, RET001) e `liveness` (REG001).
- **C4g** `memory` (MEM001–011, DIV001) e `resources` (RES001/002).
- **C4h** `hygiene` (HYG001–009), `includes` (INC001/002, separado da higiene por ser outro conceito; a
  higiene o chama na mesma ordem do Python), `sections` (SEC001/002, BLD001 montando com as flags do build)
  e `dos` (DOS001–006).
- **C4i** `check` (as famílias na ordem do `api.check`, `[suppress]`, ordenação; caminho DOS só com DOS,
  higiene e BLD001) e o comando `asmdbg-core check [--config] [--root] [--format text|json|sarif] [-o]`,
  com os mesmos códigos de saída (0/1/2). O NASM do toolchain do asmdbg fica para a C8; até lá vale o do
  projeto ou o do PATH.
- Testes: `core/tests/analysis_tool.c` (catálogo, projeto, programa, protótipos, cada família de regras,
  análise inteira) e o diferencial `tests/test_core_analysis.py`: cada família nos 119 casos (variantes do
  corpus, exemplos, Brick Smash fixture e o vivo, só leitura), a análise inteira com os suprimidos (564
  achados, 296 suprimidos), `[suppress]` inválido, protótipos (corpus, Brick Smash com headers do SDL,
  cantos), relatórios, e o `asmdbg-core check` contra o `asmdbg check`. Testes C novos:
  `test_analysis_project.c`, `test_analysis_prototypes.c`. CTest 30/30 em Debug e Release, sem aviso.
  Suíte pytest inteira: 3568 passaram, 40 pulados.
- Correção no Python: os locais relacionados do BLD001 (queda do NASM com `-F cv8`) vinham da iteração de
  um `set` e mudavam de ordem com a semente de hash; agora seguem o nome da seção, a ordem da mensagem.
- Bugs achados no C pelos diferenciais e corrigidos: pilha de trabalho dos valores lida depois de diminuir
  a contagem; junção de `defs` dos valores; ramo de PRT003 duplicado.
- Diferenças deliberadas em relação ao Python:
  - `relpath` entre drives diferentes devolve o caminho absoluto (o Python lançava ValueError);
  - erros de tipo no `asmdbg.toml` são acusados na leitura; argumentos não-string do `run.toml` são pulados;
  - protótipos e fontes C lidos como bytes; byte ≥ 0x80 conta como letra nas buscas de palavra inteira
    (o Python decodificava com `errors="replace"`);
  - valores seguem saltos para labels só dentro da mesma unidade;
  - RES001 com várias criações no mesmo mau uso: na ordem dos statements (o Python, na ordem de um
    `frozenset`);
  - BLD001: falha ao iniciar o NASM é tratada como o tempo esgotado (o Python lançava exceção);
  - `asmdbg-core check -o` grava com `\n` (o Python, `\r\n` no Windows); a versão no JSON/SARIF é a do
    núcleo C.
- Arquivos acima de ~800 linhas, cada um um conceito só, com seções: `values` (1526), `dos` (~1260),
  `stack` (1011), `prototypes` (~920), `memory` (915), `hygiene` (~810).
- Roteiro de leitura da C4 inteira (cada módulo é `.h` → `.c`):
  1. base: `base/glob`, `file_relative_path` e `file_list_folder` em `base/file`, os testes de caractere
     em `base/str`;
  2. `analysis/catalog` → `finding` → `regset` → `abi` (os tipos que todo o resto usa);
  3. `analysis/project` (o `asmdbg.toml` → `Project`) e `analysis/suppress`;
  4. `analysis/report` (texto, JSON, SARIF);
  5. `analysis/prototypes` (tokens → declarações → typedefs → a busca nos headers);
  6. as folhas das regras: `mnemonics`, `effects`, `access`;
  7. `analysis/program.h` (Function, Target, ProgramUnit) → `program.c`: `program_init` (funções, alvos,
     donos), depois `program_target`, `program_owner`, `program_finding`;
  8. `analysis/stack` (contextos por entrada, cadeias do STK001, STK002 agrupado, shadow space);
  9. `analysis/flow` (`flow_successors` e as três regras) e `analysis/cfg`;
  10. `analysis/values` (o maior: `Val`/`RegState`, ponto fixo por função e entre funções, evidências,
      regras, RET001);
  11. `analysis/liveness`;
  12. `analysis/memory` e `analysis/resources`;
  13. `analysis/hygiene`, `analysis/includes` e `analysis/sections`;
  14. `analysis/dos` (valores de 16 bits, AH, pilha, a caminhada);
  15. `analysis/check` e `main.c` (o comando);
  16. testes: `test_analysis_project.c`, `test_analysis_prototypes.c`, `analysis_tool.c` e o diferencial
      `tests/test_core_analysis.py`.
- Próximo passo: o usuário lê e aprova a C4; depois a C5 (gdb/MI).
- Aprovação (mesma data): o usuário aprovou a C4. Antes de publicar, os casos do projeto de referência
  saíram de `test_core_nasm.py`/`test_core_analysis.py` (que vão para a cópia pública) para o
  `tests/test_bricksmash_core.py` (só local, 34 testes). Cópia pública de C0–C4 enviada ao `main`
  (4721d15). Próximo passo: C5 (gdb/MI).

### Sessão C5 — 2026-12-15 (documento 1.72)

- Primeiro o bug "estado de erro preso" (pedido do usuário para o início da C5), diagnosticado na versão
  Python. Causa confirmada: hipótese (a). Breakpoint de linha `.asm` vira int3 no endereço que o mapa `.asm`
  calcula do fonte; quando o mapa não corresponde ao executável o int3 cai no meio de uma instrução e o
  programa cai. Dois caminhos reproduzidos por teste (`tests/test_session_staleness.py`, vermelhos antes):
  1. sessão ociosa: Memória/Console/Watch criam a sessão gdb sem rodar; o Executar depois do build
     reaproveitava essa sessão, com o gdb e o mapa do executável antigo (erro "Cannot access memory" ou
     int3 errado). Só reabrir a UI limpava: é o sintoma relatado;
  2. fonte salvo depois do build (build falhou, ou executável de outra versão): o mapa sai do fonte novo.
  Correção (e9a3c5d): a sessão guarda (mtime, tamanho) do executável e o servidor troca a sessão quando ele
  muda (`program_changed`); depois de resolver as bases, o mapa confere os bytes fixos de cada linha da
  listagem com a memória do programa e tira do mapa as seções que não conferem; breakpoint nelas é
  recusado com "o executavel nao corresponde ao fonte ... recompile". As hipóteses (b) e (c) não se
  confirmaram nos testes (o `kill` encerra o gdb e o host; o ambiente vem do `resolve().env()`).
  Dois testes antigos rodavam o executável do `build.py --fixed` com o fonte do exemplo (que tem o bug):
  `test_gdb.py::test_session_asm_breakpoint_and_state` e `test_runtime.py::test_typed_watchpoint` passaram
  a usar o fonte do próprio build, como a regra nova exige.
- Núcleo C (core/):
  - `nasm/listing` e `nasm/srcmap`: a listagem e o mapa endereço↔linha saíram de `dos/` (servem aos dois
    depuradores); a listagem agora traz os bytes de cada linha (-1 nos campos relocados) e
    `nasm_srcmap_verify` faz a conferência acima. `dos/srcmap` ficou com o mapa do `-f bin` e os layouts.
  - `nasm/objfile`: símbolos e seções de objetos COFF e ELF64.
  - `gdb/mi` (registros MI → árvore `Value` com a forma dos dicts do Python), `gdb/client` (processo do
    gdb, thread de leitura, tokens por comando com várias threads esperando, fila de eventos),
    `gdb/srcmap` (remonta cada unidade com listagem; bases pelos labels do objeto), `gdb/session`
    (start até o main, run, passos por linha `.asm`, finish por profundidade de pilha, backtrace completo,
    breakpoints `.asm` pendentes, watch, registradores, memória, disassembly, bibliotecas, console),
    `gdb/explain` (crash: SSE desalinhado com o call provável, ponteiro nulo/inválido, origem do valor pela
    análise de valores, achados na cadeia, DLLs), `gdb/aligncheck` (alinhamento em runtime, watch tipado),
    `gdb/runner` + `asmdbg-core run` (equivale a `asmdbg run`).
  - Análise: `stack_analyze` expõe a profundidade por instrução; `values_origin`, a origem de um
    registrador.
  - `asmdbg-console-host` (`core/console_host.c` + `base/console`): modos `run` e `attach` do
    `console_host.py`; a sessão C segura o console do programa com ele.
  - base: `file_folder_of`, `file_stamp`, `value_copy`, variável de ambiente, encerrar/observar processo por
    id, processo no console próprio, cancelar leitura bloqueada de uma thread.
- Bugs achados pelos diferenciais e corrigidos no Python: escape octal do MI é um byte cru (acentos UTF-8
  chegavam como Latin-1); registro MI mal formado (`+download,{...}`) derrubava a thread de leitura (agora
  vira texto). No C: a raiz do projeto tinha barra final (mensagens diferentes do Python, também no
  `check` da C4); o registro MI apontava para o texto da mensagem já liberado (achado pelo roteiro de
  sessão, corrigido copiando a linha para a arena de quem lê).
- Verificado: ctest 31/31 (debug; release compila sem avisos); `tests/test_core_gdb.py` 16 testes
  comparando com o Python (registros MI de uma sessão real do gdb + linhas feitas à mão, objetos e
  listagens win64/elf64 de todo o corpus, sete roteiros de sessão — crash, passos, step into, alinhamento
  com e sem bug, sem projeto, executável que não confere com o fonte — e `run` em seis casos com saída,
  stderr e código de saída idênticos); `test_console_host.py` nos dois hosts; testes do núcleo
  (2194) e a suíte Python verdes.
- Diferenças deliberadas: `gdb_find` ainda não procura o gdb do toolchain do asmdbg nem o runner põe as
  pastas do toolchain no PATH (`TODO(C8)`; nos testes o ambiente vem de `resolve().env()`); o host C
  repete o `AttachConsole` por até ~1 s quando o console do programa ainda não existe.
- Roteiro de leitura da C5 (cada módulo `.h` → `.c`):
  1. a correção do bug: `asmdbg/gdb/srcmap.py` (`listing_bytes`, `verify`), `session.py`
     (`program_changed`), `ui/server.py` (`_ensure_session`) e `tests/test_session_staleness.py`;
  2. `nasm/listing` → `nasm/srcmap` (o mapa e a conferência) → `dos/srcmap` (o que ficou);
  3. `nasm/objfile`;
  4. `gdb/mi` → `gdb/client` (filas, tokens, o fechamento com `thread_cancel_io`);
  5. `gdb/srcmap` → `gdb/session` (abrir, start, breakpoints, passos, backtrace completo);
  6. `analysis/stack` (`stack_analyze`) e `analysis/values` (`values_origin`);
  7. `gdb/explain` → `gdb/aligncheck` → `gdb/runner` e o `run` em `main.c`;
  8. `base/console` → `console_host.c`;
  9. testes: `test_nasm_srcmap.c`, `gdb_tool.c` e os diferenciais `tests/test_core_gdb.py` e
     `tests/test_console_host.py`.
- Próximo passo: o usuário lê e aprova a C5; depois a C6 (servidor JSON + CLI).

### Sessão C6 — 2026-12-15 (documento 1.73)

- O usuário aprovou a C5 e pediu a C6.
- Núcleo C, pasta nova `core/server/` (biblioteca `asmdbg_server`):
  - `nasm/overlay` (c560ff7): o texto não salvo dos editores (análise ao digitar, E6). O `overlay.py` era
    estado global; no C ele viaja no `Project` e em cada `NasmUnit` e todo leitor de fonte o usa
    (diretivas, guarda de include, `nasm -E`, montagem do BLD001, com cópia temporária e `-I` da pasta).
  - base (2638dd4): processo em console novo com saída num pipe, pasta do próprio executável, variável de
    ambiente do processo e **lista de handles herdados** no `CreateProcess` (sem ela o console host herdava
    a saída padrão do servidor e segurava o pipe da UI); `gdb_needs_alignment16` no explain.
  - `server/autodetect` (o `ui/project.py`), `server/navigate` (o `navigate.py`; cada regex virou uma função
    com o nome do que casava), `server/complete` (o `complete.py`; lista de palavras do NASM embutida com
    `#embed`, cópia em `core/server/nasm_reserved.txt` até a C8) (bcf2189).
  - O servidor (9e704fb): `server/server` (estado e saída das mensagens), `server/serve` (thread de leitura,
    thread de trabalho, tabela de comandos), `server/protocol` (argumentos e respostas),
    `server/workspace` (open/reload/set_program/check/suppress/source/run_settings/build_type/navegação/
    autocompletar), `server/debugging` (sessão gdb e o que os dois depuradores dividem: breakpoints,
    run/step/finish/back, estado, memória, símbolo tipado, watch, alinhamento, attach, executar sem
    depurar), `server/dos_debugging` (sessão DOS, tela, teclado, velocidade, fonte, histórico).
  - `server/bridge`: documentação (C7), ferramentas e novo projeto (C8) continuam em Python; o servidor C
    mantém um `python -m asmdbg serve` em segundo plano e repassa esses pedidos. Comando novo no Python:
    `docs_catalog` (as páginas que o autocompletar lê). O PATH do servidor recebe as pastas do toolchain
    (como o `resolve().env()`), então nasm, gdb e as DLLs dos programas são achados como no Python.
  - `asmdbg-core serve` e `asmdbg-core link` (o linker OMF, igual ao `asmdbg link`).
- UI: `Backend.cs` inicia o `asmdbg-core serve` (ao lado do `AsmdbgUI.exe` instalado, ou
  `build/core-release`/`core-debug` no clone), com o Python como reserva (`ASMDBG_SERVER=python` ou
  executável ausente) e `ASMDBG_PYTHON`/`ASMDBG_ROOT` para a ponte. `tools/build_dist.py` compila o núcleo
  em Release e põe `asmdbg-core.exe` e `asmdbg-console-host.exe` no pacote (só DLLs do sistema).
- Verificado: `tests/test_core_server.py` (8 testes) manda os mesmos pedidos aos dois servidores e exige as
  mesmas respostas e eventos: projeto, check com texto não salvo, supressões (arquivo gravado idêntico),
  argumentos, Debug/Release, reload, ~170 pedidos de navegação/autocompletar/assinatura no projeto de
  referência, detecção em 8 projetos gerados (CLI/GUI, wrapper, DOS) + referência + crashdemo, sessão gdb
  (21 pedidos, endereços mascarados), sessão DOS (26 pedidos: watch, INT break, voltar, histórico, tela) e
  `asmdbg link`. Também à mão: modo console próprio do "executar sem depurar" (host mostra o código e o
  servidor sai limpo) e a UI Release aberta no crashdemo usando o `asmdbg-core` (achados na tela). ctest
  31/31 (debug), release sem avisos; testes do núcleo e do servidor Python verdes.
- Diferenças deliberadas: erro sem `trace`; argumento obrigatório ausente diz "falta o argumento 'x'"; no
  "executar sem depurar" sem console próprio (testes) a saída do programa não entra no fluxo do protocolo;
  suprimir grava os IDs na ordem em que entraram (o Python usava um `set`, ordem variável); `run_settings`
  com save não fecha a sessão na hora: a próxima execução abre uma nova (o Python fechava da thread de
  leitura, o que no C seria fechar uma sessão em uso); colunas da navegação em caracteres (como o Python);
  o `.map` do `link` com `\n`.
- Pendências/limites: a ponte Python cai junto se o servidor for morto à força (a UI usa `Kill(true)`, que
  mata a árvore); instalador não regerado nesta fase (a versão instalada continua no servidor Python até o
  próximo release); a versão do `hello` vem de `ASMDBG_VERSION` em `core/CMakeLists.txt`, que agora entra
  na lista de lugares do bump de versão.
- Roteiro de leitura da C6 (cada módulo `.h` → `.c`):
  1. `nasm/overlay` e onde é usado (`nasm/unit`, `nasm/directives`, `nasm/preprocess`,
     `analysis/sections`, `analysis/includes`);
  2. base: `spawn_with` em `base/process.c` (lista de handles), `process_own_folder`;
  3. `server/autodetect` → `server/navigate` → `server/complete`;
  4. `server/server.h` (o estado e as três travas) → `server/serve.c` (leitura, fila, tabela) →
     `server/protocol`;
  5. `server/workspace` (projeto, análise, supressões, navegação) e `server/bridge`;
  6. `server/debugging` (sessão, `execute`, `after_stop`, estado do gdb) → `server/dos_debugging`;
  7. `main.c` (`serve`, `link`), `ui/AsmdbgUI/Backend.cs` (`FindCore`), `tools/build_dist.py` (`build_core`);
  8. testes: `tests/test_core_server.py`.
- Próximo passo: o usuário lê e aprova a C6; depois a C7 (documentação offline em C).

### Sessão C7a — 2026-12-15 (documento 1.74)

- O usuário aprovou a C6 e, com pouco orçamento de tokens, pediu a C7 dividida em duas: C7a (download, zip,
  decisão do índice) e C7b (o resto).
- Núcleo C:
  - base: `sha256` (BCrypt, por partes, `sha256_file`), `http` (`http_download`: WinHTTP, http/https,
    redirecionamentos, proxy do sistema, 60 s por espera, status != 200 é falha, hash calculado enquanto grava,
    arquivo parcial apagado na falha; as mensagens de erro do WinHTTP vêm do winhttp.dll), `file_make_folders`
    e `file_replace` em `base/file`. O `asmdbg_base` passa a ligar `winhttp` e `bcrypt` (DLLs do sistema).
  - pasta nova `core/docs/` (biblioteca `asmdbg_docs`): `inflate` (DEFLATE do RFC 1951, decodificação canônica
    no estilo do puff.c), `zip` (diretório central, stored/DEFLATE, CRC-32; sem zip64 nem criptografia, que
    nenhuma fonte usa), `sources` (a tabela fixa, igual à `asmdbg/docs/sources.py`), `fetch` (as regras do
    `sources.fetch`: pasta `ASMDBG_DOCS_DIR`/`%LOCALAPPDATA%\asmdbg\docs`, baixa só o que falta ou difere,
    `.part` renomeado só com o SHA256 certo, modo offline, mesmas mensagens em português).
  - `asmdbg-core docs fetch [--offline] [--folder DIR] [FONTES...]`.
- Decisão do índice (C7b): **índice invertido próprio**, num arquivo do asmdbg no lugar do `docs.sqlite`. O
  SQLite seria biblioteca de terceiros (ESTILO_C, seção 1), e a UI não lê o banco: só fala com o servidor
  (`docs_status/search/page/lookup/catalog`), então o formato é livre. O que a C7b precisa reproduzir do
  `index.py`: tabela de termos exatos com pesos (nome idêntico, depois prefixo), busca de texto livre com o
  tokenizador `unicode61 remove_diacritics 2` e a fórmula bm25 do FTS5 (pesos de coluna 10/8/1), o trecho
  (`snippet`) com os marcadores \u0002/\u0003, filtro de biblioteca (`c,sdl3*`) e o JSON da página. O arquivo
  é lido inteiro na memória (como o Python já faz com `deserialize`), para o build poder substituí-lo.
- cppreference: a fonte era `html-book-20250209.tar.xz`, que o inflate não lê. Decisão do usuário: usar o
  `.zip` oficial do mesmo release (`html-book-20250209.zip`, 55,7 MB, SHA256 5389f263...), no Python e no C,
  em vez de escrever um descompressor xz. Conferido: o importador Python lê as mesmas 618 páginas, idênticas, do
  zip e do tar.xz; o leitor C lê as 7322 entradas do zip iguais ao `zipfile`. Quem já tem a documentação
  instalada não é afetado (o `docs_status` olha as fontes do índice, e a chave continua `c`); o próximo
  `asmdbg docs build` baixa o zip uma vez. O ramo tar do `cppref.read_archive` ficou (lê os dois).
- Verificado: `tests/test_core_docs.py` (20 testes): tabela de fontes campo a campo contra a Python; inflate
  contra o zlib (6 conteúdos × níveis 0/1/6/9 × estratégias padrão/fixa/só Huffman/RLE × janelas 15/9 bits) e
  fluxos danificados (cortados e com bit trocado: erro, nunca falha de memória); zip contra o `zipfile` (zip
  feito pelo teste com comentário, pasta, nome não ASCII, entradas com descritor de dados, e os 6 zips reais
  baixados: NASM, cppreference, SDL wiki, inter61a-d), zip danificado; `docs_fetch` contra `sources.fetch` num servidor HTTP
  local (offline sem arquivo, download, já presente com e sem rede, SHA256 fixado diferente com e sem rede,
  404). Também à mão: `docs fetch --offline` confere as 6 fontes instaladas, e um download real
  (nasm, c com o redirecionamento do GitHub, win32 e msdos, 43 arquivos) em 19 s numa pasta temporária. ctest
  33/33 (debug), release sem avisos, `test_core_base.py` + `test_docs.py` verdes.
- Diferenças deliberadas: no 404 o urllib acrescenta a frase do servidor ("HTTP Error 404: File not found"), o
  C escreve só o código; o arquivo de uma lista de arquivos passa por `.part` também (o Python segurava os
  bytes na memória e gravava depois de conferir).
- Roteiro de leitura da C7a (cada módulo `.h` → `.c`):
  1. `base/sha256` → `base/http` (`transfer`: crack da URL, pedido, status, corpo) e `file_make_folders`/
     `file_replace` em `base/file.c`;
  2. `docs/inflate` (de baixo para cima: `read_bits`, `build_huffman`, `decode_symbol`, os três tipos de bloco);
  3. `docs/zip` (registro final → diretório central → cabeçalho local → dados + CRC);
  4. `docs/sources` (a tabela) → `docs/fetch` (`docs_fetch`, `fetch_files`, `download`);
  5. `main.c` (`docs fetch`);
  6. testes: `test_docs_inflate.c`, `test_docs_zip.c`, `docs_tool.c` e `tests/test_core_docs.py`.
- Próximo passo: o usuário lê e aprova a C7a; depois a C7b.

### Sessão C7b — 2026-12-16 (documento 1.75)

- O usuário aprovou a C7a e pediu a C7b. Com a C7b inteira grande demais para uma sessão (o Python dela tem
  ~3.700 linhas) e o contexto crescendo, ela foi dividida (pergunta sem resposta, depois pedido do usuário de
  fases menores): **C7b = índice + busca + comandos**, C7c = modelo/HTML + importadores NASM e cppreference,
  C7d = importadores SDL/Win32/DOS + gerador de exemplos + build em C.
- Núcleo C, `core/docs/`:
  - `unicode61` (o tokenizador do FTS5 com `remove_diacritics 2`: separadores, minúsculas, acentos; acento
    combinante continua a palavra mas não começa uma). As tabelas são dado, não código: `unicode61.txt`, gerado
    por `tools/gen_unicode61.py` perguntando ao próprio SQLite caractere por caractere (`#embed`).
  - `fulltext` (índice invertido em memória: por palavra, as posições por linha/coluna; frase = palavras em
    posições seguidas; a última palavra da busca também casa como prefixo; bm25 e `snippet` portados passo a
    passo do `fts5_aux.c`). Detalhe reproduzido: o `bm25(fts, 10.0, 8.0, 1.0)` do Python dava o 10.0 à coluna
    `id` (não indexada), então título pesa 8, palavras-chave 1 e corpo 1.
  - `index` (lê o `docs.index` inteiro; termos exatos, depois prefixo como o LIKE do SQLite, depois texto
    livre; filtro de biblioteca `c,sdl3*`; página, bibliotecas). O formato está no topo de `index.h`.
- Servidor: `server/documentation` (`docs_status/search/page/lookup` e as linhas do catálogo do autocompletar,
  sem ponte). O índice carrega no primeiro pedido e recarrega quando o `docs.index` muda (botão Instalar).
  Quem só tem o `docs.sqlite` antigo: o servidor pede à ponte `docs_convert` uma vez.
- Python: `index.write` grava também o `docs.index` (`export_plain`, a partir do próprio SQLite); comando
  `docs_convert` no servidor Python. O `asmdbg docs build` da UI continua Python até a C7d.
- Verificado: `tests/test_core_docs.py` (+2: índice de amostra com acentos, frases, prefixos, filtros e
  limites, ~350 pedidos; e o índice instalado real, ~300 pedidos) e `test_core_server.py::test_docs_commands`
  (conversão pela ponte + respostas iguais às do Python, menos o `path`). À mão: 7 rodadas de ~670 pedidos
  aleatórios no índice real (6.966 páginas), 0 diferenças. Carga do índice real + 669 pedidos: ~1,1 s no
  Release. ctest 33/33, release sem avisos, `test_core_server.py`/`test_core_base.py`/`test_docs.py` verdes.
- Diferenças deliberadas: `docs_status.path` aponta o `docs.index`; consulta é minúscula só em ASCII (os
  termos são todos ASCII); caracteres de uso privado e acentos soltos na busca seguem a tabela do SQLite, não
  o `\w` do Python (não ocorrem na documentação).
- Roteiro de leitura da C7b:
  1. `docs/unicode61.txt` (cabeçalho) → `docs/unicode61.h` → `.c` (`take_char`, `docs_tokenizer_next`);
  2. `docs/fulltext.h` (o que o FTS5 fazia) → `.c`: construção (`docs_fulltext_build`), consulta
     (`query_words`, `find_phrase`, `collect_hits`, `bm25`), trecho (`best_start`, `highlight_word`);
  3. `docs/index.h` (formato do arquivo) → `.c` (`docs_index_load`, `term_groups`, `docs_index_search`);
  4. `server/documentation.c` e as trocas em `serve.c`/`workspace.c` (`completion_environment`);
  5. Python: `export_plain` em `asmdbg/docs/index.py`, `cmd_docs_convert`; `tools/gen_unicode61.py`;
  6. testes: `docs_tool query`, `tests/test_core_docs.py` (parte C7b), `test_docs_commands`.
- Próximo passo: o usuário lê e aprova a C7b; depois a C7c.

### Sessão C7c — 2026-12-16 (documento 1.76)

- O usuário aprovou a C7b e pediu a C7c.
- Núcleo C, `core/docs/`:
  - `text` (as regras de espaço do `str` do Python em UTF-8: `strip`, `\s+`, tirar tags; o en space U+2002
    do manual do NASM e o espaço sem quebra contam como espaço, como no Python).
  - `html` (o `HTMLParser` do Python 3.14 com `convert_charrefs=True`, lendo a página inteira: tags,
    atributos com a regra própria de referências em valor de atributo, comentários/declarações/CDATA
    descartados, `<script>`/`<style>` como texto cru, `<title>` cru mas com referências; o `html.unescape`
    completo, com numéricas windows-1252 e o prefixo mais longo de nome sem `;`; e a árvore do `cppref.py`
    com elementos vazios). As 2.231 referências com nome do HTML5 são dado: `entities.txt`, gerado por
    `tools/gen_entities.py` a partir do `html.entities.html5`, com registros de largura fixa buscados por
    bissecção direto no texto embutido (`#embed`), sem montar estrutura.
  - `source_page` (o modelo de página do `model.py`: spans, blocos, `_norm_spans`, `blocks_text`, o JSON que
    o visualizador recebe, `split_keyword`). O nome não é `DocsPage` porque esse já é a linha do índice.
  - `html_blocks` (o `HtmlBlocks`, com os ganchos de link, título e linguagem do código).
  - `nasm_manual` (o `nasm.py`): cada expressão regular virou uma função de varredura com o nome do que
    achava; onde o retrocesso da expressão muda o resultado (`_LEAD`, títulos "<code>A</code> and
    <code>B</code>:"), a função tenta as mesmas alternativas na mesma ordem.
  - `mediawiki` (o `_Conv` do `cppref.py`: spans, blocos, tabelas t-dcl/t-par/t-dsc/t-rev/t-sdsc, itens
    t-li) e `cppreference` (quais páginas, links relativos dentro do arquivo, título, tipo, pai, termos
    de busca e a correção das âncoras). Cada página é lida numa arena própria, liberada depois; o que a
    página guarda é construído ou copiado na arena do chamador.
- Verificado: `tests/test_core_docs.py` (+31): `html.unescape` em ~4.600 casos (todos os nomes, com e sem
  `;`, numéricas nas bordas, 2.000 aleatórios), tokens iguais aos do `HTMLParser` em 16 casos feitos para as
  bordas (atributos, comentários abruptos, CDATA, `</>`, `<` solto, tag sem fim, script com `</scripty>`,
  plaintext) e em todas as páginas do NASM + 40 do cppreference, `html_to_blocks` em 11 casos (lista nunca
  fechada, texto solto em lista, tabela dentro de célula, `<pre>` com `\r\n`), e os dois importadores
  contra o Python nas fontes reais: **251 páginas do NASM e 618 do cppreference idênticas** (JSON da página,
  palavras-chave, títulos das âncoras e o texto do corpo). C novos: `test_docs_html`, `test_docs_source_page`.
  ctest 35/35 (debug), release sem avisos, `test_core_base.py`/`test_docs.py`/`test_core_server.py` verdes.
  Tempo (Release): cppreference 0,98 s contra 7,7 s do Python; NASM 0,08 s contra 0,23 s.
- Diferenças deliberadas: nenhuma na saída. Limites conhecidos (não ocorrem nas fontes): byte NUL no HTML
  conta como separador; o texto é suposto UTF-8 válido (o Python trocava bytes inválidos por U+FFFD; as 640
  páginas usadas são todas UTF-8 válido, conferido).
- Pendências: o `json_write` escreve com `", "`/`": "`; o `docs.index` grava o JSON da página compacto
  (`separators=(",", ":")`), o que entra na C7d junto com o `docs build`. `nasm_manual.c` tem ~900 linhas
  (um conceito só, em seções). Instalador não regerado (nada muda para o usuário até a C7d).
- Roteiro de leitura da C7c:
  1. `docs/text.h` → `.c`;
  2. `docs/entities.txt` (cabeçalho) e `tools/gen_entities.py` → `docs/html.h` → `.c`: referências
     (`find_entity`, `replace_reference`, `unescape_attribute`), tokens (`docs_html_tokens`, `read_start_tag`,
     `tag_end`, `read_end_tag`, comentários), árvore e buscas;
  3. `docs/source_page.h` → `.c` (`docs_spans_normalize`, `docs_blocks_text`, JSON);
  4. `docs/html_blocks.h` → `.c`;
  5. `docs/nasm_manual.h` → `.c` (varredura, `find_chapters`, `manual_link`, `convert_segment`, índice);
  6. `docs/mediawiki.h` → `.c` (`add_inline`, `blocks_of`, `convert_block`, `convert_table` e as tabelas);
  7. `docs/cppreference.h` → `.c` (`site_link`, termos de busca, `fix_anchors`, `docs_cppreference_import`);
  8. testes: `test_docs_html.c`, `test_docs_source_page.c`, `docs_tool` (unescape/tokens/blocks/import) e a
     parte C7c de `tests/test_core_docs.py`.
- Próximo passo: o usuário lê e aprova a C7c; depois a C7d (SDL wiki, Win32, DOS, `callgen`, `docs build` em C).

### Sessão C7d — 2026-12-16 (documento 1.77)

- O usuário aprovou a C7c e pediu a C7d. O Python dela (sdlwiki 377 + callgen 679 + win32docs 556 + dosdocs
  343 + build/escrita do índice) daria outra fase grande demais; seguindo o pedido de fases menores, a C7d ficou
  com o gerador de exemplos e o SDL wiki, e o resto virou a **C7e** (Win32, DOS, `docs build` em C).
- Núcleo C, `core/docs/`:
  - `c_text` (o texto das declarações C: comentários, linhas de pré-processador, espaços, listas no nível de
    cima, palavras, declarador de ponteiro para função), `c_prototype` (o `parse_proto`) e `c_types` (o
    `TypeDB`: typedefs, structs, unions e enums dos blocos Syntax, layout campo a campo, cache por texto).
    Cada expressão regular do `callgen.py` virou uma função de varredura que tenta as posições na mesma
    ordem (o `.*` guloso antes de um parêntese pega o último, o preguiçoso o primeiro).
  - `call_example` (as chamadas NASM System V e Microsoft x64, a chamada em C e as notas do exemplo SysV). A x64
    só será usada pelas páginas Win32 da C7e, mas já está portada e testada.
  - `markdown` (o `_Md` do `sdlwiki.py`: código, links com o retrocesso do `[...]` em volta de crases,
    ênfase, `<br>`, escapes; títulos, cercas de código, tabelas, listas por recuo, citações) e `sdl_wiki` (o
    importador: leitura dos arquivos e rodapé de categorias, tipos lidos na ordem do arquivo, páginas em ordem,
    links para páginas do arquivo, exemplo C/NASM no lugar do primeiro código de "Code Examples" ou depois da
    sintaxe, palavras-chave de `#define` e enumeradores).
  - `source_page` ganhou o bloco `example` (variantes, `official`, `notes`, `missing`); só a variante C entra no
    texto de busca, como no Python.
  - A lista de palavras reservadas do NASM saiu de `server/complete.c` para `nasm/reserved` (o autocompletar e
    os exemplos usam a mesma); `core/server/nasm_reserved.txt` virou `core/nasm/reserved.txt`.
- Verificado: `tests/test_core_docs.py` (+10): **as 5.023 páginas do SDL wiki idênticas** às do Python (JSON,
  palavras-chave, âncoras, corpo); as 1.670 funções com protótipo, chamada C e as duas chamadas NASM (SysV e x64)
  idênticas; 27 protótipos de borda (structs aninhadas e anônimas, bit-fields, arrays, ponteiros para função,
  grafias de inteiro, classes de eightbyte, argumentos na pilha, variádicas, nomes reservados, macros de
  atributo, texto que não é protótipo) e 7 textos markdown feitos para as bordas das expressões. C novo:
  `test_docs_call_example`. ctest 36/36 (debug), release sem avisos, `test_core_server.py`/`test_core_base.py`/
  `test_docs.py`/`test_core_docs.py` verdes (179). Tempo (Release): SDL wiki 0,86 s contra 11,4 s do Python.
- Diferenças deliberadas: nenhuma na saída. Limites conhecidos (não ocorrem nas fontes): na âncora de título só
  letras ASCII viram minúsculas (o único título não ASCII do wiki é em árabe, sem caixa); caractere de palavra =
  letra, dígito, `_` ou byte não ASCII (como em `base/str`); um parágrafo que o Python não conseguia consumir
  (laço infinito dele) avança uma linha.
- Pendências para a C7e: importadores Win32 (`win32docs.py`, notas x64, `struc`/`equ`) e DOS (`dosdocs.py`), as
  páginas `about/index` e `about/licenses`, o `docs build` em C com o JSON compacto do `docs.index`. O bloco
  `example` das páginas Win32 grava `official` antes de `variants` (ordem diferente da do SDL): o modelo vai
  precisar dizer essa ordem. Instalador não regerado (nada muda para o usuário até a C7e).
- Roteiro de leitura da C7d:
  1. `docs/c_text.h` → `.c` (as operações comuns);
  2. `docs/c_prototype.h` → `.c` (`docs_prototype_parse`, `read_parameter`, as macros de atributo);
  3. `docs/c_types.h` → `.c`: leitura (`docs_types_add_code`, `read_typedef` e as três formas), declaradores
     (`read_declarators`), layout (`record_type`, `name_anonymous_record`) e resolução (`resolve_text`,
     `integer_spelling`);
  4. `docs/call_example.h` → `.c` (`make_labels`, `docs_call_example_sysv` com `eightbyte_classes`,
     `docs_call_example_win64`, `listing_text`, as notas);
  5. `docs/markdown.h` → `.c`: em linha (`form_at` e as formas, `link_text_from`), linhas e blocos (`list_end`,
     `read_list`, `read_table`, `blocks_of`);
  6. `docs/sdl_wiki.h` → `.c` (`docs_sdl_wiki_read`, `wiki_link`, `add_example`, `convert_file`);
  7. `nasm/reserved` e a troca em `server/complete.c`;
  8. testes: `test_docs_call_example.c`, `docs_tool` (`import sdl`, `calls`, `calls-from`, `markdown`) e a parte
     C7d de `tests/test_core_docs.py`.
- Próximo passo: o usuário lê e aprova a C7d; depois a C7e (Win32, DOS, `docs build` em C).

### Sessão C7e — 2026-12-16 (documento 1.78)

- O usuário aprovou a C7d e pediu a C7e.
- Núcleo C, `core/docs/`:
  - `win32_markdown` (o `md_to_html` do `win32docs.py`): as páginas do Learn são markdown com HTML misturado;
    viram HTML (front matter, cercas, títulos com as seções `-param`/`-field` do Learn, tabelas, citações e
    alertas, listas, parágrafos; em linha: código, links, negrito, itálico, escapes) e passam pelo mesmo
    conversor do cppreference (`mediawiki`). Como no Python, o teste de código/tag é no primeiro caractere do
    pedaço, não em como ele foi cortado (um texto que começa com crase sem par também vira `<code>`).
  - `win32_api` (as declarações escritas à mão: PROTOS, STRUCTS, CALLBACKS, CONSTANTS, os tipos do Windows) e
    o que sai delas: Syntax, struct C + `struc` NASM com o padding do x64, `#define` + `equ`, e as notas dos
    exemplos (chamada x64, `struc`, `equ`). `win32_docs` é o importador: nome pelo front matter, links para
    as páginas da lista (o nome ANSI acha a página W) ou de volta ao Learn, Syntax/Exemplo/Definição depois
    da descrição, o exemplo oficial em C (não C++) no lugar do bloco da página, aliases, constantes das
    tabelas como termos `@`, a página de índice.
  - `msdos` (o `convert_msdos`) e `rbil` (o `convert_rbil`): cada expressão regular virou uma função de
    varredura que repete o retrocesso dela (o `\s*` dos EQUs do DOSSYM.ASM atravessa linhas; o resumo do
    `Name:` vai até a primeira linha em branco; o `SeeAlso` casa inteiro ou nada). Texto CP437 por
    `dos_cp437_decode`; por isso o `asmdbg_docs` passa a ligar o `asmdbg_dos`.
  - `build` (o `build.py` + a metade `docs.index` do `index.py`): busca o que falta (`docs_fetch`), roda o
    importador de cada fonte, junta `about/licenses` e `about/index`, calcula termos e pesos, palavras-chave
    ordenadas e o corpo do FTS, e grava o `docs.index` (`.tmp` renomeado por cima, com novas tentativas se
    outro processo segura o antigo). O JSON da página vai compacto: `json_write_compact` em `base/json`.
  - `source_page`: `is_official_first` (o exemplo Win32 grava `official` antes de `variants`);
    `docs_text_space_length` devolve 0 no fim do texto; `docs_markdown_split_row` ficou pública.
- `asmdbg-core docs build [--offline] [--dir DIR] [SOURCES...]` em `main.c`, com as mesmas linhas de
  progresso do Python. A UI: o botão Instalar da aba Docs roda o docs build do `asmdbg-core` quando o servidor
  é o C (`Backend.DocsBuildCommand`); com `ASMDBG_SERVER=python` continua o do Python.
- Verificado: `tests/test_core_docs.py` (+6): **as 44 páginas Win32, as 44 do MS-DOS e as 984 da Interrupt List
  idênticas** às do Python (JSON, palavras-chave, âncoras, corpo); `md_to_html`/`_inline_md` em 57 casos feitos
  para as bordas, 3.500 textos aleatórios dos tokens que as expressões olham e os 42 arquivos reais; e o gate da
  fase: **o `docs.index` do `asmdbg-core docs build --offline` é idêntico byte a byte ao do Python** (6.966
  páginas, 35,6 MB), mais as falhas (fonte desconhecida = 2, fonte faltando offline = 1 sem deixar índice).
  `test_json.c` +1 (saída compacta). ctest 36/36 (debug), release sem avisos, `test_core_docs.py`/
  `test_core_base.py`/`test_core_server.py`/`test_docs.py`/`test_ui_editor.py` verdes (186). Tempo do build
  completo (Release, offline): 2,1 s contra 21 s do Python.
- Diferenças deliberadas: o build em C grava só o `docs.index` (não o `docs.sqlite`, que só o servidor Python
  lê); quem roda com `ASMDBG_SERVER=python` usa o build do Python. Limites conhecidos (não ocorrem nas fontes):
  `\w` fora do ASCII = tudo menos espaço e pontuação Latin-1/General Punctuation (as páginas só têm o espaço
  sem quebra e um travessão); stem de caminho do pathlib simplificado (último ponto depois do primeiro caractere).
- Pendências: instalador não regerado (a versão instalada continua no Python até o próximo release); o comando
  mostrado na página "documentação não instalada" continua `asmdbg docs build` (o executável só ganha o nome
  final na C8). `win32_markdown.c`, `win32_docs.c` e `rbil.c` têm ~790 linhas.
- Roteiro de leitura da C7e:
  1. `base/json.h` (`json_write_compact`) e `docs/source_page` (`is_official_first`);
  2. `docs/win32_markdown.h` → `.c`: em linha (`code_span_length`, `tag_length`, `append_piece`, `link_end`,
     `replace_bold`, `replace_italics`), formas de linha (`read_fence`, `read_heading`, `read_list_item`,
     `starts_with_block_tag`) e blocos (`convert_line` e os `convert_*`);
  3. `docs/win32_api.h` → `.c` (tabelas, `struct_c`, `docs_win32_function`, `struc_nasm`, as notas);
  4. `docs/win32_docs.h` → `.c` (`read_front_matter`, `page_name`, `learn_link`, `function_example`,
     `constant_example`, `convert_file`, `index_page`);
  5. `docs/msdos.h` → `.c` (`document_pages`, `match_equ`/`syscall_numbers`, `equ_of`, `read_call_header`,
     as páginas);
  6. `docs/rbil.h` → `.c` (`read_texts`, `read_header`, `read_entries`, `index_entries`, `see_also_target`,
     `entry_page`, `interrupt_page`, `index_page`);
  7. `docs/build.h` → `.c` (`licenses_page`, `home_page`, `page_terms`, `keywords_text`,
     `docs_build_write_index`, `docs_build`) e o `docs build` em `main.c`;
  8. UI: `Backend.DocsBuildCommand` e `InstallDocs` em `MainForm.cs`;
  9. testes: `docs_tool` (`import` de qualquer fonte, `win32-html`, `win32-inline`) e a parte C7e de
     `tests/test_core_docs.py`.
- Próximo passo: o usuário lê e aprova a C7e; depois a C8 (toolchain, novo projeto, instalador sem Python).

### Sessão C8a — 2026-12-16 (documento 1.79)

- O usuário aprovou a C7e e pediu a C8. Ela inteira (toolchain ~800 linhas de Python, novo projeto 608,
  instalador e retirada do Python) não cabia numa sessão; seguindo o pedido de fases menores, virou **C8a**
  (toolchain, esta), **C8b** (novo projeto) e **C8c** (retirar o Python: ponte, nome final, instalador).
- `base/`: o leitor de zip e o inflate saíram de `docs/` para `base/zip` e `base/inflate` (`zip_open`,
  `zip_read`, `inflate_raw`): agora a documentação e o toolchain usam os dois. `file_remove_tree` (o
  `shutil.rmtree`), `file_short_path` (nome 8.3), `process_own_path` e progresso no `http_download`
  (`HttpProgress`: bytes recebidos e o Content-Length).
- Núcleo C, `core/toolchain/` (biblioteca `asmdbg_toolchain`, acima de analysis e dos):
  - `packages` (os quatro pacotes fixados, pasta do toolchain, marcador `.asmdbg-package.json`, download
    com SHA256 conferido, extração pela pasta `.part` com a recusa de caminho fora da pasta, a lista de
    exclusões, `licenses\README.txt`; o arquivo inteiro vai para a memória numa arena por pacote);
  - `toolset` (onde está cada ferramenta, o que falta, o status do `tools status --json`, o PATH);
  - `cmake_build` (pasta de build e a escolha `cmake-build-debug`/`cmake-build-asmdbg` pelo CMakeCache,
    configure e build com a saída linha a linha, o `asmdbg-rules.cmake`);
  - `rc_wrap` (o `rcwrap.py`: windres com caminho com espaço, pré-processando com o gcc e nomes 8.3);
  - `dos_build` (o `combuild.py`: .COM com `-f bin`, .EXE com `-f obj` e o linker OMF do C2);
  - `cli` (`asmdbg-core tools status|install|configure|build` e `asmdbg-core rcwrap`, mesmas linhas e
    códigos de saída do `asmdbg tools`).
- Quem passou a usar o toolchain em C: o servidor (`tools_status` nativo, sem a ponte; o nasm e o PATH do
  toolchain), `gdb_find` (o gdb do asmdbg antes do PATH), `asmdbg-core run` (PATH do toolchain) e
  `asmdbg-core check` (o nasm do asmdbg). A UI roda `tools ...` no `asmdbg-core` quando o servidor é o C
  (`Backend.AsmdbgCommand`; `DocsBuildCommand` passou a usar o mesmo caminho).
- Bug do C6 achado pelo teste novo: abrir um projeto DOS cujo `asmdbg.toml` não tem `output` deixava o
  servidor C sem programa (`output: null`); o Python usa `build\<primeiro fonte>.com/.exe`. Corrigido com
  `toolchain_dos_output`.
- Verificado: `tests/test_core_toolchain.py` (13): pacotes e tamanhos iguais aos do Python; instalação de
  pacotes falsos por um servidor HTTP local com **a árvore instalada idêntica byte a byte** (marcadores e
  README em CRLF como o `write_text`), falhas (SHA256, caminho fora da pasta, ferramenta faltando, 404) com
  as mesmas mensagens e sem `.part` sobrando; `tools status` (texto e JSON) e o `tools_status` do servidor
  em 18 pedidos (CMakeCache de outra IDE, Release, `CMAKE_RC_COMPILER` com e sem o override, toolchain
  incompleto) iguais; um
  projeto CMake real (C + asm + .rc, pastas com espaço) compilado pelos dois com a mesma saída e o exe
  rodando; `rcwrap` gerando o mesmo .obj do `rcwrap.py`; build DOS (.COM, .EXE de dois fontes, erro de
  montagem, `--clean`, `configure`) com as mesmas linhas e os mesmos .com/.exe/.map. Fora do pytest: **a
  instalação real dos quatro pacotes fixados** (baixados da internet, 334 MB, 54 s) numa pasta de rascunho
  ficou idêntica, arquivo por arquivo (SHA256 de 11.894 arquivos), à instalada pelo Python. ctest 36/36
  (debug), release sem avisos, `test_core_base`/`test_core_docs`/`test_toolchain`/`test_core_server`/
  `test_core_gdb`/`test_core_analysis` verdes, UI compila.
- Diferenças deliberadas: a regra de .rc chama `"<asmdbg-core.exe>" rcwrap` em vez de `python rcwrap.py`;
  uma pasta de build cuja regra aponta para outro executável (instalação antiga, versão Python) é
  configurada de novo na mesma pasta (senão ela continuaria chamando um Python que a C8c retira); uma
  extração que falha apaga a pasta `.part`; o arquivo baixado é lido inteiro para a memória (o do MinGW tem
  264 MB). Pendências: `new_project` e `docs_convert` continuam pela ponte (C8b/C8c); instalador não
  regerado (nada muda para o usuário instalado até o próximo release); as mensagens dizem `asmdbg tools`,
  o nome que o executável ganha na C8c.
- Roteiro de leitura da C8a:
  1. `base/zip.h`, `base/inflate.h` (só mudaram de pasta e de nome), `base/http.h` (`HttpProgress`) e
     `base/file.h` (`file_remove_tree`, `file_short_path`);
  2. `toolchain/packages.h` → `.c`: a tabela, `toolchain_package_is_installed`, `download`, `extract` e
     `extract_entry` (a recusa de caminho fora da pasta), `write_licenses`, `toolchain_install`;
  3. `toolchain/toolset.h` → `.c` (`toolset_resolve`, `toolset_status`, `toolset_put_on_path`);
  4. `toolchain/cmake_build.h` → `.c` (`read_cache`, `matches`, `cmake_build_folder`, `extra_defines`,
     `rules_are_stale`, `run`, `cmake_configure`, `cmake_build`);
  5. `toolchain/rc_wrap.h` → `.c` (`parse`, `compile_preprocessed`);
  6. `toolchain/dos_build.h` → `.c` (`toolchain_dos_output`, `assemble`, `build_com`, `build_exe`);
  7. `toolchain/cli.h` → `.c` e o despacho em `main.c`;
  8. os usuários: `workspace_tools_status`/`workspace_toolchain_nasm` em `server/workspace.c`, `gdb_find`,
     `gdb/runner.c`, `Backend.AsmdbgCommand` na UI;
  9. testes: `core/tests/toolchain_tool.c` e `tests/test_core_toolchain.py`.
- Próximo passo: o usuário lê e aprova a C8a; depois a C8b (novo projeto em C).

### Sessão C8b — 2026-12-16 (documento 1.80)

- O usuário aprovou a C8a e pediu a C8b (novo projeto em C).
- Núcleo C, três módulos novos em `core/toolchain/` (o ESTILO_C já punha o novo projeto aqui):
  - `new_project` (as opções do assistente, o que cada uma implica: `new_project_uses_wrapper`,
    `new_project_uses_platform_inc`, `new_project_has_asm`; a pasta como o `Path(location) / name` do
    Python imprime; a validação com as mesmas mensagens juntadas por "; "; a lista de arquivos na ordem de
    criação; `asmdbg.toml`; os projetos DOS .COM/.EXE; a criação e o `git init`);
  - `project_cmake` (o CMakeLists.txt: blocos de cada plataforma escritos indentados e sem a indentação
    quando o projeto é de um sistema só, como o `l[4:]` do Python; SDL3 com URL e SHA256 fixos);
  - `project_sources` (platform.inc, o .asm do exemplo CLI e GUI, sdl.inc, main.c e os wrappers SysV;
    a tabela das funções do SDL usadas, que o toml também lê).
- `asmdbg-core new NOME [--dir ...]` (em `toolchain/cli.c`, mesmas opções, linhas e códigos de saída do
  `asmdbg new`) e `new_project` nativo no servidor (`workspace_new_project`). A ponte para o Python agora
  só serve ao `docs_convert` (C8c): `workspace_bridged` e a entrada `nullptr` da tabela de comandos saíram.
- Preparado para a C9: `NewProjectLanguage` tem `NEW_PROJECT_ONLY_C`, já implementado: CMake com
  `LANGUAGES C` (sem formato do NASM, sem opções de NASM por plataforma; projeto para os dois sistemas só
  recusa os outros), `src/main.c` com o exemplo em C (CLI: `puts("Ola do C!")`; GUI: o mesmo laço do SDL
  do exemplo em asm), em branco = main.c vazio, sem platform.inc/wrapper/sdl.inc, e um `asmdbg.toml` mínimo
  (`sources = []`, `c_sources`, `entry_points`), que a C9 revisa quando abrir pasta sem `.asm`. Por ora só
  o `toolchain_tool new-only-c` chega nele: a C9 aceita o texto no protocolo/CLI e põe a opção no assistente.
- Verificado: `tests/test_core_new_project.py` (9): as 196 combinações (CLI/GUI × 3 plataformas × main ×
  wrapper × exemplo × platform.inc × toml, mais .COM/.EXE com e sem exemplo) criadas pelo C e pelo Python
  com **árvores idênticas byte a byte** e as mesmas linhas; erros de linha de comando (pasta ocupada, nome
  inválido, opções erradas) com a mesma mensagem e código 2; `--git`; o `new_project` do servidor em 10
  pedidos (incluindo erros, local com `/`, `.` e barra final) igual ao Python e o projeto criado abrindo sem
  achados; só C: arquivos, CLI compilado pelo `asmdbg-core tools build` e rodando (exemplo e em branco),
  GUI compilado (SDL3 baixado) abrindo a janela e saindo com 0 no WM_CLOSE, e o CLI compilado sem avisos e
  rodando no WSL archlinux. `test_core_server`, `test_core_base` (ctest), `test_core_toolchain` verdes;
  debug e release sem avisos.
- Diferenças deliberadas: a mensagem de argumento faltando no servidor (como no resto do C6) e a de arquivo
  que não pôde ser gravado (a do sistema). Pendências: `asmdbg new` (Python) continua existindo até a C8c;
  instalador não regerado (nada muda para o usuário instalado até o próximo release).
- Roteiro de leitura da C8b:
  1. `toolchain/new_project.h` (as opções, o que cada uma implica, o resultado);
  2. `toolchain/new_project.c`: `new_project_problems`, `python_path`, `new_project_files` → `add_sources`,
     `settings` (o toml), `add_dos_files`, `new_project_create` → `write_files`, `git_init`;
  3. `toolchain/project_cmake.h` → `.c` (`append_block`, `append_platforms`, `append_sdl`);
  4. `toolchain/project_sources.h` → `.c` (`project_platform_inc`, `cli_sample_asm`, `gui_calls` +
     `gui_sample_asm`, os exemplos em C, `project_sdl_inc`);
  5. `toolchain_cli_new`/`read_new_options` em `toolchain/cli.c` e `workspace_new_project` em
     `server/workspace.c` (e a tabela de `server/serve.c` sem a ponte);
  6. testes: `new-only-c` em `core/tests/toolchain_tool.c` e `tests/test_core_new_project.py`.
- Próximo passo: o usuário lê e aprova a C8b; depois a C8c (retirar o Python: `docs_convert`, nome final do
  executável, instalador sem Python, decisão sobre o pytest).

### Sessão C8c — 2026-12-16 (documento 1.81)

- O usuário aprovou a C8b e pediu a C8c, com um pedido junto: o desinstalador era uma cópia do instalador
  (100 MB, com botão "Instalar"), removia só parte dos arquivos e deixava pastas para trás; ele deve ser só um
  programa que remove tudo o que o asmdbg instalou.
- Por que sobravam pastas: (1) `%LOCALAPPDATA%\asmdbg` (ferramentas, documentação, configurações) só saía com
  `/purge`, uma caixa desmarcada; (2) o instalador .NET de arquivo único extrai as DLLs nativas em
  `%TEMP%\.net\AsmdbgSetup\...` e o "desinstalador" (o mesmo exe) criava essa pasta de novo a cada uso; (3) o
  `python\` e os `__pycache__` da versão Python.
- **Desinstalador novo em C** (`core/uninstall.c`, alvo `asmdbg-uninstall`, subsistema Windows, 108 KB,
  instalado como `uninstall.exe`): pergunta uma vez (lista o que vai apagar) e apaga a pasta do programa,
  `%LOCALAPPDATA%\asmdbg`, o atalho do Menu Iniciar, a entrada em Aplicativos (só se ela aponta para esta
  pasta) e `%TEMP%\.net\AsmdbgSetup`; os projetos do usuário nunca. `/S` = sem perguntar. Recusa rodar fora de
  uma instalação (sem `AsmdbgUI.exe` + `asmdbg.exe` ao lado: protege, por exemplo, `build\core-release`) e
  com o asmdbg aberto. Como um exe não apaga a si mesmo, a última etapa é um .cmd em `%TEMP%` que espera o
  processo sair, remove a pasta e se apaga. Base nova para isso: `base/registry` (HKCU), `base/dialog`
  (MessageBox), `file_is_in_use`, `process_start_detached`; `file_remove_tree` agora apaga arquivo
  somente-leitura.
- Instalador: sem o modo desinstalar (`/uninstall`, `/purge`, a cópia de si mesmo), registra o `uninstall.exe`
  do pacote; recusa instalar por cima de uma pasta não vazia que não seja uma instalação do asmdbg (antes
  apagava os arquivos dela); por padrão reinstala na pasta da instalação existente.
- **Sem Python no produto**: a ponte (`server/bridge`) saiu, e com ela o `docs_convert`: uma documentação só
  com o `docs.sqlite` da 0.4 aparece como não instalada e o botão Instalar refaz o `docs.index` a partir dos
  downloads que já estão lá. A UI só conhece o `asmdbg.exe` (`Backend`: ao lado do AsmdbgUI.exe, senão
  `build/core-release|core-debug` subindo pastas; `ASMDBG_SERVER=python`, `ASMDBG_PYTHON` e o PYTHONPATH
  saíram); a tela de abertura diz "núcleo" em vez de "backend python". `tools/build_dist.py` não baixa mais o
  Python embutido: o pacote é a UI + `asmdbg.exe`, `asmdbg-console-host.exe` e `uninstall.exe` (50 MB
  compactado, instalador de 100 MB contra 111 MB).
- **Nome final**: `asmdbg-core.exe` → `asmdbg.exe`; uma versão só (`project(... VERSION 0.5.0)` no CMake,
  usada no hello do servidor e no `--version`). Release **0.5.0** (pyproject, `__init__`, csproj da UI e do
  instalador, `Installer.Version`, build_dist, GUIA). Projetos configurados por versões antigas têm a regra de
  .rc apontando para outro executável e são configurados de novo sozinhos (C8a).
- **Decisão sobre o pytest** (tomada por mim, reversível; o usuário pode mudar): a versão Python (`asmdbg/`)
  fica no repositório congelada, só como oráculo dos testes diferenciais (nenhum recurso novo nela) e o pytest
  continua como harness de desenvolvimento (também monta o instalador). Recursos novos a partir da C9 são
  testados por comportamento (ctest e pytest sem contraparte Python). Trocar por arquivos de saída esperada
  e apagar o Python fica para quando o oráculo atrapalhar.
- Verificado: `tests/test_core_uninstall.py` (3: instalação falsa com espaço no nome, arquivo somente-leitura,
  atalho, pasta do .NET e o resto que não é do asmdbg preservado, registro do usuário intocado; recusa fora de
  uma instalação; recusa com o asmdbg aberto); `test_dist.py` atualizado (o teste de instalar/desinstalar
  continua opcional e não foi rodado: a máquina tem o asmdbg instalado). O `uninstall.exe` **do pacote real**
  (`build\dist\app` copiado para uma pasta de rascunho, com LOCALAPPDATA/APPDATA/TEMP de rascunho) removeu
  tudo em silêncio e também pelo caminho com as caixas (confirmação e "O asmdbg foi removido.", acentos
  conferidos por captura de tela). A UI do repositório abre e inicia `build\core-release\asmdbg.exe`. Pacote
  conferido: sem `python\`, `AsmdbgUI.dll` com os textos novos e sem os do Python. Testes: os 2207 de
  `test_core_docs/analysis/gdb/nasm/dos_*`, `test_core_server`, `test_core_toolchain`, `test_core_base`
  (ctest), `test_core_new_project`, `test_ui_editor` verdes; debug e release sem avisos.
- Pendências: o usuário instala o `dist\asmdbg-setup-0.5.0.exe` (fechar o asmdbg antes; o instalador remove o
  `python\` antigo) e testa o desinstalador quando quiser (ele apaga também as ferramentas baixadas: ~330 MB
  para baixar de novo). A desinstalação da 0.4.1 que estiver registrada é substituída pela nova ao instalar.
- Roteiro de leitura da C8c:
  1. `core/uninstall.c` (o programa inteiro: `locate`, `run`, `remove_registration`, `empty_install_folder`,
     `hand_over_folder`) e o que ele usa de novo em `base/registry.h`, `base/dialog.h`, `file_is_in_use` e
     `process_start_detached`;
  2. `ui/AsmdbgSetup/Installer.cs` e `Program.cs`/`SetupForm.cs` (o que saiu) e `tools/build_dist.py`;
  3. `ui/AsmdbgUI/Backend.cs` (só o `asmdbg.exe`);
  4. o que saiu do núcleo: `server/bridge.*`, o `docs_convert` em `server/documentation.c`; `core/CMakeLists.txt`
     (nome e versão);
  5. testes: `tests/test_core_uninstall.py`, `tests/test_dist.py`, `test_docs_commands` em
     `tests/test_core_server.py`.
- Próximo passo: o usuário lê e aprova a C8c; depois a C9 (projetos só em C).

### Sessão C9 — 2026-12-16 (documento 1.82)

- O usuário aprovou a C8c (pediu a C9) e a C9 foi feita: projetos só em C, sem NASM.
- Sondagem antes de mexer: um projeto só C (gerado pelo `new-only-c` da C8b e compilado) **abria** (com a nota
  de erro "nenhum fonte .asm encontrado"), mas `check`, `run`, `definition` e `completions` falhavam com esse
  erro, porque todos passam por `nasm_load_units`, que recusava lista vazia de unidades.
- Núcleo C:
  - `NasmProjectSources.allows_no_units` (`nasm/unit`): lista vazia deixa de ser erro quando o projeto permite;
    `project_allows_no_asm` (`analysis/project`) = não é DOS, nenhum fonte NASM listado em `sources` e há
    `c_sources` (as unidades, se houver, vêm só do `compile_commands.json`). Uma pasta sem `.asm` e sem `.c`
    continua com o erro antigo (a análise vazia de um projeto mal configurado pareceria limpa).
  - `open` sem nenhuma unidade (fora do DOS) acrescenta a nota "projeto so em C (sem .asm): compila e depura;
    a analise estatica nao se aplica (as regras leem o assembly)"; `check` responde sem achados.
  - Novo projeto: `main_lang`/`--main` aceitam `only-c` (`new_project_main_from_text`), no protocolo
    (`new_project`) e na CLI (`asmdbg new ... --main only-c`, usage atualizado). Com só C o wrapper e o
    platform.inc são ignorados (já era assim desde a C8b); DOS ignora a linguagem. O `new-only-c` do
    `toolchain_tool` saiu (a CLI chega lá agora). A mensagem de validação ("main deve ser em asm ou em C")
    ficou igual à do Python, para o teste diferencial do servidor continuar valendo.
- UI: no assistente, a linha "main" virou "Código" com três botões (main em asm / main em C / só C) e um ⓘ
  (`NewProjectDialog.OnlyCInfo`, mesmo mecanismo dos outros ⓘ). Com só C, wrapper e platform.inc ficam
  desligados e travados (voltar ao asm devolve o que o usuário tinha escolhido) e a prévia diz "só C, sem NASM".
  Dica do botão Novo: "Novo projeto (asm, C + asm ou só C)". `docs/GUIA.md` com `--main only-c`.
- Conferido o que supunha `.asm`: autodetect (pasta só com `.c` vira `c_sources` + `build_dir`, e funciona),
  sessão gdb (mapa `.asm` vazio, breakpoint no `.c` pelo gdb), navegação/autocompletar de C (já usavam
  `c_sources`), `asmdbg check` (sai 0). A lista de funções fica vazia num projeto só C: ela sempre veio do
  asm (as funções C nunca foram listadas). DOS fica como estava.
- Verificado: `tests/test_core_new_project.py` (11): as 196 combinações iguais ao Python; só C pela CLI
  (arquivos, wrapper/platform.inc ignorados, DOS ignora a linguagem), CLI compilado e rodando (exemplo e em
  branco), GUI compilado abrindo a janela, CLI no WSL archlinux; **novo** `test_only_c_server_open_check_and_debug`
  (pelo servidor: `new_project` só C → build → `open` com asmdbg.toml e de novo sem ele → nota, `check` sem
  achados, breakpoint em `main.c` parando na linha certa, `next` na linha seguinte, `evaluate 1+2`, e
  `asmdbg check --root` saindo 0) e `test_folder_without_any_source_still_fails`. ctest (36, incluindo o caso
  `allows_no_units` em `test_nasm_unit`), `test_core_server` (9), `test_core_toolchain`/`base`, os 2060 de
  `test_core_analysis/nasm/gdb`, `ui/AsmdbgUI.Tests` (81, com o novo `TestNewProjectOnlyC`: opções, travas,
  prévia, ⓘ, linha cabendo na janela, voltar ao asm) verdes; debug e release sem avisos.
- Pendências: instalador não regerado (nada muda para quem tem o 0.5.0 até o próximo release); olhar o
  assistente na tela (a linha Código com 4 botões foi conferida só pelo teste de layout).
- Roteiro de leitura da C9:
  1. `nasm/unit.h` (`allows_no_units`) e o fim de `nasm_load_units` em `nasm/unit.c`;
  2. `project_allows_no_asm` e `project_sources` em `analysis/project.h`/`.c`;
  3. `project_info` em `server/workspace.c` (a nota `ONLY_C_NOTE`);
  4. `new_project_main_from_text` em `toolchain/new_project.c` e o comentário de `new_project.h`;
  5. `ui/AsmdbgUI/NewProject.cs` (`_onlyC`, `OnlyCInfo`, `Current`, `Changed`);
  6. testes: o fim de `tests/test_core_new_project.py` e `TestNewProjectOnlyC` em
     `ui/AsmdbgUI.Tests/NewProjectTests.cs`.
- Próximo passo: o usuário lê e aprova a C9; depois a FX1 (fluxo gravado).

### Sessão C10a — 2026-12-16 (documento 1.83)

- O usuário aprovou a C9 (pediu a C10a). Plano da C10 registrado em "Depois da migração".
- Núcleo C, `analysis/c_compiler` (novo): cada fonte de `c_sources` é compilado de novo com o gcc do
  toolchain e as opções do build (entrada do `compile_commands.json` de `build_dir` ou, quando o toml
  não diz, de `cmake-build-debug|asmdbg|release|asmdbg-release`), mais `-Wall -Wextra -fanalyzer`
  na frente (um `-Wno-...` do build continua valendo), sem `-o/-c/-M*/-Werror`, com
  `-fdiagnostics-plain-output -S -o <temp> -MD -MF <temp>`. A saída vira achados: aviso → CC001,
  `-Wanalyzer-*` → CC002, erro → CC003; objeto = opção do gcc sem `=` (suprimível:
  `"main.c:-Wunused-variable" = "CC001"`), função = "In function", notas = `related` (o caminho de
  eventos do analisador). Só lugares dentro da raiz e fora das pastas de build. Fonte sem entrada no
  build usa `c_include_dirs`; se falta header ("No such file"), fica de fora (não vira CC003 falso).
  Texto do editor (overlay) vai por cópia temporária com `-I` da pasta original (mesmo mecanismo do NASM).
- Cache no servidor (`Server.c_compiler_cache`, sob `state_lock`): por fonte, a chave é gcc + pasta +
  opções + texto; vale enquanto os carimbos de todos os arquivos do `.d` não mudarem; esvazia a cada 256
  compilações. Medido: ~0,12 s por fonte simples, ~0,6 s com SDL3; com cache 0,002 s.
- `check_project` ganhou `const CCompiler *` (nullptr = sem C): servidor e `asmdbg check` passam o gcc do
  toolset (o CLI agora também põe o toolset no PATH); a sessão gdb e o `analysis_tool` passam nullptr
  (os testes diferenciais com o Python continuam iguais). Projeto sem unidades NASM (só C) roda só a
  família C: antes rodava a higiene, e o HYG008 chamaria toda função C não chamada de "wrapper".
- Catálogo: CC001 (aviso), CC002 (aviso), CC003 (erro), fase "C10a", no fim da tabela; REGRAS.md
  (seção "C pelo gcc" + 3 linhas), GUIA (59 regras + linhas), README (59 regras).
- `open`: a lista de funções inclui as funções definidas nos `.c` (o leitor de protótipos já guardava
  arquivo/linha/corpo), ordenadas com as do asm por arquivo e linha.
- UI: a análise ao digitar manda também o texto dos `.c` não salvos (`LiveCheck`); `.h` só depois de
  salvo (o gcc lê os headers do disco). A lista de funções e os achados já eram genéricos.
- Testes: novo `tests/test_core_c_compiler.py` (17): linhas CC do REGRAS/GUIA iguais ao catálogo C;
  avisos/analisador/lugares/`related` e header de biblioteca fora da raiz ignorado; CC003; supressão
  pela opção; opções do `compile_commands.json` (‑D/‑I, `-Wno-` vence, `-Werror` sai); header de
  biblioteca faltando sem build → fonte de fora; servidor (lista de funções do C, cache, texto do
  editor, header alterado no disco visto pelo mesmo processo); 9 projetos gerados (asm/C/só C, CLI/GUI,
  com e sem wrapper) compilados e abertos com e sem asmdbg.toml **sem achados**. Ajustados: o
  diferencial do servidor ignora o que só o C tem (funções de `.c`, achados CC*), o do catálogo e do
  SARIF tiram as CC*, `test_docs_sync` soma as 3 regras C, `test_only_c_server_open_check_and_debug`
  espera `main` na lista de funções. Verdes: test_core_base (ctest), test_core_server,
  test_core_toolchain, test_core_new_project, os 2060 de test_core_analysis/nasm/gdb, test_docs_sync,
  test_ui_editor; debug (-Werror) e release sem avisos. Brick Smash vivo: 0 achados, intocado.
- Pendências: instalador não regerado (fica para o fim da C10, como combinado); olhar os achados CC na
  UI de verdade (conferido só pelo servidor).
- Roteiro de leitura da C10a:
  1. `core/analysis/c_compiler.h` (o contrato) e `c_compiler.c` na ordem: `check_source` (comando,
     cache, execução), `build_commands`/`add_build_flags`, `read_output`/`read_diagnostic`,
     `project_file`, `read_dependencies` e o cache;
  2. `check_project` em `analysis/check.c`/`.h` (o parâmetro novo e o ramo só C);
  3. as linhas CC no fim de `analysis/catalog.c`;
  4. `run_check` e `defined_c_functions` em `server/workspace.c`; o cache em `server/server.c`/`.h`;
  5. `LiveCheck` em `ui/AsmdbgUI/MainForm.cs`;
  6. testes: `tests/test_core_c_compiler.py`, `without_c_only` em `tests/test_core_server.py`.
- Próximo passo: o usuário lê e aprova a C10a; depois a C10b.

### Sessão C10b — 2026-12-16 (documento 1.84)

- O usuário aprovou a C10a (pediu a C10b) e, no início, escolheu dividir a C10b planejada: C10b = painel de
  variáveis + memória tipada (as duas pelas variáveis do gdb); C10c = explicação de crash em C +
  definição/usos em C.
- Núcleo C, `gdb/variables` (novo): `gdb_frame_variables` (argumentos e locais de um frame:
  `-stack-list-variables` duas vezes, `--simple-values` para os tipos e `--all-values` para os valores de
  structs/arrays; o gdb não dá os dois num modo só) e `gdb_variable_view` (uma expressão por um variable
  object do gdb: filhos com a expressão C de cada um por `-var-info-path-expression`, endereço e `sizeof`
  por `-data-evaluate-expression`, deslocamento no bloco e os bytes do bloco; de um ponteiro para objeto o
  bloco é o objeto apontado). Membros de struct/union anônima entram no lugar dela, com a expressão montada
  pelo asmdbg (o gdb escreve `(p).i` mesmo quando `p` é ponteiro: corrigido para `(p)->i`). Valores longos
  cortados em 500 caracteres; bloco até 4096 bytes. `char *`, `void *`, ponteiro de função e ponteiro nulo
  não abrem. Expressão sem tipo do C (label asm: tipo `<data variable, no debug info>`) falha com mensagem
  própria. O frame é selecionado para as perguntas e o 0 volta a ser o selecionado depois.
- `GdbFrame.is_from_gdb`: o frame veio da lista do gdb (os achados pela pilha do asm não). Só esses têm
  variáveis.
- Servidor, `server/variables` (novo; `debugging.c` já passava de 1400 linhas): `variables {frame}` →
  `{frame, func, where, variables: [{name, expr, type, value, arg, expand}], note}` e
  `variable {expr, frame, first, count}` → `{expr, type, value, expand, addr, size, block, children:
  [{..., addr, size, offset}], total, more}`. Exige o programa parado numa sessão gdb (DOS recusa).
  O `state` não mudou (o diferencial com o Python continua igual).
- UI: aba "Variáveis" (segunda, depois de Achados; `VariablesPanel` em `ui/AsmdbgUI/Variables.cs`):
  árvore Nome/Tipo/Valor com ▶/▼, argumentos em ciano, valor que mudou desde a parada anterior em
  destaque, aberturas lembradas por função (voltar a uma função reabre o que estava aberto), frame
  escolhido na Pilha de chamadas troca as variáveis; clique direito: ver na memória (tipos do C), copiar
  valor/expressão. A aba Memória tenta primeiro a expressão como variável do C (no frame da aba Variáveis)
  e mostra campo por campo (`VariablesPanel.TypedMemoryLines`) + o dump do bloco; sem tipo do C cai no
  caminho antigo (símbolo asm/`simbolo@Struc`, depois endereço). O exemplo do rótulo da aba Memória
  deixou de citar nomes do Brick Smash. GUIA com a aba Variáveis.
- Limite medido (não resolvido): frames C acima de uma função asm sem informação de desempilhamento (ex.:
  `main` em C chamando o laço em asm, parado num callback C) não têm variáveis. O gdb não desempilha além
  do asm, e `frame view STACK PC` foi testado: ele usa os registradores do frame atual (rbp do callback),
  então os valores saem errados. Resolver pediria reconstruir rbp/rsp do frame pelo que a análise sabe da
  pilha do asm; fica como ideia (o painel diz "frame achado pela pilha do asm ...: sem variaveis").
- Verificado: novo `tests/test_core_variables.py` (4: variáveis dos frames, visão tipada de struct,
  ponteiro, array com faixa, `char **`, array global de 300 com `more`, ponteiro nulo, erros/estados e o
  lado asm do crashdemo); `ui/AsmdbgUI.Tests` 84 (novos `TestVariablesPanelOpensAndRemembers`,
  `TestVariablesPanelShowsServerError`, `TestTypedMemoryLines`); test_core_server, test_core_gdb,
  test_core_c_compiler, test_docs_sync, test_ui_editor e ctest (36) verdes; debug (-Werror) e release sem
  avisos. O painel foi desenhado num bitmap (projeto de rascunho com dados de servidor falso) e conferido
  na imagem: glifos ▶/▼, recuo e cores certos. Não conferido: a UI de verdade parada num programa.
- Pendências: instalador não regerado (fim da C10, como combinado); olhar a aba na UI de verdade.
- Roteiro de leitura da C10b:
  1. `core/gdb/variables.h` (o contrato) e `variables.c`: `gdb_frame_variables`, `can_expand`,
     `gdb_variable_view` → `read_block` → `add_children` (anônimos e `place`);
  2. `is_from_gdb` em `gdb/session.h` e em `gdb_session_backtrace`;
  3. `core/server/variables.c` (os dois comandos) e as duas linhas novas em `server/serve.c`;
  4. `ui/AsmdbgUI/Variables.cs` (`Load`/`Apply`, `Remembered`, `Toggle`/`Expand`, `TypedMemoryLines`) e, em
     `MainForm.cs`, `_vars` no construtor, o fim da parte de frames de `ShowState` e o começo de
     `ReadMemory`;
  5. testes: `tests/test_core_variables.py` e `ui/AsmdbgUI.Tests/VariablesTests.cs`.
- Próximo passo: o usuário lê e aprova a C10b; depois a C10c (explicação de crash em C, definição/usos em C).
- Aprovação (documento 1.85): o usuário aprovou a C10b; a C10c começa numa sessão nova.

### Sessão C10c — 2026-12-16 (documento 1.86)

- Núcleo C, leitor leve de C (novo, em `analysis/` para servir ao servidor e ao gdb):
  `analysis/c_lexer` (tokens com linha/coluna; comentários fora; string e char como um token; linhas
  de pré-processador marcadas, com continuação por `\`; `<arquivo>` do `#include` como string;
  pontuação de um caractere, menos `->`, `...` e `##`) e `analysis/c_declarations` (sobre os tokens
  de código, com o par de cada `(`/`[`/`{` achado antes: definição de função x protótipo, variável
  global/`static`/`extern`, parâmetro, local com o trecho onde é visível (da declaração ao fim do
  bloco; parâmetro na função inteira; variável do `for` no laço), membro de struct/union com o dono,
  enumerador, typedef/tag, `#define`). Sem tipos: num bloco, é declaração o que começa com palavra de
  tipo ou tem a forma `Nome nome`/`Nome *nome` seguida de `; = , [ )`; no nível do arquivo tudo é
  declaração e nomes antes do declarador (`DECLSPEC int SDLCALL f(...)`) são decoração. Ponteiro de
  função (`(*cb)(int x)`) não é função, mas os parâmetros entram.
- Servidor, `server/c_navigate` (novo): resolve o nome como o C (membro depois de `.`/`->`, senão o
  local/parâmetro mais interno visível ali, senão os nomes do arquivo e dos outros arquivos; `static`
  e `#define` de `.c` só no próprio arquivo; macro definida mais abaixo não vale). Definições
  ordenadas: corpo/definição antes de protótipo/`extern`, o arquivo atual antes dos outros. Usos =
  tokens que resolvem para a mesma coisa (local só no escopo dela; global onde nenhum local a
  esconde); membros casados só pelo nome. `server/navigate` usa isso a partir de `.c/.h` e soma o que
  só ele sabe: função declarada no C e sem corpo no C (protótipo) → o label do asm primeiro; usos de
  função/variável global do C incluem as linhas do asm; F12 num `extern` do asm que o C define vai
  para a variável do C. Se o leitor novo não acha nada, fica o caminho antigo (que agora aceita
  labels do asm a partir do C). O laço de busca em texto virou `search_text` (sem mudar o resultado
  do asm). Protocolo: `definition`/`references` aceitam `col` opcional (coluna em caracteres).
- UI: `WordAtCaret` no C não junta `.`/`@`/`$`/`?` (`b.pos` são dois nomes; o asm segue com `.loop`)
  e F12/Shift+F12 mandam `col`.
- Núcleo C, `gdb/c_crash` (novo), chamado por `gdb_explain` antes dos achados: quando o primeiro
  frame do programa (pulando os de DLL e o `_assert` do runtime) é uma linha de `.c/.h` do projeto
  (sem projeto: arquivo que existe), acrescenta "linha do C: arquivo:linha: texto" ou "o crash foi
  dentro de strlen (ucrtbase.dll), chamada de ...", os valores das variáveis citadas na linha
  (`gdb_frame_variables`) e os ponteiros da linha avaliados no frame dela: cada prefixo seguido de
  `->` ou `[` e o que vem depois de `*` unário ("'p->next->next' vale NULL (0x0) e e acessado com
  '->'", "'bad' = 0x... aponta para memoria que nao pode ser lida"); dentro de DLL, o NULL passado na
  linha. Causas próprias, que trocam a linha "causa:" da instrução: `abort` (SIGABRT ou frame
  abort/_assert...; mostra a condição do `assert(...)` da linha e a mensagem "Assertion failed" da
  saída), `division-by-zero` (SIGFPE), `stack-overflow` (a função aparece 16+ vezes na pilha). Com a
  causa `misaligned-sse` (o asm já explicou) entra só a linha do C. Frame 0 em asm: nada muda.
- Testes: novos `tests/test_core_c_navigate.py` (6: locais/parâmetros/escopos e sombra, corpo antes
  do protótipo, comentário de duas linhas e string fora, `static` por arquivo, membros e inicializador
  designado, tipos/macros/enumeradores/typedef de ponteiro de função, fronteira C↔asm, fallback, e
  todos os nomes do `wrapper_sysv.c` real resolvidos sem erro) e `tests/test_core_c_crash.py` (7:
  NULL numa cadeia, NULL passado ao strlen, assert, divisão por zero, recursão, ponteiro ilegível e o
  crashdemo ganhando só a linha do C); `DocsTests.TestWordAtCaretC` com `b.pos`/`p->x`/`.loop`.
  Diferenciais: `without_c_only` tira as linhas C da explicação (`C_EXPLANATION_LINE`, também usado
  por `test_core_gdb.compare`); `test_navigation_on_a_real_project` sorteia só `.asm/.inc` (do C
  quem responde agora é o leitor novo). Verdes: test_core_server (9), test_core_gdb +
  test_core_variables + test_core_c_compiler + test_docs_sync (41), os 13 novos, test_ui_editor, ctest
  (36); debug (-Werror) e release sem avisos. Sondado: projeto com winuser.h/winnt.h/wingdi.h do MinGW
  copiados abre e navega em 0,2 s.
- Limites: o leitor não expande macros nem avalia `#if` (os dois ramos são lidos); membros sem tipo
  (todo `x` membro é uso de todo membro `x`); declaração num bloco com tipo de macro estranho pode
  passar por expressão; `navigate.c` passou de 1000 linhas (o leitor antigo de C por texto, ~250,
  poderia ir para um arquivo próprio). Não conferido na UI de verdade (só servidor e testes C#).
- Pendências: instalador (fim da C10, como combinado) — fica para depois da aprovação da C10c;
  olhar na UI de verdade a navegação no C e a explicação de um crash em C.
- Roteiro de leitura da C10c:
  1. `core/analysis/c_lexer.h`/`.c` (`c_lex`, `lex_one`, `advance` com a continuação de linha);
  2. `core/analysis/c_declarations.h` (o contrato) e `.c`: `c_declarations_read` (tokens de código e
     pares), `read_sequence` → `read_statement`/`starts_declaration` → `read_declaration` →
     `read_declarator`, `read_tagged`, `read_parameters`, `read_defines`;
  3. `core/server/c_navigate.h`/`.c`: `resolve_token` (membro, local, `add_file_level`),
     `c_navigation_resolve`, `c_navigation_usages` (`is_same`, `only_file`);
  4. em `core/server/navigate.c`: `c_definition`, `c_references`, `search_text` e o começo de
     `navigate_definition`/`navigate_references`; `navigation_place` em `server/workspace.c`;
  5. `core/gdb/c_crash.h`/`.c`: `gdb_explain_c` → `explain_signal`, `line_values`, `line_pointers`,
     `check_pointers`; a chamada em `gdb/explain.c`;
  6. UI: `WordAtCaret` em `ui/AsmdbgUI/CodeView.cs` e as duas chamadas em `MainForm.cs`;
  7. testes: `tests/test_core_c_navigate.py`, `tests/test_core_c_crash.py`, `C_EXPLANATION_LINE` em
     `tests/test_core_server.py`.
- Próximo passo: o usuário lê e aprova a C10c; depois o instalador do fim da C10 e as FX.

### Sessão C10c (cont.) — 2026-12-16 (documento 1.87) — release 0.6.0

- O usuário aprovou a C10c e pediu o instalador do fim da C10 e um projeto para testar.
- Release 0.6.0 (C10a–C10c): versão em pyproject, `asmdbg/__init__`, `core/CMakeLists.txt`,
  `test_core_base` (hello), GUIA, `tools/build_dist.py`, csproj da UI e do instalador, `Installer.cs`,
  Dúvida 0. `dist/asmdbg-setup-0.6.0.exe` (100 MB) gerado; conferido no pacote: `asmdbg --version` =
  0.6.0, textos novos da explicação no `asmdbg.exe`, `AsmdbgUI.dll` com `CaretColumn`.
- Projeto de teste gerado com `asmdbg new teste-c10 --main c` em `C:/Users/edusc/Documents/ASM/teste-c10`
  e preenchido à mão: `src/jogo.h` (struct, `#define`, enum, `extern int pontos`, protótipos de C e de
  asm), `src/lista.c` (outro `static dobro`, laço com local), `src/main.c` (navegação + seis crashes
  escolhidos pelo argumento 1–6), `src/teste-c10.asm` (`asm_pontos` lê a global do C). Compila e roda
  (`pontos = 28`); o `check` dá os dois avisos esperados do gcc (CC001 recursão infinita, CC002 NULL no
  strlen). Num rascunho copiado e recompilado, os seis crashes dão a explicação certa pelo servidor.
- Achado no caminho: um executável copiado com a pasta continua com os caminhos de depuração da pasta
  original; aí o frame não é "do projeto" e as linhas do C não aparecem (correto). Novo teste
  `test_project_compiled_with_forward_slashes` (gcc com caminhos `C:/...`, como o CMake passa) prova
  que barras normais não atrapalham.
- Pendências: o usuário instala o 0.6.0 (fechar o asmdbg antes) e testa na UI; os `dist/` antigos podem
  ser apagados.

### Sessão FX (planejamento) — 2026-12-16 (documento 1.88)

- Sem código. O usuário deu o nome comercial **TimeFlow** à FX (linha do tempo do fluxo: voltar, avançar,
  ver o que mudou) e a proposta do relatório de divergência (mesmo ponto do fluxo, valores diferentes entre
  passagens, filtrado pela análise estática). Registrado em "FX — TimeFlow".
- Caso real 1 resolvido pelo usuário: falta do `mov dword [ball_counter], 0` em `src/game.asm:107` (só no
  fluxo de derrota). Vira caso de validação numa cópia do Brick Smash fora da pasta original, com a linha
  removida só na cópia.
- Próximo passo: FX1 (provavelmente na semana que vem, cota de tokens baixa).
- Decisão adicional: variável/contador em memória não é achado por si só; só divergência real no mesmo ponto do
  fluxo que cause problema gera relatório (registrado em "FX — TimeFlow"). Documento 1.89.

### Sessão FX (planejamento, cont.) — 2026-12-22 (documento 1.90)

- Sem código de produto. Decisões do usuário: medir a gravação no x86-64 antes de escolher; gravar também os
  valores (essenciais); começar pelo DOS; dividir as FX como ficar melhor (o relatório de divergência pode ter
  fase própria); fechar primeiro o design da tela (bem visual, como o mapa de registradores, talvez com a tela
  do programa renderizada e overlay dos dados de debug) e só depois dividir as fases, porque o design pode
  gerar recursos novos.
- Medição feita numa cópia do Brick Smash fora da pasta original (relatório e peças do spike em
  `docs/timeflow/`). Resultado e decisão em "FX — TimeFlow" (FX1): instrumentação na build.
- Mecanismo real do caso 1 encontrado lendo o código (útil para o design e para o critério): o `GameLoop`
  termina o laço das bolas com `ball_counter` = `total_balls` (`inc dword [ball_counter]`, game.asm:292); na
  primeira partida o `LoadLevel` → `SetupBalls` roda antes de qualquer `GameLoop` (0), depois de perder chega 1
  e o laço do `SetupBalls` não executa (a velocidade nunca é gravada). Recurso que isso pede: gravação contínua
  em anel desde o início do programa, para chegar à última escrita antes do reinício.
- Próximo passo: mockup HTML da tela do TimeFlow em `docs/design/`; depois de aprovado, divisão das FX.
- Mockups `docs/design/asmdbg TimeFlow.html` (v1, composição e visual aprovados) e `... v2.html` (só recursos
  medidos). O usuário apontou que a "cena" e a lista fixa de valores eram específicas do Brick Smash; daí o
  spike 2 (diário de escritas + captura da janela, `docs/timeflow/MEDICAO2.md`) e as decisões em "FX — TimeFlow"
  (FX1): diário de escritas como regra geral; painel esquerdo com tela real se houver, dados se for console;
  captura a 30 ou 60 por s à escolha, sem quebrar com programas mais rápidos ou mais lentos. Documento 1.91.
- Próximo passo: mockup v3 com essas decisões; depois de aprovado, divisão das FX.
- Mockup v3 e mockup "antes" (botão Gravar, opções, compilando, gravando, pausado) feitos; o usuário aprovou
  tudo: TimeFlow em janela própria, nada a acrescentar na revisão. Acrescentou salvar a gravação em arquivo e
  o TimeFlow como executável separado (asmdbg chama ou abre sozinho). Registrado em "FX — TimeFlow".
  Documento 1.92.
- Próximo passo: propor a divisão das FX (o design pode ter gerado recursos novos).
- Divisão proposta e aprovada: FX1a–c, FX2, FX3a–c, FX4 e FX5 (mantida, a conversar depois da FX4); arquivo
  `.tflow` autossuficiente com fatos estáticos; `TimeFlow.exe` usando o mesmo `asmdbg.exe`. Tabela de status e
  "FX — TimeFlow" atualizadas; skill de fases `asmdbg-timeflow-phases` criada. Documento 1.93.
- Próximo passo: FX1a (sessão nova).

### Sessão FX1a — 2026-12-22 (documento 1.94)

- Feito: **modelo de gravação do TimeFlow no núcleo** (DOS).
  - `core/timeflow/recording.{h,c}` (biblioteca nova `asmdbg_timeflow`, só depende de `base`): gravação
    genérica, servirá também ao x86-64 (FX3a). Tempo em ticks (n-ésima instrução desde o início da gravação).
    Um diário circular (tamanho potência de 2, posições que nunca voltam) com dois tipos de registro,
    percorrível nos dois sentidos: **trecho** (tick, contagem, segmento, primeira e última instrução = bloco
    básico como foi executado) e **escrita** (tick e endereço da instrução, endereço, bytes NOVOS, origem
    programa/sistema/depurador). Ao lado, a **base** = memória no `base_tick`: quando o anel enche, cada
    escrita descartada é aplicada à base antes, então qualquer tick de `base_tick` a `now_tick` continua
    reconstruível. Escritas maiores que 1/4 do anel vão em pedaços. O trecho em andamento fica aberto até o
    próximo desvio.
  - `core/timeflow/replay.{h,c}`: valor de qualquer faixa (até 4096 B) em qualquer tick (de trás para frente:
    para quando todos os bytes têm dono; o resto vem da base), última escrita antes de um tick, trechos e
    escritas de um intervalo, passagens por um endereço (frames quando o endereço é o marcador), com um
    callback da máquina que diz o índice da instrução dentro do trecho.
  - `core/dos/flow.{h,c}` + ganchos em `dos/machine.c`: antes/depois de cada instrução, instrução cancelada
    (falta tecla, falha que volta CS:IP) e antes de cada byte escrito. Os bytes são anotados como faixas e o
    valor novo é lido da memória quando a instrução termina (byte escrito duas vezes = valor final). Escritas
    entre instruções (IRQ empilhando) contam para a instrução anterior como "sistema"; as de BIOS/DOS
    contam para o INT que as pediu, também como "sistema"; `dos_machine_write` = "depurador". Trecho
    continua quando a instrução começa onde a anterior terminou (CS:IP + tamanho; campo novo
    `DosCpu.fetched`) no mesmo CS. Os 1 MiB inteiros são gravados (memória de vídeo inclusa). A gravação
    **termina** quando o programa sai e quando se volta no tempo (o futuro seria outro); fica legível
    enquanto a sessão existir (start/kill descartam; salvar em arquivo é a FX1b).
  - `core/server/timeflow.c`: `flow_start {ring_mb}` (1–1024, padrão 64), `flow_stop`, `flow_status`,
    `flow_runs`, `flow_hits` (passagens por linha; trechos de mesmo formato decodificados uma vez),
    `flow_frames {file,line | symbol | addr}`, `flow_value {symbol|addr, size?, tick?}`,
    `flow_last_write` (local, texto da linha, origem, bytes antes/depois só da faixa pedida) e `flow_writes`.
    Todos respondem pela gravação, nunca pela máquina viva (o mesmo código vai servir ao `.tflow`). Tamanho
    padrão de um símbolo: o declarado, senão o de um item (`dw` = 2), senão 1; "size" muda.
- Verificado:
  - Critério: `core/tests/test_dos_flow.c` compara, para **todo** tick de um programa `.COM` (133 instruções,
    laços, call/ret, INT 21h escrevendo na tela), os **1 MiB** reconstruídos com uma segunda máquina rodada
    exatamente até aquele tick: iguais em todos. A última escrita de 3 endereços em cada tick = a última
    instrução em que um watchpoint de escrita parou numa execução real. Teste de mutação (ignorar escritas do
    sistema) faz o teste falhar. `tests/test_core_timeflow.py` faz o mesmo pelo protocolo: valores e escritor
    vistos ao vivo nas paradas do watchpoint (`main.asm:12`) = `flow_value`/`flow_last_write` depois do fim;
    mais trechos/passagens/frames/escritas e mensagens de erro.
  - `core/tests/test_timeflow.c`: anel de 64 KB cheio muitas vezes sem mudar nenhum valor coberto (contra
    cópias da memória a cada tick), escrita de 100 KB em pedaços, trechos e passagens.
  - ctest debug 38/38 (-Werror); build release ok; pytest test_core_dos_cpu, test_core_dos_machine,
    test_core_dos_session, test_core_server e test_core_timeflow: 61 passed.
  - Custo medido (laço de 2,6 milhões de instruções com 1,3 milhão de escritas, mais rápido possível): ~0,75 s
    sem gravar e ~1,28 s gravando (tempo de parede do servidor inteiro, iniciar incluso); anel de 64 MB
    guardou os últimos ~1,74 milhão de ticks desse laço (escrita a cada 2 instruções e um trecho por volta).
- Pendências: nada do critério. Para as próximas: FX1b salva a gravação (anel, base, versão) e os fatos
  estáticos; consulta de valor é linear no anel (ok nos testes; se a FX1c precisar arrastar a linha do tempo
  rápido em gravações longas, pontos de controle da base). Tela por frame do DOS fica para a FX1b/FX1c.
- Próximo passo: o usuário revisa e aprova a FX1a; depois a FX1b (sessão nova).

### Sessão FX1b — 2026-12-22 (documento 1.95)

- Feito: **arquivo `.tflow` e tudo que a gravação precisa para ser lida sem o projeto** (DOS).
  - `core/timeflow/tflow.{h,c}` (lib `asmdbg_timeflow`, só `base`): `TfInfo` = máquina, programa, raiz, anel,
    **fontes** (cópia do texto), **linhas** (endereço, tamanho, fonte, linha, texto; busca igual à do
    `nasm_srcmap_lookup`), **símbolos** (nome, endereço, tamanho padrão) e **fatos estáticos**. Arquivo: cabeçalho
    `TFLOW\r\n\x1a` + versão (1) e pedaços `tag + tamanho + conteúdo` (INFO, RECD, SRCS, LINE, SYMB, FACT, END);
    pedaço desconhecido é pulado, versão maior é recusada ("atualize o asmdbg"), arquivo cortado/corrompido dá
    erro. RECD = cabeçalho da gravação + base + diário em uso do mais antigo ao mais novo (escrito e lido em
    pedaços de 1 MB direto do/para o anel; ao abrir as posições recomeçam em 0 e o anel tem o tamanho usado).
  - **Tela**: a paleta VGA passa a ser gravada como memória logo depois de 1 MiB (`DOS_FLOW_PALETTE`, 768 B;
    `dos_flow_note_palette` nos dois caminhos que a mudam: OUT do programa e BIOS; grava só os bytes que mudaram,
    contra uma cópia). Modo, tamanho e cursor já estão na área da BIOS e a imagem na memória de vídeo, então a
    tela de qualquer tick sai da gravação (`flow_screen`, mesmo formato do `dos_screen`). Não há capturas no DOS.
  - **Fatos estáticos** `core/analysis/facts.{h,c}`: por instrução e variável (rótulo de dados do projeto): lê,
    escreve, valor usado como índice (`[tabela+bx]`) ou endereço (`[bx]`), decide desvio condicional, e se esse
    desvio mantém/encerra um laço (volta para trás, ou vai para logo depois de um `jmp` que volta). Valores
    seguidos por registradores em ordem de fonte dentro de cada função (possibilidade, não prova; desvios não
    são seguidos — documentado no .h).
  - Servidor: `flow_start` monta o `TfInfo` da sessão; **todos** os `flow_*` respondem só por gravação + info
    (nem projeto nem máquina viva), então a gravação aberta de arquivo responde igual. Novos: `flow_save {path}`,
    `flow_open {path}` (funciona sem projeto nem sessão; fica valendo até `flow_close` ou `flow_start`),
    `flow_close`, `flow_screen {tick, pixels}`, `flow_sources`, `flow_source {file}`, `flow_symbols`,
    `flow_facts {symbol?}`. Código dividido em `server/timeflow.c` (gravar/perguntar) e `timeflow_file.c`.
- Verificado:
  - Critério: `tests/test_core_tflow.py` grava um `.COM` até o fim (contador zerado só na 1ª entrada, texto,
    modo 13h com paleta e pixels; 55 ticks), faz 295 perguntas (valores de 3 faixas e última escrita de 2
    em **todo** tick, trechos, passagens, frames, diário, telas, símbolos, fatos, fontes), salva, **apaga a
    pasta do projeto**, move o arquivo para outra pasta e um servidor novo que nunca viu o projeto abre e responde **igual** (só o
    `file` do status muda). A tela refeita da gravação = `dos_screen` ao vivo em dois breakpoints (texto e 13h).
    Mutação (linha +1 ao ler LINE) faz o teste falhar.
  - `core/tests/test_tflow.c`: anel de 64 KB que deu muitas voltas, com trecho aberto: todos os valores e últimas
    escritas em todo tick, trechos e escritas iguais depois de abrir; salvar o que foi aberto dá o mesmo arquivo
    byte a byte; pedaço desconhecido pulado; cortado, versão 2, não-gravação e inexistente com mensagem. Duas
    mutações (byte do diário, número de linha) fazem falhar.
  - `test_dos_flow.c` novo caso: paleta reconstruída = paleta de uma máquina rodada até cada tick (20 ticks) e
    origem certa (OUT = programa em 0114h, INT 10h/1010h = sistema); tirar o gancho do OUT faz falhar.
  - ctest debug 39/39 (-Werror); release compila. pytest test_core_timeflow, test_core_tflow, dos_session,
    dos_machine, dos_cpu: 55 passed. test_core_server + test_core_analysis: 1814 passed, 1 falha em
    `test_gdb_session` (`libraries` do gdb: o oráculo Python vê `windhawk.dll`, injetada pelo Windhawk desta
    máquina, e o C não; caminho do gdb não foi tocado, não comparado com o código anterior).
- Pendências: tamanho padrão de símbolo continua o da FX1a (um item: `speed dw 0,0` = 2; `size` muda). Consulta de
  valor segue linear no anel (tela 13h = 16 consultas de 4 KB); pontos de controle se a FX1c precisar. Fatos não
  seguem desvios nem chamadas. A FX1a segue "aguardando aprovação" (não foi commitada); nada commitado.
- Próximo passo: o usuário revisa e aprova a FX1a e a FX1b; depois a FX1c (sessão nova).

### Sessão FX1c — 2026-12-22 (documento 1.96)

- Feito: **TimeFlow.exe com uma gravação, Gravar (F6) no asmdbg e abrir arquivo sozinho** (DOS).
  - **Medição antes (anunciada no relatório)**: num `.COM` modo 13h que enche um anel de 64 MB (1,77 milhão de
    registros), a tela do tick mais antigo levava **1,1 s** (meio 650 ms, fim 160 ms), valor 60 ms e
    `flow_runs` 60 ms — reprodução a 30 passos/s impossível. Daí o índice abaixo; depois dele, no mesmo arquivo:
    1ª tela 68 ms (inclui construir o índice, uma vez por gravação), demais telas **3,6 ms**, valor 0,1–0,8 ms,
    `flow_at` 0,1–0,2 ms (11 ms o primeiro), `flow_changes` 22 ms, `flow_loops` 426 ms e `flow_hits` 385 ms
    (uma vez ao abrir).
  - `core/timeflow/index.{h,c}` (lib `asmdbg_timeflow`): para uma gravação parada, até 64 **pontos de controle**
    (cópia da memória gravada em fronteiras de registro, espaçados no diário, mín. 256 KB) e uma **marca a cada
    256 trechos** (posição, tick, ordinal). Memória em qualquer tick (sem o limite de 4 KB), última escrita
    andando para trás só a partir do ponto seguinte, trecho de um tick e os vizinhos (com o número do bloco),
    mudanças de um valor num intervalo (instrução que reescreve o mesmo valor não conta). Respostas idênticas às
    do `replay` (os testes comparam). O servidor guarda um índice (`Server.flow_index`), refeito quando a
    gravação muda (estado guardado + invalidado em `flow_start`/`flow_open`/`flow_close`); `flow_value`,
    `flow_last_write` e `flow_screen` passaram a usá-lo.
  - Servidor `server/timeflow_browse.c`: `flow_at {tick, around}` (instrução do tick, linha, `function` = rótulo
    não local antes dele, `label`, trechos em volta com função e `last_line`, `current`, `run_index`; no fim da
    gravação `end` e os últimos trechos), `flow_loops` (saltos para trás: trecho que termina em JMP/Jcc/LOOP —
    decodificado, `dos_flow_run_ends_in_jump` — seguido de trecho que começa antes; ordenados por extensão;
    `suggested` = o mais externo com 2+ voltas), `flow_changes {symbol|addr, size, from, to, limit}`.
  - `ui/TimeFlow` (TimeFlow.exe, WinForms): layout da v3 em modo Gravação — topo (logo, pílula, cartão A, Abrir…/
    Salvar…, transporte ⏮ ← bloco, ◀ ⇧← frame, ▶ Reproduzir/espaço, ▶ ⇧→, ⏭ →, FRAME n · bloco i/N · instr.),
    TELA (`DosScreenView`, refeita da gravação), FLUXO (raias por função dos 81 trechos em volta, clique = ir),
    CÓDIGO (cópia gravada, passagens por linha, faixa do trecho atual, ▶ e ⧗ do marcador; clique = próxima
    passagem; botão direito = passagem anterior / usar como marcador de frame), ESTADO (variáveis de dados que o
    código usa pelos fatos estáticos + "+ fixar" símbolo/endereço,tamanho; valor e gráfico no tempo por
    `flow_changes`; ÚLTIMA ESCRITA exata com origem e "ir para a escrita"), LINHA DO TEMPO (régua em instruções,
    frames, mudanças da variável selecionada, clique/arraste). Marcador de frame: o sugerido, trocável no chip
    "frame = …" (laços que rodaram, ou nenhum). Reprodução: um frame por passo a 30/s; sem marcador, 1/600 da
    gravação por passo. Pedidos seguidos (arrastar) ficam só com o último. Modelo testável em `Recording.cs`.
  - asmdbg: "◉ Gravar" (F6) ao lado de Executar (`MainForm.TimeFlow.cs`): compila o .COM, `start`,
    `flow_start` (64 MB), `cont`; F6 de novo ou Parar pausam e salvam; ao terminar salva em
    `%LOCALAPPDATA%\asmdbg\timeflow\<programa>-<data>.tflow` (ficam as 5 mais novas) e abre o TimeFlow.exe com
    o arquivo e `ASMDBG_CORE` = o núcleo do asmdbg. Breakpoint para a gravação no ponto (F5 continua). Projeto
    x86-64: aviso "por enquanto só programas DOS". "⧗ TimeFlow" reabre a última gravação da sessão. TimeFlow.exe
    é achado ao lado do AsmdbgUI.exe ou, no clone, em `ui/TimeFlow/bin/{Release,Debug}`.
- Verificado:
  - Critério, **sozinho**: `tests/test_timeflow_ui.py` grava um `.COM` (modo 13h, 12 frames, volta ao texto),
    salva, **apaga o projeto** e roda o harness C# (`ui/AsmdbgUI.Tests`, testes "TimeFlow"): bloco a bloco para a
    frente e para trás visita exatamente os trechos que o núcleo gravou; frame a frame exatamente as passagens
    pelo marcador sugerido; reproduzir anda frame a frame até o fim (modelo e janela com o timer); a janela aberta
    fora da tela mostra FRAME/bloco, valor de `box_x` igual ao `flow_value` e o número de mudanças, tela no fim em
    modo texto. Mutação (bloco anterior errado) faz falhar.
  - Critério, **pelo asmdbg**: AsmdbgUI (Release do repositório, configurações num arquivo de teste) aberto num
    projeto DOS de rascunho; F6 compilou, gravou 9.203 instruções, salvou o `.tflow` e abriu o TimeFlow.exe com
    ele (linha de comando conferida); no TimeFlow → anda bloco a bloco (FRAME 1 · bloco 5/1.796 · instr.
    15/9.203, `move_box / .x_ok`, main.asm:38), capturas conferidas com vision_analyze. Gravação de teste apagada
    depois.
  - `core/tests/test_timeflow_index.c`: anel de 64 KB que deu muitas voltas, indexado com 2 KB entre pontos: memória
    inteira e faixas em **todo** tick, última escrita, trecho de cada tick, vizinhos + ordinal, mudanças contra a
    verdade tick a tick; também com o espaçamento padrão e trecho aberto + leitura de 12 KB de uma vez. Três mutações (tick do
    ponto de controle, parada na escrita do próprio tick, "mudança" sem diferença) fazem falhar.
  - `tests/test_core_timeflow_browse.py`: `flow_at` em todo tick = linha vista passo a passo (stepi) no programa
    real; vizinhos = fatia do `flow_runs`; `run_index`; fim; `flow_loops` aponta só `loop again` (call/ret não são
    laços) com 3 voltas e é o sugerido; `flow_changes` = ticks em que `flow_value` muda; tudo igual depois de
    salvar/abrir.
  - ctest debug 40/40 (-Werror); release compila. pytest timeflow, tflow, timeflow_browse, timeflow_ui,
    dos_session, dos_machine, dos_cpu, ui_editor: 61 passed; test_core_server: 8 passed (`test_gdb_session`
    deixado de fora: falha conhecida do Windhawk, diário 1.95).
  - **Achado do ambiente**: o Malwarebytes desta máquina pôs `TimeFlow.dll` em quarentena ao executar
    ("MachineLearning/Anomalous.95%", detecção em tempo real) enquanto o csproj tinha `ApplicationIcon` (o ícone
    embutido numa dll pequena). Sem o `ApplicationIcon` não detecta (o ícone da janela vem do recurso do
    AsmdbgUI). Ícone do TimeFlow.exe e assinatura ficam para a FX4 (instalador).
- Pendências: instalador/`dist` não leva o TimeFlow.exe ainda (FX4); no asmdbg instalado o Gravar avisa que não
  achou o TimeFlow.exe. Marcas, trechos automáticos e A × B são a FX2; janela ao vivo e opções do Gravar, a FX3b.
  A lista de variáveis do Estado vem dos fatos estáticos (rótulos de dados usados pelo código); tamanho padrão
  continua o da FX1a.
- Próximo passo: o usuário revisa e aprova a FX1c; depois a FX2 (sessão nova).

### Sessão FX2 — 2026-12-22 (documento 1.97)

- Feito: **TimeFlow no DOS, comparar A × B e divergência** (a FX1c foi aprovada e commitada pelo usuário).
  - Decisão desta sessão (anunciada no relatório): A e B são **dois trechos da mesma gravação** (a do DOS cobre o
    programa inteiro: 1ª rodada e rodada depois de reiniciar), como no mockup ("ainda no anel"). Comparar dois
    arquivos `.tflow` diferentes não entrou.
  - `core/timeflow/align.{h,c}`: alinhamento guloso de duas sequências (igual = mesma coluna; na diferença, o ponto
    mais próximo em que voltam a concordar por 4 itens, até 64 de cada lado; o resto vira colunas de um lado só).
  - `core/timeflow/compare.{h,c}` (genérico; a máquina dá `TfRunDecode` e `TfIndexInRun`): cada trecho vira a lista
    de **blocos do projeto** que executou — o trecho como rodou é cortado depois de todo desvio condicional não tomado
    e antes de todo endereço onde algum trecho de A ou B começa, então o mesmo código dá os mesmos blocos nos dois
    lados (o corpo de um laço que só A executou depois de um `jge` não tomado vira bloco próprio; uma interrupção no
    meio de um bloco só num lado também não cria código "diferente"). Código fora do projeto (sem linha) fica de fora.
    Divergência = na coluna em que os dois executaram o mesmo bloco, a variável que o fato estático diz que o bloco lê
    tem valor diferente em A e B **e** a função que a lê a usa como índice, endereço ou condição **e** em A ou em B
    nada a escreveu dentro do trecho antes da leitura (um caminho a definiu, o outro herdou). Instrução que lê e
    escreve (`inc [x]`) não é ponto de comparação: só leva o valor adiante. Cada variável é apontada uma vez; as outras
    diferenças ficam como "sem risco" (ocultas, com "mostrar"). Cada divergência aponta o trecho que só um lado
    executou depois dela na mesma função, com as variáveis que ele escreveu. Valores por duas imagens da memória
    andando uma vez pelo diário (sem consulta por tick). Limite: 500 mil trechos lidos por lado (`truncated`).
  - Servidor `server/timeflow_compare.c`: `flow_segments` (sem função: candidatas = funções que entraram 2+ vezes,
    sugerida = a de menos entradas, depois a que entrou primeiro; com função: os trechos de cada entrada até a
    próxima), `flow_compare {a, b}` (passos, colunas, `only` com escritas nos ligados a divergências, `divergences`
    com valores, `written`, `uses`, última escrita de cada lado, `hidden`), `flow_compare_at {side, tick, around}`
    (colunas em volta e `other_tick` = a mesma instrução do mesmo bloco no outro lado; onde só um lado executou, o
    outro fica no fim do último bloco comum), `flow_mark/flow_unmark/flow_marks`. Resultado guardado em
    `Server.flow_compare`, invalidado quando a gravação muda. `dos_flow_run_instructions` decodifica um trecho.
  - `.tflow`: pedaço novo `MARK` (tick + rótulo); leitores antigos o pulam, então a versão do formato continua 1.
  - TimeFlow (`ui/TimeFlow`): botão "⇄ A × B" (C) entra no modo comparar já com a função sugerida (A = 1ª entrada,
    B = 2ª); cartões A (ciano) e B (magenta) clicáveis para trocar o trecho (entradas da função e trechos entre
    marcas); chip "alinhado: função ▾" troca a função; TELA com as duas telas lado a lado; FLUXO com as colunas A × B
    em raias e a faixa vermelha "só um executou" (`Views.Compare.cs`); CÓDIGO com passagens A e B por linha e as
    linhas que só um lado executou tingidas; ESTADO com colunas A e B, o cartão de divergência (valores, uso,
    trecho que só um lado executou e o que escreveu, origem de cada valor) com "Ir ao ponto", "Trecho que só A
    executou" e "Última escrita em B" (anterior ao trecho B → volta ao modo Gravação naquele ponto; ⇄ retoma a
    mesma comparação), "N diferenças sem risco ocultas · mostrar"; LINHA DO TEMPO com os trechos A e B, o ponto
    alinhado de B tracejado, marcas e divergências. "⚑ Marcar" (M) marca/desmarca o ponto atual; Salvar… guarda as
    marcas. No modo comparar Abrir/Salvar/Marcar ficam só com ícone (o topo não cabia a 1600 px).
  - `examples/restartdemo` (DOS .COM, modo 13h, sem menção a projeto do usuário): duas rodadas automáticas;
    `ball_counter` só é zerado no início do programa, o laço de frames o deixa em `total_balls`, e na 2ª rodada
    `setup_balls` não dá velocidade à bola.
- Verificado:
  - Critério (`tests/test_core_timeflow_compare.py`, oráculo = execução real): breakpoint na leitura
    `cmp [ball_counter], ax` no programa vivo lê 0, 1, 1 (A lê duas vezes, B uma). Gravado, salvo e **com o projeto
    apagado**: sugerida `setup_round` (2 entradas), 2 trechos; `flow_compare` aponta **só** `ball_counter` em
    `setup_balls` (main.asm:51), A = 0000 e B = 0100 (= 1ª leitura de A e de B no programa vivo), usos índice +
    condição, última escrita em A = `mov word [ball_counter], 0` (linha 27) e em B = `inc word [ball_counter]` no
    laço de frames da rodada anterior (antes do início de B); trecho que só A executou = corpo do laço (linha 53) com
    `ball_speed = 0300`; `round`, `ball_x`, `ball_speed` ficam ocultas; os trechos de um lado só batem com as linhas
    que `flow_hits` de cada trecho mostra; `flow_compare_at` no ponto da divergência dá o tick de B da divergência;
    valores e última escrita iguais a `flow_value`/`flow_last_write`. Marcas: salvas e reabertas; erros.
  - `core/tests/test_timeflow_compare.c`: alinhamento (casos + 300 rodadas aleatórias: todo item uma vez e em ordem,
    coluna só com chaves iguais, inserção isolada achada exata) e uma gravação feita à mão com uma variável por regra
    (herdada+índice = apontada; sem uso; escrita no trecho; lida por `inc`). Quatro mutações (tirar a regra do
    `inc`, a da escrita no trecho, o corte nos inícios de trecho, o corte depois do desvio) fazem falhar.
  - Janela (`tests/test_timeflow_ui.py::test_timeflow_compares_a_and_b` → harness "TimeFlowCompare", arquivo sem o
    projeto): entra em A × B com `setup_round`, trechos, divergência e textos do cartão; "Ir ao ponto" põe A e B na
    mesma coluna com os valores do núcleo no Estado; "Trecho que só A executou" vai ao corpo do laço (passagens A > 0,
    B = 0; faixa no fluxo); clique em B faz A acompanhar; "Última escrita em B" volta ao modo Gravação no tick dela;
    ⇄ retoma; marca. Capturas do TimeFlow.exe real (PrintWindow) conferidas com vision_analyze: duas telas, raias A/B
    com a faixa vermelha, topo legível depois do modo compacto.
  - ctest debug 41/41 (-Werror); release compila. pytest timeflow, tflow, timeflow_browse, timeflow_compare,
    dos_session, dos_machine, dos_cpu: 62 passed; timeflow_ui: 2 passed (harness 6 ok); test_core_server (sem
    `test_gdb_session`, falha conhecida do Windhawk) + ui_editor: 9 passed.
- Pendências: custo do `flow_compare` numa gravação grande não medido (só no exemplo, instantâneo); limite de 500 mil
  trechos por lado. Comparar dois arquivos `.tflow` não entrou. As marcas só ficam no arquivo depois de Salvar…. A
  ÚLTIMA ESCRITA da variável selecionada mostra o lado ativo (o cartão de divergência mostra os dois). Os fatos
  estáticos continuam sem seguir desvios (diário 1.95), então "uso como índice/condição" vale por função.
- Próximo passo: o usuário revisa e aprova a FX2; depois a FX3a (sessão nova; começa pela medição da macro sem
  registrador reservado).

### Sessão FX3a — 2026-12-22 (documento 1.98)

- Feito: **TimeFlow x86-64, parte 1: instrumentador, anel em memória compartilhada e pausa cooperativa** (a FX2
  foi aprovada e commitada pelo usuário).
  - Medição primeiro (`docs/timeflow/MEDICAO3.md`, fontes em `docs/timeflow/spike3/`): sem registrador reservado
    a macro custa ~2 ns por registro (bloco ou escrita) contra 0,5–0,8 ns com r13/r14 reservados; salvar em globais,
    em slots TLS do TEB ou com push/pop custa o mesmo. Escolha: **slots TLS do TEB 60–63** (`mov [gs:0x1660..]`):
    cada thread tem o seu ponteiro, então outra thread que rode código do projeto escreve num buffer próprio que é
    descartado e nunca corrompe a gravação; push/pop descartado (escreve abaixo de rsp). Fim de pedaço sem
    comparação (nada mexe nas flags): página de guarda sem acesso depois de cada pedaço do anel e um tratador de
    exceção vetorizado que move o registro cortado para o próximo pedaço.
  - Formato (`core/timeflow/x64_layout.h`, compartilhado pelo asmdbg e pelo runtime): memória nomeada
    `Local\asmdbg-timeflow-<pid>` = cabeçalho + base (memória gravável da imagem no início) + pedaços com guarda.
    Registros: bloco = RVA (4 B); escrita = marca + endereço + bytes novos relidos depois da instrução (16 B para
    até 4 bytes); preenchimento = `rep stos`/`stos` (rdi, rcx, rax), antes da instrução. A n-ésima escrita depois de
    um bloco pertence à n-ésima instrução do bloco que grava (o bloco roda inteiro); seção `.tfmap` do executável
    descreve cada instrução (RVA, linha, flags) e referencia `__tf_frame` (sem o runtime o link falha).
  - Instrumentador `core/timeflow/x64_instrument.{h,c}` (biblioteca nova `asmdbg_timeflow_x64`): sobre as linhas de
    `nasm -E`; bloco depois de rótulo usado como código, desvio condicional, `call`, `jmp`/`ret` e início de seção
    (não entre um rótulo e dados, como tabelas de salto); escrita depois de toda instrução que grava memória fora
    da pilha (base/índice rsp/rbp fica de fora), com tamanho pela palavra de tamanho, pela instrução ou pelo
    registro (até 32 bytes: xmm, ymm, tword); registradores de trabalho escolhidos fora do endereço; atômicos,
    `movs`, `fs:`/`gs:` e instruções que ele não conhece ficam marcados como não vistos. Linhas acrescentadas
    atribuídas (por `%line`) à instrução, linhas originais no lugar delas. Marcador de frame: `call __tf_frame`
    antes do registro do bloco da linha marcada (num rótulo, vale a próxima instrução).
  - Runtime `core/timeflow/target/tf_runtime.c` (embutido no asmdbg por `#embed`, escrito e compilado em
    `build-timeflow/timeflow-runtime/`): callback TLS (antes do código do programa e da CRT) toma os slots, cria a
    memória compartilhada (anel `ASMDBG_TF_RING_MB`, padrão 256), copia a base e instala o tratador; cada thread
    nova ganha um buffer descartado; ao reusar um pedaço aplica as escritas dele na base e avança `base_tick`
    (conta as instruções pelos blocos do `.tfmap`); `__tf_frame` guarda todos os registradores e flags, conta o
    frame, publica a posição e espera enquanto o asmdbg pede pausa. Sem gdb nem Debug API.
  - Build: `asmdbg timeflow build ROOT --frame ARQUIVO:LINHA` (`core/toolchain/timeflow_build.{h,c}`) configura o
    mesmo CMake em `ROOT/build-timeflow` com `CMAKE_ASM_NASM_COMPILE_OBJECT` = `asmdbg tf-nasm [--frame=...] <nasm>
    ...` (roda `nasm -E` com as opções da regra — o arquivo de dependências continua certo —, instrumenta, grava
    `OBJ.tf.asm` e monta) e o runtime em `CMAKE_EXE_LINKER_FLAGS`; `CmakeProject` ganhou pasta própria +
    definições extras. As pastas de build normais não são tocadas.
  - Leitura `core/timeflow/x64_ring.{h,c}`: mapa do `.tfmap` e símbolos COFF das seções graváveis do executável;
    pedaços em ordem de sequência → `TfRecording` (novo `tf_recording_open_run`: um bloco inteiro de uma vez),
    `TfInfo` com fontes, linhas e símbolos. Base: `base/shared_memory`; `process_start_unattached` e
    `process_has_exited` em `base/process`.
  - Servidor `server/timeflow_x64.c`: `flow_x64_start {program, args?, ring_mb?}`, `flow_x64_status`,
    `flow_x64_pause {timeout_ms?}` (pede a pausa, espera o marcador ou o fim do programa e lê a gravação: daí em
    diante todos os `flow_*` respondem dela), `flow_x64_resume`, `flow_x64_stop`. Ordem das perguntas: arquivo
    aberto > gravação x86-64 > gravação DOS; endereços de 64 bits em `timeflow_memory_range`.
  - `examples/timeflow64` (CMake, Windows): laço de frames que escreve em globais de vários jeitos (inc, add,
    indireto, byte, word, float, 16 bytes, `rep stosb`, `stosq`, pilha) e uma segunda thread.
- Verificado:
  - Critério no Brick Smash (cópia em `%LOCALAPPDATA%\hermes\cache\scratch\fx3a-spike\bs`, original intacto:
    `git status` vazio): 2.122 instruções, 624 blocos, 221 escritas (as 159 + 62 do spike 2), 13 na pilha, 1
    `rep stosb`, 0 não vistas. **144 fps** com gravação (menu 143,8; jogo 143,4–143,8; build normal 143,7). Sem teto,
    bola em movimento, rodadas alternadas: normal 3.367 / 3.984 fps, gravação 3.644 / 3.108 (contador do anel
    3.787 / 3.538) — dentro do ruído. Reconstrução contra ReadProcessMemory (90.112 B) com o jogo parado no
    marcador: 16 pausas (6 com a bola em movimento), `balls` idêntico 16/16, diferenças de 129–134 B sempre em
    nomes escritos fora do código do jogo (`event` 36 B, `window`, `renderer`, `scoreBuffer`, `HiScoreBuffer`, CRT,
    o estado do gravador), como no spike 2. Anel de 256 MB que deu a volta: 36,2 milhões de blocos lidos, nenhum
    desconhecido, nenhum salto de tick.
  - `tests/test_core_timeflow_x64.py` (4): build separado e instrumentado; 5 pausas com anel de 1 MB (dá várias
    voltas) comparando a memória toda com o processo real — nenhuma variável do projeto difere, `counter` =
    frames − 1 (espera antes do `inc` do frame), a variável da outra thread difere (não gravada); depois do fim:
    valores finais, última escrita de `counter` na linha do `inc`, de `buf+16` no `rep stosb`, de `buf` no `movups`,
    nenhuma escrita na linha da pilha; programa sem `.tfmap` recusado. Mutação (ignorar os registros de
    preenchimento na leitura) faz dois testes falharem.
  - `core/tests/test_timeflow_x64.c`: escritas indiretas com registradores de trabalho fora do endereço, pilha,
    atômicos/`movs`/`fs:` não vistos, `rep stosd`/`stosb`, 16 e 10 bytes, `cmp` sem registro, blocos, tabela em
    código, marcador num rótulo e numa instrução.
  - ctest debug 42/42 (-Werror); release compila. pytest timeflow, tflow, timeflow_browse, timeflow_compare,
    timeflow_x64, toolchain, server (sem `test_gdb_session`): 38 passed; timeflow_ui 2 passed (o teste A × B travou
    uma vez rodando junto com o Brick Smash e passou sozinho em 27 s).
- Pendências: ler a gravação numa pausa custa 0,55–0,63 s com ~2,5 milhões de blocos e cresce com ela (cada bloco
  vira um trecho de 41 B no `TfRecording`); o diário do asmdbg é 12× o anel usado, até 1 GB. Programa sem
  marcador de frame (console) só é lido depois de terminar. `flow_hits`, `flow_frames`, `flow_at`, `flow_loops` e
  A × B decodificam código DOS: numa gravação x86-64 respondem "ainda nao disponivel para gravacoes x86-64"
  (`timeflow_view_decoded`); ficam para a FX3b/FX3c (mapa de instruções no lugar do decodificador). `flow_value`,
  `flow_last_write`, `flow_writes`, `flow_runs`, `flow_changes`, `flow_status` e `flow_symbols` já respondem. Tela, painel de dados, Gravar F6, janela ao vivo e salvar `.tflow` x86-64 = FX3b. Escritas de
  DLL/CRT e de outras threads ficam fora, como decidido.
- Próximo passo: o usuário revisa e aprova a FX3a; depois a FX3b (sessão nova).

### Sessão FX3b — 2026-12-22 (documento 1.99, registrado na sessão FX3c1)

- A sessão da FX3b acabou antes de fechar este documento; o usuário aprovou e commitou o código (commit `FX3b`).
  Este registro foi feito na sessão seguinte a partir do commit, sem rodar de novo os números daquela sessão.
- Feito (pelo commit): compressão `base/compress` (XPRESS da Compression API), captura `base/window_capture`
  (PrintWindow, thread com DPI próprio, pula janelas de console), `timeflow/screens` (capturas em blocos de 8 MB,
  o mais antigo sai no limite), `TfInfo` com marcador de frame/saltos e pedaços FRAM/JUMP/SCRN, servidor
  `server/timeflow_capture.c` (thread de captura, `flow_screen` x86-64 com defasagem), máquina genérica em
  `server/timeflow.c` (`flow_hits/frames/at/loops` em x86-64 pelas linhas gravadas), `flow_x64_live/mark/suggest`,
  `flow_x64_start {screen}` (anel dividido pelas taxas medidas), `analysis/frame_marker`; exemplos
  `examples/timeflowgui` (cor da janela = número do frame) e `examples/timeflow64`; TimeFlow `--live`
  (`TimeFlowForm.Live.cs`, `Views.Live.cs`, `Views.Capture.cs`) e opções do Gravar no asmdbg (`TimeFlowOptions.cs`).
  Testes: `core/tests/test_timeflow_screens.c`, `tests/test_core_timeflow_screen.py`,
  `tests/test_timeflow_ui.py::test_timeflow_x64_screen_data_and_live`.

### Sessão FX3c1 — 2026-12-22 (documento 2.00)

- Feito: **TimeFlow x86-64, A × B e divergência** (a FX3b foi aprovada e commitada pelo usuário). No início o
  A × B recusava gravações x86-64 e elas não tinham fatos estáticos; o usuário dividiu a FX3c em FX3c1 (isto,
  testado num exemplo) e FX3c2 (Brick Smash).
  - Fatos estáticos x86-64 (`core/server/timeflow_x64_facts.c`): o programa foi compilado em
    `ROOT/build-timeflow`, então o projeto é o de ROOT (asmdbg.toml ou detecção); `flow_x64_start` lê as unidades
    antes de iniciar o programa, roda `facts_collect` e põe cada fato no endereço da sua instrução. Encontro pelo
    lugar no fonte (arquivo:linha do `.tfmap` = linha de chamada da macro, igual ao `site` da análise); um lugar
    com várias instruções pareia em ordem, só quando uma unidade tem o lugar e os dois lados contam o mesmo
    número; o resto fica sem fato (não adivinha). `flow_x64_start` devolve `facts`.
  - Nomes repetidos (`core/timeflow/x64_ring.c`): variáveis estáticas de mesmo nome em unidades diferentes (no
    Brick Smash `ball_counter` está em game.asm, input.asm e powerup.asm) colapsavam num endereço só no `TfInfo`.
    Agora o leitor separa os símbolos por objeto (registros `.file` do COFF que o ld mantém) e dá a cada nome
    repetido o nome da sua unidade: `ball_counter@game` (`tfx_unit_name`; objeto sem código do projeto:
    `nome@N`). Os fatos usam o mesmo nome.
  - Rótulos de código no endereço da instrução: o rótulo fica antes do código que a instrumentação põe na frente
    da instrução (registro do bloco, marcador de frame), então nenhum trecho começava no endereço de uma função e
    `flow_segments` não achava candidatas. O leitor move cada rótulo do projeto para a instrução seguinte (até 256
    bytes).
  - `flow_segments`, `flow_compare`, `flow_compare_at` aceitam x86-64 (`timeflow_view_decoded` removida;
    `timeflow_machine` dá ao A × B as instruções de um trecho: DOS decodifica, x86-64 anda pelas linhas gravadas;
    cada trecho x86-64 é um bloco da instrumentação, que já termina em todo desvio). `flow_segments`/`flow_hits`
    com `symbol`/`addr` de código não passam mais pela checagem de memória gravada (`timeflow_code_address`).
  - Programa que termina na hora: a memória compartilhada sumia com o processo antes de o asmdbg abri-la
    ("o programa terminou antes de gravar"). Com `ASMDBG_TF_HOLD` (o servidor põe), o runtime espera no fim até o
    asmdbg marcar `attached` no cabeçalho (até 10 s; campo novo tirado de `reserved`, sem mudar o tamanho).
    Rodado sozinho, sem o asmdbg, o programa não espera.
  - TimeFlow: botão ⇄ A × B liberado para x86-64; com janela, as capturas de A e de B lado a lado (`_captureB`,
    defasagem de cada uma); console, o painel de dados mostra as escritas do lado ativo.
  - `examples/restartdemo64` (CMake, console, sem menção a projeto do usuário): o padrão do contador em x86-64,
    com um segundo `ball_counter` estático em `hud.asm`; cada rodada imprime o valor que setup_balls vai ler.
- Verificado:
  - Critério (`tests/test_core_timeflow_compare_x64.py`, oráculo = saída do próprio programa): rodadas imprimem
    `ball_counter = 0` (bola termina em x = 56) e `= 1` (x = 20). Gravado pelo `serve`, `flow_segments` sugere
    `setup_round` (2 entradas); `flow_compare` aponta **só** `ball_counter@main` em `setup_balls` (main.asm:70,
    `cmp [ball_counter], eax`), A = 0 e B = 1 (= o impresso), usos índice + condição, nenhum lado escreveu no
    trecho, última escrita em A = `mov dword [ball_counter], 0` e em B = `inc dword [ball_counter]` de play_round
    antes do início de B; trecho que só A executou em setup_balls com `ball_speed = 3`; `ball_counter@hud` não
    aparece. Valores e última escrita iguais a `flow_value`/`flow_last_write`; no fim, `ball_counter@main` = 1 e
    `ball_counter@hud` = 3 (as duas variáveis separadas). Salvo, movido, projeto e executável apagados: mesmos
    trechos e mesmo `flow_compare`. Fatos de cada `ball_counter` só nas linhas da sua unidade.
  - Janela (`tests/test_timeflow_ui.py::test_timeflow_compares_a_and_b_x64` → harness "TimeFlowAbX64", arquivo
    sem o projeto): entra em A × B com `setup_round`, divergência `ball_counter@main`, valores, textos do cartão,
    Ir ao ponto, trecho que só A executou, clique em B, última escrita em B, ⇄ e marca; painel de dados visível
    no A × B. Capturas do TimeFlow.exe real (PrintWindow + vision_analyze): console em A × B (painel de dados,
    cartão de divergência, raias A/B) e `timeflowgui` comparado por marcas (duas capturas lado a lado com
    defasagens −3 e −1 coerentes com a legenda).
  - ctest debug 43/43 (-Werror); release compila. pytest timeflow, tflow, timeflow_browse, timeflow_compare,
    timeflow_x64, timeflow_screen, timeflow_compare_x64: 24 passed (num primeiro run `test_program_faster_than_the_rate`
    teve 8 capturas com o frame anterior para 6 aceitas, com a máquina ocupada; passou no run seguinte);
    test_core_server (sem `test_gdb_session`) 8 passed; timeflow_ui: walks + compares DOS + compares x64 = 3 passed.
  - `test_timeflow_x64.py` esperava a recusa do A × B em x86-64: passou a conferir que responde.
    `test_timeflow_walks_a_dos_recording` esperava "6 ok" para o filtro "TimeFlow", que já contava 9 testes desde a
    FX3b: agora "10 ok".
- Pendências:
  - **Falha que já vinha da FX3b**: `test_timeflow_x64_screen_data_and_live` falha (TestTimeFlowX64Recording:
    `MoveTo` de um tick com captura não termina em 60 s; TestTimeFlowX64Live: depois de continuar, os segundos ao
    vivo não andam). Conferido num worktree limpo do commit `FX3b` (núcleo e harness daquele commit): mesma falha,
    então não vem desta fase. As respostas do núcleo para esses pontos chegam em milissegundos (medido), então o
    travamento está do lado C#; não investigado nesta sessão.
  - Mudar o runtime não refaz o link de um `build-timeflow` existente (o objeto do runtime entra pelas opções do
    linker, sem dependência no ninja): quem já tem `build-timeflow` precisa apagá-lo para o programa ganhar a
    espera do fim. Corrigir na FX4 (instalador/release) ou antes.
  - Os fatos x86-64 dependem de achar o projeto em ROOT e de as linhas baterem (macro chamada em duas unidades
    pela mesma linha de um .inc fica sem fato). Vetores (`resd 4`) aparecem como bytes no Estado e no cartão.
- Próximo passo: o usuário revisa e aprova a FX3c1; depois a FX3c2 (sessão nova): cópia do Brick Smash longe do
  original sem `mov dword [ball_counter], 0` (game.asm:107), gravar, perder, reiniciar, lançar, comparar; caso 2
  como investigação.

### Sessão FX3c2 — 2026-12-22 (documento 2.01)

- Feito: **TimeFlow x86-64 nos casos reais do Brick Smash** (a FX3c1 foi aprovada e commitada pelo usuário). Cópia
  do Brick Smash em `%LOCALAPPDATA%/hermes/cache/scratch/fx3c2/bs` (longe do original; sem `.git`/`cmake-build-*`),
  com `mov dword [ball_counter], 0` (primeira linha de `SetupBalls`, game.asm:107 no original) retirado só na cópia.
  Gravação pelo `serve` com o jogo dirigido por mensagens de janela (Enter, Espaço, raquete segurada de um lado ao
  outro até perder, Enter, Enter, Espaço). Três defeitos apareceram no caminho e foram corrigidos:
  - **Marcador de frame relativo** (`core/toolchain/cli.c`, `timeflow_build.c`): `--frame src/window.asm:278`
    era resolvido na pasta atual, não achava o arquivo e o build saía sem marcador, em silêncio (sem tela, sem
    pausa, e `flow_x64_stop` sem marcador perde a gravação). Agora o caminho relativo é relativo ao projeto, um
    arquivo que não existe é erro antes do build e, depois do build, um marcador que não caiu em nenhuma
    instrução (`.tfmap` sem `TFX_INSTRUCTION_FRAME`) é erro com o arquivo:linha.
  - **Detecção automática lia `build-timeflow/`** (`core/server/autodetect.c`): sem asmdbg.toml (caso do Brick
    Smash), as cópias instrumentadas `*.tf.asm` viravam unidades a mais; cada lugar do fonte tinha dois donos e
    `timeflow_x64_facts` deixava quase tudo sem fato (196 fatos, nenhum em `SetupBalls`, nenhuma divergência). A
    pasta entra na lista de ignoradas (como `cmake-build-*`): 862 fatos. Afetava também o asmdbg (análise com
    unidades duplicadas depois de um Gravar). O oráculo Python congelado não foi mudado (nenhum teste diferencial
    tem `build-timeflow`).
  - **Escrita desviada no A × B** (`core/timeflow/compare.{h,c}` `TfMovedWrite`, `server/timeflow_compare.c`
    `moved`): o critério pede ligar o 0 × 1 à escrita da velocidade no lugar errado, e o cartão só mostrava o
    trecho que só A executou (a 2ª volta do laço, `balls` inteiro em hex). Agora, para cada divergência, as
    instruções da mesma função que ambos executaram depois da leitura e cujo endereço vem da variável (fato
    `index`/`pointer`) têm suas escritas comparadas; a primeira que foi para endereços diferentes vira `moved`
    (instrução, linha, e em A e B: tick, endereço, símbolo + deslocamento, bytes). Até 64 candidatas por
    divergência e uma passada pelo diário para todas. TimeFlow: frase no cartão ("Por isso a mesma escrita foi
    para outro lugar: ... escreveu em balls+32 em A e em balls+90 em B") e botão "Escrita em B"; os botões do
    cartão quebram linha quando não cabem (eram 4 e o último saía do cartão).
- Verificado:
  - **Critério (caso 1)**: o jogo gravado confirma o defeito pela memória do processo (1ª partida: bola com
    velocidade 300; depois de perder e reiniciar: velocidade 0, a bola não sai do lugar; a velocidade foi para a
    bola 1). No `.tflow` (aberto sem o projeto), A × B alinhado por `GameStart` (2 entradas): primeira divergência
    `ball_counter@game` em `SetupBalls`, `cmp [ball_counter], eax` (game.asm:109 da cópia), A = 0, B = 1, usos
    índice + condição de laço, A nunca escrito, B herdado de `inc dword [ball_counter]` do `GameLoop`
    (game.asm:291 da cópia = 292 do original) 820 mil instruções antes de B; escrita desviada em game.asm:116
    `movss [r9 + rax + BallDefinition.speed], xmm0`: `balls+32` (bola 0) em A e `balls+90` (bola 1, 58 bytes
    depois) em B, ambas 300.0. Conferido com `flow_writes`: em A as velocidades vão para +32 e +90, em B só +90.
    Teste `tests/test_timeflow_bricksmash.py` (opt-in `ASMDBG_TEST_BRICKSMASH=1`: copia o Brick Smash vivo,
    retira a linha, compila com marcador relativo, grava, oráculo pela memória, núcleo e janela pelo harness
    "TimeFlowRealCase"; confere que o original segue limpo): 2 passed em 4 min 52 s. Janela real (form na tela +
    PrintWindow + vision_analyze): cartão com valores, frase da escrita desviada e botões sem cortar.
  - Sugestão automática do A × B nesta gravação = `MainMenu` (empate de funções com 2 entradas; o trecho passa de
    500 mil blocos e não chega em `SetupBalls`); `GameStart`/`LoadLevel` estão na lista "alinhado: ▾" (as 20
    primeiras). Comparação de 7,6 M × 2 M instruções: 1,2 s (release).
  - Testes novos: `test_core_timeflow_x64.py` (marcador relativo, arquivo inexistente, linha sem código: 3 RED
    antes da correção), `test_core_timeflow_compare_x64.py::test_facts_without_asmdbg_toml` (RED antes),
    `core/tests/test_timeflow_compare.c` (escrita desviada num registro feito à mão; falha com
    `find_moved_writes` desligado). ctest debug 43/43 (-Werror), release compila; pytest timeflow (7 arquivos) +
    test_core_server sem `test_gdb_session`: 36 passed; test_timeflow_ui sem o live: 3 passed (filtro "TimeFlow"
    agora "11 ok"). Brick Smash: `git status` limpo; nenhum BrickSmash.exe/asmdbg.exe deixado rodando.
- **Caso 2 (investigação, não critério)**: no A × B do caso 1 o TimeFlow apontou também `destroyed_bricks` em
  `GameLoop` (`cmp [destroyed_bricks], eax`, game.asm:263 da cópia = 264 do original), A = 0, B = 3, condição, B herdado de
  `mov [destroyed_bricks], eax` (ball.asm:972) da partida perdida. No código (original): o contador só é zerado em
  `PrepareLevel` (game.asm:326, caminho de passar de fase); o caminho da derrota (`GameLose` → menu → `GameStart` →
  `LoadLevel`) não zera, e a vitória é `destroyed_bricks == level_brick_count`. Gravação de confirmação na cópia
  com a linha do caso 1 de volta (= original), raquete por WriteProcessMemory: 1ª partida quebra 5 tijolos e
  perde; a 2ª começa com os 30 tijolos (`bricks_hits` 5..1) e `destroyed_bricks` = 5; a vitória vem com
  `destroyed_bricks` = 30 e 5 tijolos ainda com vida (`bricks_hits` = 5, 5, 5, 4, 5). Sintoma: depois de perder com
  tijolos quebrados, a fase seguinte termina antes, com tijolos de pé — depende de uma ação anterior, nem sempre.
  Correção sugerida ao usuário (ele aplica): zerar `destroyed_bricks` também no início da partida (ex.: em
  `GameStart`/`LoadLevel`, junto com o que `PrepareLevel` já zera). Se o "erro aleatório" que ele vê for outro,
  ainda não foi achado.
- Pendências:
  - `flow_x64_stop` num programa sem marcador de frame (ou que não chega a ele) mata o processo sem ler o anel: a
    gravação se perde (o ponteiro do registro fica num slot TLS do programa). Opções: ler o slot 60 da thread
    principal suspensa (TEB) antes de matar, ou o runtime publicar a posição no cabeçalho a cada pedaço. Decidir
    na FX4.
  - Ritmo do anel medido no Brick Smash jogando (autoplay): ~1,9 MB/s de blocos + diário, contra 0,82 MB/s da
    MEDICAO2 (usado na estimativa das opções do Gravar e na divisão anel/tela): 1 GB com tela a 30/s guardou
    ~3,8 min e a 1ª partida saiu do anel. Rever a estimativa (medir com mais cenas) antes de mostrar números.
  - A sugestão de alinhamento (menos entradas, ≥ 2, a primeira) escolhe mal num jogo real (`MainMenu`); pensar em
    critério melhor (ex.: preferir a candidata cuja comparação tem divergência, ou a que leva a menos blocos).
  - Herdadas: `test_timeflow_x64_screen_data_and_live` (falha desde a FX3b, lado C#); `build-timeflow` antigo não
    refaz o link quando o runtime muda.
- Próximo passo: o usuário revisa e aprova a FX3c2; depois a FX4 (sessão nova).

### Sessão FX4a — 2026-12-22 (documento 2.02)

- O usuário aprovou a FX3c2 e dividiu a FX4 em FX4a (projetos C), FX4b (escritas externas + pendências da FX3c2)
  e FX4c (instalador, associação `.tflow`, release).
- Feito: **TimeFlow grava unidades C** (projetos C + asm e só C), com A × B e divergência nelas.
  - Medição curta antes (`docs/timeflow/MEDICAO4.md`): `gcc -S -masm=intel -g` sai em sintaxe GNU as com `.loc`
    por linha; decidido instrumentar esse texto no lugar (unwind `.seh_*`, DWARF e COMDAT `.refptr` intactos) em
    vez de traduzir o arquivo para NASM. O id do bloco vai como `.byte 0xC7, 0x00` + `.rva` (o `OFFSET x@IMGREL`
    do GNU as vira um símbolo inexistente, conferido no objdump). `-fsanitize=thread`/`trace-pc` descartados (sem
    valor novo, sem mapa por instrução).
  - `core/timeflow/x64_emit.{h,c}` (novo): o que os dois instrumentadores partilham — classificação das
    instruções, código dos registros (bloco, escrita, preenchimento, marcador) e o `.tfmap`, em sintaxe NASM ou GAS.
    `x64_instrument.c` passou a usá-lo (saída NASM idêntica: `test_timeflow_x64` sem mudança).
  - `core/timeflow/gas_text.{h,c}` (novo): linhas do gcc (rótulo, diretiva, instrução, comentário) e cada instrução
    reescrita em NASM (`DWORD PTR -4[rbp]` → `dword [rbp-4]`, `"x"[rip+8]` → `[rel x+8]`, `.L3` → `..@L3`,
    `rep stosq ... es:[rdi], rax` → `rep stosq`, `st(1)`, `OFFSET`, `movabs`, nome reservado com `$`).
  - `core/timeflow/gas_instrument.{h,c}` (novo): instrumenta o texto do gcc (blocos em função, `.L<número>`, depois
    de desvio/chamada; rótulos `.LBB`/`.LFB`/`.LVL` só de depuração não abrem bloco), lê `.file`/`.loc` para a linha
    de cada instrução, deixa o asm em linha (`/APP`…`/NO_APP`) como está, e escreve a unidade em NASM para a
    análise (mesmas instruções na mesma ordem sob `%line` da linha do C, rótulos, dados com tamanho, `.lcomm`).
  - `asmdbg tf-gcc` (`toolchain/timeflow_build.c`, `cli.c`, `main.c`) e `-DCMAKE_C_COMPILE_OBJECT=... tf-gcc ...` no
    configure do `build-timeflow`: `gcc -S` com as opções da regra (o `.d` continua saindo) → `OBJ.tf.gcc.s`,
    instrumentado → `OBJ.tf.s` (montado em `OBJ`) e `OBJ.tf.nasm` (análise). Unidade que não dá para gravar (asm em
    linha AT&T sem `-masm=intel` do projeto, `-flto`, texto recusado pelo montador) compila como a regra pedia,
    com aviso "compilado sem gravacao do TimeFlow (motivo)", e apaga os textos de uma gravação anterior.
  - Fatos (`server/timeflow_x64_facts.c`): os `*.tf.nasm` do `build-timeflow` entram no mesmo programa das unidades
    NASM do projeto (valores seguidos entre C e asm); nomes `@unidade` de uma unidade C saem do arquivo C.
  - `analysis/facts.c` (corrigido, vale também para asm): `lea` não é mais uso de índice/endereço (só calcula; o
    resultado carrega os registros — o `lea edx, [rax+1]` do gcc para `x + 1` dava um falso "endereço"); `[rdx + rax]`
    com `rax` = `lea` de uma tabela conta como índice (como `[tabela + rdx]`); `x++` em três instruções (carga, soma,
    gravação de volta) marca a carga como parte de uma atualização (leitura + escrita, como `inc [x]`), a não ser que
    o valor carregado seja usado como endereço ou condição antes. Sem isso o laço `round_number` do exemplo virava
    uma segunda divergência. `div`/`idiv`/`mul`/`imul` com memória deixaram de ser "invisíveis" (só leem).
  - `examples/restartdemoc` (C + NASM, console): o padrão do contador do `restartdemo64` em C (`main.c`), com o
    placar em `hud.asm` e um `ball_counter` estático em cada unidade.
  - AsmdbgUI: "Linha do cursor" nas opções do Gravar aceita também linha de `.c` (antes só `.asm`).
- Verificado:
  - Critério (`tests/test_core_timeflow_c.py`, oráculo = saída do programa: rodada 1 `ball_counter = 0`, x = 56;
    rodada 2 `= 1`, x = 20): gravado pelo `serve`, A × B sugerido por `setup_round` (2 entradas) aponta **só**
    `ball_counter@main` em `setup_balls`, main.c:36 `while (ball_counter < total_balls) {`, A = 0 e B = 1, usos
    índice + condição, última escrita em A = main.c:66 `ball_counter = 0;`, em B = main.c:53 (o `for` do
    `play_round`) antes do início de B; trecho que só A executou = main.c:37 com `ball_speed = 3`. Salvo, movido,
    projeto apagado: mesmas respostas, fontes `main.c` e `hud.asm` no arquivo. Fatos de `ball_counter@main` só em
    main.c e de `ball_counter@hud` só em hud.asm; `unseen` 0.
  - Memória: programa C com campos, bit-fields, float/double, 64 bits, cópia de struct, ponteiro e heap, marcador de
    frame numa linha do C, anel de 1 MB dando a volta: em 4 pausas a memória reconstruída = a do processo em todas as
    variáveis do programa. Marcador de frame numa linha do C: 24 frames contados (12 × 2 rodadas). Unidade com asm em
    linha AT&T: build passa com o aviso e o programa roda.
  - Cobertura (MEDICAO4): 40 arquivos .c do próprio núcleo, -O0 e -O2, 80/80 montados instrumentados; 143.222
    instruções, 3.848 escritas, 27 invisíveis (`xchg`, `rep movsd`, `lock`).
  - Janela real (TimeFlow.exe + PrintWindow + vision_analyze) com a gravação C em A × B: cartão com
    `ball_counter@main` 0 × 1 em main.c:36, código `main.c` da cópia gravada, painel de dados com as escritas do C.
  - ctest debug 44/44 (-Werror, `timeflow_gas` novo); release compila; AsmdbgUI Release compila. pytest timeflow (8
    arquivos, com o novo) 33 passed; test_core_server sem `test_gdb_session` 8 passed; test_timeflow_ui sem o live 3
    passed.
- Pendências:
  - Custo num laço C apertado sem teto de frames: ~8–14 ns por registro (MEDICAO4), acima dos ~2 ns da MEDICAO3; é
    do gravador (o mesmo código do NASM), não investigado. Num programa com teto de frames não aparece.
  - Limites: cópias de struct grandes que o gcc faz com `rep movsd` ficam invisíveis (como no NASM); a sugestão
    automática de marcador de frame continua só para asm (em C, escolher a linha pelo cursor); unidade só com asm em
    linha AT&T fica sem gravação; um projeto só C sem asmdbg.toml que a detecção não reconheça fica sem fatos.
    `static inline` de um .h incluído por várias unidades: lugar compartilhado, sem fatos.
  - O Gravar (F6) do AsmdbgUI num projeto C não foi dirigido nesta sessão (o caminho é o mesmo `timeflow build`).
  - Herdadas: `test_timeflow_x64_screen_data_and_live` (lado C#); `build-timeflow` antigo não refaz o link quando o
    runtime muda; as pendências da FX3c2 estão na FX4b.
- Próximo passo: o usuário revisa e aprova a FX4a; depois a FX4b (sessão nova).

### Sessão FX4b1 — 2026-12-22 (documento 2.03)

- O usuário aprovou a FX4a (commit `FX4a` feito no início desta sessão, a pedido dele) e dividiu a FX4b em FX4b1
  (as quatro pendências da FX3c2) e FX4b2 (escritas externas).
- Feito:
  - **Parar sem marcador** (`server/timeflow_x64.c`, `base/remote_thread.{h,c}` novo): `flow_x64_stop` lê no
    marcador se o programa chegar lá em 1 s; senão (sem marcador, ou laço que não volta a ele) suspende a thread
    principal, pega o TEB por `NtQueryInformationThread`, lê o ponteiro de registro do slot TLS 60 por
    `ReadProcessMemory` e só então encerra o programa — a gravação vai até o último registro completo, em vez de se
    perder. O runtime marca `switching` no cabeçalho (campo novo no lugar de `unused`, `x64_layout.h`) enquanto troca
    de pedaço; o núcleo só aceita o ponteiro com `switching = 0` e dentro do pedaço atual, senão solta a thread 1 ms e
    tenta de novo (até 200 vezes). Textos da UI ("a gravação abre ao Parar ou quando o programa termina").
  - **Relink do runtime** (`toolchain/timeflow_build.c`): `tf_runtime.o` só é recompilado quando o fonte/cabeçalho
    embutidos mudam (antes: a cada build); quando muda, os `.exe` do `build-timeflow` são apagados para o link ser
    refeito (o objeto entra pelas opções do linker, que o Ninja não acompanha). Mesmo runtime: programa intacto.
  - **MB/s medidos por projeto** (`server/timeflow_rates.c` novo, `flow_x64_rates {root?}`): cada gravação mede
    blocos + diário e as capturas (bytes comprimidos, também as descartadas pelo orçamento) sobre os segundos em que
    o programa rodou gravando (pausas descontadas), na pausa ou no Parar, a partir de 2 s; grava em
    `ROOT/build-timeflow/timeflow-rates.json`. `flow_x64_start` divide o anel pelas taxas do projeto e devolve
    `rates` e `thread`. Padrão sem medição: 1,9 MB/s (o jogo sendo jogado, FX3c2), tela 1,08/2,16 (MEDICAO2).
    AsmdbgUI: `TimeFlowRates` + `Estimate(ring, screen, rates)`; o texto diz se é "medido na última gravação deste
    projeto" ou "estimado de um jogo SDL a 144 fps; a primeira gravação deste projeto mede o dele".
  - **Sugestão do alinhamento** (`server/timeflow_compare.c`, `flow_suggest_align {limit?}`): entre as candidatas do
    `flow_segments` (menos entradas primeiro), compara o começo (300 mil ticks) das duas primeiras entradas e escolhe
    a primeira com divergência que **desviou uma escrita** (`moved`); candidatas cujas entradas caem no mesmo momento
    de outra já testada (< 2.000 ticks: a função e o que ela chama logo) são puladas; no máximo 6 comparações; sem
    nenhuma, a de menos entradas (`reason` "entries"). TimeFlow: "Comparar" sem função escolhida pergunta isso uma vez
    por gravação ("procurando a função para alinhar A × B…"); erro do núcleo = fica a sugestão antiga.
  - **C de biblioteca fora da gravação** (achado ao rodar o caso 1 do Brick Smash: a FX4a quebrou o build dele — o
    SDL compilado do fonte em `external/` passou a ser instrumentado e a DLL não linka sem `__tf_frame`):
    `asmdbg timeflow build` escreve a lista das unidades C do projeto (`timeflow_project_c_units`: o projeto como o
    asmdbg o lê, asmdbg.toml ou detecção, que já deixa `external/` de fora) em
    `build-timeflow/timeflow-runtime/c-units-<hash>.txt` e passa `--units=` ao `tf-gcc`; C fora da lista compila como
    a regra pedia, sem aviso. O nome muda com o conteúdo, então mudar a lista refaz a regra.
  - Corrigida corrida antiga no `flow_x64_resume`: ele agora espera o programa sair do marcador (até 2 s); uma pausa
    pedida logo depois via `paused` ainda 1 e devolvia o mesmo frame (`test_frame_marker_on_a_c_line` falhava ~1 em
    10; 40 repetições limpas depois).
- Verificado:
  - `tests/test_core_timeflow_stop.py` (novo): timeflow64 sem marcador num laço sem fim, parado de fora — memória
    real lida com a thread suspensa = reconstruída pela gravação em todas as variáveis do projeto (no máximo a escrita
    da instrução onde a thread parou); taxas gravadas e devolvidas por `flow_x64_rates`/`flow_x64_start`; relink só
    quando o runtime muda. 5 repetições verdes.
  - `tests/test_core_timeflow_align.py` (novo): programa com menu (temporizador diferente a cada passagem, espera mais
    longa que o trecho comparado) e início de jogo que herda `ball_counter`: `flow_segments` sugere `show_menu`,
    `flow_suggest_align` escolhe `game_start` ("moved"), conferidas `show_menu` (sem desvio) e `game_start`.
  - `test_core_timeflow_c.py`: novo `test_c_library_built_from_source_is_not_recorded` (DLL de `external/` no mesmo
    CMake): build sem aviso, DLL sem `.tf.s`, `main.c` gravado, programa roda; sem a lista o mesmo teste falha com
    `undefined reference to __tf_frame` (conferido).
  - Brick Smash caso 1 (`tests/test_timeflow_bricksmash.py`, cópia; o original intacto): passou de novo com a lista
    de unidades; `flow_suggest_align` = GameStart ("moved", MainMenu conferida sem desvio, 1,7 s na gravação de 112 MB
    da FX3c2); taxas medidas no jogo automatizado: anel 0,80 MB/s, tela a 30/s 0,22 MB/s em 23,9 s.
  - ctest debug 44/44 (-Werror); release compila; AsmdbgUI e TimeFlow Release compilam; harness C# 95 ok
    (`TimeFlowX64Options` com as estimativas novas). pytest timeflow (todos os arquivos `test_core_timeflow*`,
    `test_core_tflow`) verdes; test_core_server sem `test_gdb_session` verde; test_timeflow_ui sem o live 3 passed.
- Pendências / observações:
  - Achado de desempenho (de antes, FX3a): num programa que escreve muito (timeflow64, ~440 MB/s de registros) o
    programa passa 66–78% do tempo trocando de pedaço (`ticks_in` + `apply_to_base` varrem o pedaço inteiro); num
    jogo (~0,8 MB/s) é desprezível. Não mexido; candidato a fase própria se aparecer num caso real.
  - A janela do TimeFlow com a sugestão nova não foi conferida por captura (coberta pelo test_timeflow_ui do A × B).
  - Herdadas: `test_timeflow_x64_screen_data_and_live` (lado C#, FX4c); Gravar (F6) do AsmdbgUI num projeto C não
    dirigido.
- Próximo passo: o usuário revisa e aprova a FX4b1; depois a FX4b2 (sessão nova).

### Sessão FX4b2 — 2026-12-23 (documento 2.04)

- O usuário aprovou e commitou a FX4b1 (`fx4b1`). Critério desta fase (não estava escrito; proposto na abertura):
  num exemplo x86-64 em que DLLs escrevem em globais do projeto, o valor no ponto pausado bate com a memória real
  e o possível escritor aponta a linha da chamada e a DLL; o mesmo depois de salvar e reabrir sem o projeto.
- Feito:
  - **Comparação na pausa** (`server/timeflow_outside.c` novo, chamado por `read_recording` do
    `server/timeflow_x64.c` quando o programa espera no marcador): lê a memória gravável do executável por
    `ReadProcessMemory` (`remote_memory_read`, em `base/remote_thread`), reconstrói a do tick da pausa e agrupa os
    bytes diferentes por símbolo (um grupo por variável, no máximo 4096 bytes). Cada grupo vira uma escrita de origem
    nova `TF_ORIGIN_OUTSIDE` ("outside") no tick da pausa (`at` = 0) e um `TfOutside` na info com `since` = depois
    da última escrita registrada desses bytes, da pausa anterior (onde foram comparados) e do começo do anel
    (`since_start` quando o anel já não guarda o começo). As variáveis do próprio gravador ficam de fora (endereço e
    tamanho novos no cabeçalho: `own_address`/`own_size`, no lugar de 2 dos `reserved`).
  - O anel é relido a cada pausa: o servidor guarda as diferenças e o leitor as recoloca no diário onde o tick cai
    (`tfx_ring_read_with`, `timeflow/x64_ring`); quando a base do anel passa de uma delas, os bytes vão para a base
    a cada leitura (o runtime nunca os tem), tirados da gravação anterior no tick da base nova
    (`timeflow_outside_rebase`, `Server.flow_x64_patched`). Se o anel inteiro passou entre duas pausas, perde-se
    (e a próxima pausa acha a diferença de novo, com `since_start`).
  - **Possível escritor**: `TfHiddenWriter` na info (pedaço novo HIDW; OUTS para as diferenças; sem mudar a versão
    do formato) = chamadas para fora do projeto que recebem o endereço de uma variável (fato estático novo
    `TF_FACT_PASSED`, "passed" no `flow_facts`) e instruções que o diário não vê (`TFX_INSTRUCTION_UNSEEN`). A DLL
    vem da tabela de importação do PE (`TfxMap.imports`, `tfx_map_import_library`). `flow_last_write` ganhou
    `outside {written, since, tick, since_start, writers}`: quando o valor veio de fora, ou quando o tick está dentro
    do intervalo (o valor mostrado pode ser o antigo); `writers` = os que rodaram no intervalo, primeiro os ligados à
    variável, depois os de endereço calculado, com execuções e último tick. Comando novo `flow_outside`.
  - `analysis/facts.c`: endereço de variável seguido em registradores (`lea`, `mov r, x`, cópia, ± constante) e em
    posições da pilha (`[rbp-8]`: o C sem otimização guarda o argumento ali); chamada para fora (nome externo,
    `[__imp_x]`, ou `jmp` = chamada de cauda) com ele em rcx/rdx/r8/r9/rdi/rsi = PASSED; função do projeto que
    repassa o endereço que recebeu leva o PASSED para quem a chama, com a cadeia como nome
    ("SDL_PollEvent_sysv → SDL_PollEvent"; até 4 passadas para wrappers de wrappers).
  - TimeFlow: variável com escrita de fora em laranja com ⚠ no Estado; valor em laranja quando o cursor está no
    intervalo; cartão ÚLTIMA ESCRITA com "escrita fora do código do projeto", o intervalo, até 3 possíveis
    escritores (linha · texto (DLL) e o porquê) e o aviso do design ("o valor só é exato no ponto pausado ao vivo");
    o cartão agora quebra linhas longas. Painel de dados: escrita de fora com ⚠.
  - Exemplo `examples/outside64` (NASM, console): `GetSystemTimeAsFileTime(&filetime)`, `QueryPerformanceCounter`
    através de `read_counter` (função do projeto que repassa o endereço vindo de rbx), `sprintf(text, ...)` a cada 8
    frames, `rep movsb` em `copy`.
- Verificado:
  - Critério (`tests/test_core_timeflow_outside.py`, novo): em 3 pausas a memória reconstruída = a real (oráculo
    ReadProcessMemory) em tudo, menos as variáveis do gravador; `flow_outside` lista filetime, perf, text, copy (não
    counter) com `since` = pausa anterior + 1; escritor de filetime = main.asm `call GetSystemTimeAsFileTime`
    (KERNEL32.dll), de perf = `call read_counter` ("read_counter → QueryPerformanceCounter", KERNEL32.dll), de text =
    `call sprintf` (estática da CRT, sem DLL), de copy = `rep movsb` (endereço calculado); no intervalo o valor vem
    marcado; salvo, movido, `build-timeflow` apagado: `flow_outside` e `flow_last_write` iguais. Segundo teste: anel
    de 1 MB dando a volta várias vezes (pausas calibradas pela taxa medida) — o que a CRT escreveu antes do `main` só
    aparece na 1ª pausa (vai para a base), memória = real em todas. Esse teste achou o erro da primeira versão
    (a base perdia a correção na 2ª volta).
  - Brick Smash (cópia, `build-timeflow` do teste opt-in): `event` escrito fora do diário e o escritor =
    window.asm:306 `call SDL_PollEvent`, "SDL_PollEvent_sysv → SDL_PollEvent", SDL3.dll, 185 execuções no
    intervalo — como no design. O teste opt-in (`ASMDBG_TEST_BRICKSMASH=1`) ganhou essa verificação e passou inteiro
    (2 passed, 4 min 53 s; 570 execuções no intervalo; caso 1 e alinhamento como na FX4b1).
  - Janela real (TimeFlow.exe + PrintWindow + vision_analyze) com a gravação do exemplo: ⚠ em filetime/perf/text,
    cartão com o intervalo, os dois escritores e o aviso, sem texto cortado. Harness C# `TimeFlowOutside` (novo):
    ⚠ no Estado, cartão no ponto pausado e no intervalo; harness completo 96 ok.
  - ctest debug 44/44 (-Werror; `test_tflow` com OUTS/HIDW); release compila; TimeFlow/AsmdbgUI Release compilam;
    pytest timeflow (11 arquivos) verdes; test_timeflow_ui sem o live 5 passed.
  - Testes antigos ajustados ao comportamento novo: `test_pauses_rebuild_the_memory` (a outra thread agora aparece
    como escrita de fora em `flow_outside`, em vez de diferença na memória) e `test_console_program_shows_data`
    (escritas de origem "outside" perto da pausa não têm linha).
- Pendências / observações:
  - Só nas pausas no marcador: o Parar que suspende a thread (sem marcador) não compara (a thread pode estar entre a
    escrita e o registro dela), e um programa que terminou não tem mais memória para ler.
  - Escritor é "possível": argumentos na pilha (5º em diante) não são seguidos; rdi/rsi contam como argumento de
    nome externo (wrapper SysV), então um ponteiro preservado num deles numa chamada Win64 pode aparecer como
    candidato a mais; uma função que guarda o endereço e o usa noutra chamada depois não é seguida.
  - O Estado padrão mostra as variáveis com fatos; uma escrita só de fora sem fato (ex.: `copy`, só `rep movsb`) não
    entra sozinha ("+ fixar").
  - `test_core_timeflow_screen` (faster/slower than the rate) falhou nesta máquina numa rodada também no HEAD
    (worktree da FX4b1), e passou na seguinte: ambiente (captura da janela). Os testes A × B do test_timeflow_ui
    travaram uma vez rodando logo depois da suíte inteira e passaram sozinhos (já anotado antes).
  - Herdadas: `test_timeflow_x64_screen_data_and_live` (lado C#, FX4c); Gravar (F6) do AsmdbgUI num projeto C.
- Próximo passo: o usuário revisa e aprova a FX4b2; depois a FX4c (sessão nova).

### Sessão FX4c — 2026-12-23 (documento 2.05) — release 0.7.0

- O usuário aprovou e commitou a FX4b2 (`FX4b2`). Critério desta fase (linha da tabela): o instalador leva o
  `TimeFlow.exe`, associa os `.tflow` a ele, release nova, e a falha antiga do teste ao vivo do C# resolvida.
- Feito:
  - **Falha antiga do teste ao vivo** (`test_timeflow_x64_screen_data_and_live`, desde a FX3b): a causa estava no
    harness, não no TimeFlow. Fora de um `Application.Run`, cada `Application.DoEvents` abre e fecha o seu próprio
    laço de mensagens e, ao fechar o último, o WinForms troca o `WindowsFormsSynchronizationContext` por um
    `SynchronizationContext` simples (`WindowsFormsSynchronizationContext.Uninstall`). Medido com sondas: o contexto
    instalado à mão pelo teste já era o simples logo depois do primeiro `DoEvents`; daí em diante as continuações dos
    `await` iam para o pool de threads (a revisão inteira da pausa rodou fora da thread da janela) e o relógio ao vivo,
    religado depois do `await flow_x64_resume`, nascia num thread sem mensagens e nunca tocava (segundos parados). No
    TimeFlow.exe o `Application.Run` mantém o laço aberto, então o defeito não existe lá. A mesma causa explica os
    travamentos intermitentes do harness (A × B x86-64, `MoveTo` do `TestTimeFlowX64Recording`): uma pilha tirada com
    `dotnet-stack` num travamento mostrou a thread principal parada em `SetWindowPos` (`LeaveCompare` →
    `SetVisibleCore`) esperando um controle cujo handle nasceu num thread do pool, que não processa mensagens.
    Correção: o harness inteiro roda dentro de um `Application.Run` (`InMessageLoop` em
    `ui/AsmdbgUI.Tests/Program.cs`); o teste ao vivo confere que o contexto do WinForms está lá. Medido: A × B x86-64
    sozinho 5/5 em 3,8 s (antes ~30 s quando passava, e travava em ~1 de 3); `test_timeflow_ui.py` 52 s (antes 10 min
    com 2 falhas).
  - **Instalador com o TimeFlow**: `tools/build_dist.py` publica `AsmdbgUI` e `TimeFlow` (`UI_PROJECTS`) na mesma
    pasta (mesmo runtime self-contained, o mesmo `AsmdbgUI.dll`); falha se um `.exe` não sair. O `TimeFlow.exe`
    instalado acha o `asmdbg.exe` ao lado dele; o asmdbg acha o `TimeFlow.exe` ao lado do `AsmdbgUI.exe` (já era
    assim, `FindTimeFlow`).
  - **Associação `.tflow`** (`ui/AsmdbgSetup/Installer.cs` `RegisterTflow`, por usuário em HKCU\Software\Classes):
    `.tflow` → `asmdbg.tflow` (+ `OpenWithProgids`), ProgId "Gravação do TimeFlow", ícone do `AsmdbgUI.exe` (o
    TimeFlow.exe continua sem ícone próprio por causa do Malwarebytes, diário da FX1c), `shell\open\command` =
    `"<pasta>\TimeFlow.exe" "%1"`, e `SHChangeNotify(SHCNE_ASSOCCHANGED)`. O desinstalador (`core/uninstall.c`)
    apaga o ProgId só quando o comando abre o `TimeFlow.exe` da pasta que está sendo desinstalada, e o `.tflow` só
    quando ainda aponta para o nosso ProgId; avisa o Explorer (`registry_notify_associations` em `base/registry`,
    shell32). A raiz das classes vem de `ASMDBG_REGISTRY_CLASSES` nos testes (como LOCALAPPDATA/APPDATA/TEMP).
    A confirmação do desinstalador menciona a abertura dos `.tflow`.
  - **Topo do TimeFlow sem sobreposição** (achado ao conferir a janela instalada a 1600 px: os controles de
    reprodução cobriam o começo de "bloco … · instr. …"; já era assim antes): `TopStrip` (`ui/TimeFlow/Views.Top.cs`)
    agora encolhe um passo de cada vez até caber — botões de arquivo só com ícone e tecla, cartões A/B com reticências,
    pílula sem o subtítulo, transporte só com ícones, botões sem a tecla — decidindo pelas larguras medidas (não oscila).
  - Release **0.7.0** (pyproject, `asmdbg/__init__`, `core/CMakeLists.txt`, hello do test_core_base, csproj da UI,
    do TimeFlow e do instalador, `Installer.Version`, GUIA). `docs/GUIA.md`: instalação cita o TimeFlow e a
    associação; seção nova "TimeFlow (gravar e rever a execução)".
- Verificado:
  - Teste ao vivo: antes da correção falhava igual ao diário da FX3b ("continuou", s = 0,16); depois, harness
    `TimeFlowX64` 3 ok; `test_timeflow_ui.py` inteiro 5 passed (duas rodadas, a segunda com `test_ui_editor`: 6 passed).
  - Associação: harness `TestSetupTflowAssociation` (chave de teste no HKCU, nunca a raiz real) confere os valores
    gravados pelo `RegisterTflow`; `tests/test_core_uninstall.py` novo: o desinstalador apaga a associação gravada
    pelo próprio `RegisterTflow` (pelo harness) quando aponta para a pasta dele, deixa a de outra instalação e deixa
    o `.tflow` que o usuário apontou para outro programa (5 passed). No pacote montado: cópia de `build/dist/app`
    numa pasta de rascunho, associação gravada numa chave de teste, `uninstall.exe /S` com LOCALAPPDATA/APPDATA/TEMP e
    `ASMDBG_REGISTRY_CLASSES` de rascunho: pasta e chaves removidas. A raiz real (`Software\Classes\.tflow`) segue sem
    nada nesta máquina.
  - `dist/asmdbg-setup-0.7.0.exe` (100 MB) montado; no pacote: `TimeFlow.exe/.dll/.deps.json/.runtimeconfig.json`
    ao lado do `AsmdbgUI.exe`, `asmdbg --version` = 0.7.0. Cópia do pacote numa pasta com espaço, `TimeFlow.exe
    janela.tflow` sem `ASMDBG_CORE` (como o duplo clique): abriu a gravação com o `asmdbg.exe` da própria pasta
    (título e janela conferidos por PrintWindow + vision_analyze). O instalador não foi executado nesta máquina (o
    asmdbg está instalado: a entrada em Aplicativos passaria a apontar para a cópia).
  - Topo da janela conferido por captura a 1920/1600/1280/1100 px, gravação simples e A × B: nada se sobrepõe.
  - ctest debug 44/44 (-Werror), release compila; harness C# completo 97 ok; pytest test_dist, test_core_base,
    test_core_server (sem `test_gdb_session`): 87 passed, 1 skipped.
  - **Gravar (F6) num projeto C** (pendência herdada da FX4b1): AsmdbgUI Release com `ASMDBG_UI_SETTINGS` de
    rascunho (opções do Gravar já escolhidas: marcador `src/main.c:56` `hud_update();`, sem tela, anel 64 MB), cópia de
    `examples/restartdemoc`, F6 por PostMessage: `build-timeflow/restartdemoc.exe` compilado, TimeFlow aberto com
    `--live ... --ring 64 --screen 0`, o programa terminou e a revisão abriu ("o programa terminou": 24 frames, 1.398
    instruções, fonte `main.c` gravado, `ball_counter@main` no Estado, painel de dados do console). Observação: o chip
    do marcador mostra só o endereço (`frame = 0x7FF6…`) num marcador em C; no NASM mostra o rótulo e a linha.
- Pendências:
  - O usuário instala o 0.7.0 (fechar o asmdbg antes; o instalador apaga os arquivos antigos) e confere o duplo
    clique num `.tflow`. `dist/asmdbg-setup-0.6.0.exe` pode ser apagado.
  - Marcador de frame em linha C: o chip da linha do tempo mostra o endereço em vez de `main.c:56` (cosmético).
  - O Windows pode manter uma escolha do usuário para `.tflow` (UserChoice) por cima da associação; não há como o
    instalador por usuário mudar isso, e não foi preciso aqui.
  - Herdadas ainda abertas: desempenho da troca de pedaço num programa que escreve muito (FX4b1); pausas sem marcador
    não comparam a memória (FX4b2).
- Próximo passo: o usuário revisa e aprova a FX4c; depois a conversa sobre a FX5.

### Conversa sobre a FX5 — 2026-12-23 (documento 2.06), só análise, sem código

- O usuário aprovou e commitou a FX4c (`FX4c`) e perguntou o que seria a FX5 e se ela vale a pena diante do que o
  TimeFlow já entrega.
- Avaliação apresentada: o A × B já resolve o caso 1 com valores reais (o critério antigo da FX5 para cenários); a
  simulação abstrata é a parte mais cara e a mais imprecisa justamente em jogos (entrada, tempo, SDL/Windows
  viram "desconhecido"); o "e se" a partir de um ponto gravado é respondido mudando a linha e gravando de novo.
  Só a regra preditiva tem valor próprio (avisa sem gravar) e cabe no catálogo estático.
- Decisões do usuário: a FX5 fica **só com a regra preditiva**; a decisão de 2026-12-16 pode ser revista quando
  ferir práticas de código, porque o propósito dela era evitar falsos positivos e o produto será comercial
  (registrado em "Revista em 2026-12-23" junto da decisão original).
- Proposta de divisão (aguardando aprovação): FX5a medição (`docs/timeflow/MEDICAO5.md`), FX5b a regra. Detalhes
  em "FX — TimeFlow", item FX5. Investigar o caso 2 do Brick Smash com o TimeFlow atual continua sugerido (pode
  revelar outro padrão para a regra), sem ser pré-requisito.
- Próximo passo: o usuário aprova (ou ajusta) a divisão; depois a FX5a (sessão nova).
- Na mesma conversa (documento 2.07): o usuário relatou dois defeitos e duas melhorias do TimeFlow, a fazer antes da
  FX5a — registrados como FX4d em "FX — TimeFlow" (relato, medição do núcleo e forma escolhida para o A × B).
  Respondido também: o TimeFlow é genérico (DOS pelo emulador; x86-64 NASM e C com CMake no Windows); o Brick
  Smash é só caso de validação.
- Próximo passo: FX4d (sessão nova); depois a FX5a.

### Sessão FX4d — 2026-12-23 (documento 2.08)

- Tabela: FX4b2 e FX4c marcadas como aprovadas (commits `FX4b2` e `FX4c`; a aprovação estava só no diário). O
  usuário pediu a FX4d inteira nesta sessão (a divisão em correções × redesenho foi oferecida e recusada).
- Feito:
  - `examples/restartlive64` (novo): o caso do ball_counter em `RODADAS` rodadas (padrão 3) com `Sleep(MS)` por
    frame (padrão 30), marcador `.frame`; serve para gravar ao vivo e ter três passagens por `setup_round`.
  - Núcleo: `tf_compare_build_with(..., max_runs)` e `TfSide.aligned_to` (tick depois do último pedaço lido);
    `flow_compare` devolve `aligned` e aceita `max_runs` (1 a 500 mil).
  - TimeFlow: A × B na gravação inteira (`CompareResult.AlignedToA/B`, `SideAt`; `InPass`; cursor sem trava no
    trecho; fluxo/telas/Estado/código alinhados só dentro da parte alinhada; posição "fora de A e B" ou "A depois
    da parte alinhada"; linha do tempo com as passagens e o resto do trecho cortado listrado; aviso do corte no
    Estado reescrito). Última escrita em B antes do trecho B: o cursor vai lá sem sair do A × B.
  - Saída: `_wholeBtn` "✕ Gravação completa" (Esc, `KeepLabel`), item no menu dos cartões (`StretchMenu`), C
    comparando sai; mensagem "gravação completa · N instruções · C volta à mesma comparação A × B".
  - Modo Gravação sem a letra A (cartão, linha do tempo, coluna VALOR, última escrita, chip do código);
    `FlowRecording.SavedPath/WhereText` (título e cartão mostram o arquivo salvo).
  - FLUXO: `FlowLanes.HitAt`/`CompareLanes.HitAt` (nó de centro mais próximo) e âncora do nó clicado.
- Verificado:
  - ctest debug 44/44 (novo caso em `test_timeflow_compare.c`: trecho cortado alinhado até o fim do 1º pedaço);
    builds debug (-Werror) e release.
  - `tests/test_core_timeflow_passes.py` (novo, 2): `aligned` == trechos sem corte; com `max_runs=20` termina no
    fim do 20º pedaço de cada lado; `max_runs=0` recusado.
  - Harness `TestTimeFlowWholeRecording` (filtro "TimeFlowWhole", via
    `tests/test_timeflow_ui.py::test_timeflow_whole_recording_after_live`): o caminho do usuário ao vivo, clique
    real (WM_LBUTTONDOWN/UP) num nó do FLUXO — antes da correção o cursor ia ao nó anterior (681 → 680) —, A × B
    com 3 passagens, dentro/fora/depois do corte, Esc / menu do cartão / C, salvar e reabrir inteiro.
    `test_timeflow_ui.py` inteiro + compare/compare_x64/passes: 14 passed (filtro "TimeFlow" = 13 ok); os demais
    `tests/test_core_timeflow*.py`: 31 passed.
  - Capturas da janela (DrawToBitmap de cada etapa) conferidas: botão de saída escrito, passagens 1ª–3ª, B "—"
    fora, listrado depois do corte, modo Gravação sem resto do A × B.
- Pendências: o item 2 foi reproduzido pelo caminho descrito com um exemplo pequeno, não com o projeto dele; se
  ainda reabrir "num trecho" com o projeto real, falta o .tflow dele (ou o anel cheio: base > 0 mostra só os
  últimos instantes, como avisa o painel ao vivo). Mudança de UI = nova versão do instalador quando ele quiser
  usar (não feita nesta fase).
- Próximo passo: o usuário revisa e aprova a FX4d; depois a FX5a (sessão nova).

### FX4d — complemento (documento 2.09) — release 0.7.2

- O usuário montou e instalou o 0.7.1 (commit pendente dele) e mandou `Documents\BrickSmash.tflow` (30 s de
  jogo, "não está tudo aí"). Análise: a gravação estava inteira (ticks 0 a 27.261.752, nada descartado, base 0;
  o `.main_loop` de `window.asm:278` passa 4.975 vezes), mas o marcador de frame era `LoadLevel:`
  (`game.asm:132`), que roda 2 vezes: 2 frames e 3 capturas. O marcador veio da sugestão do asmdbg.
- Pedidos dele: (1) corrigir a sugestão; (2) trocar o marcador no TimeFlow atualizando o arquivo aberto;
  (3) remover os testes que vazaram para o `ui-settings.json` dele.
- Feito:
  1. `analysis/frame_marker.c`: (a) a chamada que mostra o frame vale também com sufixo de wrapper (`_x`/`@n`:
     o `%define SDL_RenderPresent SDL_RenderPresent_sysv` do Brick Smash escondia a chamada); (b) salto para o
     começo de outra função (`jmp LoadLevel` no fim do GameLoop) não é laço (`owners` do rótulo e do salto
     diferentes). Brick Smash agora sugere `window.asm:278` (`create_window.main_loop`, mostra
     `SDL_RenderPresent_sysv`). As opções do Gravar já salvas dele continuam em `game.asm:132`: trocar no ▾.
  2. Núcleo: `flow_set_frame {addr | file, line, save?}` (`timeflow_capture.c`): troca o marcador da própria
     gravação (recusa com o programa rodando); a 1ª passagem vira o frame 1 (voltar ao marcador gravado devolve
     a numeração dele); as capturas continuam numeradas pelo marcador com que foram tiradas
     (`TfInfo.capture_address/capture_first_frame`, gravados no fim do chunk `FRAM` — leitores antigos ignoram),
     então a tela de cada tick não muda; `save` regrava o arquivo aberto por um `.part` + `file_replace`.
     `timeflow_line_address`: linha de rótulo = a instrução abaixo (também no `flow_frames` por linha).
     TimeFlow: `FlowRecording.ChangeFrameMarker` (arquivo aberto → núcleo regrava; gravação ao vivo já salva →
     Salvar de novo no mesmo arquivo; sem arquivo → vale na gravação), usado pelo menu do chip (agora
     "⧗ marcador de frame: … · trocar ▾") e pelo botão direito no código; "nenhum" e programa rodando ficam só
     na janela, com aviso. GUIA: parágrafo do marcador na revisão.
  3. Causa do vazamento: `TestDosDebugTab` punha `ASMDBG_UI_SETTINGS = null` no fim, e os testes seguintes
     (`TestTimeFlowX64Options`) gravavam no arquivo real. Agora restaura o valor anterior, e o
     `Program.Main` do harness falha qualquer teste que deixe a variável fora do arquivo temporário. Entrada
     `...\Temp\asmdbg-tfopt-43364` removida do `ui-settings.json` dele (cópia em
     `%LOCALAPPDATA%\hermes\cache\scratch\fx4d\ui-settings.backup.json`).
- Verificado: ctest 44/44 (novo caso de `FRAM` com o marcador das capturas em `test_timeflow_screens.c`);
  `tests/test_core_timeflow_suggest.py` (novo, 2; os dois falham no código antigo); novo
  `test_changing_the_frame_marker_keeps_the_captures` (timeflowgui ao vivo: recusa rodando, troca, telas iguais
  por tick, salva, volta ao gravado com a numeração original, reabre); harness: `TestTimeFlowWholeRecording`
  estendido (troca no arquivo reaberto → 3 frames, aviso "salvo em", reabrir mostra o mesmo) e o harness inteiro
  98 ok sem tocar o `ui-settings.json` real; pytest TimeFlow (13 arquivos) 48 passed; base + server 87 passed
  (sem `test_gdb_session`, falha conhecida do Windhawk). Probe no `BrickSmash.tflow` (cópia): trocar para
  `window.asm:278` dá 4.975 frames, as mesmas 3 capturas por tick, e reabre assim.
- Próximo passo: o usuário instala o 0.7.2, revisa e commita; depois a FX5a.

### Conversa — 2026-12-23 (documento 2.10), sem código

- O usuário perguntou que marcador escolher e se dá para gravar sem marcador. Resposta: `window.asm:278`
  (`.main_loop`, o laço principal; ⧗ Sugerido no 0.7.2 ou ↦ Linha do cursor); sem marcador tudo é gravado,
  menos as capturas da janela e a pausa no topo do frame. Ele apontou que o ▾ do Gravar não tem seletor (só
  sugerido / cursor / nenhum) e perguntou pelo overlay da tela do mockup v3, que nunca foi implementado.
- Registrado como FX4e (tabela e "FX — TimeFlow"): seletor (laços + arquivo e linha manual) e overlay genérico
  (valores ao lado da tela com linhas ligando ao objeto na imagem, sem coordenadas).
- Próximo passo: o usuário instala o 0.7.2 e commita o que está pendente (FX4d, complemento); depois a FX4e
  (sessão nova); depois a FX5a.
- (documento 2.11) O usuário aprovou a FX4e como registrada, com as decisões do overlay (ponto clicado fixo por
  grupo; rastro = série do valor; fantasma = valor de B ao lado; aviso de captura anterior). 0.7.2 instalado e
  FX4d commitada (`FXd4`, inclui o complemento e o documento 2.10).
- Próximo passo: FX4e (sessão nova); depois a FX5a.

### Sessão FX4e — 2026-12-23 (documento 2.12)

- Decisões da abertura (perguntadas e respondidas): tudo nesta sessão (seletor primeiro, depois o overlay); um
  grupo por símbolo fixado, com "juntar ao ponto de…"; estado da janela no `.tflow` e lembrado por programa.
- Feito:
  - Núcleo: `analysis/frame_marker` ganhou `frame_marker_candidates` (todos os laços com chamadas, um por rótulo
    com o salto de volta mais largo, ordem: chama a função que mostra o frame, depois o mais largo; o sugerido é o
    primeiro) e `FrameMarker.span`; `flow_x64_suggest` devolve o melhor como antes + `candidates`.
  - Núcleo: pedaço `VIEW` no `.tflow` (`TfInfo.view`, texto opaco, só quando não vazio, `tf_info_set_view`);
    `flow_save {path, view?}` guarda o estado na gravação (`timeflow_own_info`, antes `marked_info`), `flow_open`
    devolve `view`, comando novo `flow_view`.
  - AsmdbgUI: opções do Gravar com `FrameLoop` (lista do núcleo), botões ⧗ Sugerido / ☰ Laços (N) ▾ (menu com
    "arquivo:linha rótulo · chama X") / ✎ Arquivo e linha… (`FrameLineDialog`: arquivo do projeto .asm/.c/.inc
    num menu + linha, `CheckFileLine` confere que existe e está dentro do arquivo; linha sem instrução continua
    sendo recusada pelo `timeflow build`) / ↦ Linha do cursor / ∅ Nenhum; nota diz a origem (sugerido, laço da
    análise, arquivo e linha). `TimeFlowRecordOptions.FrameArgument` (o `--frame` do build). `NeonButton.SetLabel`.
    Nota da TELA no diálogo deixou de ser cortada (altura maior).
  - TimeFlow: `Overlay.cs` (`ViewState`/`OverlayGroup`, `ViewStore`, `OverlayFrame.Build`, `OverlayPainter`,
    `LayerChips`) e `TimeFlowForm.Overlay.cs`: clique na captura = menu (● Ligar X a este ponto / ↦ Mover o ponto
    de X; perto de um ponto: ＋ Juntar Y ao ponto de X, − Separar, ✕ Remover o ponto; ＋ Fixar outro símbolo e ligar
    a este ponto…). Caixas numa coluna à direita da imagem (a imagem encolhe para dar lugar), ordenadas pelo y do
    ponto, linha tracejada até o ponto (fixo, relativo à imagem). Valores do tick exato; "●" e cor = mudou neste
    frame; rastro = série das últimas 32 mudanças até o cursor; fantasma de B = valor de B embaixo do de A
    (comparando; na captura de B os valores de B); caixa "mudou neste frame" com até 6 variáveis do Estado fora de
    grupos; aviso "valores do instante exato (frame N); a imagem é a captura do frame M (−k)". Os fixados do Estado
    passaram a ser guardados (antes sumiam ao reabrir). `PinSpec` público.
- Verificado:
  - Builds debug (-Werror) e release; ctest debug 44/44 (`test_tflow`: VIEW ida e volta, regravado igual, removido).
  - pytest: `test_core_timeflow_suggest.py` (novo caso: dois laços, ordem, span) e `test_core_tflow.py` (novo:
    estado viaja no arquivo) — 4 passed; `tests/test_core_timeflow*.py` 43 passed; `test_timeflow_ui.py` 6 passed
    (filtro "TimeFlow" = 15 ok, "TimeFlowX64" = 4 ok). Harness inteiro sem filtro: 101 ok.
  - Harness novo: `TestFrameSelector` (dentro de `TestTimeFlowX64Options`), `TestTimeFlowOverlayModel` (grupos,
    linhas, mudou, fantasma, rastro, JSON) e `TestTimeFlowX64Overlay` na gravação de examples/timeflowgui: menu do
    clique, caixa com o valor de `frame` igual ao do núcleo, ponto pintado na cor do grupo onde foi clicado, caixa ao
    lado da imagem, aviso com a defasagem, juntar `painted`, mudanças no fim do frame e nada no início, rastro até o
    valor atual, chips, lembrado por programa, salvo e reaberto do `.tflow` (o do arquivo vence o lembrado).
  - Visual: TimeFlow.exe real com a gravação (PrintWindow) — caixa "frame" com frame e painted, rastro subindo,
    linha até o ponto, aviso (−4); diálogo do Gravar (DrawToBitmap) sem cortes.
- Pendências: overlay só nas capturas x86-64 (a tela DOS não tem); `painted` aparece como bytes porque o símbolo
  ocupa até o próximo (tamanho do COFF), como no Estado. Mudança de UI = nova versão do instalador quando o usuário
  quiser usar (não feita nesta fase).
- Próximo passo: o usuário revisa e aprova a FX4e; depois a FX5a (sessão nova).

### Sessão FX5a — 2026-12-24 (documento 2.13), medição, sem código de produção

- O usuário aprovou e commitou a FX4e (`FX4e`) e pediu a FX5; começou pela FX5a, como registrado.
- Feito: protótipo descartável `docs/timeflow/spike5/predict.py` (motor interprocedural com variáveis de controle,
  sete versões da regra lado a lado) e `docs/timeflow/MEDICAO5.md`.
- Verificado (saída real do protótipo): N5 dá 1 achado no caso 1, 1 no fixture `bricksmash_c524549` e 1 em cada um dos
  três exemplos `restart*` em NASM, todos `ball_counter`; 0 no Brick Smash vivo; 0 em 321 programas NASM de terceiros
  (202 com entry point em asm). Mutação: das 19 inicializações apagadas, N5 acha 5 (7 com limite maior e sem controle).
- Descobertas: a regra larga (N1) é ruído; o reset que falta na derrota (`destroyed_bricks`, caso 2) não é separável
  de estados legítimos por análise estática e fica com o A × B; o padrão é raro em código de terceiros.
- Pendências: C não medido; 3 mutações não achadas sem causa investigada. Nada em `core/`, `ui/` ou testes mudou, por
  isso a suíte não foi rodada. Brick Smash só lido (cópias no scratch).
- Próximo passo: o usuário decide sobre a FX5b (escopo N5, outro escopo, ou parar).

### Sessão FX5b — 2026-12-24 (documento 2.14), regra LOOP001

- O usuário aprovou seguir com a regra estreita ("ainda que seja raro, pode ser um diferencial").
- Feito: LOOP001 (aviso) no núcleo C, para x86-64 e DOS com entry point em assembly. `base/intern` (conjunto de
  registros numerados), `analysis/loop_graph` (instruções e variáveis), `analysis/loop_paths` (motor de caminhos) e
  `analysis/loop_counter` (condições e achado). Só na versão C, como as CC*: os testes diferenciais filtram a regra e
  os casos dela ficam em `tests/test_core_loop_counter.py`. REGRAS, GUIA e README atualizados (60 regras).
- A mensagem traz os dois valores, quem escreveu cada um e os caminhos de chamadas; `chain` = caminho da sobra.
- Verificado: caso 1, fixture e os três `restart*` em NASM dão 1 achado; Brick Smash vivo, 0; 534 programas de
  terceiros, 0; mutação 6 de 24 (detalhes e o que mudou em relação à N5: MEDICAO5.md, seção 7). Cada condição foi
  desligada para conferir que um teste a cobre; só o resumo "a função chamada sempre reinicia" não tem teste que
  falhe sem ele (é um atalho: o motor chega ao mesmo resultado).
- Suíte: tudo passa, menos `test_autodetect_cmake_project` (o autodetect Python congelado lê a pasta
  `build-timeflow` do Brick Smash vivo; o do núcleo C a ignora). Três testes de ritmo de captura
  (`test_core_timeflow_screen`) falharam com a máquina ocupada e passaram ao repetir.
- Pendências: `build/core-release/asmdbg.exe` não foi religado porque estava em uso pela UI aberta; sem mudança de
  versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a FX5b, que fecha a FX5.

### FX5b — release 0.8.0 (2026-12-24)

- Pedido do usuário: recompilar e gerar o instalador. Versão 0.8.0 (inclui a FX4e, que não estava no 0.7.2, e a LOOP001);
  `dist/asmdbg-setup-0.8.0.exe` gerado por `tools/build_dist.py`.
- Verificado no pacote: `asmdbg.exe --version` = 0.8.0, LOOP001 sai no `restartdemo64` e no fixture, os três executáveis
  em 0.8.0; testes de versão, pacote, documentos, regra, UI do TimeFlow e desinstalador passam. O instalador não foi executado.
- `build/core-release/asmdbg.exe` estava travado sem processo visível; foi renomeado para `asmdbg.exe.old` (pode ser
  apagado depois de reiniciar o Windows) e recompilado.
- Próximo passo: o usuário instala o 0.8.0 e revisa.

### Aprovação da FX5 — 2026-12-24 (documento 2.15)

- O usuário aprovou e commitou a FX5b e o release 0.8.0. A FX5 está fechada, e com ela a divisão FX1–FX5 do TimeFlow.
- Próximo passo: nenhuma fase definida; o usuário decide o que vem a seguir.

### Conversa — planejamento comercial (CM), 2026-12-24 (documento 2.16), sem código

- Pedido do usuário: preparar o asmdbg para ser software comercial (inclusões de layout, terminal, Modo Editor
  com LSP, correções da tela de registradores, "Limpar e compilar", polimento da barra de ações, versão, temas).
- Levantado no código: `--clean-first` como causa do "Limpar e compilar" incompleto; blocos vetoriais A/B
  duplicados e sem valor na tela de registradores (o core só lê `v4_float`); tokens do Theme `static readonly`
  (~800 usos, ~30 cores fixas fora do Theme.cs); barra com glifos de fonte; sem tela de Configurações.
- Decidido: seção "CM — asmdbg comercial" e fases CM1–CM7c na tabela. Pesquisa de assinatura registrada na
  seção (Artifact Signing indisponível no Brasil; Store MSIX assina de graça; site precisa de certificado OV).
- Pendências: Dúvida CM (preço, avaliação, ativação, pessoa física ou empresa) antes da CM7b.
- Próximo passo: "Iniciar CM1".

### Conversa — licença (CM7b), 2026-12-24 (documento 2.17), sem código

- O usuário respondeu a Dúvida CM: perpétua até a próxima major + upgrade pago, avaliação de 7 dias, 2 máquinas
  por chave, 100% offline com ativação na primeira abertura (3 dias de tolerância se offline), validade de 1 mês
  renovada diariamente quando online, venda como pessoa física. Registrado em "Licença" na seção CM, com as
  implicações da Store e do canal do site como propostas para a CM7b.
- Próximo passo: "Iniciar CM1".

### Sessão CM1 — 2026-12-24 (documento 2.18), correções do plano comercial

- **Limpar e compilar**: `asmdbg tools build --clean` apaga a pasta de build do projeto e configura do zero
  (`start_over` em `toolchain/cmake_build.c`), e o botão da UI passou a chamar esse comando. Só a pasta que o
  asmdbg usa é apagada; a de outra IDE, a Release e a `build-timeflow` ficam. `file_remove_tree` agora apaga uma
  junção/link sem entrar na pasta apontada (antes apagaria os arquivos de fora). Arquivo em uso: tenta por 2 s e
  diz qual é. No DOS, `--clean` apaga o programa, o `.map` e os `.obj` dos fontes, não a pasta (`output` pode
  estar junto de arquivos do usuário).
- Dois problemas achados no caminho e corrigidos: um configure que falhou deixava `CMakeCache.txt` sem
  `build.ninja` e contava como configurado (o build seguinte falhava mesmo com o CMake consertado); com o programa
  já terminado, o gdb da sessão segurava o `.exe`, então a UI fecha a sessão antes de limpar.
- **Registradores**: o estado do servidor ganhou `vectors` (`gdb_session_vectors`): os 128 bits de xmm0–xmm15 em
  hex. O mapa mostra um bloco vetorial só (◀ ▶), com hex, float, double, int32 e int8 alinhados pelos bits, e os
  algarismos todos no detalhe. A caixa "UMA ARQUITETURA. VÁRIAS VISÕES." saiu. Em janela estreita o bloco ocupa
  a largura toda. Bits acima de 127 (YMM/ZMM) não são lidos, e a tela diz isso.
- **Sobre o asmdbg**: o botão ☰, que abria direto a tela inicial, agora abre um menu com ela e "Sobre o asmdbg…"
  (versão da interface e do núcleo, ferramentas por pacote, licenças). A versão do núcleo vem do evento `hello`.
- Verificado: build debug (-Werror) e release; ctest 45/45; testes novos em `test_core_toolchain.py`
  (script apagado cujo caminho ficou no cache, junção, pasta em uso, outra IDE, arquivo em uso, configure que
  falhou, depurador aberto, DOS), `test_core_server.py` (xmm9 com valor conhecido) e `RegisterValuesTests.cs`. Na
  janela real (MainForm fora da tela, projeto no scratch): dois "Limpar e compilar" seguidos com execução entre
  eles. Suíte: 3883 passam e 2 falhavam: `test_autodetect_cmake_project` (falha já conhecida, FX5b) e
  `test_gdb_session`, que comparava lixo de heap do xmm0 e a `apphelp.dll` (só carrega na primeira execução de um
  .exe novo); o teste passou a ignorar os dois. `test_newproject.py` (só o Python congelado) não foi rodado.
- Pendências: sem mudança de versão nem instalador novo. Opções de cache do CMake mudadas à mão na pasta de build
  se perdem no "Limpar e compilar" (é o efeito de configurar do zero; está no GUIA).
- Próximo passo: o usuário revisa e aprova a CM1; depois "Iniciar CM2".

### Conversa — registradores AVX (CM8), 2026-12-24 (documento 2.19), sem código

- O usuário perguntou por que a tela só lê 128 bits; medido que o limite é do gdb no Windows, não da CPU. Ele pediu
  para registrar a leitura dos YMM/ZMM como fase futura: CM8a (medição) e CM8b (tela).
- Próximo passo: o usuário revisa e aprova a CM1; depois "Iniciar CM2" (ou a CM8a, se quiser adiantar).

### Sessão CM2 — 2026-12-24 (documento 2.20), modo foco e abas

- O usuário aprovou a CM1.
- **Modo foco** (`ShellLayout.FocusMode`, `MainForm.SetFocusMode`): botão ⛶ ao lado do ☰ (no começo da barra para
  nunca ser cortado em janela estreita) e Shift+Alt+Enter. Some tudo menos a barra de ações e o painel do código; os
  tamanhos dos painéis são preservados. Não fica salvo: a UI abre sempre fora do foco.
- Decisões de comportamento: o que acontece sozinho (crash, build que falhou, fim da análise) não tira do foco, só
  mostra o aviso no alto; o que o usuário pede e só existe num painel escondido tira (Ctrl+Shift+F, Shift+F12, F12
  com várias definições, instalar a documentação). Erros e respostas do F12 que iam só para a barra de status viram
  aviso no foco (`Announce`).
- **Abas** (`NeonTabs`): as do editor têm entre 110 e 220 px; as fixas (esquerda e de baixo) usam a largura do texto.
  Nenhuma encolhe mais: sem espaço, a faixa mostra só abas inteiras, com ‹ › nas pontas (a roda do mouse também anda)
  e ▾ com a lista (● na ativa; nomes repetidos levam a pasta). Escolher, fechar ou redimensionar traz a ativa de
  volta; andar com as setas não troca a aba. O ` *` de não salvo aparece mesmo com o nome cortado.
- Verificado: `ui/AsmdbgUI.Tests` 111/111 (testes novos em `LayoutTests.cs`), `test_ui_editor.py`,
  `test_docs_sync.py`, `test_timeflow_ui.py`; TimeFlow compila. Na janela real (MainForm fora da tela, projeto no
  scratch com 18 arquivos): atalho, botão, F1, busca, crash e build que falhou em foco, e capturas conferidas. O
  resto da suíte não foi rodado: o núcleo não mudou.
- Pendências: clique e roda do mouse conferidos por eventos simulados, não com o mouse de verdade. Sem mudança de
  versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM2; depois "Iniciar CM3a" (design da barra e dos temas, sem código).

### Sessão CM3a — 2026-12-24 (documento 2.21), design da barra de ações e dos temas, sem código

- O usuário aprovou a CM2 e pediu "Iniciar CM3"; a sessão fez só a CM3a (a CM3b depende da escolha abaixo).
- Mockup: `docs/design/asmdbg Barra e Temas.html` (abre no navegador; usa as fontes de `ui/AsmdbgUI/Fonts`). A faixa
  de cima troca tema, barra, estado, largura e projeto x64/DOS; há folhas de ícones e de cores.
- **Barra**, três opções com os mesmos ícones: A = os 31 botões e a ordem de hoje; B (recomendada) = grupos por
  tarefa, ações menos usadas em menus ▾ (Projeto: Executável, Anexar; Analisar: Alinhamento; Executar: Sem depurar,
  Execução; Gravar: opções, TimeFlow) e botões de DOS só em projeto DOS; C = grupos da B com o rótulo embaixo.
- **Falta de espaço** (todas): somem atalhos, depois rótulos por prioridade, por fim ações vão para um menu ⋯. Hoje
  a barra passa por baixo da pílula de estado quando nem os ícones cabem.
- **Ícones**: grade 24×24, traço 1,75, a 20 px; só linha, Bézier, arco, círculo e retângulo (GDI+ direto). Nos passos,
  ponto = linha e traço = instrução.
- **Temas**: Synthwave igual; Light e Dark em cinzas neutros com magenta e ciano menos saturados, sem sol, horizonte
  nem brilho; mesmo layout e fontes. Todo texto e ícone deles tem contraste calculado de 4,5 ou mais nos cinco fundos
  usados. No Synthwave atual o `Dim` fica abaixo (4,44 no painel 2, 3,83 na linha atual, 3,58 na seleção); não foi mudado.
- Para a CM4: tokens novos `Icon`, `Tint` e `Width64/32/16/8`. Há cores fixas fora do Theme a trocar por tokens em
  Panels.cs (branco translúcido), RegisterCatalog.cs, RegisterMap.cs (inclusive `Color.White` em texto selecionado),
  Chrome.cs e no menu do próprio Theme.cs. `BackColor`/pincéis guardados em `static readonly` precisam ser criados
  depois de carregar o tema. A Tela DOS continua preta nos três.
- Verificado no navegador: 216 combinações (barra, estado, 1600/1280/1024, x64/DOS, os três temas) sem botão cortado
  nem ação perdida (fora as de DOS em projeto x64, de propósito), e capturas conferidas nos três temas.
- Nenhum código da UI mudou.
- **Decisão do usuário (2026-12-24)**: barra **C** (rótulo embaixo do ícone, grupos por tarefa, menus ▾, botões de DOS
  só em projeto DOS). Light e Dark aprovados como no mockup. O Synthwave não muda em nada, inclusive o `Dim`.
- Para a CM3b: no mockup os rótulos da C somem todos juntos quando não cabem (em 1280 px já não aparecem). A barra é
  implementada ainda no Synthwave, com as cores atuais; os temas entram na CM4.
- Próximo passo: "Iniciar CM3b".

### Sessão CM3b — 2026-12-24 (documento 2.23), barra de ações

- **Ícones** (`BarIcons.cs`): os 32 do mockup, em dados (linha, Bézier, círculo, retângulo, arco na grade 24×24),
  desenhados a 18 px na cor do tema. Nenhum glifo do Segoe UI Symbol na barra; os painéis continuam como eram.
- **Barra** (`TopBar`/`BarButton` em `Chrome.cs`, grupos em `MainForm.cs`): rótulo embaixo, grupos por tarefa, ▾ como
  área de clique própria (abre mesmo com o botão desabilitado), `Voltar`/`Voltar até`/`Tela DOS` só em projeto DOS.
- **Falta de espaço**, nesta ordem: rótulos secundários; ações raras no ⋯ (Ferramentas, Tela DOS, Registradores, Novo,
  Docs, Salvar); rótulos principais (Debug/Release, Continuar, Entrar, Passar, Sair, Gravar); outras ações no ⋯; por
  último o logo. Difere do mockup, em que os rótulos sumiam todos juntos. No Synthwave, a 100%: em 1920 px todos os
  rótulos; em 1600 os dos botões mais usados; em 1366 e 1280 os principais; em 1024 só ícones.
- A largura reservada já conta com "Continuar", "Release" e a pílula mais larga: a barra não anda a cada passo.
- Os atalhos saíram dos botões (não cabem com o rótulo embaixo): ficam na dica do mouse e nos menus.
- Synthwave com as mesmas cores; Parar (ativo) e Gravar passam a vermelho, como no design. GUIA atualizado.
- Verificado: `ui/AsmdbgUI.Tests` 117/117 (6 novos em `ActionBarTests.cs`: larguras de 760 a 3000 px em todos os estados,
  x64 e DOS, sem corte, sobreposição nem ação perdida), `test_docs_sync.py`, `test_timeflow_ui.py`, `test_ui_editor.py`;
  TimeFlow compila. Na janela real (fora da tela): projeto x64 compilado e executado até o crash em 1920–800 px,
  projeto DOS, e os menus ▾ e ⋯ abertos por clique simulado. O resto da suíte não foi rodado: o núcleo não mudou.
- Pendências: não conferido com o mouse de verdade nem em escala do Windows acima de 100%. As capturas de
  `docs/screenshots` ainda mostram a barra antiga (refazer no release). Sem mudança de versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM3b; depois "Iniciar CM4" (temas Light e Dark, tela de Configurações).

### Sessão CM4 — 2026-12-24 (documento 2.24), temas e Configurações

- O usuário aprovou a CM3b.
- **Temas** (`Palette.cs`): Synthwave (padrão), Light e Dark com as cores do mockup da CM3a. Os tokens do `Theme` leem o
  tema em uso, carregado uma vez no `Theme.Init`. As cores fixas de Panels, RegisterCatalog, RegisterMap, Chrome, do menu
  e do TimeFlow viraram tokens. Ficam fixas a Tela DOS (cores do CGA), o sol/cromado (só no Synthwave) e o instalador.
- **Light e Dark**: sem sol, grade, horizonte, tela de abertura, brilhos nem sombra dos painéis; logo e linha atual lisos;
  barra de título e barras de rolagem do Windows acompanham o tema. Cores que o mockup não tinha: `Width128` = `Str`;
  texto do item selecionado = `Ink` no Light e branco no Dark; ponto atual do fluxo do TimeFlow = `Ink`.
- **Configurações** (`SettingsDialog.cs`, menu ☰): três cartões com amostra de código, Decoração e Movimento. Cada clique
  já grava. O tema escolhido só entra na próxima abertura, e a tela avisa; o TimeFlow pega o tema novo ao abrir. A
  decoração fica desabilitada fora do Synthwave, sem perder a preferência (o chip dela some da barra de status).
- Com duas janelas abertas, a que gravar outra preferência não desfaz o tema escolhido na outra (`Theme.SaveSettings`).
- Verificado: `ui/AsmdbgUI.Tests` 122/122 (5 novos em `ThemeTests.cs`: contraste de 4,5 ou mais em todos os textos do Light
  e do Dark, preferência, tela de Configurações, pintura no Light), `test_ui_editor.py`, `test_docs_sync.py` e
  `test_timeflow_ui.py`. Na janela real (fora da tela, projeto compilado e executado até o crash) e no TimeFlow (fluxo e
  A × B), capturas em Light e Dark. O Synthwave foi comparado pixel a pixel com a versão anterior: só mudam os valores
  que já variam entre duas execuções. O resto da suíte não foi rodado: o núcleo não mudou.
- **Problema antigo achado, não corrigido**: em parte das aberturas a Orbitron não carrega e os títulos ou o logo saem em
  JetBrains Mono. Medido abrindo 25 vezes cada versão: 5 na anterior e 9 na atual; é aleatório e o carregamento das fontes
  (`Theme.Load`) não mudou nesta fase. Causa não investigada.
- Pendências: não conferido com o mouse de verdade nem em escala do Windows acima de 100%. Sem mudança de versão nem
  instalador novo.
- Próximo passo: o usuário revisa e aprova a CM4; depois "Iniciar CM5a" (terminal: ConPTY + emulador VT).

### Sessão CM5a — 2026-12-24 (documento 2.25), terminal: ConPTY e emulador VT

- O usuário aprovou a CM4. Nada muda na tela do asmdbg nesta fase: o painel com as abas é a CM5b.
- **Código** (`ui/AsmdbgUI/Terminal/`): `PseudoConsole` (programa num console sem janela), `TerminalParser` (lê as sequências
  VT, partidas em qualquer byte), `TerminalScreen` (grade, cores, região de rolagem, tela alternativa, histórico de 10 mil
  linhas, texto para copiar), `CharWidth` (CJK e emoji em duas colunas, tabela do Unicode 16), `TerminalKeys` (teclas, colar
  sem caracteres de controle, mouse) e `TerminalSession` (junta tudo; saída, entrada e fim do programa em threads próprias).
- **Teclas**: o ConPTY pede a tecla inteira (`?9001h`), então combinações como Shift+Enter chegam ao shell.
- **Mudança de tamanho**: o ConPTY redesenha a tela inteira depois. O emulador faz a mesma conta antes, para as linhas que
  sobem irem uma vez só ao histórico, e o histórico é quebrado de novo na largura nova.
- **Defeito achado e corrigido**: "ignorar Ctrl+C" é herdado de quem abriu o asmdbg; o Ctrl+C não parava nada no terminal.
- Verificado: `ui/AsmdbgUI.Tests` 142/142 (20 novos em `TerminalTests.cs`, com cmd real) e `test_docs_sync.py`.
  Comparação com o ConPTY por sequências aleatórias (a tela do emulador contra o redesenho que ele manda): 210 casos sem
  mudar a largura, iguais em texto, cor, estilo e cursor. Mudando o tamanho com saída típica de shell: iguais, menos 2 em
  80 quando a largura muda, com caractere de duas colunas na borda (sobra um espaço no meio da linha). PowerShell 7 e
  Windows PowerShell reais: Shift+Enter, Ctrl+C, setas, Home/End, cores, `cls`, tela alternativa e código de saída.
  Nenhum processo sobrou depois de fechar. 9,6 MB de texto: 0,7 s no emulador, 9,9 s com o ConPTY.
- Pendências: com um programa de tela cheia fora da tela alternativa e o cursor no meio, a conta da mudança de largura pode
  diferir da do ConPTY (o redesenho corrige a tela; o histórico pode repetir ou perder uma linha). Emoji compostos (família,
  bandeiras) aparecem como as partes separadas. `test_ui_editor.py` e `test_timeflow_ui.py` não rodaram pelo pytest: o
  asmdbg estava aberto a partir de `ui/AsmdbgUI/bin/Release` e o build não grava lá; o harness C# foi compilado em outra
  pasta. O resto da suíte não foi rodado: o núcleo não mudou. Sem mudança de versão nem instalador novo.
- Para a CM5b: desenhar a `Screen` dentro de `lock (Sync)` e juntar os `Changed` (vêm muitos por segundo); mandar `SendKey` no
  KeyDown e, se devolver falso, o texto do KeyPress com `Send`; atrasar um pouco o `Resize` enquanto a janela é arrastada;
  escolher as 16 cores ANSI de cada tema; `History.Dropped` diz quantas linhas saíram do começo (seleção e rolagem).
- Próximo passo: o usuário revisa e aprova a CM5a; depois "Iniciar CM5b" (abas de terminais na parte de baixo).

### Sessão CM5b — 2026-12-24 (documento 2.26), terminal: abas na parte de baixo

- O usuário aprovou a CM5a.
- **Aba `Terminal`** (depois de Erros), com uma faixa própria de terminais: `+` abre o primeiro shell instalado, `▾` escolhe
  (PowerShell 7, Windows PowerShell, CMD). O primeiro terminal só abre quando a aba é mostrada. Código em `Terminal/`:
  `TerminalPanel`, `TerminalView` (+ `.Input.cs`), `TerminalShells`, `TerminalColors`; ligação em `MainForm.Terminal.cs`.
- **Teclado**: com o terminal em uso, tudo vai para o shell, menos F5, F6, F10, F11, Ctrl+Shift+F, Shift+Alt+Enter, Alt+F4,
  Alt+Espaço e Ctrl+' / Ctrl+Shift+' (`TerminalView.IsAppKey`). Ctrl+' vai e volta entre código e terminal, e sai do modo foco.
- **Decisões de comportamento a revisar**: `exit` com código 0 fecha a aba, com erro ela fica e mostra o código; fechar a aba ou
  o asmdbg encerra o que está rodando, sem perguntar; ao trocar de projeto os terminais abertos continuam, e a aba ganha o nome
  da pasta antiga; sem projeto o terminal não abre.
- **Cores**: as 16 ANSI saem dos tokens de cada tema (`Palette.Ansi`), e todo texto é ajustado até o contraste de 4,5 com o fundo
  da célula (o branco do PowerShell sumiria no Light). Molduras e blocos ficam na cor pedida.
- Verificado: `ui/AsmdbgUI.Tests` 147/147 (5 novos em `TerminalViewTests.cs`, com cmd real), `test_ui_editor.py`,
  `test_docs_sync.py` e `test_timeflow_ui.py`. Na janela real (fora da tela, projeto novo no scratch, nos três temas): os três
  shells, teclas pela fila de mensagens (texto, Tab, Esc), ida e volta, saída do modo foco, minimizar sem mexer no tamanho,
  "Limpar e compilar" com um programa rodando no terminal, e nenhum shell sobrando depois de fechar. Capturas conferidas. O resto
  da suíte não foi rodado: o núcleo não mudou.
- Pendências: não conferido com teclado e mouse de verdade (acentos com tecla morta, arrastar para selecionar, roda), nem com
  programa de tela cheia que usa o mouse, nem em escala do Windows acima de 100%. Colar várias linhas não pede confirmação. Sem
  mudança de versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM5b; depois "Iniciar CM6a" (Modo Editor).

### Sessão CM6a — 2026-12-24 (documento 2.27), Modo Editor

- O usuário commitou a CM5b e pediu a CM6a.
- **Abrir**: ▾ do botão Projeto, Ctrl+Shift+O e tela inicial. Texto: "Abrir no Modo Editor…" + "qualquer linguagem, só edição (sem
  compilar nem depurar)". Os recentes têm a coluna Modo e reabrem no último usado (`Theme.IsEditorFolder`).
- **Janela** (`MainForm.EditorMode.cs`): `_editorFolder` preenchido e `_root`/`_program` nulos; o servidor não participa. Somem os botões de
  projeto, registradores, pilhas e as abas que dependem do depurador ou da análise (`NeonTabs.Show`); ficam Projeto, Saída, Terminal e
  Busca. Trocar de modo encerra o programa em depuração; durante um build ou uma gravação, pede para esperar.
- **Cor de sintaxe** (`Language.cs`): tabela de 34 linguagens por nome ou extensão, com comentários e textos que atravessam linhas,
  recolhimento por chaves ou indentação e a marca de comentário. O asm mantém as cores de antes.
- **Muda também nos projetos**: o C usa a tabela nova (comentário `/* */` agora aparece como comentário, mais palavras-chave), e `.md`,
  `.toml`, `CMakeLists.txt` etc. deixam de ser coloridos como asm e de abrir o autocompletar do asm.
- **Perdas de texto antigas, corrigidas nos dois modos**: arquivo que não era UTF-8 perdia os acentos ao salvar (`TextFile.cs` guarda a
  codificação); abrir outro projeto ou fechar o asmdbg descartava alterações sem perguntar (`ConfirmUnsaved`); e arquivo mudado no disco
  sobrescrevia o que estava digitado ao voltar para a janela.
- Outras: raiz de disco (`D:\`) funciona na árvore; linha com mais de 5000 caracteres sai sem cor, para não travar.
- Verificado: `ui/AsmdbgUI.Tests` 156/156 (9 novos em `EditorModeTests.cs`), `test_ui_editor.py`, `test_docs_sync.py` e
  `test_timeflow_ui.py`. O asmdbg estava aberto a partir de `ui/AsmdbgUI/bin/Release`: os testes do pytest usaram o harness compilado
  em outra pasta. Na janela real (fora da tela, projeto novo no scratch): parado num breakpoint → Modo Editor (executável liberado) →
  de volta ao projeto, que compilou e rodou; busca, foco, terminal na pasta e recarga pelo disco, com capturas nos três temas. O resto da
  suíte não foi rodado: o núcleo não mudou.
- Pendências: não conferido com teclado e mouse de verdade nem em escala acima de 100%. A cor é por linha, sem entender o programa: JS e
  CSS dentro de HTML saem sem cor. Arquivo criado por fora (ou pelo terminal) só aparece na árvore ao voltar para a janela ou em
  Atualizar, como já era. Sem mudança de versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM6a; depois "Iniciar CM6b" (cliente LSP).

### Sessão CM6b — 2026-12-24 (documento 2.28), language servers no Modo Editor

- O usuário aprovou a CM6a (não commitada: a árvore de trabalho tem a CM6a e a CM6b juntas).
- **Cliente** (`ui/AsmdbgUI/LanguageServer/`, sem bibliotecas): `JsonRpc` (mensagens), `LanguageClient` (processo e initialize),
  `LanguageServerHost` (um server por linguagem na pasta, diagnósticos), `LanguageDocument` (um arquivo: texto, autocompletar,
  assinatura, dica, F12), `ServerCatalog` (tabela e procura), `LanguageServersDialog` (tela). `MainForm.LanguageServers.cs` liga tudo.
- **O que faz**: autocompletar (com o import do item), assinatura, erros no trecho exato e na aba Erros (agora também no Modo Editor), dica
  do mouse, F12 e Shift+F12. Fora: renomear símbolo, formatar, correções rápidas e configurações próprias de cada server.
- **Qual server**: comando configurado → baixado pelo asmdbg → PATH (lido do Windows na hora; programa dentro da pasta aberta nunca é
  achado sozinho). 22 linhas conhecidas na tabela; as outras linguagens aceitam um comando.
- **Download** (`asmdbg servers list|install`, `core/toolchain/language_servers.c`): clangd 23.1.0, rust-analyzer 2026-12-21,
  lua-language-server 3.19.4 e taplo 0.10.0, em `%LOCALAPPDATA%\asmdbg\servers`. O taplo não publica SHA256: o fixado é o do arquivo
  baixado nesta sessão. O zls ficou de fora porque tem de ser da mesma versão do Zig do usuário.
- **Pergunta de confiança (mantida pelo usuário em 2026-12-24)**: na primeira vez em cada pasta o asmdbg pergunta se pode ligar os servers, porque alguns executam
  código da própria pasta (build.rs, plugins, node_modules).
- **Fatos medidos com os servers reais**: os do VS Code (HTML, CSS, JSON) só completam para quem declara snippets; o TypeScript 7
  (`tsc --lsp --stdio`) só dá erros quando perguntado, e o typescript-language-server não funciona com ele (precisa do 5).
- Verificado: `ui/AsmdbgUI.Tests` 165/165 (9 novos, com um server de mentira); `test_core_toolchain.py`, `test_docs_sync.py`,
  `test_ui_editor.py`, `test_timeflow_ui.py` e `test_dist.py` (33 ok, 1 pulado). Com servers reais: clangd, pyright, tsc 7,
  typescript-language-server, HTML, CSS, JSON, bash, yaml, lua, taplo e rust-analyzer, sem processo sobrando no fim. Download real dos quatro.
  Janela real fora da tela com o pyright, nos três temas. O resto da suíte não foi rodado.
- Pendências: não conferido com teclado e mouse de verdade, nem o botão Baixar clicado na tela. O rust-analyzer só foi testado sem o
  Cargo (não há Rust nesta máquina). Os comandos de C#, Java, Dart, Go, Zig, Swift, PHP, Ruby, CMake, Markdown e Dockerfile vêm da
  documentação de cada projeto e não foram executados. Sem mudança de versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM6b; depois "Iniciar CM6c" (abrir no navegador) e, em seguida, a CM6d (achados + lints).

### Sessão CM6c — 2026-12-24 (documento 2.30), abrir no navegador

- O usuário aprovou a CM6b e a ordem CM6c → CM6d → CM7a. Nada commitado: CM6a, CM6b e CM6c estão juntas na árvore de trabalho.
- **Botão `Navegador`** (Ctrl+F5), só no Modo Editor: `MainForm.Browser.cs` (fluxo) e `WebBrowserLauncher.cs` (endereço e navegador padrão).
  Abre o endereço da pasta; sem ele, a página atual (.html, .htm, .xhtml, .svg); sem os dois, pergunta. No ▾: `Abrir este .html` e
  `Endereço do projeto…`. Salva antes todos os arquivos alterados, como o Executar já faz.
- O endereço fica em `ui-settings.json` (`BrowserAddresses`, por pasta), sem criar arquivo na pasta do usuário. Só http e https, sem usuário e
  senha. Sem esquema: http para localhost, IP, rede local e endereço com porta; https para o resto.
- Uma página do disco é aberta pelo programa do navegador padrão, e não pela associação do `.html`, que pode ser um editor de texto.
- Verificado: `ui/AsmdbgUI.Tests` 167/167 (2 novos), `test_docs_sync.py` e `test_timeflow_ui.py` (10 ok); janela real fora da tela em
  Synthwave e Light; o Edge (padrão desta máquina), sem janela, carregou a página pelo endereço gerado, com espaço, `#`, `%` e acento no caminho.
- Pendências: o clique real abrindo a janela do navegador não foi feito, e só o Edge foi testado. Sem mudança de versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM6c; depois "Iniciar CM6d" (achados + lints).

### Sessão CM6d — 2026-12-24 (documento 2.31), achados e lints no Modo Editor

- O usuário pediu "a cm6b", já aprovada; entendido como CM6d, a próxima da ordem. Nada commitado: CM6a a CM6d estão juntas na árvore.
- **Uma lista só**: no Modo Editor a aba Achados substitui a aba Erros, com o filtro por gravidade, o detalhe e o menu dos projetos. As regras
  do asmdbg (Assembly e C) continuam só nos projetos.
- **Dois servers por arquivo**: `DocumentSync.cs` é o texto de um editor num server; `LanguageDocument` tem o da linguagem e o de lint
  (`ServerCatalog.Lints`: ruff e ESLint). O lint só dá diagnósticos e correções. ESLint só liga com arquivo de configuração na pasta ou acima.
- **Correções rápidas** (Ctrl+. ou menu do achado): CodeAction com edição, com `codeAction/resolve` ou com comando + `workspace/applyEdit`.
  Uma correção para um texto que já mudou é recusada, assim como a que cria, renomeia ou apaga arquivos. Nada é salvo.
- **Supressões** em `.asmdbg/lints.json`, com as chaves do `suppress.toml`, mas à parte: o núcleo recusa a análise se achar uma regra
  desconhecida no `suppress.toml`. Arquivo com erro não esconde nada e não é sobrescrito.
- **Download**: ruff 0.17.8 (SHA256 conferido com o publicado pelo projeto). O Biome ficou de fora: é um .exe solto de 105 MB, e o instalador
  de pacotes só trata .zip.
- Verificado: `ui/AsmdbgUI.Tests` 169/169 (2 novos), `test_core_toolchain.py`, `test_docs_sync.py`, `test_ui_editor.py` e `test_timeflow_ui.py`.
  Na janela real, com correções aplicadas: pyright + ruff, tsc 7 + ESLint 10 e clangd. O resto da suíte não foi rodado.
- Pendências: não conferido com teclado e mouse de verdade; supressão por linha não acompanha o código que muda de lugar (igual aos projetos);
  renomear um arquivo não atualiza as supressões dele. Sem mudança de versão nem instalador novo.
- Próximo passo: o usuário revisa e aprova a CM6c e a CM6d; depois "Iniciar CM7a" (medição do MSIX).

### Sessão CM7a — 2026-12-24 (documento 2.32), medição do MSIX, sem código de produção

- Resultado completo em `docs/msix/MEDICAO.md`; scripts em `docs/msix/spike/`.
- **O asmdbg roda empacotado, mas falta uma mudança**: numa máquina que nunca teve o asmdbg, as ferramentas baixam e nenhum projeto compila.
  O Windows desvia a pasta nova de `%LOCALAPPDATA%` para dentro do pacote, e o cmake e o gcc, que rodam fora dele, não a encontram.
- **Correção recomendada** (testada por variável de ambiente, sem mudar o código): usar o caminho real da pasta de dados quando houver
  identidade de pacote, no núcleo e na UI. Não pede capacidade restrita além de `runFullTrust`.
- Com esse caminho passaram: criar, compilar, analisar, depurar e gravar com o TimeFlow. Também no pacote: 169/169 testes da UI, `.rc`, console
  próprio, download de language server e abertura de `.tflow` pela associação.
- **Achado à parte**: 2 testes de `test_core_timeflow_screen.py` falham também fora do pacote (a captura mostra um frame anterior ao marcado).
- O pacote de teste e os dados dele foram removidos; `%LOCALAPPDATA%\asmdbg` do usuário ficou igual (tamanho e data de cada arquivo).
- Pendências: pacote assinado e instalado em `WindowsApps` e kit de certificação (exigem administrador); Windows 10 e Windows 11 estável.
- Próximo passo: o usuário revisa a CM7a e decide onde entra a correção da pasta de dados (proposta: fase própria, CM7a2, antes da CM7b) e se
  a falha da captura é investigada antes.

### Sessão CM7a2 — 2026-12-24 (documento 2.33), pasta de dados no pacote e investigação da captura

- O usuário aceitou as recomendações da CM7a: investigar a captura, corrigir a pasta de dados e deixar o pacote assinado para quando
  a conta da Store existir.
- **Pasta de dados**: `core/base/app_folder` e `ui/AsmdbgUI/AppFolder.cs` seguem a mesma regra: `%LOCALAPPDATA%\asmdbg`; num pacote,
  `%LOCALAPPDATA%\Packages\<família>\LocalCache\Local\asmdbg`. Usam a função: toolchain, documentação, language servers, preferências, gravações
  temporárias e estados do TimeFlow. Fora do pacote o caminho é o mesmo de antes. Mudou só o caso sem `LOCALAPPDATA`: a toolchain agora
  cai em `AppData\Local` do usuário, como a documentação, e não mais em `.local\share`.
- Verificado no pacote, sem variável de ambiente e com a pasta dele vazia: baixar as ferramentas, criar, compilar, analisar e depurar (C e
  Assembly), gravar com o TimeFlow, instalar o ruff, abrir a UI e um `.tflow`. `%LOCALAPPDATA%\asmdbg` do usuário ficou igual.
- Regressão: 46/46 testes C, 170/170 da UI; toolchain, documentação, desinstalador, projetos novos, servidor e TimeFlow (`x64` e `ui`) passaram.
  Não rodei a suíte inteira.
- **Captura do TimeFlow**: `docs/timeflow/CAPTURA.md`. O Windows entrega a imagem com cerca de 2 ms ou 11 ms de atraso, conforme um estado da máquina cujo
  gatilho não foi achado (suspeita: tela desligada). Uma correção por atraso fixo foi feita, medida e retirada, porque só trocava o
  estado em que erra. Com a máquina em uso, `test_program_faster_than_the_rate` ainda falha às vezes (2 de 3 rodadas), por 1 frame.
- Próximo passo: o usuário revisa a CM7a e a CM7a2; confirmar a suspeita da tela desligada; depois CM7b (antes dela, resolver a Dúvida CM).

### Fechamento da CM7a e da CM7a2 — 2026-12-25 (documento 2.34)

- O usuário commitou a CM7a e a CM7a2 (`af56d36`) e pediu uma fase curta para medir outra forma de captura, depois de fechar estas.
- Suíte Python inteira: 3943 passaram, 42 pulados, 2 falharam:
  - `test_program_faster_than_the_rate`: a falha conhecida da captura; fica para a FX6.
  - `test_autodetect_cmake_project`: a detecção em Python (referência) lia o `build-timeflow` do Brick Smash. O núcleo em C já ignorava a
    pasta; `asmdbg/ui/project.py` agora também. O teste passa.
- **FX6 (medição, sem código de produção)**. Responder: o Windows Graphics Capture funciona de outro processo, com a janela coberta e
  com programas GDI e Direct3D? Quanto custa por imagem e que taxa alcança? A hora que ele informa, comparada com a hora de cada frame
  (patch em `docs/timeflow/spike_captura/`), dá o frame certo nos dois estados da máquina? Aparece borda na janela gravada? Qual a versão
  mínima do Windows? Registrar a ociosidade em cada medição. Só depois decidir se troca o `PrintWindow`.
- Próximo passo: "Iniciar FX6".

### Sessão FX6 — 2026-12-25 (documento 2.35), medição do Windows Graphics Capture, sem código de produção

- Feito: `docs/timeflow/MEDICAO6.md` e `docs/timeflow/spike6/` (alvo em GDI, Direct3D 11 e SDL3; captura por WGC e `PrintWindow`; 160 gravações com a
  tela ligada, escurecida e desligada, e a ociosidade registrada em cada uma).
- Resultado: o WGC funciona de outro processo e com a janela coberta, a 0,7 ms por imagem (`PrintWindow`: 15 ms), e chega às 60 por segundo pedidas. **A hora
  que ele informa não dá o frame certo sozinha**: o atraso muda com o tipo de janela. Frame exato com a tela ligada: 70% hoje, 86% com WGC,
  chegada da imagem e hora da pintura (100% com até 1 frame de erro).
- Suspeita da CM7a2 confirmada em parte: a tela escurecida ou desligada faz os dois testes de captura falharem, mas há erro também com ela ligada.
- Verificado: `test_core_timeflow_screen.py -k "faster or slower"` falha com a tela desligada, sem mudança no núcleo. Não rodei o resto da suíte: nada de
  produção mudou.
- Pendente: o usuário decide se troca o `PrintWindow` (recomendado: WGC com `PrintWindow` de reserva, hora da pintura publicada pelo gravador e
  testes com tolerância de 1 frame). Seria uma fase nova, FX6b.
- Próximo passo: essa decisão; depois CM7b (antes dela, resolver a Dúvida CM).

### Sessão FX6b — 2026-12-25 (documento 2.36), captura pelo Windows Graphics Capture

- Decisão do usuário: fazer as três partes recomendadas na FX6 antes da CM7b.
- Núcleo:
  - `base/window_stream` (novo): imagens da janela pelo WGC, em C puro; sem borda onde o Windows deixa. `base/window_capture` (`PrintWindow`) fica de
    reserva quando o WGC não abre ou a placa de vídeo some. `flow_x64_live` ganhou `capture_method` (`stream` | `printwindow`);
    `ASMDBG_TF_CAPTURE=printwindow` força a reserva (testes).
  - Instrumentador: `call __tf_painted` depois de cada chamada que mostra ou pinta (`nasm/shows_frame`: SDL, OpenGL e GDI; nome direto, wrapper,
    `__imp_` ou registrador carregado dele). `TfxHeader` versão 2: horas em que os últimos 64 frames começaram e foram pintados. A regra do CMake leva
    `--recorder=N`, então objetos de uma versão antiga são refeitos.
  - `server/timeflow_capture`: a imagem recebe o último frame pintado quando ela chegou (`tfx_frame_painted_by`); sem chamada conhecida, o último começado.
- Janela: as legendas e a ajuda das opções dizem que a imagem pode ser de um frame vizinho. GUIA atualizado.
- Defeitos do WGC achados e contornados (detalhes em `MEDICAO6.md`): fechar a captura de uma janela que acabou de sumir travava; `GraphicsCapture.dll`
  descarregada em uso derrubava o núcleo. Depois, 180 gravações seguidas sem falha.
- **Correção da FX6:** o erro de até 1 frame só vale a 60 fps ou menos. A 144 fps, 9% das imagens ficaram a 2 frames. Os testes aceitam até 20 ms de atraso
  (1 frame a 10 fps, 3 a 144) e são pulados com a tela desligada (`tests/display_state.py`; o pulo foi visto com a tela escurecida de verdade).
- Verificado: ctest 46/46; suíte Python (com `test_newproject.py` à parte): só 3 falhas, os testes de captura que rodaram com a tela escurecida porque o
  detector da tela tinha um defeito; corrigido, 5 passam e 4 são pulados nesse estado, e com a tela ligada os 9 passam; cópia do Brick Smash (`ASMDBG_TEST_BRICKSMASH=1`): o caso real passa e as pinturas pela SDL são
  detectadas. `test_original_is_untouched` falha porque já existe um `build-timeflow/` no projeto original, anterior a esta sessão.
- Pendente: não testado em Windows 10, outra placa de vídeo ou dentro do pacote MSIX (a borda pode exigir a capacidade
  `graphicsCaptureWithoutBorder`: conferir na CM7b). Direct3D direto (`IDXGISwapChain::Present`) não tem nome na chamada: usa o frame começado.
  Versão do produto não mudou (0.8.0); o instalador não foi refeito.
- Próximo passo: o usuário revisa a FX6 e a FX6b; depois CM7b (antes dela, resolver a Dúvida CM).

### Sessão CM7b1 — 2026-12-25 (documento 2.37), licença do canal do site

- Decisões do usuário registradas na seção CM ("Decisões do usuário na CM7b1"): compra vitalícia, checagem mensal só contra pirataria,
  licença permanente, repositório público, só abrir e editar quando bloqueado, linha de comando com a mesma licença, Store na CM7b2.
- Núcleo:
  - `core/license/`: `token` (lê a resposta assinada), `store` (`license\license.json` na pasta do asmdbg), `license` (estado e perguntas ao
    servidor), `cli` (`asmdbg license status|activate|refresh|deactivate|import [--json]`). `base/signature` (ECDSA P-256), `base/machine`
    (identificador do computador, números aleatórios), `http_post_json` em `base/http`, hora em segundos em `base/clock`.
  - Ligada só quando o CMake recebe `ASMDBG_LICENSE_SERVER` e `ASMDBG_LICENSE_PUBLIC_KEY`; sem eles (fonte, desenvolvimento) nada muda.
  - `server/serve`: cada comando da tabela diz se precisa de licença. Os que abrem sessão sozinhos (`cont`, `memory`...) passam quando já
    há uma aberta. `server/licensing`: `license_status`, evento `license` e a thread que fala com o servidor.
  - `rcwrap`, `tf-nasm` e `tf-gcc` não perguntam: rodam uma vez por arquivo dentro de um build já autorizado.
- Interface: janela **Licença…** no menu (só no programa com licença), linha em Sobre, pergunta antes de criar, compilar, executar, anexar ou
  gravar; o painel Achados diz "Sem análise" em vez de "Nenhum achado".
- `tools/build_dist.py` lê `tools/license_channel.json` (ainda não existe) e compila o núcleo em `build/core-dist`. Contrato em
  `docs/licenca/API.md`; GUIA com a seção Licença.
- Verificado: ctest 46/46; suíte Python 3928 passam e 42 pulados, mais `test_console` que falhou uma vez (tecla a mais no console visível) e
  passou sozinho; `test_newproject.py` à parte, verde; UI 174/174; 28 casos da licença (meses simulados, sem conexão, relógio errado, respostas
  forjadas e repetidas, servidor com defeito). Janela de verdade contra o servidor de mentira: bloqueada, chave errada, chave certa,
  compilou e executou.
- Não verificado: HTTPS contra um servidor real (os testes usam HTTP local); instalador completo com licença; clique humano nas telas.
- Pendências do usuário, antes de vender:
  - Servidor de licenças (contrato pronto), par de chaves e `tools/license_channel.json`.
  - Revisão da EULA por advogado (ver a sessão "EULA própria").
  - Endereço da loja para um botão "Comprar" na janela Licença (hoje não há).
- Versão do produto não mudou (0.8.0); instalador não refeito.
- Próximo passo: o usuário revisa a CM7b1. A CM7b2 depende do produto criado no Partner Center; a CM7c pode vir antes se ele preferir.

### Sessão EULA própria — 2026-12-25 (documento 2.38)

- Decisão do usuário: sai a PolyForm Noncommercial; o `LICENSE.md` passa a ser a EULA do asmdbg 1.0, para o programa pronto e para o código.
- Respostas dele: código para ler, compilar e modificar em uso próprio não comercial, sem redistribuir; compra para uso pessoal e comercial,
  até 2 computadores da mesma pessoa, uma licença por usuário em empresas; reembolso de 7 dias com cancelamento da licença; licenciante Eduardo
  Soares, contato pelas issues; o instalador exige o aceite.
- Cláusulas propostas pelo assistente, a confirmar: empresa pode passar a licença a outro funcionário; contribuições podem entrar na versão
  vendida; 30 dias para corrigir um descumprimento; projetos criados e código de gravação do TimeFlow sem restrição; responsabilidade
  limitada ao valor pago; lei brasileira.
- Cópias já publicadas (até a v0.4.1 e o que está no GitHub) continuam sob a PolyForm para quem as recebeu.
- Também mudaram: README, `TRADEMARK.md`, `pyproject.toml`, tela Sobre, GUIA e `tools/export_public.py` (aceita o nome do licenciante só no
  `LICENSE.md`). Instalador: caixa "Li e aceito a EULA do asmdbg", desmarcada, com o texto embutido; `/S` vale como aceite.

### Sessão CM7b2 — 2026-12-26 (documento 2.39), canal Microsoft Store

- Decisões do usuário: avaliação por tempo limitado (7 dias) da própria Store, com o programa sem abrir depois dela; a mesma regra no canal do
  site; upgrades de versão principal como complementos duráveis, sem nunca tirar ou mudar recursos das versões anteriores; na EULA, valem as
  regras da Microsoft onde as nossas não puderem ser aplicadas.
- Núcleo: `base/store_app` (pergunta ao Windows, com as interfaces WinRT declaradas à mão porque o mingw não tem o cabeçalho),
  `license/microsoft_store` (estado a partir da resposta), ligado por `ASMDBG_STORE_ID`. `license_status` ganhou `editing` e `store_id`.
- Interface: sem licença ao abrir, só a janela da licença, e fechá-la fecha o asmdbg. Se a avaliação termina com ele aberto, dá para salvar. Na
  cópia da Store a janela não tem chave: tem "Comprar na Microsoft Store" e confere sozinha na volta.
- Pacote: `tools/build_store.py`, `tools/store_identity.json`, ícones em `ui/Store/Assets`. `build_dist.py` divide com ele a montagem da pasta.
- Textos: EULA 1.1 (item 2 e item 13, Microsoft Store), `docs/licenca/PRIVACIDADE.md`, `docs/msix/LOJA.md` (envio, conferência, upgrades), GUIA, README, API.
- Achados com o pacote real: sem licença o Windows responde "avaliação" até o ano 9999; a consulta leva de 1,2 a 1,6 s (feita numa thread).
- Verificado: ctest 47/47; `test_core_license`, `test_dist`, `test_docs_sync`, `test_core_uninstall`, `test_core_server` (51 passam, 1 pulado); UI 176/176. Pacote
  registrado neste computador com a identidade real: abre bloqueado, fecha ao sair da janela da licença, `asmdbg` do terminal responde e recusa
  trabalho. Pacote de teste removido depois. Não rodei a suíte Python inteira.
- Testes da UI intermitentes: em 3 de 12 rodadas falharam testes de autocompletar, de foco ou de edição, diferentes a cada vez. No commit anterior, 2 de
  8 rodadas falharam em `TestLanguageServerInEditorMode`. Causa não investigada (suspeita: a janela de teste perde o foco com o computador em uso).
- Não verificado: avaliação ativa, compra, uso sem conexão e certificação (só no app publicado); capacidade `graphicsCaptureWithoutBorder`.
- Pendências do usuário: preencher e enviar no Partner Center (roteiro em `LOJA.md`); decidir a versão de lançamento, porque a Store não aceita 0.x;
  quando houver upgrade, decidir o que paga quem compra pela primeira vez já na versão nova.
- Próximo passo: o usuário revisa e envia para o público privado; com o app publicado, conferir os passos de `LOJA.md`. Depois, CM8a.

### Sessão do site — 2026-12-26 (documento 2.40), site de venda e servidor de licenças

- Repositório próprio e privado: `../asmdbg-site` (Cloudflare Workers + D1, Stripe, Resend). O README dele tem os segredos, a administração e o passo a
  passo para abrir as vendas. Aqui mudou só `docs/licenca/PRIVACIDADE.md` (compra, e-mail e hospedagem); a página do site é copiada dele e da EULA.
- Decisões do usuário: código fora do repositório público; domínio `asmdbg.com.br` ainda não pago, por ora no endereço do Cloudflare; conta nova da
  Stripe; chave na página e por e-mail (Resend). Preço: R$ 99 no Brasil e US$ 29 fora.
- Publicado em `https://asmdbg.eduscxbox.workers.dev`, com vendas fechadas e fora dos buscadores. **Nenhum instalador deve ser distribuído com esse
  endereço**: `tools/license_channel.json` só depois do domínio.
- Verificado: 14 testes do site, com Stripe e Resend simulados e o `license_tool.exe` (o código C daqui) como cliente, no servidor local.
- Não verificado: o asmdbg contra o servidor publicado (HTTPS), compra real na Stripe e envio real de e-mail.
- Defeito achado no TimeFlow, não corrigido: numa gravação cujo começo já saiu do anel, o painel "Tela" mostra "instr." sem descontar o início
  (331.259.634 numa gravação de 127.715.099); "Última escrita" mostra o número certo (76.597.631).

### Language servers com um clique e site em duas línguas — 2026-12-26 (documento 2.41)

- Pedido do usuário: instalar os servers direto da janela. O botão só existia para 5; agora toda linguagem com server conhecido tem um botão.
  - Núcleo: `toolchain/server_installers` (novo) instala pelo npm, com um Node.js próprio (pacote `node`), pelo `dotnet` e pelo `go`; `packages` aceita
    download que já é o programa (`.exe`, marksman). `servers list --json` ganhou `manager`, `needs` e `needs_url`.
  - `file_remove_tree` apaga caminhos com mais de 260 caracteres: as pastas do npm passam disso, e a desinstalação falharia.
  - csharp-ls está preso na 0.28.0: a 0.29 em diante exige .NET 11. Ele é instalado com `--allow-roll-forward`.
  - Ruby, Java, Dart, Swift e Zig abrem a página oficial, porque dependem do SDK.
- Verificado: os 13 servers novos ou já existentes instalados de verdade e respondendo ao `initialize` sem Node no PATH; janela real: clique em Python baixou
  o Node e o pyright, e os erros apareceram em Achados. ctest 47, harness da UI 176, `test_core_toolchain`, `test_dist` e `test_core_uninstall` verdes, menos um caso.
- Não verificado: `test_removes_the_tflow_association_it_registered` e o build `release` do núcleo, porque a UI de desenvolvimento estava aberta e
  segurava os arquivos. Pacote da Store e instalador precisam ser montados de novo para levar esta mudança.
- Site em português e inglês, escolhido pelo país; R$ 99 em português, US$ 29 em inglês. A página em inglês avisa que a interface do asmdbg está só em
  português: traduzir o programa é uma fase própria, ainda não planejada.

### Simulações do TimeFlow e do mapa no site — 2026-12-26 (documento 2.42)

- A página inicial do site trocou as capturas do TimeFlow e do mapa de registradores por recriações interativas, com dados reais: uma gravação inteira de um
  exemplo próprio (`asmdbg-site/src/demos/bola`) e 11 paradas do `crashdemo`. Sem JavaScript, continua a captura.
- Quem mudar `ui/TimeFlow` ou `RegisterMap.cs`/`RegisterCatalog.cs` deve avisar o site: as recriações ficam em `asmdbg-site/src/demos`.
- Teste do asmdbg contra o servidor publicado: autorizado pelo usuário, mas o aviso do terminal expirou; continua pendente.
### Sessão CM7c — 2026-12-26 (documento 2.43), atualização do programa do site

- Decisões do usuário: procurar uma vez por dia e avisar, baixando e instalando só quando ele clicar; a procura diária pode ser desligada em
  Configurações; as atualizações são assinadas com uma chave própria, guardada só no computador dele, e não com a das licenças.
- Núcleo: `core/update` (`asmdbg update status|check|download|install [--json]`), ligado por `ASMDBG_UPDATE_PUBLIC_KEY` junto do servidor de licenças.
  O aviso assinado fica em `SERVIDOR/updates/MAJOR.txt`; outra versão principal nunca chega como atualização. `base/signed_text` saiu de `license/token`.
- Instalador: extrai ao lado e troca as pastas, em vez de apagar a antiga primeiro. Vale também para a instalação comum: antes, reinstalar com o
  asmdbg aberto parava no meio e deixava a pasta pela metade. `/update` espera o asmdbg fechar, pede aceite só se a EULA mudou e abre o programa.
- Interface: `UpdateDialog`, `MainForm.Update.cs`, ponto no botão do menu, seção Atualização em Configurações (só na cópia que se atualiza).
- Ferramentas: `tools/release_update.py` (`key`, `sign`); `build_dist.py` compara as versões repetidas nos arquivos e, com atualização ligada, não monta se
  discordarem. Contrato e roteiro em `docs/licenca/ATUALIZACAO.md`; GUIA e PRIVACIDADE atualizados.
- **Achado**: `build_dist.py` está em 1.0.0 desde `6da4a05` e o resto do produto em 0.8.0; o `dist/asmdbg-setup-1.0.0.exe` é por dentro a 0.8.0. Não mudei
  versão nenhuma: hoje o script só avisa.
- Verificado: `test_core_update`, `test_core_license`, `test_dist`, `test_core_uninstall`, `test_docs_sync`, `test_core_base` (com o ctest), `test_core_toolchain`
  e `test_core_server` verdes; harness da UI 186. Janela de verdade contra um site de mentira: aviso, download, fechamento e instalador chamado com a
  pasta certa. Troca de pastas com o pacote real (282 arquivos).
- Não verificado: o instalador real rodando `/update` do começo ao fim, porque ele mexe no registro e no atalho da instalação do usuário; HTTPS contra o
  site publicado; a suíte Python inteira.
- Pendências do usuário: criar a chave e guardar a cópia (`ATUALIZACAO.md`, "Preparar, uma vez") **antes do primeiro instalador vendido**; decidir a versão de
  lançamento e acertá-la em todos os arquivos; no site, `npm run sync` e a tradução da privacidade em `content/en`.
- Próximo passo: o usuário revisa a CM7c. Depois, CM8a (AVX).

### Sessão CM8a — 2026-12-26 (documento 2.44), medição dos registradores AVX

- Só medição; o código do asmdbg não mudou. Relatório em `docs/avx/MEDICAO.md`, programas em `docs/avx/spike/`.
- Resultado: ler os YMM direto do Windows funciona. Certos em 1.200 de 1.200 paradas (breakpoint, `vzeroupper`, `vzeroall`), e também em passo de instrução,
  acesso inválido, Pausar e com duas threads. 14 µs por leitura, sem suspender a thread e sem alterar o programa.
- Cuidados para a CM8b: disponibilidade só por `GetEnabledXStateFeatures`; bit AVX ausente na resposta = metade alta zero; RIP continua vindo do gdb.
- O gdb está recebendo o mesmo suporte (série v5, ainda sem aprovação em 2026-12-23); a recomendação é não esperar.
- Não verificado: ZMM e K0–K7 (esta CPU não tem AVX-512); leitura de dentro do servidor do asmdbg e do pacote da Store. Os testes do projeto não foram
  rodados, porque nenhum código do produto mudou.
- Próximo passo: o usuário revisa a CM8a. Depois, CM8b.

### Sessão CM8b — 2026-12-26 (documento 2.45), registradores AVX na tela de registradores

- Núcleo: `base/vector_state` lê o estado estendido da thread parada; `gdb_session_thread_id` diz qual é; `server/vector_registers` (o que era
  `vector_list` em `debugging.c`) põe no estado `avx`, `avx512`, `wide_vectors` (ymm0–15, ou zmm0–31 com AVX-512) e `masks`. `vectors` não mudou.
- Se o gdb mostra outro valor para os 128 bits baixos (registrador alterado pelo usuário, ou frame de cima selecionado), o registrador largo
  fica de fora, para não juntar metades de momentos diferentes.
- Interface: `VectorRegisters` em `VectorValue.cs`. O bloco vetorial mostra a largura do nome escolhido; o painel ao lado, todas as leituras. No YMM o
  int8 fica só no painel, e no ZMM só o hex fica no bloco. Sem a largura na CPU: "não disponível nesta CPU", com os bits conhecidos.
- Verificado: YMM pelo servidor, com valores conhecidos (duas threads, `vzeroupper`, registrador alterado no gdb); ctest 48; harness da UI 188; 125 testes Python
  do servidor, gdb, variáveis, crash e documentação; mapa em janela larga e estreita; sessão completa na janela principal, sem exceção.
- Não verificado: ZMM e K0–K7 reais (só com dados fabricados); pacote da Store; a suíte Python inteira.
- Durante a sessão o usuário viu diálogos de erro do .NET. Foi reproduzido num programa de captura da própria sessão, que não chamava `Theme.Init`; não
  se achou queda no asmdbg.
- Pendências: o site tem uma recriação do mapa (`asmdbg-site/src/demos`) que não cita YMM; conferir se vale atualizar; instalador e pacote da Store precisam ser remontados.
- Próximo passo: o usuário revisa a CM8b. É a última fase CM planejada.
