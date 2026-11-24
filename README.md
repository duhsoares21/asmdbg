# asmdbg

Analisador estático e depurador para projetos **NASM + C x86-64** (Windows/MinGW e Linux/elf64).
Nasceu dos bugs reais do Brick Smash: chamadas com RSP desalinhado que só quebram lá dentro de
uma biblioteca C, registradores destruídos por `call`, ponteiro no lugar de valor, memória sem
tamanho que o NASM monta como byte.

Três peças:

- `asmdbg check` — análise estática (30 regras: pilha, flags, ABI, protótipos C, memória, higiene).
- `asmdbg run` — executa sob o gdb e explica o crash (instrução, alinhamento, cadeia de chamadas
  atravessando asm, origem do ponteiro, DLLs carregadas e de onde vieram).
- `asmdbg ui` — interface desktop (Windows) que trabalha junto do CLion: abre a pasta do projeto
  do CLion ou só o executável.

## Instalação

Requisitos: Python 3.11+, NASM no PATH, gdb (o do CLion serve: é encontrado sozinho em
`Program Files/JetBrains/CLion*/bin/gdb`). Para a UI: SDK .NET 10.

```
git clone <repositorio> asmdbg
cd asmdbg
pipx install .            # ou: python -m pip install .
python -m asmdbg ui --build # compila e instala a UI em %LOCALAPPDATA%\asmdbg\ui (uma vez)
```

Variáveis opcionais: `ASMDBG_GDB` (gdb), `ASMDBG_UI` (executável da UI), `ASMDBG_PYTHON`
(Python usado pela UI), `ASMDBG_GCC` (só para montar o exemplo).

## Configuração (`asmdbg.toml`)

Sem `asmdbg.toml` a UI detecta o projeto sozinha a partir da pasta (fontes `.asm`, `-DWIN32`
do CMakeLists, wrappers `sysv_abi`, headers em `external/*/include`, executável mais novo em
`cmake-build-*`). Para a linha de comando, ou para fixar a configuração:

```toml
sources = ["src/*.asm"]          # ou build_dir = "cmake-build-debug" (compile_commands.json)
defines = ["WIN32"]
include_dirs = ["includes"]
cwd = "cmake-build-debug"        # diretório de trabalho do NASM
entry_points = ["main"]
default_abi = "win64"            # externos sem regra
internal_abi = "sysv"            # funções asm do projeto
c_sources = ["wrapper/wrapper_sysv.c"]
c_include_dirs = ["external/SDL/include"]
known_externs = ["printf"]
program = "cmake-build-debug/BrickSmash.exe"

[[abi_rule]]                     # vale para externos e para funções asm do projeto
match = "main"                   # main é chamada pela CRT: ABI da plataforma
abi = "win64"

[[abi_rule]]
match = "*_sysv"
abi = "sysv"

[types]                          # tipo C do conteúdo de um símbolo, quando a inferência não basta
# ScoreValueOutput = "TTF_Text*"

[suppress]                       # "arquivo:alvo" = "ID[,ID]"; alvo = * | linha | função | objeto
# "src/ball.asm:Continue" = "STK004"   # todos os saltos para o label Continue
# "src/render.asm:212" = "MEM007"      # acesso parcial intencional nesta linha
# "src/*.asm:printf" = "HYG003"        # arquivo aceita glob
```

O objeto de um achado (registrador, extern, label, campo/array) aparece na especificação de
cada regra. Chave de `[suppress]` sem `:` ou com ID inexistente é erro de configuração (exit 2).

O `asmdbg.toml` deste repositório é o do Brick Smash (`--root` aponta para a pasta dele).

## Uso

```
asmdbg check --config asmdbg.toml [--root PASTA] [--format text|json|sarif] [-o arquivo]
asmdbg run   --config asmdbg.toml programa.exe [args...]     # exit 3 = crash explicado
asmdbg run   --check-alignment --config asmdbg.toml programa.exe
asmdbg ui    [PASTA | asmdbg.toml | programa.exe]
```

`check` sai com 0 (limpo), 1 (achados) ou 2 (erro). O SARIF abre no VS Code (extensão SARIF
Viewer) e no CLion (plugin Qodana/SARIF).

### Regras

Especificação completa (definição, onde reporta, o que não reporta, supressão, corpus):
`docs/REGRAS.md`.

| ID | Sev. | Título |
|---|---|---|
| STK001 | erro | call com RSP desalinhado |
| STK002 | aviso | alinhamento correto por acaso (dois erros se anulam) |
| STK003 | erro | profundidade de pilha diferente entre caminhos |
| STK004 | aviso | salto para label de outra função |
| STK005 | erro | call Win64 sem shadow space de 32 bytes |
| STK006 | aviso | análise de pilha inconclusiva (salto indireto ou RSP dinâmico) |
| STK007 | erro | escrita sobrescreve endereço de retorno salvo |
| STK008 | aviso | escrita abaixo da área de pilha reservada |
| FLAGS001 | aviso | salto condicional usa flags sobrescritas |
| ABI001 | erro | callee-saved alterado sem restaurar |
| ABI002 | erro | caller-saved usado após call como se preservado |
| ABI003 | erro | direction flag ativo em call ou retorno |
| ABI004 | erro | XMM6-XMM15 não preservado pela função Win64 |
| PRT001 | erro | argumento com valor de outro parâmetro/tipo incompatível |
| PRT002 | erro | nível de ponteiro trocado (valor vs endereço) |
| PRT003 | erro | int/float no banco de registradores errado |
| PRT004 | erro | retorno testado com largura errada |
| MEM001 | erro | escrita maior que o símbolo |
| MEM002 | erro | leitura maior que o símbolo |
| MEM003 | erro | acesso com offset constante fora do símbolo |
| MEM004 | erro | operando de memória sem tamanho: NASM assume byte |
| MEM006 | erro | acesso ultrapassa campo de estrutura ou elemento de array |
| MEM007 | aviso | acesso parcial a campo de estrutura |
| MEM008 | erro | acesso SIMD alinhado com endereço desalinhado |
| MEM010 | aviso | acesso usa registrador diferente do índice escalado |
| HYG001 | erro | extern sem definição no projeto nem em bibliotecas |
| HYG002 | aviso | %define apontando para símbolo não declarado |
| HYG003 | aviso | extern não usado |
| HYG004 | aviso | global sem definição correspondente |
| HYG005 | aviso | label NASM sem dois-pontos |

## Interface desktop

- Esquerda: arquivos e funções do projeto. Centro: código com breakpoints na margem (clique),
  linha atual, achados do analisador marcados (passe o mouse para ver a mensagem e a cadeia).
- Direita: registradores (vermelho = mudou; RSP com o resto mod 16), XMM como floats, pilha de
  chamadas que atravessa funções asm (o gdb sozinho para no primeiro frame asm).
- Abaixo: achados, saída do programa, disassembly, pilha em memória (por frame, com
  alinhamento e endereços de retorno), memória tipada (`simbolo` ou `simbolo@Struc`), console
  gdb, DLLs carregadas (as de fora do sistema em laranja), explicação do crash e verificação de
  alinhamento em runtime.
- Teclas: F5 executar/continuar, Shift+F5 parar, F10 passar, F11 entrar, Shift+F11 sair da
  função, F7/F8 uma instrução (entrando/sem entrar), Ctrl+O abrir projeto. Duplo clique numa
  palavra abre a memória do símbolo.
- No Windows o NASM só gera CodeView, que o gdb não lê: o CLion não para em linhas `.asm`.
  O asmdbg monta o mapa endereço ↔ linha sozinho, então breakpoints e passos por linha `.asm`
  funcionam.

### Junto do CLion

- **Abrir o projeto do CLion**: `Abrir projeto…` e escolher a pasta aberta no CLion.
- **Do CLion para o asmdbg** (Settings → Tools → External Tools → `+`):
  Program `asmdbg`, Arguments `ui "$ProjectFileDir$" --line "$FilePath$:$LineNumber$"`.
  (Se o `asmdbg` não estiver no PATH, use o `AsmdbgUI.exe` instalado com os mesmos argumentos.)
- **Do asmdbg para o CLion**: botão `Abrir no CLion` abre o arquivo/linha atual.
- **Processo já rodando** (aberto pelo CLion ou fora dele): `Anexar…` com o PID.

## Exemplo

`examples/crashdemo` é um projeto mínimo C + NASM (Win64 direto) com o mesmo tipo de bug do
Brick Smash antigo:

```
python examples/crashdemo/build.py examples/crashdemo/build
asmdbg check --config examples/crashdemo/asmdbg.toml
asmdbg run --config examples/crashdemo/asmdbg.toml examples/crashdemo/build/crashdemo.exe
asmdbg ui examples/crashdemo/asmdbg.toml
```

## Desenvolvimento

```
python -m venv .venv && .venv/Scripts/python.exe -m pip install -e .[dev]
.venv/Scripts/python.exe -m pytest                 # tudo (gdb/gcc/Brick Smash: testes pulam se faltarem)
dotnet build ui/AsmdbgUI -c Release
```

Histórico, decisões e estado de cada fase: `docs/CONTINUIDADE.md`.
