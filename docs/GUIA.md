# asmdbg — guia completo

Apresentação e download: [README](../README.md).

Analisador estático e depurador para projetos **NASM + C x86-64** (Windows/MinGW e Linux/elf64).
Nasceu de bugs reais de um jogo em NASM + C + SDL3: chamadas com RSP desalinhado que só quebram lá dentro de
uma biblioteca C, registradores destruídos por `call`, ponteiro no lugar de valor, memória sem
tamanho que o NASM monta como byte.

Três peças:

- `asmdbg check` — análise estática (60 regras: pilha, flags, fluxo de controle, ABI, protótipos C, recursos, memória, higiene, includes, seções, montagem real, DOS .COM e o C julgado pelo gcc com `-Wall -Wextra -fanalyzer`).
- `asmdbg run` — executa sob o gdb e explica o crash (instrução, alinhamento, cadeia de chamadas
  atravessando asm, origem do ponteiro, DLLs carregadas e de onde vieram). Crash no C (ou numa
  função de DLL chamada pelo C): a linha do C, os valores das variáveis dela e o ponteiro que está
  NULL ou aponta para memória ilegível (`p->next->next`, `*p`, `a[i]`, ou o NULL passado para a
  função da DLL); `abort()` de um assert que falhou (com a condição), divisão inteira por zero e
  recursão sem fim são reconhecidos.
- `asmdbg ui` — interface desktop (Windows): abre a pasta do projeto (CMake) ou
  só o executável, compila, executa e depura.
- `asmdbg new` — novo projeto NASM + C (ou só C) com CMake pronto para Windows e/ou Linux (também pelo botão
  `Novo` da UI).
- `asmdbg tools` — ferramentas de build e depuração próprias (MinGW-w64 GCC + binutils + GDB, CMake,
  Ninja, NASM), baixadas uma vez com versão e SHA256 fixos.
- `asmdbg servers` — language servers do Modo Editor que o asmdbg baixa (`list`, `install clangd`, `install pyright`).
- `asmdbg docs` — documentação offline (manual do NASM, referência C do cppreference, SDL Wiki:
  SDL3, SDL3_ttf, SDL3_image, SDL3_mixer, Win32 básico de janelas e botões, documentos técnicos do MS-DOS
  2.0 e a lista de interrupções x86/MS-DOS de Ralf Brown), também na aba Docs da UI.

## Instalação

### Instalador (Windows, sem pré-requisitos)

`asmdbg-setup-0.8.0.exe` instala só para o usuário (sem administrador) em
`%LOCALAPPDATA%\Programs\asmdbg`, com atalho no Menu Iniciar e entrada em Aplicativos. Leva a UI
com o runtime do .NET, o TimeFlow (`TimeFlow.exe`, a janela das gravações; um duplo clique num arquivo
`.tflow` abre nele) e o núcleo em C (`asmdbg.exe`, que também é a linha de comando); compilador,
depurador, CMake, Ninja e NASM são baixados na primeira compilação e a documentação pelo botão da aba
Docs. O instalador pede o aceite da EULA (`LICENSE.md`). Modo
silencioso: `asmdbg-setup-0.8.0.exe /S [/D=pasta] [/noshortcut]`; usar `/S` é aceitar a EULA.

Desinstalar: pela entrada em Aplicativos ou pelo `uninstall.exe` da pasta instalada (`/S` = sem
perguntar). Ele apaga tudo o que o asmdbg pôs no computador: a pasta do programa,
`%LOCALAPPDATA%\asmdbg` (ferramentas, language servers, documentação, configurações e as gravações temporárias), o
atalho, a entrada em Aplicativos e a associação dos arquivos `.tflow`. Os seus projetos e as gravações
salvas por você não são tocados.

Montar o instalador a partir do repositório (precisa do SDK .NET 10 e do toolchain do asmdbg para
compilar o núcleo): `python tools/build_dist.py` -> `dist/asmdbg-setup-0.8.0.exe`.

### A partir do repositório

Requisitos: o núcleo em C compila com o próprio toolchain do asmdbg (`core/`, ver
`docs/ESTILO_C.md`, seção 12) e gera `build/core-release/asmdbg.exe`; a UI acha esse executável
subindo a partir da pasta dela. Para a UI: SDK .NET 10. Python 3.11+ só para os testes (pytest) e
para montar o instalador: a versão Python do asmdbg (`asmdbg/`) ficou no repositório como oráculo
dos testes diferenciais e não vai mais no instalador. Compilador, gdb, CMake, Ninja e NASM não
precisam estar instalados: `asmdbg tools install` (ou o primeiro Executar da UI) baixa as próprias
do asmdbg para `%LOCALAPPDATA%\asmdbg\toolchain` (~320 MB baixados, ~830 MB instalados):

| Pacote | Versão | Licença |
|---|---|---|
| WinLibs MinGW-w64 UCRT (GCC, binutils, GDB) | GCC 16.2.0, binutils 2.47, GDB 18.1, r3 | GPL-3.0+ (runtime do GCC com exceção), mingw-w64 ZPL |
| CMake | 4.5.1 | BSD-3-Clause |
| Ninja | 1.13.2 | Apache-2.0 |
| NASM | 3.02 | BSD-2-Clause |

O asmdbg usa só esse conjunto, nunca o que estiver no PATH: o build não muda conforme o que
estiver instalado na máquina. Licenças e links do fonte das
versões GPL ficam em `%LOCALAPPDATA%\asmdbg\toolchain\licenses`.

```
asmdbg tools status            # o que foi achado e o que falta
asmdbg tools install           # baixa o que falta (SHA256 conferido) e extrai
asmdbg tools configure [pasta] # cmake -G Ninja -B cmake-build-debug com as ferramentas do asmdbg
asmdbg tools build [pasta] [--clean]  # --clean apaga a pasta de build e configura do zero
```

### Novo projeto

```
asmdbg new NOME [--dir PASTA] [--platform windows|linux|both] [--main asm|c|only-c] [--wrapper]
                [--gui | --com] [--no-sample] [--platform-inc] [--git] [--no-toml]
```

Cria `PASTA/NOME` com `CMakeLists.txt`, `src/` (todo `.asm` e `.c` de lá entra no build sem editar o
CMake: `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)`) e, conforme as opções, `includes/platform.inc`
(o que muda entre os sistemas), `wrapper/wrapper_sysv.c` e `asmdbg.toml`:

- Windows: objetos win64, `-DWIN32`; Linux: elf64, DWARF e `-z noexecstack` no link.
- `--platform-inc` (botão platform.inc, com ⓘ explicando): `includes/platform.inc` com `bits 64`,
  `default rel`, `EXTCALL(f)` (no Linux `f wrt ..plt`, porque o gcc gera PIE por padrão),
  `.note.GNU-stack` e as macros de ABI abaixo. Opcional; o exemplo usa, então vem junto com ele.
- Sem wrapper o asm usa a ABI da plataforma, com `ARG1..ARG4` e `SHADOW` em `platform.inc` para o
  mesmo código servir nos dois sistemas. Com `--wrapper` o asm usa SysV nos
  dois; no Windows chama C pelas funções `*_sysv` do wrapper (só compilado no Windows) e o `main` em
  asm usa `SYSV_BRIDGE_ENTER/LEAVE` (guarda rdi, rsi e xmm6-xmm15, que a Win64 manda preservar).
- `--no-sample`: projeto em branco, sem nenhum código: só a configuração de build (CMake,
  `.gitignore`, `asmdbg.toml`) e os fontes vazios já ligados no CMake (`src/main.asm`, ou
  `src/main.c` + `src/NOME.asm`, e `wrapper/wrapper_sysv.c` com wrapper). O primeiro build só linka
  depois que você escrever o `main`. Com `--platform-inc` o `.asm` vem só com o `%include`. Com
  exemplo, imprime uma linha com `puts`.
- `--main only-c` (botão Novo: Código "só C", com ⓘ): projeto só em C, sem NASM: `CMakeLists.txt`
  com `LANGUAGES C`, `src/main.c` (exemplo: `puts` no CLI, a janela do SDL3 no GUI; em branco: vazio)
  e um `asmdbg.toml` com `sources = []`. Wrapper e platform.inc não se aplicam. Abrir a pasta (com ou
  sem `asmdbg.toml`), compilar, executar e depurar (breakpoint no `.c`, passos, registradores,
  avaliar) funcionam como nos outros; a análise estática não se aplica (as regras leem o assembly) e
  a Saída diz isso ao abrir. Qualquer pasta CMake só com `.c` abre do mesmo jeito.
- `--gui` (botão Novo: Tipo "GUI (SDL3)"): projeto com SDL3 3.4.22. No Windows o CMake baixa o pacote
  oficial de desenvolvimento para MinGW (FetchContent, SHA256 fixo, uma vez por pasta de build) e
  copia a `SDL3.dll` para o lado do exe; no Linux usa o SDL3 do sistema e, se não houver, compila o
  fonte oficial (também com SHA256; sem headers de X11/Wayland o configure avisa o que instalar).
  O exemplo abre uma janela em branco com o laço de eventos (`SDL_Init`,
  `SDL_CreateWindowAndRenderer`, `SDL_PollEvent` até `SDL_EVENT_QUIT`, desenho, `SDL_Delay`,
  destruir e `SDL_Quit`); constantes e externs ficam em `includes/sdl.inc` (com wrapper, os
  `*_sysv` de `wrapper/wrapper_sysv.c`). Argumentos 5 e 6 sem wrapper: macros `SET_ARG5`/`SET_ARG6`
  (pilha na Win64, r8/r9 no SysV).
- `--com` (botão Novo: Tipo "DOS .COM", com ⓘ explicando): programa MS-DOS de 16 bits no formato .COM.
  Gera só `src/main.asm` (com exemplo: `bits 16`, `org 100h` e uma linha impressa pelo INT 21h/09h;
  sem exemplo: vazio), `.gitignore` e o `asmdbg.toml` com `target = "com"`, que marca o projeto (vem
  sempre). Sem CMake, C, linker, plataforma, wrapper ou platform.inc. Compilar
  (ou `asmdbg tools build`) roda `nasm -f bin -o build/NOME.com src/main.asm`; Executar e Sem depurar
  compilam e rodam o .COM no emulador de DOS do próprio asmdbg (ver "Depurar programas DOS"). Erros do
  NASM vão para a aba Erros. A análise roda as regras de DOS (DOS001–DOS006: string sem `$` no INT
  21h/09h, AH não carregado, push/pop desequilibrado, programa sem saída para o DOS, segmento errado,
  código caindo nos dados; no .EXE também DS ainda no PSP e `ret`/`int 20h` no programa principal) e as que não dependem de arquitetura (montagem real com `-f bin`, includes,
  símbolos); as de pilha, ABI e fluxo do x86-64 ficam de fora. Só o NASM é
  necessário (o asmdbg oferece baixar só ele). F1 num `.asm` procura no NASM e na documentação do DOS.
- `--exe` (botão Novo: Tipo "DOS .EXE"): programa MS-DOS de 16 bits no formato .EXE (MZ), com segmentos
  separados de código, dados e pilha e vários `.asm`. O `asmdbg.toml` traz `target = "exe"`. Compilar
  monta cada fonte de `sources` com `nasm -f obj` (em `build/obj/`) e o linker do próprio asmdbg liga os
  objetos, na ordem de `sources`, em `build/NOME.exe`, com `build/NOME.map` ao lado (segmentos, públicos,
  entrada e pilha). O programa começa no label `..start`; a pilha é o segmento declarado com
  `segment NOME stack` (SS:SP no fim dele). O linker junta segmentos públicos de mesmo nome e classe,
  aceita grupos (`group`), `global`/`extern` entre os fontes, `call far`, `seg` e ponteiros far
  (viram relocações do MZ). O exemplo carrega DS com o segmento dos dados e imprime pelo INT 21h/09h.
  O linker também roda sozinho: `asmdbg link a.obj b.obj -o prog.exe` (com `--map`/`--no-map`) e
  `asmdbg link --info arquivo.obj|.exe` mostra segmentos, símbolos, cabeçalho MZ e relocações. Manual
  completo (diretivas, ordem dos segmentos, grupos, `common`, correções, mapa, mensagens e limites):
  [docs/LINKER.md](LINKER.md).

O primeiro Executar da UI configura (`cmake -G Ninja`), compila e roda. No Linux: `cmake -S . -B
build-linux -G Ninja && cmake --build build-linux`.

A pasta de build é a `cmake-build-debug`. Se ela já foi configurada com outro compilador (por
outra IDE, por exemplo), o asmdbg não mexe nela e usa `cmake-build-asmdbg`.

O configure sempre usa as ferramentas do asmdbg, mesmo que o `CMakeLists.txt` fixe as de outra IDE:
`gcc`, `g++` e `windres` do toolchain. Os recursos `.rc` são compilados por
`asmdbg/toolchain/rcwrap.py`, porque o `windres` não aceita caminho de include com espaço
(`C:/Meus Projetos/...`): o script pré-processa com o `gcc` e depois chama o `windres`. A regra fica
no `asmdbg-rules.cmake` da pasta de build. Se o projeto traz o SDL_ttf com as fontes do FreeType em
`external/` (submódulos baixados), o configure liga `SDLTTF_VENDORED`: o toolchain do asmdbg não tem
FreeType instalado.

```
git clone <repositorio> asmdbg
cd asmdbg
pipx install .            # ou: python -m pip install .
python -m asmdbg ui --build # compila e instala a UI em %LOCALAPPDATA%\asmdbg\ui (uma vez)
```

Variáveis opcionais: `ASMDBG_TOOLCHAIN_DIR` (pasta das ferramentas), `ASMDBG_SERVERS_DIR` (pasta dos language servers), `ASMDBG_GDB` (gdb), `ASMDBG_UI` (executável da UI), `ASMDBG_PYTHON`
(Python usado pela UI), `ASMDBG_GCC` (só para montar o exemplo).

## Configuração (`asmdbg.toml`)

Sem `asmdbg.toml` a UI detecta o projeto sozinha a partir da pasta (fontes `.asm`, `-DWIN32`
do CMakeLists, wrappers `sysv_abi`, headers em `external/*/include`, executável mais novo em
`cmake-build-*`; externs da libc comum e das bibliotecas que o CMakeLists liga, hoje SDL3 -> `SDL_*`). Para a linha de comando, ou para fixar a configuração:

```toml
sources = ["src/*.asm"]          # ou build_dir = "cmake-build-debug" (compile_commands.json)
defines = ["WIN32"]
nasm_flags = ["-g", "-Fcv8"]     # flags de debug do build; o BLD001 monta cada unidade com elas
include_dirs = ["includes"]
cwd = "cmake-build-debug"        # diretório de trabalho do NASM
entry_points = ["main"]
default_abi = "win64"            # externos sem regra
internal_abi = "sysv"            # funções asm do projeto
c_sources = ["wrapper/wrapper_sysv.c"]
c_include_dirs = ["external/SDL/include"]
known_externs = ["printf"]
program = "cmake-build-debug/MeuJogo.exe"

[[abi_rule]]                     # vale para externos e para funções asm do projeto
match = "main"                   # main é chamada pela CRT: ABI da plataforma
abi = "win64"

[[abi_rule]]
match = "*_sysv"
abi = "sysv"

[types]                          # tipo C do conteúdo de um símbolo, quando a inferência não basta
# ScoreValueOutput = "TTF_Text*"

[suppress]                       # "arquivo:alvo" = "ID[,ID]"; alvo = * | linha | função | objeto
# "src/orb.asm:Continue" = "STK004"   # todos os saltos para o label Continue
# "src/render.asm:212" = "MEM007"      # acesso parcial intencional nesta linha
# "src/*.asm:printf" = "HYG003"        # arquivo aceita glob
```

O objeto de um achado (registrador, extern, label, campo/array) aparece na especificação de
cada regra. Chave de `[suppress]` sem `:` ou com ID inexistente é erro de configuração (exit 2).


## Uso

```
asmdbg check --config asmdbg.toml [--root PASTA] [--format text|json|sarif] [-o arquivo]
asmdbg run   --config asmdbg.toml programa.exe [args...]     # exit 3 = crash explicado
asmdbg run   --check-alignment --config asmdbg.toml programa.exe
asmdbg ui    [PASTA | asmdbg.toml | programa.exe]
asmdbg docs  build [--offline] [--only nasm|c|sdl|win32|msdos|rbil] # baixa (versão e SHA256 fixos) e indexa
asmdbg docs  search TEXTO   |   asmdbg docs page nasm/5.6
```

A documentação fica em `%LOCALAPPDATA%\asmdbg\docs` (outra pasta: `ASMDBG_DOCS_DIR` ou `--dir`),
nada vai para o repositório. Depois do `build` funciona sem rede. Fontes, versões, SHA256 e
licenças: página "Licenças" da aba Docs.

`check` sai com 0 (limpo), 1 (achados) ou 2 (erro). O SARIF abre no VS Code (extensão SARIF
Viewer) e em outros leitores de SARIF.

### Regras

Especificação completa (definição, onde reporta, o que não reporta, supressão, corpus):
`docs/REGRAS.md`.

| ID | Sev. | Título | Como corrigir |
|---|---|---|---|
| STK001 | erro | call com RSP desalinhado | Ajuste a pilha antes do call (sub rsp, 8 ou um push a mais) para que RSP fique múltiplo de 16; corrija no ponto de origem da cadeia. |
| STK002 | aviso | alinhamento correto por acaso (dois erros se anulam) | Corrija a entrada desalinhada (o call em 'related') e remova o ajuste local que a compensa, juntos. |
| STK003 | erro | profundidade de pilha diferente entre caminhos | Faça cada push/sub ter o pop/add correspondente em todos os caminhos antes do ret ou da junção. |
| STK004 | aviso | salto para label de outra função | Duplique o trecho comum como label local da função ou transforme-o em função chamada com call. |
| STK005 | erro | call Win64 sem shadow space de 32 bytes | Reserve pelo menos 32 bytes (sub rsp, 32 + alinhamento) antes de chamar funções Win64. |
| STK006 | aviso | análise de pilha inconclusiva (salto indireto ou RSP dinâmico) | Realinhe RSP com and rsp, -16 e restaure por rbp/leave, ou torne o destino do salto direto. |
| STK007 | erro | escrita sobrescreve endereço de retorno salvo | Reserve espaço com sub rsp antes de escrever argumentos/locais e use deslocamentos dentro dele. |
| STK008 | aviso | escrita abaixo da área de pilha reservada | Reserve a área com sub rsp antes de escrever; abaixo de RSP o próximo call ou interrupção sobrescreve o dado. |
| FLAGS001 | aviso | salto condicional usa flags sobrescritas | Mova o CMP/TEST para logo antes do Jcc ou a instrução intermediária para antes da comparação. |
| FLAGS002 | aviso | salto condicional com resultado já determinado | Troque o salto sempre tomado por jmp, remova o nunca tomado, ou corrija a condição que deveria ser testada. |
| ABI001 | erro | callee-saved alterado sem restaurar | Salve o registrador na entrada (push ou mov para a pilha) e restaure antes de cada ret. |
| ABI002 | erro | caller-saved usado após call como se preservado | Recarregue o valor depois do call ou guarde-o num registrador callee-saved/na pilha antes. |
| ABI003 | erro | direction flag ativo em call ou retorno | Execute cld depois da operação de string com std e antes de qualquer call/ret. |
| ABI004 | erro | XMM6-XMM15 não preservado pela função Win64 | Salve xmm6-xmm15 usados com movdqu/movaps na pilha e restaure antes do ret. |
| PRT001 | erro | argumento com valor de outro parâmetro/tipo incompatível | Passe em cada registrador de argumento o valor do tipo que o protótipo C pede. |
| PRT002 | erro | nível de ponteiro trocado (valor vs endereço) | Use lea para passar o endereço do símbolo e mov para passar o conteúdo, conforme o nível do parâmetro. |
| PRT003 | erro | int/float no banco de registradores errado | Passe float/double em xmm (movss/movsd) e inteiros/ponteiros nos registradores inteiros da ABI. |
| PRT004 | erro | retorno testado com largura errada | Teste a largura do tipo de retorno: al para bool, eax para int, rax para ponteiro/int64. |
| RET001 | erro | retorno indefinido em algum caminho | Defina rax em todos os caminhos até o ret (ex.: xor eax, eax no caminho de erro) e documente o contrato. |
| REG001 | aviso | valor escrito em registrador nunca lido | Remova a instrução ou use o valor onde ele era esperado (às vezes o registrador errado foi lido depois). |
| RES001 | aviso | resultado de função falível ignorado ou usado sem verificação | Teste o ponteiro (test rax, rax / jz erro) logo após o call e trate a falha antes de usá-lo. |
| RES002 | aviso | recurso criado sem liberação correspondente no projeto | Chame a função que libera esse tipo de recurso no encerramento (ou antes de recriá-lo). |
| CFG001 | erro | execução continua além do fim da seção de código | Termine o caminho com ret ou jmp para a continuação pretendida. |
| CFG002 | aviso | função cai na função seguinte sem ret | Termine a função com ret/jmp, ou faça a continuação explícita com jmp/call. |
| CFG003 | aviso | código inalcançável | Remova o trecho ou ligue-o ao fluxo (o salto que deveria chegar nele pode estar errado). |
| CFG004 | aviso | salto para a instrução seguinte | Remova o salto; se havia intenção de pular algo, o alvo está errado. |
| MEM001 | erro | escrita maior que o símbolo | Use a largura do símbolo (byte/word/dword) ou aumente a declaração. |
| MEM002 | erro | leitura maior que o símbolo | Leia com a largura do símbolo (movzx/movsx para estender) ou aumente a declaração. |
| MEM003 | erro | acesso com offset constante fora do símbolo | Corrija o deslocamento ou a largura para ficar dentro do símbolo. |
| MEM004 | erro | operando de memória sem tamanho: NASM assume byte | Escreva o tamanho explícito (byte/word/dword/qword) igual ao da declaração. |
| MEM006 | erro | acesso ultrapassa campo de estrutura ou elemento de array | Use a largura do campo/elemento declarado ou corrija o deslocamento. |
| MEM007 | aviso | acesso parcial a campo de estrutura | Acesse o campo inteiro (movzx/movsx para ler parte com extensão) ou suprima se for intencional. |
| MEM008 | erro | acesso SIMD alinhado com endereço desalinhado | Alinhe o endereço a 16 bytes (ajuste da pilha/área local) ou use a forma não alinhada (movups/movdqu). |
| MEM010 | aviso | acesso usa registrador diferente do índice escalado | Use no endereço o mesmo registrador que foi multiplicado pelo tamanho do elemento. |
| MEM011 | aviso | índice vindo de dado sem verificação de limites | Compare o índice com o número de elementos (cmp idx, N / jae erro) antes de indexar a tabela. |
| DIV001 | aviso | divisor vindo de variável sem verificação de zero | Teste o divisor (test reg, reg / jz) antes de div/idiv ou garanta que a variável nunca é zero. |
| LOOP001 | aviso | contador de laço em memória chega com a sobra de outra contagem | Reinicie o contador logo antes do laço (mov dword [contador], 0), e não só num dos caminhos que chegam a ele: o valor inicial do .bss/.data só vale na primeira vez. |
| HYG001 | erro | extern sem definição no projeto nem em bibliotecas | Defina o símbolo (global no .asm certo), corrija o nome ou declare-o em known_externs se vier de biblioteca. |
| HYG002 | aviso | %define apontando para símbolo não declarado | Corrija o nome no %define ou declare o símbolo de destino (extern/label). |
| HYG003 | aviso | extern não usado | Remova a declaração extern. |
| HYG004 | aviso | global sem definição correspondente | Defina o label na mesma unidade ou remova o global (e declare extern onde ele é definido). |
| HYG005 | aviso | label NASM sem dois-pontos | Acrescente ':' ao label (ou corrija a instrução que foi lida como label). |
| HYG006 | aviso | dado definido e nunca referenciado | Remova o dado ou use-o onde ele deveria ser usado. |
| HYG007 | aviso | dado escrito e nunca lido | Remova as escritas e o dado, ou leia-o onde o valor deveria ser usado. |
| HYG008 | aviso | função do wrapper C nunca chamada | Remova a função do wrapper ou chame-a onde ela era necessária. |
| HYG009 | aviso | label local com o nome de um global de outra unidade | Se é a mesma variável/função, apague a definição local e declare extern no arquivo; se é outra, renomeie. Com o mesmo nome, o arquivo usa a cópia local e quem declara extern usa a global: o que um grava o outro não vê. |
| INC001 | aviso | include sem guarda incluído mais de uma vez | A correção é no próprio arquivo .inc acusado, não no .asm que faz o %include: envolva TODO o conteúdo do .inc numa guarda. Antes da primeira linha de código (comentários podem ficar acima) escreva %ifndef NOME_INC e, logo abaixo, %define NOME_INC; depois da última linha do arquivo escreva %endif. NOME_INC é só uma marca de “já incluído”: não precisa de valor nem é usado em outro lugar; use o nome do arquivo em maiúsculas (types.inc → TYPES_INC). Na primeira inclusão a marca é criada; nas seguintes o %ifndef é falso e o NASM pula o arquivo inteiro. |
| INC002 | aviso | include com dados ou código em várias unidades | Defina o dado/código num único .asm (global) e deixe no include só extern, equ, struc e macros. |
| SEC001 | aviso | seção desconhecida no win64 vira seção de código | Use section .rdata para constantes ou section .data para dados alteráveis (os dois nomes montam também no elf64); no win64 um nome que o NASM não conhece, como .rodata, vira seção de código executável. |
| SEC002 | aviso | dados caem na .text por falta de diretiva section | Escreva section .data (ou .rdata para constantes, .bss para res*) logo antes dos dados; se eles vêm de um .inc, coloque a diretiva dentro do próprio .inc, para não depender da seção ativa no ponto do %include. |
| BLD001 | erro | o NASM não monta a unidade com as flags do build | Corrija o erro apontado; se o NASM caiu sem mensagem só com -g/-F (debug), deixe a .text como única seção executável da unidade (SEC001) ou tire dela os dados que vêm de include (SEC002). |
| DOS001 | erro | string do INT 21h/09h sem '$' | Termine a string com "$" (ex.: db "Ola", 13, 10, "$"); para imprimir um '$' use a função 02h caractere a caractere ou a 40h com o tamanho. |
| DOS002 | erro | INT 21h sem a função carregada em AH | Carregue a função em AH (mov ah, NNh) logo antes de cada int 21h; o valor que estava em AH foi trocado pelo resultado da instrução ou interrupção anterior. |
| DOS003 | erro | push/pop desequilibrado antes do ret | Faça cada push ter o pop correspondente em todos os caminhos antes do ret (ou da junção); com pilha a mais, o ret volta para o valor empilhado e não para quem chamou. |
| DOS004 | erro | programa .COM termina sem INT 21h/4Ch ou INT 20h | Termine o programa principal com mov ax, 4C00h / int 21h (ou int 20h, ou ret com a pilha do início) antes dos dados e das sub-rotinas. |
| DOS005 | erro | variável acessada com segmento que não é o do programa | Restaure o segmento antes de acessar as variáveis do programa (push ds / pop ds em volta do trecho, ou push cs / pop ds), ou use o prefixo cs: no acesso. |
| DOS006 | erro | execução cai nos dados | Termine a rotina com ret ou jmp antes dos dados e corrija o salto que aponta para um label de dados. |
| CC001 | aviso | aviso do compilador C | Corrija o trecho do .c que o gcc aponta; se o aviso não se aplica, suprima pela opção do gcc (ex.: "main.c:-Wunused-parameter" = "CC001"). |
| CC002 | aviso | problema achado pelo analisador do gcc (-fanalyzer) | Siga o caminho em 'related' (onde o valor nasce até onde dá errado) e corrija o ponto que falta: liberar, conferir NULL, inicializar ou limitar o tamanho. |
| CC003 | erro | fonte C não compila | Corrija o erro que o gcc aponta na linha; erros seguintes costumam ser efeito do primeiro. |

## Interface desktop

Três temas: Synthwave (padrão), Light e Dark, escolhidos em Menu → Configurações. A troca vale na próxima vez que
o asmdbg abrir, e o TimeFlow segue o mesmo tema. Light e Dark não têm sol, grade nem brilhos.

O Synthwave é o visual "Outrun + Vetor" (mockup em `docs/design/asmdbg Synthwave Layouts v2.html`,
direção E). Fontes embutidas: Orbitron e JetBrains Mono (SIL OFL, licenças em
`ui/AsmdbgUI/Fonts/`). Ícone: `ui/AsmdbgUI/asmdbg.ico`, gerado por `ui/make_icon.ps1`.

- Topo: sol listrado que reage ao estado (parado / executando / crash / sem processo; só no Synthwave), botões em
  grupos (os rótulos viram só ícone quando falta largura; a dica mostra o nome e o atalho) e a
  pílula de estado.
- Esquerda: Arquivos (só o código, com o número de achados de cada um), Funções e Projeto (todas
  as pastas e arquivos do disco; `.git` fica de fora). Na aba Projeto, clique abre o arquivo (o que
  não é texto abre no programa padrão do Windows) e o botão direito tem novo arquivo, nova pasta,
  renomear (F2, o nome é editado na própria linha), excluir (Del, vai para a Lixeira), copiar
  caminho e mostrar no Explorer. Editores abertos e breakpoints acompanham o arquivo renomeado;
  criar, renomear ou excluir código recarrega o projeto e refaz a análise. Se o `CMakeLists.txt` ou
  o `asmdbg.toml` listar o arquivo pelo caminho antigo, a Saída avisa (a lista não é reescrita).
  Na aba Arquivos o botão direito também renomeia, exclui e mostra o arquivo na aba Projeto.
  Centro: código
  com breakpoints na margem (clique), linha atual, achados do analisador marcados (passe o mouse
  para ver a mensagem e a cadeia) e, na linha atual e na anterior, o valor dos registradores
  citados (`ecx = 0x3a`).
- Direita: registradores em blocos (destaque magenta = mudou; RSP com o resto mod 16), flags, XMM
  como floats, anel de RSP mod 16, pilha de chamadas que atravessa funções asm (o gdb sozinho
  para no primeiro frame asm) e a coluna "Pilha · RSP" (torre por frame, com endereços de
  retorno e células alinhadas em 16).
- Abaixo: achados (com "como corrigir"; filtro por severidade com a contagem de cada uma e
  ordenação por severidade, ID, arquivo:linha, função ou mensagem clicando no cabeçalho),
  variáveis do C, saída do programa, terminais, disassembly, pilha em memória (por
  frame, com alinhamento e endereços de retorno), memória tipada (variável do C, `simbolo` ou
  `simbolo@Struc`), console gdb, DLLs carregadas (as de fora do sistema em laranja), explicação
  do crash e verificação de alinhamento em runtime.
- Aba `Variáveis`: argumentos (em ciano) e variáveis locais do C no frame escolhido na pilha de
  chamadas, com tipo e valor; Enter ou duplo clique abre structs, unions, arrays e ponteiros (os
  membros de union/struct anônima aparecem no lugar dela, como o C os nomeia). O que estava aberto
  continua aberto nos próximos passos dentro da mesma função, e o valor que mudou desde a parada
  anterior fica em destaque. Clique direito: "Ver na memória (tipos do C)" mostra na aba Memória
  cada campo com deslocamento, tipo, tamanho e valor, mais os bytes do objeto (de um ponteiro, o
  objeto apontado). A aba Memória aceita a expressão C direto (`bola`, `p->pos`, `v[3]`). Frames C
  acima de uma função asm sem informação de desempilhamento (achados pela pilha do asm) não têm
  variáveis: o gdb não sabe reconstruir os registradores deles.
- Aba `Terminal`: um ou mais terminais, cada um numa aba, sempre abertos na pasta do projeto. O `+` abre o primeiro shell
  instalado, nesta ordem: PowerShell 7, Windows PowerShell, CMD; o `▾` ao lado deixa escolher. Ctrl+' (a tecla à esquerda do 1)
  vai do código para o terminal e volta; Ctrl+Shift+' abre outro terminal.
  - Com o cursor no terminal, as teclas são do shell, inclusive Ctrl+S, Ctrl+F, F1 e Esc. Continuam do asmdbg: F5, F6, F10 e F11
    (com ou sem Shift e Ctrl), Ctrl+Shift+F, Shift+Alt+Enter e Alt+F4.
  - Copiar: selecione com o mouse (clique duplo pega a palavra, triplo a linha) e Ctrl+C; sem seleção, Ctrl+C interrompe o
    programa. Colar: Ctrl+V. O botão direito tem Copiar, Colar e Selecionar tudo. Quando um programa usa o mouse, segure Shift
    para selecionar.
  - A roda do mouse e Shift+PgUp/PgDn andam no histórico (10 mil linhas); digitar volta ao fim.
  - `exit` fecha a aba. Se o shell terminar com erro, ela fica aberta com o código de saída, e Enter fecha. Fechar a aba ou o
    asmdbg encerra o que estiver rodando no terminal, sem perguntar.
  - Ao abrir outro projeto, os terminais abertos continuam na pasta em que estavam, e a aba passa a mostrar o nome dela.
  - As 16 cores do terminal seguem o tema, e um texto com pouco contraste é clareado ou escurecido até ficar legível.
- Modo Editor: abre qualquer pasta, em qualquer linguagem, só para editar. Fica no ▾ do botão `Projeto`
  (`Abrir no Modo Editor…`, Ctrl+Shift+O) e na tela inicial; os projetos recentes lembram o modo em que cada pasta foi aberta.
  - Ficam a árvore da pasta, as abas de arquivos, a busca e os terminais. Compilar, executar, depurar, analisar e gravar não
    existem nesse modo. Para voltar, abra um projeto (Ctrl+O).
  - Autocompletar, erros, dica do mouse e F12 vêm de um language server, um programa separado para cada linguagem. O asmdbg liga
    o server quando você abre o primeiro arquivo da linguagem, e a barra de status mostra o estado dele (um clique ali abre a
    configuração).
    - Autocompletar: aparece ao digitar ou com Ctrl+Espaço; Enter ou Tab aceita, e o import que o item precisar entra junto.
      Ctrl+Shift+Espaço mostra os parâmetros da chamada.
    - Erros, avisos e lints: sublinhados no texto e juntos na aba Achados, com ou sem salvar. Os botões do alto filtram por gravidade, e a
      coluna Origem diz quem achou.
    - Correções rápidas: Ctrl+. na linha, ou botão direito no achado. O arquivo muda no editor e não é salvo; Ctrl+Z desfaz.
    - Suprimir: botão direito no achado (nesta linha, no arquivo ou no projeto inteiro). Fica em `.asmdbg/lints.json` da pasta, que pode ir
      para o Git; sem nenhuma supressão, o arquivo não existe. O mesmo menu abre a página da regra, quando o server informa uma.
    - F12 vai à definição, Shift+F12 lista os usos, Alt+← volta.
  - Lint à parte, junto com o server da linguagem: ruff em Python, e ESLint em JavaScript e TypeScript (só em projeto com `eslint.config.*` ou
    `.eslintrc` e o pacote `eslint`). As regras ficam no arquivo de cada um (`ruff.toml`, `eslint.config.js`…); ao salvar esse arquivo no asmdbg,
    o lint reinicia com as regras novas.
  - Menu → `Language servers…` mostra o que cada linguagem usa, e o botão `Baixar e instalar` instala o server ali mesmo, em
    `%LOCALAPPDATA%\asmdbg\servers`. Ali também se define outro comando, desliga ou reinicia.
    - C e C++, Rust, Lua, TOML, CMake, Markdown e ruff: programa pronto do projeto oficial, com versão e SHA256 fixos.
    - Python, JavaScript e TypeScript, HTML, CSS, JSON, YAML, PHP, Shell, Dockerfile e ESLint: vêm do npm, com versão fixa. O asmdbg baixa um
      Node.js só dele (39 MB, uma vez); o Node.js e o npm que você tiver não mudam.
    - C# e Go: instalados com o SDK da linguagem, que o server também usa. Sem o SDK, o botão abre a página dele.
    - Java, Dart, Swift, Zig e Ruby: dependem do SDK da linguagem; o botão abre a página oficial, e o asmdbg acha o server no PATH.
  - Na primeira vez em cada pasta, o asmdbg pergunta se pode ligar os language servers, porque alguns executam código da própria
    pasta. O Sim fica lembrado; com Não, o resto do editor funciona igual.
  - Sem server, a cor de sintaxe continua, e F12 avisa o que falta. Arquivos com mais de 4 milhões de caracteres ficam sem server.
  - Botão `Navegador` (Ctrl+F5), que só existe nesse modo: salva o que mudou e abre no navegador padrão o endereço do projeto ou, sem
    endereço, o `.html` atual. No ▾, `Endereço do projeto…` guarda o endereço da pasta (basta `3000` para `http://localhost:3000/`;
    vazio apaga) e `Abrir este .html` mostra o arquivo do editor mesmo com um endereço definido. O asmdbg não liga o servidor do seu
    projeto: faça isso no terminal.
  - Cor de sintaxe, comentar (Ctrl+/) e recolher blocos seguem a linguagem, reconhecida pelo nome do arquivo: C, C++, C#, Java,
    Kotlin, Swift, Dart, Go, Rust, Zig, JavaScript, TypeScript, Python, Ruby, PHP, Lua, Shell, PowerShell, Batch, SQL, HTML, XML, CSS,
    JSON, YAML, TOML, INI, Markdown, CMake, Makefile, Dockerfile, GLSL/HLSL e NASM. Os outros abrem como texto.
  - A barra de status mostra linha e coluna, linguagem, codificação e quebra de linha, também no modo foco.
  - A busca (Ctrl+Shift+F) lê todos os arquivos de texto da pasta, menos `.git`, `.hg`, `.svn`, `.vs`, `.idea`, `node_modules`,
    `__pycache__` e `.venv`.
- Codificação: o arquivo é salvo como foi lido (UTF-8 com ou sem BOM, UTF-16 com BOM ou Windows-1252). Se você digitar um caractere
  que o Windows-1252 não tem, ele passa a UTF-8, com aviso.
- Botão `Registradores` (barra de cima): mapa interativo dos registradores x86-64, com o conteúdo de
  `docs/register-map.jpeg` (GPR e seus aliases de 32/16/8 bits, R8–R15, notas, SIMD XMM/YMM/ZMM com
  um registrador vetorial por vez, escolhido em ◀ ▶ (0–31), K0–K7, MXCSR, RIP, RFLAGS, segmentos, CR, DR, x87, referência rápida,
  comportamento e disponibilidade). Passar o mouse acende a família inteira (RAX/EAX/AX/AH/AL);
  clicar mostra os bits que o nome ocupa, observações (zera/preserva, REX, uso implícito), o papel
  na Win64 e na SysV e, com o programa parado, o valor atual fatiado (AH de RAX, flags do RFLAGS).
  Os registradores vetoriais aparecem inteiros, em hex e lidos como float, double, int32 e int8: XMM0–15 e YMM0–15 e, se a CPU
  tiver AVX-512, XMM/YMM/ZMM0–31 e K0–K7. O que a CPU não tem aparece como "não disponível nesta CPU". O valor é o da
  thread parada agora, e não o de um frame acima na pilha.
  "Ir para" aceita rax, r10w, ah, xmm7, k1, st0, cr3. A janela fica aberta e acompanha as paradas.
- Botão direito num achado: suprimir só aquela linha, o objeto do achado no arquivo (registrador,
  extern, símbolo), a função, o arquivo inteiro ou a regra no projeto inteiro; copiar mensagem, ID
  ou arquivo:linha. As supressões vão para `.asmdbg/suppress.toml` na raiz do projeto (mesmo
  formato do `[suppress]`, vale também para `asmdbg check`; pode ser versionado). Os suprimidos
  somem da lista e das marcas no código; o botão "suprimidos (n)" mostra os suprimidos
  esmaecidos, e no botão direito de um deles fica "Remover supressão". Supressão escrita no
  `asmdbg.toml` aparece, mas só se remove editando esse arquivo.
- Barra de ações: ícone com o nome embaixo, em grupos por tarefa; a dica do mouse mostra o atalho. O ▾ ao lado de um
  botão tem as ações ligadas a ele: Projeto (`Abrir no Modo Editor…`, `Executável`, `Anexar`), Analisar (`Alinhamento`), Executar (`Sem depurar`,
  `Execução`) e Gravar (`Opções do Gravar`, `TimeFlow`). Em janela estreita somem primeiro os nomes dos botões
  secundários, depois as ações menos usadas vão para o menu ⋯. `Voltar`, `Voltar até` e `Tela DOS` só aparecem em
  projeto DOS, e `Navegador` só no Modo Editor.
- Modo foco (botão `Foco`, ao lado do `Menu`, ou Shift+Alt+Enter): deixa só o código e a barra de ações; o mesmo botão devolve os
  painéis como estavam. Compilar, executar e depurar continuam funcionando: um crash ou um build que falhou aparece
  como aviso no alto, e o painel com os detalhes já está aberto quando você sai do foco. Ctrl+Shift+F e Shift+F12
  saem do foco sozinhos, porque o resultado fica na aba Busca. A UI sempre abre fora do foco.
- Os vãos entre os painéis são arrastáveis (o tamanho fica salvo). Na barra de status,
  `decoração` (só no Synthwave) liga/desliga sol, grade, estrelas, horizonte e a tela de abertura, e
  `movimento` liga/desliga as animações; os dois também estão em Configurações (preferências em
  `%LOCALAPPDATA%\asmdbg\ui-settings.json`).
- Executar (F5, e também Reiniciar) funciona como o Debug de uma IDE: salva os arquivos alterados,
  confere as ferramentas (se faltar alguma, abre a aba Ferramentas e oferece o download), configura
  o CMake na primeira vez (`cmake -G Ninja`), roda `cmake --build` (só recompila o que mudou) e só
  então executa o executável que saiu do build; se a compilação falhar, mostra o erro em Saída e não
  executa. Sem `CMakeLists.txt` (`asmdbg.toml` ou só o executável) executa direto. `Compilar` é
  limpar e compilar: apaga a pasta de build do projeto (`cmake-build-…`), configura de novo e compila
  tudo. Opções de cache do CMake mudadas à mão nessa pasta se perdem: deixe-as no `CMakeLists.txt`.
- Menu (primeiro botão da barra): Configurações (tema e efeitos), Sobre o asmdbg (versão da interface e do núcleo, ferramentas baixadas, licenças) e Tela
  inicial: projetos recentes (os que sumiram do disco aparecem apagados), Novo projeto, Abrir
  projeto e Abrir no Modo Editor; abre sozinha quando a UI começa sem projeto.
- Configuração (botão `Debug`/`Release` na barra; clique alterna), salva em `.asmdbg/run.toml` (`build_type`); cada uma
  tem a pasta de build dela (`cmake-build-debug`/`cmake-build-release`, ou `cmake-build-asmdbg[-release]`
  quando a padrão foi configurada com outro compilador). Linha de comando: `asmdbg tools build --release`.
- Análise ao digitar: ~1 s depois de parar de digitar, o projeto é analisado com o texto ainda não
  salvo dos editores (no lugar do arquivo do disco, que não muda); os achados e as marcas aparecem
  na hora. Não roda com o programa executando.
- Recolher blocos: clique na coluna do marcador (à direita do número) na primeira linha do bloco, ou
  Ctrl+Shift+- / Ctrl+Shift++ (Ctrl+- / Ctrl++ do teclado numérico) no bloco do cursor. Blocos: função
  (label global até o próximo), `%macro`, `struc`, `section` e, no C, chaves. O bloco recolhido mostra
  "⋯ N linhas"; ir para uma linha escondida (busca, F12, parada do depurador) abre o bloco.
- Arquivo aberto alterado fora do asmdbg: sem alteração no editor, recarrega (mantém a linha); com
  alteração, a barra de status avisa que salvar sobrescreve.
- Autocompletar: a lista abre ao digitar 2 letras (ou `.` e depois de `call `/`jmp `), ou com
  Ctrl+Espaço; ↑/↓ escolhem, Enter/Tab aceitam, Esc fecha. Depende do lugar: começo da linha =
  instruções, diretivas e macros do projeto; depois de `call`/`jmp`/`jcc` = labels (os locais da
  função), funções, externs e as funções das bibliotecas que o projeto usa (C, SDL3, Win32, pela
  documentação offline); dentro de `[...]` = registradores, dados, equ e campos; `Struc.` = os
  campos dela; no C = palavras-chave, definições do projeto e funções/macros/tipos das bibliotecas.
  Assinatura: ao aceitar o alvo de um `call` (ou Ctrl+Shift+Espaço) aparece o protótipo com o
  registrador de cada argumento na ABI do alvo (SysV para `*_sysv`/regras do asmdbg.toml, senão a
  do projeto) e as notas (shadow space, variádica); no C abre com `(`, a vírgula avança o argumento
  destacado e `)` fecha.
- Navegação: F12 vai para a definição do nome sob o cursor (label, label local `.x` da função
  certa, global de outra unidade, `equ`, `struc` e campo `Struc.campo`, `%define`/`%macro`/
  `%assign`, função/`#define`/tipo em C); com mais de uma definição a lista vai para a aba Busca.
  Nome só declarado com `extern` (biblioteca): a barra de status avisa e F1 abre a documentação.
  Shift+F12 lista os usos na aba Busca (sem comentários; label local só dentro da função).
  Alt+← / Alt+→ voltam e avançam entre os pulos.
- Navegação no C: o nome é resolvido como o C resolve. Variável local e parâmetro vão para a
  declaração que vale ali (a do bloco mais interno) e os usos ficam no escopo dela; depois de `.`
  ou `->` é um membro de struct/union (casado só pelo nome, o asmdbg não conhece os tipos); uma
  função vai primeiro para o corpo e depois para os protótipos, uma variável global para a
  definição e depois para as declarações `extern`; `static` fica no próprio arquivo. Comentários
  e strings não contam. Função declarada no C e escrita no asm vai para o label do asm, e os usos
  de uma função ou variável global do C incluem as linhas do asm que a citam (e o F12 no `extern`
  do asm vai para a variável do C). Macros não são expandidas e `#if` não é avaliado.
- Erros do build: as mensagens do nasm, do gcc e do ld vão para a aba `Erros` (tipo, arquivo:linha,
  mensagem; notas do gcc juntas do erro). Enter ou duplo clique abre o arquivo na linha; o editor
  marca a margem e sublinha a linha (vermelho = erro, amarelo = aviso; o texto aparece ao passar o
  mouse). `undefined reference` sem linha vai para o fonte do objeto e para a linha do `call` do
  símbolo. A lista é refeita a cada build e some quando o build passa sem aviso. Ao salvar (ou
  recarregar do disco) um arquivo, os erros dele saem da lista: eram do texto antigo; erro de NASM
  que continuar volta logo pelo analisador (BLD001) e o próximo build confere tudo de novo.
- O programa roda no console dele (janela própria): `scanf`/`fgets`/`ReadConsoleW` recebem o teclado
  e a saída não se mistura com a do gdb. Quando o programa termina, a janela fica aberta com o
  código de saída até você apertar uma tecla (Executar de novo ou Parar fecha a antiga). `Sem depurar` (Ctrl+F5) compila o que mudou e roda sem o
  gdb; o código de saída aparece em Saída e na barra de status. `Execução` (os dois ficam no ▾ de Executar): argumentos
  (como no terminal, aspas agrupam) e pasta de trabalho, salvos em `.asmdbg/run.toml`; no
  `asmdbg.toml` valem `args = [...]` e `workdir = "pasta"` (o run.toml vale por cima). Padrão: sem
  argumentos, na pasta do executável.
- Ferramentas (barra de cima): tabela com cada ferramenta do asmdbg (versão, caminho, ok/falta), "Baixar o que falta" com o
  progresso, a pasta de build do projeto e as licenças.
- Teclas: F5 executar/continuar, Ctrl+F5 executar sem depurar (no Modo Editor, abrir no navegador), Shift+F5 parar, F10 passar, F11 entrar, Shift+F11 sair da
  função, F7/F8 uma instrução (entrando/sem entrar), Ctrl+O abrir projeto, Ctrl+Shift+O abrir no Modo Editor, Ctrl+S salvar,
  Shift+Alt+Enter modo foco, Ctrl+' terminal.
  Duplo clique numa palavra seleciona e abre a memória do símbolo.
- Editor:
  - Abas: o X ou o clique do meio fecham a aba; o clique direito abre Fechar esta aba / outras abas /
    abas à direita / abas à esquerda / todas as abas. Arquivo com alteração não salva pergunta antes
    (Sim salva, Não descarta, Cancelar mantém tudo aberto), também ao abrir outra pasta e ao fechar o asmdbg; os breakpoints continuam valendo.
    A largura não encolhe com muitos arquivos: quando não cabem, ‹ › (ou a roda do mouse na faixa) andam pelas
    abas e ▾ lista todas. A aba escolhida sempre aparece.
  - Seleção: Shift + setas/Home/End/PgUp/PgDn, Ctrl+Shift+←/→ por palavra, Ctrl+A tudo,
    Ctrl+L linha (repetir estende), arrastar com o mouse, Shift+clique. Home alterna entre o
    início do texto e a coluna 0; Ctrl+Home/End vão ao início/fim do arquivo.
  - Tab indenta e Shift+Tab desindenta a linha ou todas as linhas selecionadas (espaços de 4 em 4
    ou tab, conforme o arquivo); Enter mantém a indentação; Backspace na indentação volta até a
    parada de tab anterior; Ctrl+Backspace/Delete apaga palavra.
  - Linhas: Ctrl+D duplica, Ctrl+Shift+K apaga, Alt+↑/↓ move, Ctrl+/ comenta/descomenta (`;` em
    asm, `//` em C, a marca da linguagem nos outros). Ctrl+C/X sem seleção copiam/recortam a linha. Ctrl+Z/Ctrl+Y desfazem/refazem.
  - Ctrl+F busca no arquivo (contador "n de m", todas as ocorrências destacadas, `Aa` diferencia
    maiúsculas, Enter/F3 próxima, Shift+Enter/Shift+F3 anterior, Esc fecha), Ctrl+H substitui
    (uma ou todas; Ctrl+Z desfaz), Ctrl+G vai para a linha.
  - Ctrl+Shift+F busca em todos os arquivos do projeto (aba "Busca"; arquivos abertos entram com
    o texto ainda não salvo); Enter ou duplo clique no resultado abre o arquivo na ocorrência.
- Documentação offline (botão `Docs` ou F1): F1 numa palavra do editor abre a página dela: em
  `.asm` diretiva, instrução ou macro do NASM; em `.c`/`.h` função, tipo, macro, palavra-chave ou
  diretiva (`#include`, `#define`) da referência C; nos dois, nomes do SDL3/ttf/image/mixer abrem a
  página do SDL Wiki. Funções do SDL têm um bloco "Example" com abas C e NASM: C é o exemplo oficial
  da página (ou a chamada montada do protótipo) e NASM é a chamada mínima System V (`rdi`, `rsi`,
  `rdx`, `rcx`, `r8`, `r9`, `xmm0-7`, `call ... wrt ..plt`) gerada do protótipo. A aba escolhida vale
  para todas as páginas e fica salva. Win32 (janelas e botões): funções com chamada C e chamada NASM
  na ABI Win64 (`rcx`, `rdx`, `r8`, `r9`, `xmm0-3`, shadow space de 32 bytes, `call [rel __imp_X]`),
  estruturas com a `struc` NASM (deslocamentos e preenchimento do x64) e mensagens com `equ`. Os
  exemplos NASM trazem notas sobre o que é opcional em cada caso; busca incremental, voltar/avançar (Alt+←/→ ou
  botões do mouse), links internos, blocos de código com destaque e botão "Copiar". Sem o índice,
  o botão "Instalar documentação" roda o `asmdbg docs build`; ele também aparece quando o índice
  instalado não tem uma fonte nova desta versão. DOS: os documentos técnicos do MS-DOS 2.0 que a
  Microsoft publicou sob licença MIT (SYSCALL.DOC com uma página por chamada e o número da função do
  INT 21h tirado do DOSSYM.ASM, INT24, DEVDRIV, ANSI, CONFIG, UTILITY, INCOMP) e a Ralf Brown's
  Interrupt List (release 61, pacotes originais baixados sem modificação), só o núcleo: kernel do DOS
  (INT 20h-2Fh), BIOS, interrupções da CPU, vídeo (INT 10h) e mouse (INT 33h), uma página por função
  com o texto original e os "SeeAlso" como links. F1 em `21h` abre o índice do INT 21h.
- No Windows o NASM só gera CodeView, que o gdb não lê: um gdb sozinho não para em linhas `.asm`.
  O asmdbg monta o mapa endereço ↔ linha sozinho, então breakpoints e passos por linha `.asm`
  funcionam.

### Depurar programas DOS (.COM e .EXE)

- Projeto DOS .COM (`target = "com"`): Executar compila com `nasm -f bin` e roda o .COM no emulador
  8086 nativo do asmdbg. Projeto DOS .EXE (`target = "exe"`): compila com `nasm -f obj` + o linker do
  asmdbg e carrega o MZ como o DOS (imagem logo depois do PSP, relocações somadas ao segmento de carga,
  CS:IP e SS:SP do cabeçalho, DS = ES = PSP); breakpoints valem em todos os fontes e segmentos, e a pilha
  de chamadas reconhece `call far`. `int 20h` ou `int 21h`/00h num .EXE (CS diferente do PSP) param com a
  explicação, em vez de travar como no DOS real. Breakpoints na margem, passos por linha (`call` e `int` por cima com
  Passar), Sair da função, Pausar e Parar funcionam como no x86-64.
- Registradores em 16 bits: AX…DI, SP (com SS:SP), CS/DS/ES/SS (com a base linear), IP (com CS:IP e a
  linha) e FLAGS. A coluna "Pilha · SP" mostra as words a partir de SS:SP, marcando endereços de
  retorno de `call` e o retorno ao DOS; disassembly e pilha de chamadas usam endereços `CS:offset`.
- Janela **Tela DOS** (abre sozinha ao executar; botão `Tela DOS` reabre): a tela do programa em texto
  80x25 com as 16 cores ou no modo 13h (320x200, paleta do DAC), atualizada enquanto ele roda. O que
  se digita nela vai para o teclado do programa (INT 16h/INT 21h), inclusive setas, F1–F10, Esc,
  Enter e Backspace. A saída de texto também aparece na aba Saída.
- Sem depurar (Ctrl+F5) roda o .COM no emulador com a Tela DOS; o código de saída (ou a falha
  explicada) aparece no log.
- **Voltar no tempo**: com o programa parado, `Voltar` (Shift+F10) desfaz até o começo da linha
  executada antes, Shift+F7 desfaz uma instrução e `Voltar até` (Ctrl+Shift+F5) volta até o
  breakpoint anterior ou até a instrução que escreveu por último num watchpoint de escrita.
  Registradores, memória, tela, paleta, teclas já lidas e o estado do BIOS/DOS voltam juntos. O
  emulador guarda as últimas 50.000 instruções (só na depuração; Sem depurar roda sem esse custo).
  Não volta para antes de uma operação de disco (criar, abrir, fechar, gravar, apagar ou renomear
  arquivo): o aviso diz qual foi.
- **Aba DOS**: o histórico das últimas instruções executadas (duplo clique abre a linha), os
  breakpoints de interrupção (digite `21h` para parar em todo `INT 21h` ou `21h 09h` para só quando
  AH=09h; o programa para antes do `INT`) e os watchpoints. Um watchpoint vigia um símbolo (com o
  tamanho dele, ou `buf,12` para 12 bytes), um endereço linear (`0xB8000`) ou `SSSS:OOOO`, por escrita
  ou por leitura; o programa para logo depois da instrução que mexeu, com valor antigo, valor novo
  e a linha no log. Escritas do BIOS e do DOS (INT 10h na tela, INT 21h/0Ah num buffer) também
  disparam. O botão "Watchpoint" da aba Memória cria o mesmo watchpoint. Watchpoints e
  breakpoints de interrupção valem nas próximas execuções e podem ser criados antes de compilar.
- **Jogos e tempo real**: a Tela DOS manda cada tecla apertada e solta como no teclado do PC (código
  make/break na porta 60h, IRQ1/INT 9, prefixo E0h nas setas): um tratador de INT 9 do programa vê
  as teclas seguradas. O texto digitado continua indo para o buffer do BIOS (INT 16h/INT 21h). O timer
  segue o canal 0 do PIT (portas 40h–43h; ex.: 1000 Hz com divisor 1193), o PIC exige o EOI
  (`out 20h, 20h`) e respeita a máscara da porta 21h; com o IRQ1 mascarado o programa pode consultar as
  portas 64h/60h. O alto-falante do PC (canal 2 do PIT + bits 0–1 da porta 61h) toca no Windows (botão
  `♪ Som` da Tela DOS). Velocidade: `Máx` (o mais rápido que o emulador consegue) ou 200%/100%/50%/25%/10%
  de um 8086 de 4,77 MHz; o relógio do programa (timer, PIT, INT 15h/86h) acompanha, então 25% é uma
  câmera lenta do jogo inteiro. A tela de texto usa a fonte de mapa de bits 8x16 da página 437 (as fontes
  OEM que vêm com o Windows) e o modo 13h desenha o texto do INT 10h com a fonte 8x8 da ROM.
- **386 em modo real**: com `cpu 386` no fonte valem os registradores de 32 bits (EAX…ESP, pelo prefixo
  66h), o endereçamento de 32 bits (`[ebx+ecx*4+8]`, prefixo 67h), FS e GS, `movzx`/`movsx`, `setcc`,
  `jcc near`, `bt`/`bts`/`btr`/`btc`, `bsf`/`bsr`, `shld`/`shrd`, `imul` de 2 operandos, `lss`/`lfs`/`lgs`,
  `pushad`/`popad`, `pushfd`/`popfd`, `cwde`/`cdq` e as strings de dword (`rep movsd`, `loop x, ecx`).
  Quando o programa usa 32 bits ou FS/GS, o painel de registradores passa a mostrar EAX…ESP (8 dígitos) e
  FS/GS. Offset acima de FFFFh num acesso à memória para com a explicação (#GP do modo real); `lea` de
  32 bits pode passar disso. A detecção clássica de CPU pelo FLAGS vê um 386.
- O emulador cobre o 8086/80186 e o 386 em modo real, o PSP, as funções mais usadas do INT 21h (console,
  arquivos na pasta do programa, memória, vetores, data/hora), o INT 10h (texto e modo 13h, ponteiro das
  fontes da ROM no AX=1130h), o INT 16h, o INT 1Ah, o INT 15h/86h (espera), o timer (INT 8/1Ch com o PIT
  programável), o teclado de hardware (INT 9, portas 60h/64h), o PIC, o alto-falante e as portas do DAC do VGA. Divisão por zero, opcode inválido,
  instrução de 486+ (bswap, cpuid…), de sistema/modo protegido ou de ponto flutuante e função do DOS não
  implementada param o programa na linha,
  com a explicação na aba "Explicação do crash".

### TimeFlow (gravar e rever a execução)

**Gravar** (F6), na barra de ações, grava o programa inteiro para rever depois, sem depurador:

- DOS (.COM/.EXE): executa no emulador gravando cada instrução, as escritas e a tela; ao terminar (ou F6 /
  Parar) abre a gravação no TimeFlow.
- x86-64 (projeto CMake, NASM e C): compila uma variante gravando em `build-timeflow/` (o build normal fica
  intacto) e a executa com a janela do TimeFlow ao vivo. **▾ → Opções do Gravar** abre as opções, lembradas por projeto:
  marcador de frame (a linha do laço principal; o TimeFlow sugere uma), tela capturada 30 ou 60 vezes por
  segundo e tamanho do anel (a estimativa de quantos segundos cabem usa a taxa medida na última gravação do
  projeto). Ao vivo: **❚❚ Pausar e revisar** (F6) para o programa no topo do próximo frame e abre o que foi
  gravado até ali (F6 de novo continua gravando), **⚑** (M, ou Ctrl+Alt+M com o programa em foco) marca o
  frame, **■ Parar** encerra o programa e abre tudo.

Na revisão: o fluxo por bloco e por frame, o código de cada ponto, o Estado (valor das variáveis naquele
ponto e a última escrita de cada uma), a tela do frame (ou, num programa de console, as escritas em volta
do ponto). A tela vem de capturas da janela feitas de fora do programa: a imagem pode ser de um frame vizinho
(acima de 100 fps, até uns três), enquanto os valores são sempre os do ponto exato. No Windows 10 pode aparecer uma
borda em volta da janela durante a gravação. **⚑ Marcar** (M) divide a gravação em trechos; **⇄ A × B** (C) compara dois trechos da mesma
gravação (por exemplo, a primeira partida e a reiniciada) e mostra onde um valor lido diverge e de onde ele
veio. Escritas que o código do projeto não faz (DLLs, sistema) aparecem como "escrita fora do código do
projeto", com os possíveis escritores; o valor delas é exato no ponto pausado ao vivo.

O marcador de frame também muda depois de gravar: **⧗ marcador de frame … · trocar ▾** na linha do tempo
(os laços que rodaram) ou botão direito numa linha do código → **⧗ Usar como marcador de frame**. A troca
vale para a própria gravação: o `.tflow` aberto é regravado na hora (reabrir mostra o mesmo marcador) e as
telas capturadas continuam nos mesmos pontos. Para as próximas gravações, troque o marcador nas opções do
Gravar (**▾ → Opções do Gravar**).

**⤓ Salvar…** guarda a gravação num `.tflow`: o arquivo leva tudo o que a revisão usa (fontes, símbolos,
telas) e abre em outro computador ou pasta sem o projeto (duplo clique, ou TimeFlow → Abrir gravação…).
Sem salvar, o asmdbg guarda só as gravações mais recentes em `%LOCALAPPDATA%\asmdbg\timeflow`.

### Licença

Uma cópia compilada do código-fonte não pede licença. O programa pronto existe em dois canais.

**Comprado no site**

- A licença é **vitalícia** para a versão major comprada (com as atualizações dela) e vale em até 2 computadores. Ative em Menu →
  **Licença…** com a chave. "Desativar neste computador" libera a vaga para usar a chave em outro.
- **Confirmação pela internet**: evita cópias da chave e é automática, uma vez por dia quando há conexão. Sem conexão, tudo
  funciona por 30 dias. Depois disso o asmdbg pede para conectar; até confirmar, dá para abrir, editar e salvar, mas não compilar,
  depurar, analisar, criar projeto nem usar o TimeFlow. A compra não vence.
- **Avaliação**: 7 dias com tudo liberado, começa sozinha na primeira abertura. Se ela for sem internet, o asmdbg funciona por
  3 dias e então pede uma conexão.
- O asmdbg envia ao servidor só a chave, a versão e um código que identifica o computador, sem nome nem dados do projeto.

**Comprado na Microsoft Store**

- A licença é da sua conta Microsoft: não há chave. Menu → **Licença…** mostra o estado e, na avaliação, o botão
  **Comprar na Microsoft Store**. Depois da compra, volte ao asmdbg: ele confere sozinho.
- Avaliação, número de aparelhos, uso sem conexão e reembolso seguem as regras da Microsoft.

**Nos dois**

- Quando a **avaliação termina**, ou sem licença, o asmdbg não abre: aparece só a janela da licença (na Store, o próprio Windows
  oferece a compra). Se ela terminar com o asmdbg aberto, ainda dá para salvar o trabalho. Uma sessão de depuração já aberta vai até o fim.
- **Linha de comando**: a mesma licença vale para `asmdbg check`, `run`, `new`, `link`, `tools configure`, `tools build` e `timeflow build` (sem ela,
  código de saída 2). `asmdbg license status` e `refresh` valem nos dois canais; `activate CHAVE`, `deactivate` e `import ARQUIVO`, só
  no do site. `--json` responde em JSON.

### Atualização

No programa do site, o asmdbg procura uma versão nova uma vez por dia e avisa, com um ponto no botão do menu. Menu → **Atualizar para a…** mostra o que
muda; **Baixar e instalar** baixa, confere a assinatura, fecha o asmdbg (perguntando antes o que falta salvar), instala e abre de novo. Configurações,
ferramentas e projetos ficam como estão. Se houver outra janela do asmdbg ou do TimeFlow aberta, feche-a: a versão instalada só é trocada com todas fechadas.

A procura diária pode ser desligada em Configurações; Menu → **Procurar atualização…** funciona do mesmo jeito. No terminal: `asmdbg update check`,
`download` e `install`. A cópia da Microsoft Store é atualizada pela Store; a compilada do código-fonte não procura atualização.

### Abrir de fora e anexar

- `asmdbg ui PASTA --line ARQUIVO:LINHA` abre o projeto já no arquivo e na linha (o `AsmdbgUI.exe`
  instalado aceita os mesmos argumentos).
- **Processo já rodando**: `Anexar`, no ▾ do botão Projeto, com o PID.

## Exemplo

`examples/crashdemo` é um projeto mínimo C + NASM (Win64 direto) com o mesmo tipo de bug que
motivou o asmdbg:

```
python examples/crashdemo/build.py examples/crashdemo/build
asmdbg check --config examples/crashdemo/asmdbg.toml
asmdbg run --config examples/crashdemo/asmdbg.toml examples/crashdemo/build/crashdemo.exe
asmdbg ui examples/crashdemo/asmdbg.toml
```

## Desenvolvimento

```
python -m venv .venv && .venv/Scripts/python.exe -m pip install -e .[dev]
.venv/Scripts/python.exe -m pytest                 # tudo (sem gdb/gcc, os testes que dependem deles pulam)
dotnet build ui/AsmdbgUI -c Release
dotnet run --project ui/AsmdbgUI.Tests -c Release   # testes do editor (também rodam pelo pytest)
```

Histórico, decisões e estado de cada fase: `docs/CONTINUIDADE.md`.
