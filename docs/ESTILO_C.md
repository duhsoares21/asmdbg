# Guia de estilo do núcleo em C

Este guia define como o núcleo do asmdbg é escrito em C. Ele vale para todo arquivo em `core/`,
seja escrito por uma pessoa ou por um agente. O objetivo é um só: **quem conhece C abre qualquer
arquivo e entende o que ele faz, por que faz assim e como ele se liga ao resto**, sem precisar
de quem escreveu ao lado.

O texto do guia é em português; todo o código, nomes, comentários e mensagens de log são em
inglês. As mensagens que aparecem para o usuário final (achados, erros na interface) continuam em
português, como na versão Python, porque fazem parte do protocolo com a UI.

---

## 1. Linguagem e compilador

- **C23**, compilado com o GCC do toolchain do próprio asmdbg
  (`%LOCALAPPDATA%\asmdbg\toolchain\mingw-16.2.0-r3`, GCC 16.2, UCRT).
- Só a biblioteca padrão do C e a API do Windows. Nenhuma biblioteca de terceiros.
- Avisos: `-Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wvla`.
  No build Debug os avisos viram erro (`-Werror`): código com aviso não entra.
- Recursos do C23 que **usamos**, porque deixam o código mais claro:

  | Recurso | Para quê |
  |---|---|
  | `bool`, `true`, `false` | já são palavras da linguagem; nada de `int` como booleano |
  | `nullptr` | ponteiro nulo explícito, no lugar de `NULL` e `0` |
  | `constexpr` | constantes com tipo, no lugar de `#define` numérico |
  | `enum : uint8_t { ... }` | enum com tamanho fixo quando ele vai para memória/estrutura |
  | `static_assert` | conferir tamanhos e layouts que o código supõe |
  | `[[nodiscard]]` | funções cujo retorno não pode ser ignorado (as que falham) |
  | `[[fallthrough]]` | queda proposital entre `case` |
  | `[[maybe_unused]]` | parâmetro exigido por uma assinatura e não usado |
  | `[[gnu::format(gnu_printf, N, M)]]` | funções no estilo printf (`error_set`, `str_format`): o compilador confere o formato contra os argumentos, como faz com o `printf`. É o único atributo do GCC usado; `gnu_printf` porque, no MinGW, `printf` designa o formato antigo da Microsoft, que não conhece `%zu` |

- Recursos que **não usamos**: `auto` para inferir tipo, `typeof` fora de casos muito pontuais,
  `_Generic`, VLAs, `goto` (exceto o padrão de limpeza da seção 7, se um dia for necessário),
  extensões do GCC (`__attribute__`, expressões-instrução `({ })`, `case 1 ... 5`), exceto o
  atributo de formato da tabela acima.

## 2. Organização em pastas e módulos

```
core/
  CMakeLists.txt
  CMakePresets.json
  main.c              entrada do executável: lê a linha de comando e chama o módulo certo
  base/               C1: arena, string, vetor, tabela hash, arquivos, processos, JSON, TOML, erro
  nasm/               C3: unidades, diretivas, nasm -E + %line, expressões, parser, símbolos
  dos/                C2: CPU 8086/186/386, máquina DOS, disassembler, linker OMF, mapa de linhas, sessão
  analysis/           C4: programa/CFG, pilha, valores/ABI, liveness, fluxo, memória, laços, regras, relatórios
  gdb/                C5: protocolo MI, sessão, mapa .asm, explicação de crash
  server/             C6: servidor JSON, CLI, navegação, autocompletar
  docs/               C7: download, zip, importadores, índice de busca
  toolchain/          C8: download do toolchain, build CMake, novo projeto
  license/            CM7b1/CM7b2: licença do canal do site (resposta assinada, estado, servidor de ativação) e da Microsoft Store
  update/             CM7c: versões novas do programa do site (aviso assinado, download, chamada do instalador)
  timeflow/           FX1a-b: gravações do TimeFlow (trechos + diário de escritas), perguntas a elas, arquivo .tflow
  tests/              testes em C dos módulos (seção 11)
```

Cada pasta só passa a existir quando a fase dela começa.

Regras:

- **Um módulo = um par `nome.h` + `nome.c`.** O `.h` é a porta de entrada: abrindo só ele dá
  para saber o que o módulo oferece, quem é dono de cada ponteiro e como cada função falha.
- Uma pasta depende só das pastas "abaixo" dela: `base` não inclui ninguém; `nasm` inclui
  `base`; `timeflow` inclui só `base`; `dos` inclui `nasm`, `timeflow` e `base` (o mapa de
  linhas de um programa DOS sai do front-end NASM, em `dos/program`; `dos/flow` alimenta a
  gravação do TimeFlow); `analysis` inclui `nasm` e `base`; `server` pode incluir todos. Dependência
  circular entre módulos não existe; se aparecer, o desenho está errado.
- Includes com o caminho a partir de `core/`: `#include "base/arena.h"`, nunca `"../base/arena.h"`.
- Todo `.h` começa (depois do comentário de topo) com `#pragma once`, no lugar do include guard
  com `#ifndef`: faz o mesmo, sem um nome de macro a manter. Cada arquivo inclui o que usa,
  sem contar com includes que vêm "de carona" de outro `.h`.
- Arquivo grande é sinal de dois conceitos juntos. Referência: um `.c` passa de ~800 linhas só
  quando o conceito é de fato um só (ex.: o `switch` dos opcodes da CPU). Nesse caso o arquivo
  ganha seções com títulos (seção 5).
- Código específico do Windows fica em `base/` (arquivos, processos, pipes, relógio). O resto do
  núcleo é C portátil e não inclui `<windows.h>`.

## 3. Nomes

| O quê | Forma | Exemplo |
|---|---|---|
| Funções | `modulo_verbo_objeto`, minúsculas com `_` | `dos_cpu_step`, `nasm_parse_line`, `arena_alloc` |
| Tipos (`struct`, `enum`, `typedef`) | `PascalCase` com o prefixo do módulo | `DosCpu`, `NasmStatement`, `Arena` |
| Valores de enum | `MAIUSCULAS` com o prefixo do tipo | `NASM_OPERAND_REGISTER`, `FINDING_ERROR` |
| Constantes (`constexpr`) | `MAIUSCULAS` com prefixo | `DOS_MEMORY_SIZE` |
| Variáveis e campos | minúsculas com `_`, palavras inteiras | `line_number`, `segment_base` |
| Funções `static` (internas ao `.c`) | sem prefixo do módulo, verbo claro | `decode_modrm`, `skip_spaces` |

- O prefixo do módulo é o nome do arquivo: tudo que `dos/cpu.h` exporta começa com `dos_cpu_`
  ou `DosCpu`. Assim, ao ler uma chamada, dá para saber em que arquivo ela está.
- Palavras inteiras: `count`, `index`, `length`, `buffer`, `message`. Abreviação só quando é o
  nome do domínio: `rsp`, `modrm`, `psp`, `cfg`, `abi`, `eflags`, `ip`, `omf`.
- Laços curtos podem usar `i`/`j`. Fora disso, o nome diz o que a variável guarda.
- Proibidos nomes que não dizem nada: `helper`, `util`, `utils`, `manager`, `handler` genérico,
  `data`, `tmp`, `do_stuff`, `process_thing`.
- Booleanos leem como pergunta: `is_far`, `has_prefix`, `was_patched`.

## 4. Formatação

- 4 espaços, nunca tab. Linha até 100 colunas.
- Chaves no estilo K&R: a de abertura na mesma linha (também em funções), e **sempre** chaves em
  `if`/`for`/`while`, mesmo com uma linha só.
- Uma declaração por linha. Variável declarada onde é usada pela primeira vez, já inicializada.
- `*` junto do nome: `char *name`.
- Uma linha em branco entre funções; dentro da função, linha em branco separa os passos.
- O repositório tem um `.editorconfig` com essas regras para o editor aplicar sozinho.

```c
bool dos_session_set_breakpoint(DosSession *session, uint32_t address, Error *error) {
    if (session->breakpoint_count == DOS_MAX_BREAKPOINTS) {
        error_set(error, "too many breakpoints (limit is %d)", DOS_MAX_BREAKPOINTS);
        return false;
    }

    session->breakpoints[session->breakpoint_count] = address;
    session->breakpoint_count += 1;
    return true;
}
```

## 5. Comentários

Comentário existe para dizer **o que o código não consegue dizer sozinho**: o porquê, a regra do
mundo real por trás, a armadilha que já mordeu alguém.

1. **Topo de cada arquivo**: um parágrafo dizendo o que o arquivo faz, de onde vêm os dados e
   para onde vão, e qualquer decisão de desenho que o leitor precisa saber antes de ler o resto.
2. **No `.h`, antes de cada função pública**: o que ela faz, quem é dono do que ela devolve, e
   quando ela falha. Uma a quatro linhas; se precisar de mais, a função faz coisa demais.
3. **Dentro das funções**: só onde a razão não é óbvia. Nunca comentário que repete o código.
4. **Seções** em arquivos longos: um título em comentário separa os grupos de funções.
5. Referências externas com o nome do documento e a seção, não só um link:
   `/* Intel SDM vol. 2, "MOV—Move": a MOV to SS inhibits interrupts for one instruction. */`

```c
/*
 * dos/cpu.c — executes one 8086/80186/386 real-mode instruction at a time.
 *
 * The CPU knows nothing about DOS: memory and port accesses go through the DosMachine
 * passed in, which is where the BIOS, the screen and the keyboard live. Instructions the
 * emulator does not implement stop execution with an explanation instead of guessing,
 * because a debugger that silently computes a wrong result is worse than one that stops.
 */
```

Ruim (repete o código):

```c
count += 1;  /* increment count */
```

Bom (diz o porquê):

```c
/* DOS rounds the program size up to whole paragraphs before allocating it. */
paragraphs = (size + 15) / 16;
```

`TODO` só com o que falta e o motivo de não estar feito: `/* TODO: LIDATA nested blocks; NASM
never emits them, so no test exercises it. */`.

## 6. Memória: arenas

Um único padrão em todo o núcleo: **arenas** (implementadas na C1, em `base/arena.h`).

- Uma arena é um bloco de memória de onde se tiram pedaços em sequência. Não existe `free`
  de um objeto sozinho: a arena inteira é liberada de uma vez quando o trabalho dela termina.
- Cada arena tem um **tempo de vida** com nome claro. Os tempos de vida do asmdbg:

  | Arena | Vive enquanto | Exemplos |
  |---|---|---|
  | do programa | o processo roda | catálogo de regras, configuração |
  | da sessão | uma sessão de depuração existe | memória do DOS emulado, mapa de linhas |
  | da análise | um `check` roda | unidades, símbolos, CFG, achados |
  | do pedido | um pedido JSON é atendido | resposta montada, textos temporários |

- **O dono de cada ponteiro é dito no `.h`**. Função que aloca recebe a arena como parâmetro,
  e o comentário diz isso:

  ```c
  /* Reads the whole file into memory taken from `arena`; the text lives as long as the arena. */
  [[nodiscard]] bool file_read_all(Arena *arena, Str path, Str *text, Error *error);
  ```

- `malloc`/`free` só aparecem em `base/arena.c`. O resto do código nunca chama `malloc`.
  O que cresce (vetor, `StrBuilder`, tabela hash) cresce dentro da arena com `arena_grow`:
  quando o bloco a crescer é o último alocado, ele aumenta no lugar; senão é copiado, e a
  cópia antiga fica sem uso até a arena ser liberada.
- Texto é `Str` (ponteiro + tamanho, sem depender do `\0` final), definido em `base/str.h`.
  Conversão para `char *` terminado em zero ou para UTF-16 só na fronteira com a API do Windows
  e com a biblioteca padrão.
- Texto interno é UTF-8. A API do Windows é chamada sempre na versão `...W` (UTF-16), com a
  conversão feita dentro de `base/`.

## 7. Erros

Um único padrão para falhas que podem acontecer de verdade (arquivo inexistente, JSON inválido,
processo que não abriu):

- A função devolve `bool` (`true` = deu certo) e recebe `Error *error` como **último parâmetro**.
  Em falha, ela preenche a mensagem com `error_set(error, formato, ...)` e devolve `false`.
- `Error` (`base/error.h`) guarda só uma mensagem em buffer fixo; não aloca.
- Quem chama decide: repassar (`return false;`, a mensagem já está preenchida), acrescentar
  contexto (`error_prefix(error, "reading %s", path)`) ou mostrar.
- Resultados saem por parâmetro de saída, depois das entradas e antes do `error`.
- Toda função que pode falhar é `[[nodiscard]]`.

```c
NasmUnit unit;
if (!nasm_unit_load(arena, source_path, &unit, error)) {
    error_prefix(error, "loading %.*s", STR_PRINT(source_path));
    return false;
}
```

Erro de programação (estado que "não pode acontecer", índice fora do vetor) **não** é `Error`:
é `assert`. Não se escreve código defensivo para situações que o próprio programa garante; cada
validação fica num lugar só, na fronteira por onde o dado entra (arquivo, JSON, linha de
comando, saída de um processo).

Nada de `exit()` fora do `main.c`. A única exceção é a falta de memória: a arena aborta o
programa, porque o núcleo não tem o que fazer sem memória e tratar isso em toda chamada
esconderia a lógica. Nada de `errno` como canal de erro do núcleo.

## 8. Tipos e números

- Tamanhos e índices: `size_t`. Valores de hardware: `uint8_t`, `uint16_t`, `uint32_t`,
  `uint64_t`. Valores de expressões do NASM: `int64_t`.
- Conversão que pode perder informação é sempre explícita com cast, e o cast fica onde a
  perda é intencional (ex.: pegar os 8 bits baixos de um registrador).
- `static_assert` para layouts que o código supõe (tamanho de cabeçalho de arquivo, etc.).
- `const` em ponteiros que a função não altera. Isso faz parte da documentação.

## 9. Funções

- Uma função faz uma coisa, e o nome diz qual. Referência: cabe numa tela (~50 linhas). A
  exceção são `switch` grandes de despacho (opcodes, tipos de pedido JSON), onde cada `case`
  é curto e chama uma função com nome.
- Ordem dos parâmetros: o objeto principal (`DosCpu *cpu`), depois a arena (se aloca), as
  entradas, as saídas, e por último `Error *error`.
- No `.c`, as funções `static` vêm antes de quem as usa; o leitor lê de cima para baixo, das
  peças pequenas para a função pública.
- A CPU é um `switch` legível por opcode; nada de tabela de ponteiros gerada por macro.

## 10. O que não fazer (cara de código gerado)

Estas são as marcas que tornam código difícil de confiar e de ler. Nenhuma entra:

- **Validação redundante**: conferir de novo o que quem chamou já garantiu; checar `nullptr`
  em ponteiro que nunca é nulo. A validação fica na fronteira (seção 7).
- **Funções quase iguais**: duas funções que diferem num detalhe viram uma com parâmetro, ou o
  detalhe vira uma função pequena usada pelas duas.
- **Generalidade especulativa**: opções, parâmetros, camadas ou "plugins" que nenhum código usa
  hoje. Escreve-se para o caso que existe; quando o segundo caso chegar, generaliza-se.
- **Truques de macro**: macros que geram funções ou tabelas, macros com efeitos colaterais,
  macros no lugar de funções. As únicas macros permitidas são as que só uma macro consegue
  fazer, cada uma explicada no `.h`: `STR_LIT("...")` (tamanho de literal em tempo de
  compilação), `STR_PRINT(s)` (par tamanho/ponteiro para `%.*s`) e o `CHECK`/`CHECK_STR` dos
  testes (precisam do texto da expressão e de `__FILE__`/`__LINE__`).
- **Comentário linha a linha** ou comentário que narra o óbvio.
- **Arquivos gigantes** e "arquivos de tudo" (`common.c`, `misc.h`).
- **Abstração por abstração**: interfaces com uma única implementação, `struct` de ponteiros de
  função onde um `switch` resolve.
- **Logs e mensagens de depuração esquecidos** no código.

## 11. Testes

- Os testes pytest continuam como estão e passam a ser também **testes diferenciais**: rodam a
  versão Python e a versão C com as mesmas entradas (corpus, exemplos, programas DOS, pedidos
  JSON) e exigem a mesma saída, até a Python ser retirada na C8.
- Cada módulo da `base/` e as peças com lógica própria (CPU, parser, expressões) têm testes em C
  em `core/tests/test_<modulo>.c`: um executável por módulo, sem framework, rodado pelo CTest.
  Um teste é uma função `static void test_<o_que_confere>(void)` com chamadas a `CHECK(...)`,
  que mostra arquivo, linha e a expressão que falhou; `CHECK_STR(atual, esperado)` mostra
  também os dois textos. As duas vêm de `core/tests/check.h`.

## 12. Build

- CMake + Ninja + GCC, todos do toolchain do asmdbg. Os presets em `core/CMakePresets.json`
  já apontam para eles; não é preciso nada no `PATH`.

  ```
  cmake --preset debug          (configura em build/core-debug)
  cmake --build --preset debug
  ctest --preset debug
  ```

  Os comandos `cmake`/`ctest` são os de `%LOCALAPPDATA%\asmdbg\toolchain\cmake-4.5.1\bin`.
- `debug`: `-O0 -g`, avisos como erro, `assert` ligado. `release`: `-O2`, `assert` desligado.
- O executável é `asmdbg.exe` (foi `asmdbg-core` durante a migração, para não se confundir com a
  versão Python, até a C8c). O desinstalador é `asmdbg-uninstall.exe`, instalado como `uninstall.exe`.

## 13. Commits e processo

- Commits pequenos, **um conceito por commit**, mensagem em português explicando a decisão
  (o código diz o que mudou; a mensagem diz por quê).
- Cada fase termina com um **roteiro de leitura**: por qual arquivo começar, que fluxo seguir,
  o que observar. O usuário lê e aprova; a próxima fase só começa depois disso.
- Se o guia e o código discordarem, um dos dois está errado: corrige-se o código ou muda-se o
  guia (com aprovação), nunca se deixa a divergência.

## 14. Exemplo de módulo

Um `.h` completo no estilo deste guia (ilustrativo; o módulo real nasce na C1):

```c
/*
 * base/arena.h — memory that is released all at once.
 *
 * Every allocation in asmdbg comes from an arena whose lifetime matches a piece of work:
 * the whole program, one debug session, one analysis run or one JSON request. Nothing is
 * freed individually, so there are no leaks to hunt and no double frees; when the work ends,
 * its arena is freed and everything taken from it disappears together.
 */
#pragma once

#include <stddef.h>

typedef struct ArenaBlock ArenaBlock;

typedef struct {
    ArenaBlock *current;    /* block that new allocations come from */
    size_t block_size;      /* size of each new block, unless one allocation is larger */
} Arena;

/* Prepares an empty arena; no memory is taken until the first allocation. */
void arena_init(Arena *arena, size_t block_size);

/* Returns `size` zeroed bytes aligned for any type. Never fails: running out of memory
   aborts the program, because the core cannot do anything useful without it. */
void *arena_alloc(Arena *arena, size_t size);

/* Releases every block. All pointers taken from the arena become invalid. */
void arena_free(Arena *arena);
```
