# asmdbg — arquitetura e mapa do código

Documento para quem vai **mexer no código**: como as peças se encaixam, onde fica cada coisa e por
onde começar uma alteração. Para o uso do programa, veja o [guia](GUIA.md); para a especificação das
regras de análise, [REGRAS.md](REGRAS.md); para o linker de DOS, [LINKER.md](LINKER.md).

Versão do código descrita: 0.4.1 (núcleo Python). Desde a 0.5.0 o núcleo é C (`core/`, ver `docs/ESTILO_C.md` e o diário do CONTINUIDADE); a versão Python ficou no repositório só como oráculo dos testes.

---

## 1. Visão geral

O asmdbg tem dois programas que conversam por um protocolo JSON:

```
┌──────────────────────────────┐   stdin: {"id":1,"cmd":"open","args":{...}}    ┌─────────────────────────────────┐
│  UI desktop (C# / WinForms)  │ ─────────────────────────────────────────────▶ │  Núcleo (Python, "asmdbg serve") │
│  ui/AsmdbgUI  (.NET 10)      │ ◀───────────────────────────────────────────── │  asmdbg/ui/server.py             │
│  editor, painéis, Tela DOS   │   stdout: {"id":1,"ok":true,"result":{...}}    │                                 │
└──────────────────────────────┘           {"event":"stopped",...}              └────┬──────────┬──────────┬──────┘
          │                                                                          │          │          │
          │ processos à parte: "python -m asmdbg tools build", "docs build"          │          │          │
          ▼                                                                          ▼          ▼          ▼
   CMake / Ninja / GCC / NASM                                              analisador    gdb/MI     emulador DOS
   (toolchain baixado pelo asmdbg)                                         estático      (x86-64)   (8086–386, Python)
```

- **Núcleo Python** (`asmdbg/`, ~22 mil linhas, só biblioteca padrão): analisador estático, controle
  do gdb, emulador DOS, linker OMF, documentação offline, toolchain, criação de projetos, CLI e o
  servidor JSON que a UI usa.
- **UI C#** (`ui/AsmdbgUI/`, ~12 mil linhas, só .NET/WinForms + P/Invoke): toda a interface é
  pintada à mão (sem componentes prontos de editor, sem WebView). Não tem lógica de análise nem de
  depuração: pede tudo ao núcleo.
- **Instalador C#** (`ui/AsmdbgSetup/`): extrai o pacote (UI self-contained + núcleo em C, sem
  Python desde a 0.5.0) e cria os atalhos; o desinstalador é `core/uninstall.c`.

Regra de projeto que vale para todo o código: **nenhuma biblioteca de terceiros**. Python só com a
biblioteca padrão; C# só com .NET/WinForms e API do Windows. Ferramentas externas (NASM, GCC, GDB,
CMake, Ninja) são executadas como processos, nunca ligadas ao código.

### 1.1 As três "peças" funcionais

| Peça | Entrada | Saída | Código |
|---|---|---|---|
| Análise estática | `ProjectConfig` (asmdbg.toml ou detecção da pasta) | `list[Finding]` | `asmdbg/frontend`, `asmdbg/analysis`, `asmdbg/api.py` |
| Depuração x86-64 | executável + mapa `.asm`↔endereço | paradas, registradores, pilha, explicação de crash | `asmdbg/gdb` |
| Depuração DOS | `.COM`/`.EXE` + mapa da listagem do NASM | a mesma interface da sessão do gdb | `asmdbg/dos` |

As duas sessões de depuração expõem **a mesma interface** (`start/cont/step_line/nexti/finish`,
breakpoints, registradores, memória, `Stop`), então o servidor e a UI tratam as duas quase igual.

---

## 2. Layout do repositório

```
asmdbg/                  pacote Python (o núcleo)
  __main__.py, cli.py    CLI: check | run | serve | ui | docs | tools | new | link
  api.py                 check(config) -> findings  (ponto de entrada do analisador)
  catalog.py             catálogo das regras (ID, título, severidade, dica): fonte de verdade
  findings.py            Finding / Location (contrato analisador -> relatórios/UI/testes)
  config.py              ProjectConfig, leitura do asmdbg.toml, .asmdbg/suppress.toml e run.toml
  complete.py            autocompletar e dica de assinatura
  navigate.py            ir para definição / achar usos
  newproject.py          gerador de projetos (CMake x86-64, DOS .COM/.EXE)
  console_host.py        segura o console do programa depois que ele termina (script avulso)
  frontend/              leitura do NASM: unidades, pré-processador, parser, símbolos
  analysis/              regras (pilha, ABI, valores, memória, fluxo, higiene, seções, DOS...)
  abi/                   modelos SysV e Win64
  cprotos/               leitor próprio de protótipos C
  report/                saída texto / JSON / SARIF
  gdb/                   sessão gdb/MI, mapa .asm, explicação de crash, alinhamento em runtime
  dos/                   CPU 8086/186/386 (modo real), máquina DOS, disassembler, linker OMF, sessão
  docs/                  importadores da documentação offline + índice SQLite FTS5
  toolchain/             download do toolchain, configure/build CMake, build de DOS
  ui/                    server.py (protocolo JSON), app.py (lança a UI), project.py (detecção)
ui/
  AsmdbgUI/              UI WinForms
  AsmdbgUI.Tests/        harness de testes da UI (console C#, rodado também pelo pytest)
  AsmdbgSetup/           instalador
tests/                   pytest: corpus de regras, frontend, emulador, servidor, docs, toolchain...
  corpus/<ID>/           um caso por regra (variantes bad/good com marcadores EXPECT)
  dos_oracle.c           oráculo em C: confere ULA/flags do emulador contra a CPU real
tools/build_dist.py      monta dist/asmdbg-setup-<versão>.exe
examples/crashdemo/      projeto de exemplo (crash por pilha desalinhada)
docs/                    GUIA, REGRAS, LINKER e este documento
```

### 2.1 Pastas fora do repositório usadas em tempo de execução

| Caminho | Conteúdo | Quem escreve |
|---|---|---|
| `%LOCALAPPDATA%\asmdbg\toolchain` | MinGW-w64/GCC/GDB, CMake, Ninja, NASM + `licenses/` | `toolchain/packages.py` |
| `%LOCALAPPDATA%\asmdbg\servers` (`ASMDBG_SERVERS_DIR`) | language servers do Modo Editor + `licenses/` | `core/toolchain/language_servers.c`, `core/toolchain/server_installers.c` (npm, dotnet, go) |
| `<pasta>/.asmdbg/lints.json` | supressões de lints feitas no Modo Editor | `LintSuppressions.cs` |
| `%LOCALAPPDATA%\asmdbg\docs` (`ASMDBG_DOCS_DIR`) | fontes baixadas e `index.sqlite` | `docs/build.py` |
| `%LOCALAPPDATA%\asmdbg\ui` | UI publicada por `asmdbg ui --build` | `ui/app.py` |
| `%LOCALAPPDATA%\Programs\asmdbg` | instalação do instalador | `AsmdbgSetup` |
| `<projeto>/.asmdbg/suppress.toml`, `run.toml` | supressões feitas pela UI; argumentos/pasta do programa | `config.py` |
| `%LOCALAPPDATA%\Packages\<família>\LocalCache\Local\asmdbg` | num pacote MSIX, no lugar de `%LOCALAPPDATA%\asmdbg` | `core/base/app_folder.c`, `ui/AsmdbgUI/AppFolder.cs` |
| `%TEMP%\asmdbg-ui.log` | exceções não tratadas da UI | `ui/AsmdbgUI/Program.cs` |

### 2.2 Variáveis de ambiente úteis

| Variável | Efeito |
|---|---|
| `ASMDBG_PYTHON` | Python que a UI usa para o servidor (senão: `python\` embutido, `.venv`, `python`) |
| `ASMDBG_ROOT` | raiz do pacote `asmdbg` que a UI usa (senão: embutido ou subindo pastas a partir do exe) |
| `ASMDBG_UI` | executável da UI que `asmdbg ui` abre |
| `ASMDBG_DOCS_DIR` | pasta da documentação offline |
| `ASMDBG_NEW_CONSOLE=0` | programa depurado sem console próprio (testes sem janelas) |

---

## 3. Ambiente de desenvolvimento

```
python -m venv .venv && .venv/Scripts/python.exe -m pip install -e .[dev]
.venv/Scripts/python.exe -m pytest                       # tudo; testes que dependem de gdb/gcc/dotnet pulam sem eles
.venv/Scripts/python.exe -m pytest -m "not detection"    # sem os casos do corpus
.venv/Scripts/python.exe -m asmdbg tools install         # baixa o toolchain (~320 MB)
dotnet build ui/AsmdbgUI -c Release
dotnet run --project ui/AsmdbgUI.Tests -c Release        # harness da UI (também via tests/test_ui_editor.py)
python tools/build_dist.py                               # instalador em dist/
```

Para rodar a UI contra o código do clone: compile `ui/AsmdbgUI` e execute o `AsmdbgUI.exe` de
`bin/Release/...`; o `Backend` sobe pastas a partir do exe até achar `asmdbg/__init__.py`, usa o
`.venv` do clone e põe a raiz no `PYTHONPATH`. Alterações em Python valem na próxima abertura da UI
(o servidor é um processo novo a cada execução).

Convenções:
- Python ≥ 3.11 (`tomllib`); comentários e docstrings em português **sem acentos** em boa parte dos
  `.py` (alguns arquivos ainda estão em Windows-1252: abra/salve preservando a codificação).
- Textos da interface e mensagens de achado em português; documentação importada em inglês.
- Versão em três lugares: `pyproject.toml`, `ui/AsmdbgUI/AsmdbgUI.csproj` e `asmdbg/__init__.py`.

---

## 4. Núcleo Python

### 4.1 Pontos de entrada

- `asmdbg/cli.py` — `main()` monta o `argparse` com os subcomandos `check`, `run`, `serve`, `ui`,
  `docs {build,search,page}`, `tools {status,install,configure,build}`, `link`, `new`. Cada
  subcomando chama uma função pequena (`_check`, `_docs`, `_tools`, `_new`, `_link`) que delega ao
  pacote certo. Códigos de saída do `check`: 0 sem achados, 1 com achados, 2 erro.
- `asmdbg/ui/server.py` — `serve_main()`; é o que a UI executa (`python -m asmdbg serve`).
- `asmdbg/api.py` — `check(config, keep_suppressed=False) -> list[Finding]`: API programática do
  analisador, usada pela CLI, pelo servidor e pelos testes.

### 4.2 Configuração (`config.py`, `ui/project.py`)

`ProjectConfig` (dataclass) é o objeto que todas as partes recebem. Campos principais: `root`,
`build_dir` (para ler `compile_commands.json`) ou `sources`, `defines`, `include_dirs`,
`nasm_flags`, `cwd`, `entry_points`, `default_abi`/`internal_abi`/`abi_rules`, `c_sources`,
`c_include_dirs`, `known_externs`, `types`, `suppress` (efetiva = toml + `.asmdbg/suppress.toml`),
`program`, `args`, `workdir`, `build_type`, `target` (`""` = x86-64, `"com"`, `"exe"`), `output`.
Propriedades `is_com`, `is_exe`, `is_dos`, `nasm_format`.

- `ProjectConfig.load(path, root)` lê o `asmdbg.toml`; `from_dict` resolve caminhos relativos.
- `ui/project.py` faz a **detecção sem toml**: percorre a pasta (pulando `build`, `external`,
  `cmake-build*`...), acha `.asm`/`.c`, lê o `CMakeLists.txt` (flags do NASM, bibliotecas ligadas →
  `known_externs`), acha o executável. É o que o servidor usa quando a UI abre uma pasta.
- Supressões locais: `read_local_suppress` / `write_local_suppress`; argumentos do programa:
  `read_local_run` / `write_local_run`.

### 4.3 Front-end NASM (`asmdbg/frontend/`)

Pipeline de uma unidade (`symbols.load_unit(unit)`):

```
units.py         NasmUnit (fonte, cwd, -f/-D/-I/flags) a partir do compile_commands.json + asmdbg.toml
   │
directives.py    varredura do FONTE ORIGINAL: %define/%macro/%include/%if com estado ativo,
   │             corpos de macro, arquivos incluídos (o nasm -E apaga tudo isso)
preprocess.py    roda "nasm -E" e lê os marcadores "%line N+M arquivo" -> PPLine(pos, site);
   │             reconcile() confere os %if avaliados aqui com o que o NASM emitiu (Conflict)
parser.py        PPLine -> Statement(label?, Instruction|Data|Reserve|Equ|Directive|Incbin|Unknown)
   │             operandos Reg/Imm/Mem; labels locais .x viram Pai.x
expr.py          expressões NASM: tokenizador, árvore, evaluate() -> int | Addr(seção, offset)
   │
symbols.py       SymbolTable: seções, offsets de dados/bss, tamanhos de símbolos, struc/campos,
                 globals/externs, constantes
```

Peças de apoio:
- `overlay.py` — análise "ao digitar": `with overlay.use({caminho: texto})` faz a leitura de fonte e
  o NASM verem o texto não salvo do editor (cópia temporária com o mesmo nome).
- `objfile.py` — lê a tabela de símbolos de objetos COFF/ELF64; usado nos testes para conferir a
  `SymbolTable` com o que o montador realmente gerou.

Conceito importante: **`pos` × `site`**. `pos` é de onde o texto veio (pode ser a linha da
definição de uma macro); `site` é onde reportar (a linha que chamou a macro). Todo achado usa
`site`, sempre em coordenadas do fonte original, nunca do `nasm -E`.

Onde mexer:
- Instrução nova não reconhecida → tabela de mnemônicos em `parser.py` (`_build_mnemonics`).
- Diretiva de pré-processador que a varredura não avalia → `directives.py` (`_Scanner.condition`,
  `eval_expr`). Condição não suportada pode retornar `None`; o `reconcile` decide pela saída do NASM.
- Formato de número/operador → `expr.py` (`tokenize`, `_Parser`, `evaluate`).

### 4.4 Análise estática (`asmdbg/analysis/`, `api.py`, `catalog.py`)

`api.check()` constrói um `Program` e chama cada família de regras em sequência; cada `check_*`
devolve `list[Finding]`. Depois `_finish` aplica supressões e ordena por (arquivo, linha, id).
Projetos DOS (`config.is_dos`) só rodam `check_dos`, higiene e `BLD001`.

| Arquivo | Conteúdo |
|---|---|
| `program.py` | `Program`: todas as unidades (`UnitView`), descoberta de funções (alvo de `call`, `global`, entry point ou órfã), dono de cada instrução, resolução de símbolos entre unidades, ABI de cada função/destino (`abi_of`, `function_abi`), alvos de salto |
| `regs.py` | leituras/escritas de registradores por instrução (famílias rax..r15, xmm0..31) |
| `stack.py` | STK001–STK008: interpretação abstrata de RSP mod 16 por contexto (função, alinhamento de entrada), cadeia de chamadas e origem do desalinhamento |
| `values.py` | ABI001–002, ABI004, PRT001–004, RET001: fluxo de valores por registrador (ponto fixo no CFG), cruzado com protótipos C |
| `liveness.py` | REG001: valor escrito e nunca lido (liveness interprocedural) |
| `flow_rules.py` | FLAGS001–002, ABI003 (Direction Flag), desvios decididos |
| `cfg_rules.py` | CFG001–004: alcançabilidade global, código morto, queda de fluxo |
| `memory.py` | MEM*, DIV001: largura do acesso × símbolo/campo de struc/elemento, alinhamento SIMD, índice e divisor sem checagem |
| `resources.py` | RES001–002: construtor sem destrutor, retorno não checado (por verbo no nome da função C) |
| `hygiene.py` | HYG*, INC*: externs/globais sem uso ou sem definição, `%define`, includes, label local que esconde global |
| `sections.py` | SEC001–002, BLD001: seções no COFF, dados caindo na `.text`, montagem real com as flags do build |
| `dos_rules.py` | DOS001–006: interpretação abstrata de 16 bits (AH antes de `INT 21h`, `$` em string, pilha, saída do programa, segmentos) |
| `abi/models.py` | `Abi`: registradores de argumento/retorno/preservados de SysV e Win64 |
| `cprotos/cparse.py` | leitor de protótipos C (funções, typedefs, macros objeto) sem libclang |

`catalog.py` (`RULES: dict[str, Rule]`) é a fonte de verdade dos IDs. `findings.py` define
`Finding(id, location, message, function, related, chain, origin, suppressed)`; a severidade vem
do catálogo. `report/formats.py` converte para texto, JSON e SARIF 2.1.0.

**Como adicionar uma regra** (o teste `tests/test_docs_sync.py` obriga a fazer tudo junto):
1. Entrada nova em `catalog.py` (ID, título, severidade, fase, dica de correção).
2. Implementar no módulo da família (ou num novo `check_xxx(prog, ...)` chamado em `api.check`).
   Use `prog.site(...)`/`prog.location(...)` para a posição e preencha `function`/`related`.
3. Caso em `tests/corpus/<ID>/` com `case.toml`, variante `bad` (linhas marcadas com
   `; EXPECT: <ID>`) e `good` (zero achados). O teste compara achados e marcadores **exatamente**.
4. Documentar em `docs/REGRAS.md` (definição + tabela do corpus) e na lista do `docs/GUIA.md`;
   atualizar a contagem de regras no README.

### 4.5 Depuração x86-64 via gdb (`asmdbg/gdb/`)

| Arquivo | Conteúdo |
|---|---|
| `mi.py` | protocolo GDB/MI: `parse_line` → `Record`; `GdbMI` (processo do gdb, thread leitora, `command`, `wait_event`); `find_gdb` |
| `srcmap.py` | **mapa `.asm` ↔ endereço sem informação de depuração**: remonta o texto do `nasm -E` com listagem (`-l`) e casa offsets por seção com os símbolos do executável. Existe porque o gdb não lê o CodeView que o NASM gera no Windows |
| `session.py` | `Session`: start/run/cont/step/next/stepi/nexti/finish/interrupt/kill, breakpoints em linhas `.asm` (via `SourceMap`), registradores, memória, backtrace (`Frame`), disassembly, DLLs (`Library`), `Stop` (motivo, sinal, saída) |
| `explain.py` | `explain(session, stop)`: instrução que falhou, endereço efetivo, `movaps` desalinhado, origem do ponteiro, ligação com achados estáticos |
| `aligncheck.py` | verificador de alinhamento em runtime (breakpoints silenciosos na entrada das funções e antes de calls externos); `watch_symbol` (watchpoints tipados) |
| `runner.py` | `asmdbg run` na linha de comando |

O console do programa: no Windows o programa roda em console próprio (`set new-console on`) e o
`console_host.py` (executado como script) se liga a ele para segurar a janela depois da saída.

### 4.6 Emulador DOS (`asmdbg/dos/`)

| Arquivo | Conteúdo |
|---|---|
| `cpu.py` | `Cpu`: registradores, flags, memória de 1 MiB (`bytearray`), decodificação ModR/M. **Despacho por tabela**: `self.ops[opcode](opcode)` montada em `_build_table`; `step()` executa uma instrução; faltas viram `CpuFault` |
| `cpu386.py` | instruções do 386 em modo real: tabela `ops32` (prefixo 66h), mapa `0Fh`, strings 32 bits. Separado para o caminho de 16 bits não pagar o custo |
| `machine.py` | `Machine`: layout de memória (IVT, BDA, PSP em 0800h, A000/B800, stubs em F000:1000), carga de `.COM`/`.EXE` (`load_program_file`), BIOS/DOS em Python (`_int10`, `_int16`, `_int1a`, `_int21`, arquivos, memória), teclado (fila + INT 9/porta 60h), PIT/PIC/alto-falante, modo texto e 13h, `run(limit)` com breakpoints, watchpoints (`set_watches`), **histórico para voltar no tempo** (`enable_history`, `undo`, `recent`) |
| `disasm.py` | `decode(read, ip) -> Insn(tamanho, texto, tipo)`; o `tipo` (call/int/ret/jmp/...) alimenta o "passar por cima" |
| `srcmap.py` | `ComSourceMap` / `ExeSourceMap`: endereço linear ↔ linha `.asm` a partir da listagem do NASM + `[map all]` (ou do mapa do linker para `.EXE`) |
| `session.py` | `DosSession`: a interface da sessão do gdb sobre a `Machine`; roda o emulador numa thread, emite eventos (`output`, `dos_input`, `dos_speaker`, `running`), traduz paradas para `Stop` com os mesmos motivos do gdb |
| `omf.py` | linker OMF → MZ (`read_obj`, `link`, `link_files`, `describe_obj/mz`); ver [LINKER.md](LINKER.md) |
| `romfont.py` | fontes 8x8 e 8x16 lidas dos `.fon` OEM do Windows (para modo 13h e Tela DOS) |

Interrupções: enquanto o vetor aponta para o stub original, a `INT` é tratada em Python dentro da
própria instrução (`_native`). Se o programa instala o próprio tratador, a CPU desvia de verdade.
Função não implementada **para a execução com explicação** (nunca segue com resultado errado).

Onde mexer:
- Instrução nova: tratador em `cpu.py` (ou `cpu386.py`) + registro na tabela + texto em `disasm.py`
  + teste em `tests/test_dos_cpu.py`/`test_dos_386.py` (ULA/flags conferidas pelo `dos_oracle.c`).
- Função de `INT 21h`/`10h`/`16h`: o `if`/tabela da função `_int21`/`_int10`/`_int16` em `machine.py`.
- Porta de E/S: `_port_in` / `_port_out`.
- Desempenho: ~750 mil instruções/s em Python; o laço quente é `Machine.run` → `Cpu.step`.

### 4.7 Servidor JSON (`asmdbg/ui/server.py`)

Protocolo de linhas JSON em stdin/stdout:

```
pedido:   {"id": 7, "cmd": "break_set", "args": {"file": "src/main.asm", "line": 12}}
resposta: {"id": 7, "ok": true, "result": {...}}   |   {"id": 7, "ok": false, "error": "...", "trace": "..."}
evento:   {"event": "hello"|"stopped"|"running"|"output"|"library"|"log"|"program_started"|
                    "program_exited"|"dos_input"|"dos_speaker", ...}
```

Despacho: `_handle` chama `getattr(self, "cmd_" + cmd)(**args)`. **Para criar um comando basta um
método `cmd_<nome>`** com argumentos nomeados que devolve algo serializável em JSON.

Concorrência: uma thread de trabalho atende a fila `jobs`. Comandos em `EXEC_CMDS` (run, cont,
step, ...) bloqueiam até a parada; os de `INLINE_CMDS` (interrupt, docs_*, completions, dos_key,
dos_screen...) são atendidos **na hora**, na thread de leitura, mesmo com o programa rodando. Um
comando novo só de leitura e independente da sessão pode entrar em `INLINE_CMDS`. Toda escrita na
saída passa por `_send` (com trava).

Comandos por grupo:

| Grupo | Comandos |
|---|---|
| Projeto | `open`, `reload`, `set_program`, `source`, `check` (com `texts` = análise ao digitar), `suppress`, `new_project`, `tools_status`, `build_type`, `run_settings` |
| Editor | `definition`, `references`, `completions`, `signature` |
| Execução | `run`, `start`, `cont`, `step`, `next`, `stepi`, `nexti`, `finish`, `interrupt`, `kill`, `attach`, `run_nodebug`, `align_check` |
| Breakpoints | `break_set`, `break_del`, `break_list` |
| Inspeção | `state` (registradores, pilha, frames, disassembly), `memory`, `symbol` (memória tipada), `evaluate`, `console` (comando gdb), `libraries`, `explain` |
| DOS | `dos_key`, `dos_keyevent`, `dos_screen`, `dos_speed`, `dos_font`, `watch`, `watch_del`, `int_break`, `int_break_del`, `dos_debug_list`, `back` (voltar no tempo), `history` |
| Documentação | `docs_status`, `docs_search`, `docs_page`, `docs_lookup` |

`_ensure_session` escolhe `DosSession` (projeto DOS) ou `Session` (gdb). `cmd_state` monta o
retrato completo depois de cada parada (para DOS, `_dos_state`). Build e download **não** passam
pelo servidor: a UI executa `python -m asmdbg tools build ...` como processo separado e lê a saída.

### 4.8 Editor: navegação e autocompletar

- `navigate.py` — `build_index(program, ...)` → `NavIndex` com definições (labels, locais `.x`,
  equ, struc/campos, `%define`/`%macro`, funções C lidas como texto); `definition()` e
  `references()`. O servidor guarda o índice e o refaz quando as fontes mudam.
- `complete.py` — `completions(...)` por contexto (início de linha → instruções/diretivas/macros;
  depois de `call` → labels/funções/externs/funções das bibliotecas usadas; dentro de `[]` →
  registradores/dados/campos; `Struc.` → campos). `signature()` mostra o parâmetro atual e o
  registrador da ABI (`arg_locations`). Funções de bibliotecas vêm do índice da documentação.

### 4.9 Documentação offline (`asmdbg/docs/`)

```
sources.py   Source(nome, versão, URL, SHA256, licença); fetch() com conferência de hash
   │
importadores nasm.py (manual HTML em zip), cppref.py (cppreference, parte C), sdlwiki.py (markdown
   │         do SDL3/ttf/image/mixer), win32docs.py (Win32 básico), dosdocs.py (MS-DOS 2.0 + interrupções)
   │         -> Page (model.py): id, library, title, kind, signature, blocks, keywords
callgen.py   exemplos de chamada gerados do protótipo: C e NASM (SysV / Win64)
index.py     write() grava SQLite (meta, pages, terms + FTS5); DocsIndex.search/page/lookup
build.py     asmdbg docs build: baixa, converte, gera página inicial e de licenças, grava o índice
```

Para adicionar uma biblioteca: entrada em `sources.py`, um importador que produza `Page`s no
modelo de `model.py` (blocos: heading, paragraph, list, table, code, example...), registrar em
`build.py` e, se for usada pelo autocompletar, mapear em `complete.LibCatalog`. A UI não precisa
mudar enquanto o modelo de blocos for o mesmo.

### 4.10 Toolchain, build e projetos

| Arquivo | Conteúdo |
|---|---|
| `toolchain/packages.py` | `Package` (URL, versão, SHA256), `install()` com extração atômica (`.part` → pasta final + marcador) e licenças |
| `toolchain/toolset.py` | `Toolset` resolvido: caminhos de gcc/gdb/cmake/ninja/nasm, `env()` para os processos. Nunca usa o PATH |
| `toolchain/cmakebuild.py` | `configure()` (`cmake -G Ninja`), `build()`, escolha da pasta (`cmake-build-debug` ou `cmake-build-asmdbg` se a primeira foi configurada por outro compilador), `newest_exe` |
| `toolchain/combuild.py` | build DOS: `.COM` = `nasm -f bin`; `.EXE` = `nasm -f obj` por fonte + `dos/omf.py` |
| `toolchain/rcwrap.py` | wrapper do `windres` para caminhos com espaço (o CMake o chama como script Python) |
| `newproject.py` | `NewProjectOptions` + `create()`: gera `CMakeLists.txt`, `src/`, `includes/platform.inc`, wrapper SysV, sample SDL3, `asmdbg.toml`, ou projeto DOS. Os modelos são strings dentro das funções `_cmake*`, `_asm_file`, `_gui_*` |

Para trocar a versão de uma ferramenta: URL + versão + SHA256 em `packages.py` (e a tabela do GUIA).

---

## 5. UI C# (`ui/AsmdbgUI/`)

### 5.1 Estrutura

Aplicação WinForms única: `Program.Main` inicializa o `Theme` (DPI) e abre o `MainForm`. O
`MainForm` é `partial`, dividido por assunto. Todos os controles visuais derivam de `NeonControl`
(buffer duplo, pintura própria em `OnPaint`) e usam as cores/fontes do `Theme`.

| Arquivo | Responsabilidade |
|---|---|
| `Program.cs` | entrada, captura de exceções → `%TEMP%\asmdbg-ui.log` |
| `Backend.cs` | processo `python -m asmdbg serve`; `Call(cmd, args) -> Task<JsonNode?>` (correlação por `id`), evento `EventReceived` (vem **fora** da thread da UI), `AsmdbgCommand(args)` para outros subcomandos; descoberta do Python e da raiz do pacote |
| `MainForm.cs` | montagem da janela (abas, painéis, atalhos), abrir projeto/arquivo, achados, build (`BuildAsync`), execução (`Exec`, `HandleStop`, `ShowState`), memória, console gdb, busca no projeto, documentação, ferramentas |
| `MainForm.Files.cs` | aba Projeto: criar/renomear/excluir com editores e breakpoints acompanhando |
| `MainForm.Findings.cs` | menu de contexto dos achados (suprimir por alcance, remover supressão, copiar) |
| `MainForm.Dos.cs` | estado de 16 bits, janela Tela DOS, teclado → `dos_key`/`dos_keyevent` |
| `MainForm.DosDebug.cs` | voltar no tempo, watchpoints, breakpoints de INT, histórico |
| `CodeView.cs` | editor/visualizador: texto, seleção, desfazer, realce NASM/C, margem de breakpoints, linha atual, marcas de achados e erros de build, valores ao lado da linha |
| `CodeView.Folding.cs` | recolher blocos (função, `%macro`, `struc`, `section`, chaves em C) |
| `FindBar.cs` | buscar/substituir no arquivo |
| `Completion.cs` | `CompletionPopup`, `SignatureTip`, `CompletionController` (chama `completions`/`signature`) |
| `NavHistory.cs` | histórico Alt+←/Alt+→ |
| `BuildDiagnostics.cs` | leitor de erros do nasm/gcc/ld (`arquivo:linha:col: error`) → `BuildDiag` |
| `Controls.cs` | `NeonControl`, `NeonScrollBar`, `Pane`, `NeonTabs`, `NeonButton`, `SideBySide` |
| `Grid.cs` | `NeonGrid` (tabelas com ordenação/filtro e pintura por célula), `FileTree` |
| `ProjectTree.cs` | árvore do disco sob demanda; `PathOps` (renomear/mover com segurança) |
| `Panels.cs` | `ScrollPainted`, `RegisterView` (blocos, flags, XMM, anel RSP; 16/32 bits no DOS), `StackTower`, `DocView` |
| `RegisterMap.cs`, `RegisterCatalog.cs`, `VectorValue.cs` | mapa interativo dos registradores x86-64, o catálogo de cada nome e os valores vetoriais (XMM/YMM/ZMM, K) |
| `Docs.cs` | `DocPageView` (página da doc pintada à mão: blocos, links, código com cópia, abas C/NASM) e `DocsPanel` (busca, resultados, voltar/avançar) |
| `DosScreen.cs` | `DosScreenView` (texto CP437/CGA, modo 13h, fonte 8x16) e `DosScreenForm` |
| `PcSpeaker.cs` | alto-falante via `waveOut` (P/Invoke) |
| `Chrome.cs` | `TopBar` (sol, logo, botões, estado), `StatusView`, `Toast`, `BootOverlay`, `ShellLayout` |
| `Theme.cs` | tokens de cor/fonte, fontes embutidas, escala DPI, preferências (`ui-settings`), relógio das animações, renderer dos menus |
| `NewProject.cs` | assistente Novo projeto → `new_project` |
| `RunSettings.cs` | argumentos/pasta de trabalho → `run_settings` |
| `StartPanel.cs`, `Tools.cs` | tela inicial (recentes) e aba Ferramentas |
| `MainForm.Terminal.cs` | aba Terminal: pasta em que os terminais abrem, Ctrl+' e Ctrl+Shift+' |
| `Terminal/` | terminal. Visual: `TerminalPanel` (abas, + e ▾), `TerminalView` (desenho, rolagem; teclado, mouse e seleção em `TerminalView.Input.cs`), `TerminalShells` (shells instalados), `TerminalColors` (cores do tema e contraste mínimo). Motor: `PseudoConsole` (ConPTY), `TerminalParser` (sequências VT) → `TerminalScreen` (grade, histórico, mudança de tamanho), `TerminalKeys` (teclado, colar, mouse) e `TerminalSession`, que junta tudo num shell rodando; os eventos dela vêm **fora** da thread da UI e a `Screen` se lê dentro de `lock (Sync)` |

### 5.2 Fluxos principais na UI

- **Inicialização**: `MainForm` → `ShowBoot` → `StartBackend` cria o `Backend`, assina
  `EventReceived` (repassa para a thread da UI com `BeginInvoke` e cai em `OnEvent`) e, se houver
  argumento, chama `OpenTarget`.
- **Abrir projeto**: `Open(args)` → `open` → `ApplyProjectInfo` (árvore, executável, tipo) →
  `RunCheck` → `check` → `ApplyCheckResult` (grade de achados + marcas em cada `CodeView`).
- **Análise ao digitar**: `ScheduleLiveCheck` (atraso) → `LiveCheck` → `check` com `texts`.
- **Compilar**: `BuildAsync` → `EnsureTools` (`tools_status`, oferece download) →
  `RunAsmdbg("tools configure ...")` se preciso → `RunAsmdbg("tools build ...")`; a saída vai ao log e
  `ApplyBuildDiagnostics` preenche a aba Erros. Projetos DOS usam `BuildComAsync`.
- **Depurar**: `RunWithBuild` → `Exec("run")`; ao voltar, `HandleStop` → `ShowState` (registradores,
  pilha, frames, disassembly) e `ShowLocation` (abre o arquivo na linha). Crash → `explain` →
  `ShowExplanation`. Breakpoints: `ToggleBreakpoint` → `break_set`/`break_del`.
- **DOS**: mesmos botões; `ShowState` desvia para o estado de 16 bits; a Tela DOS consulta
  `dos_screen` por timer e envia teclas.

### 5.3 Como adicionar algo na UI

1. Se precisa de dados novos, crie `cmd_<nome>` no `server.py` (seção 4.7).
2. Na UI, chame com `var r = await _backend.Call("<nome>", new { arg1, arg2 });` dentro de
   `Guard(async () => ...)` (mostra o erro do servidor sem derrubar a UI).
3. Controle novo: derive de `NeonControl` (ou `ScrollPainted` se rola), pinte com cores e fontes do
   `Theme` (nunca cores literais), escale tamanhos com `Theme` (DPI).
4. Atalho: `MainForm.OnKeyDown` (atalhos globais) ou o `OnKeyDown` do `CodeView` (atalhos do editor).
5. Teste: um arquivo em `ui/AsmdbgUI.Tests/` (`partial class Program`), em geral com servidor falso
   (veja `CompletionTests.cs`, `ToolsTests.cs`); o `Main` do `Program.cs` do harness chama os testes.

### 5.4 Instalador (`ui/AsmdbgSetup/`)

`Program.cs` interpreta `/S`, `/D=pasta`, `/noshortcut`; `Installer.cs` extrai o pacote embutido,
cria atalho (COM `IShellLinkW`) e a entrada de desinstalação, que aponta para o `uninstall.exe` do
pacote (C, `core/uninstall.c`: apaga a pasta, `%LOCALAPPDATA%\asmdbg`, o atalho e a entrada);
`SetupForm.cs` é a janela. O pacote é montado por `tools/build_dist.py` (UI self-contained +
`asmdbg.exe`, `asmdbg-console-host.exe` e `uninstall.exe`).

---

## 6. Testes

| Onde | O que cobre |
|---|---|
| `tests/test_corpus_integrity.py` | corpus bem formado: todo ID tem caso, marcadores válidos, variantes montam em win64 e elf64 |
| `tests/test_detections.py` (`-m detection`) | analisador contra o corpus, comparação exata |
| `tests/test_rule_hardening.py`, `test_memory_widths.py`, `test_values.py` | regressões e casos de borda das regras |
| `tests/test_frontend.py`, `test_parser.py` (+ `objsyms.py`, `symcheck.py`) | front-end conferido com a tabela de símbolos do objeto |
| `tests/test_docs_sync.py` | `catalog.py` == `REGRAS.md` == `GUIA.md` == README == corpus |
| `tests/test_dos_*.py` | CPU (com oráculo C), 386, máquina, sessão, `.EXE`/linker, tempo real, depuração |
| `tests/test_gdb.py`, `test_runtime.py`, `test_live_check.py` | sessão gdb (pulam sem gdb/gcc) |
| `tests/test_server*.py`, `test_console*.py`, `test_suppress_ui.py` | protocolo do servidor |
| `tests/test_docs*.py` | importadores e índice (fixtures pequenas) |
| `tests/test_toolchain.py`, `test_newproject.py`, `test_examples.py`, `test_dist.py` | build, projetos gerados, exemplo, instalador |
| `tests/test_ui_editor.py` | roda o harness `ui/AsmdbgUI.Tests` (pula sem `dotnet`) |

---

## 7. Receitas rápidas

| Quero... | Arquivos |
|---|---|
| nova regra de análise | `catalog.py`, `analysis/<família>.py`, `api.py` (se for família nova), `tests/corpus/<ID>/`, `docs/REGRAS.md`, `docs/GUIA.md`, README |
| nova chave no `asmdbg.toml` | `config.py` (`ProjectConfig` + `from_dict`), `ui/project.py` se detectável, `docs/GUIA.md` |
| novo comando para a UI | `ui/server.py` (`cmd_*`, talvez `INLINE_CMDS`), chamada em `MainForm*.cs`, `tests/test_server.py` |
| novo painel/aba | `MainForm.cs` (montagem), controle em `Controls.cs`/`Panels.cs`/arquivo novo, `Theme.cs` para tokens |
| instrução no emulador | `dos/cpu.py` ou `dos/cpu386.py`, `dos/disasm.py`, `tests/test_dos_cpu.py`/`test_dos_386.py` |
| serviço de BIOS/DOS | `dos/machine.py` (`_int10/_int16/_int21/_port_*`), `tests/test_dos_session.py` |
| mudar o que aparece após uma parada | `server.cmd_state`/`_dos_state` + `MainForm.ShowState` |
| explicar um novo tipo de crash | `gdb/explain.py` |
| nova biblioteca na documentação | `docs/sources.py`, importador novo, `docs/build.py`, `complete.py` |
| novo modelo de projeto | `newproject.py` (+ `NewProject.cs` se houver opção nova), `tests/test_newproject.py` |
| versão nova do toolchain | `toolchain/packages.py`, tabela no `docs/GUIA.md` |
| nova versão do asmdbg | `pyproject.toml`, `asmdbg/__init__.py`, `AsmdbgUI.csproj`, `python tools/build_dist.py` |

---

## 8. Limites conhecidos que afetam implementações

- Análise de pilha é estática: saltos indiretos e RSP com valor dinâmico viram "desconhecido".
- Código não é codificado pelo front-end: depois da primeira instrução, offsets da `.text` são
  desconhecidos (labels de código só têm seção e ordem). Endereços reais vêm do `srcmap` (listagem).
- Emulador DOS: modo real até 386, sem x87, sem modo protegido, sem modos EGA/VGA planares.
- Linker OMF: sem bibliotecas `.LIB` nem overlays.
- A UI é só Windows; projetos gerados compilam também no Linux, mas a depuração é no Windows.
