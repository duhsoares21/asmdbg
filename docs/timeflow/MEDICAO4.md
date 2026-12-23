# Medição FX4a — gravar unidades C pelo mesmo instrumentador

Máquina: Windows 11, AMD Ryzen 7 5700G (uso normal, há ruído). Toolchain do asmdbg: mingw
16.2.0-r3 (gcc + GNU as), nasm 3.02.

## 1. Caminho escolhido: `gcc -S -masm=intel` instrumentado no lugar

- `gcc -S -masm=intel -g` escreve sintaxe GNU as (`.intel_syntax noprefix`), não NASM, com uma
  diretiva `.loc ARQUIVO LINHA` antes das instruções de cada linha do C. O instrumentador NASM lê
  `nasm -E`, então não dá para passar o texto do gcc direto por ele.
- Decisão: instrumentar o texto do gcc **no lugar** e montar com o GNU as. Diretivas de unwind
  (`.seh_*`), DWARF (`.loc`, `.cfi_*`, `.debug_*`) e seções/COMDAT (`.refptr`) passam intactas;
  só as instruções ganham código em volta. A classificação (o que escreve, tamanho, pilha,
  invisível), os registros e o `.tfmap` são os mesmos do NASM (`timeflow/x64_emit.c`), porque cada
  instrução do gcc é reescrita em sintaxe NASM só para ser lida pelo parser e classificada
  (`timeflow/gas_text.c`). Traduzir o arquivo inteiro para NASM foi descartado: perderia o unwind
  (.pdata), as seções COMDAT e o DWARF, e cada diretiva de dados viraria um caso.
- Conferido no GNU as (objdump): `mov QWORD PTR gs:[0x1668], rax` monta igual ao NASM;
  `.rva rótulo` gera `IMAGE_REL_AMD64_ADDR32NB` em qualquer seção. `mov DWORD PTR [rax], OFFSET
  rótulo@IMGREL` **não** funciona (o `@IMGREL` vira parte do nome, relocação ADDR32 para um
  símbolo inexistente), então o registro de bloco escreve a instrução como `.byte 0xC7, 0x00` +
  `.rva rótulo` (mesmos 6 bytes de `mov dword [rax], imm32`).
- Alternativa descartada: `-fsanitize=thread` compila no mingw, mas o gancho recebe só o endereço
  antes da escrita (sem o valor novo) e o leitor x86-64 precisa do mapa por instrução; e
  `-fsanitize-coverage=trace-pc` só dá blocos.
- Fato do mingw: o asm em linha vem entre `/APP` e `/NO_APP` (não `#APP`). Com o `-masm=intel`
  forçado, um asm em linha em AT&T montou sem erro mas errado; por isso uma unidade com asm em
  linha e sem `-masm=intel` do próprio projeto é compilada sem gravação (aviso no build).

## 2. Cobertura (40 arquivos .c do próprio núcleo do asmdbg, em -O0 e em -O2)

80 compilações por `asmdbg tf-gcc`, 80 montadas (nenhuma caiu na compilação sem gravação):

| Medida | Valor |
|---|---|
| instruções instrumentadas | 143.222 |
| início de bloco | 27.500 |
| escritas gravadas | 3.848 |
| escritas na pilha (fora) | 19.872 |
| invisíveis | 27 (`xchg` 14, `rep movs` (cópia de string) 11, `lock` 2) |

Conferência independente das escritas fora da pilha no texto do gcc: 3.853 (a diferença são os
`xchg`/`lock`, que ficam invisíveis de propósito). `div`/`idiv`/`mul`/`imul` com operando de memória
apareciam como invisíveis (lista de só leitura incompleta, também no NASM): corrigido.

Tempo de compilação das 80: 49,7 s com `tf-gcc` contra 34,0 s do gcc direto (+46%: um `gcc -S`, a
instrumentação e um `gcc -c` do texto).

## 3. Valores (oráculo = memória do processo)

`tests/test_core_timeflow_c.py::test_pauses_rebuild_the_memory_of_c_code`: programa C com campos,
bit-fields, float, double, 64 bits, cópia de struct, ponteiros e heap, marcador de frame numa linha
do C, anel de 1 MB que dá a volta. Em 4 pausas a memória gravável da imagem reconstruída da gravação
é igual à do processo em todas as variáveis do programa.

## 4. Custo em tempo de execução (laço C sem teto de frames, -O0)

Mesmo código acrescentado que no NASM. Melhor de 3, anel padrão de 256 MB (rodado sozinho):

| Programa | normal | gravando | a mais por volta |
|---|---|---|---|
| `counter = i` (2 blocos + 1 escrita por volta), 50 M voltas | 0,06 s | 1,25 s | 23,7 ns |
| programa do item 3 (~31 registros por volta), 5 M voltas | 0,12 s | 2,27 s | 429 ns |

Isso dá ~8–14 ns por registro num laço apertado, acima dos ~2 ns do microbenchmark da MEDICAO3
(medido com o anel quente). Não investigado nesta fase: o custo é do gravador (o mesmo para NASM), e
num programa com teto de frames (o caso da MEDICAO3, 144 fps) não aparece.
