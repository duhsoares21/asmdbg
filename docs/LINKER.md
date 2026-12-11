# Linker do asmdbg — manual

O linker do asmdbg junta objetos OMF gerados pelo `nasm -f obj` num programa **DOS .EXE** (formato MZ),
com um mapa (`.map`) ao lado. Ele faz parte do próprio asmdbg (não usa linker externo nem baixa nada) e é
o mesmo usado pelo build dos projetos DOS .EXE, pelo emulador 8086/386 e pelo depurador. Por isso o
endereço de cada linha que o depurador mostra é exatamente o endereço em que o linker colocou o código.

Código: `asmdbg/dos/omf.py`. Build de projeto: `asmdbg/toolchain/combuild.py`.

---

## 1. Três jeitos de usar

### 1.1 Projeto DOS .EXE (o caminho normal)

```
asmdbg new hello --exe          # ou: botão Novo, Tipo "DOS .EXE"
asmdbg tools build hello        # ou: Compilar / Executar na UI
```

O `asmdbg.toml` do projeto marca o alvo:

```toml
target = "exe"
sources = ["src/main.asm", "src/video.asm"]   # ordem de ligação
include_dirs = ["src"]
output = "build/hello.exe"
entry_points = ["..start"]
```

O build faz, para cada fonte de `sources`, na ordem:

```
nasm -f obj -I<include_dirs> -D<defines> -o build/obj/<fonte>.obj <fonte>
```

e liga os objetos **na ordem de `sources`** em `output`, gravando `build/<nome>.map` ao lado. Erros do
NASM e do link vão para a aba Erros/Saída da UI; se algo falha, o `.exe` antigo é apagado (nunca sobra
um programa desatualizado para executar).

### 1.2 Comando `asmdbg link`

Usa o linker direto, com objetos que você já montou:

```
asmdbg link OBJ [OBJ ...] [-o SAIDA.exe] [--map ARQ.map | --no-map]
asmdbg link --info ARQUIVO [ARQUIVO ...]
```

| Opção | O que faz |
|---|---|
| `OBJ ...` | Objetos `.obj` do `nasm -f obj`, na ordem de ligação. |
| `-o`, `--output SAIDA` | Programa gerado. Padrão: nome do primeiro objeto com `.exe`. |
| `--map ARQ` | Onde gravar o mapa. Padrão: `.map` ao lado do `.exe`. |
| `--no-map` | Não grava o mapa. |
| `--info` | Não liga nada: mostra o conteúdo de cada arquivo (`.obj` ou `.exe`). |

Saída de um link bem-sucedido (código de saída 0):

```
build\hello.exe (88 bytes; entrada 0000:0000, pilha 0006:0080, 2 relocacoes); mapa em build\hello.map
```

Avisos saem em stderr com o prefixo `aviso:`; erros com `erro de link:` e código de saída 1.

Exemplo completo, à mão:

```
nasm -f obj -o main.obj main.asm
nasm -f obj -o video.obj video.asm
asmdbg link main.obj video.obj -o jogo.exe
```

### 1.3 `asmdbg link --info`

Para um **objeto** mostra módulo, segmentos (classe, combinação, alinhamento, tamanho), grupos,
símbolos públicos, externos, variáveis comuns, quantidade de dados e de correções, e se o objeto tem o
ponto de entrada:

```
modulo: h.asm
segmentos:
  1. far_dados        classe=FAR_DATA   private  align=1    2 bytes
publicos:
  outro                    far_dados:0000
comuns: buf_comum (16 bytes)
dados: 2 bytes em 1 registros; 0 correcoes
ponto de entrada (..start): nao
```

Para um **programa MZ** mostra o cabeçalho e a tabela de relocações:

```
programa MZ: 88 bytes; cabecalho 48 bytes; imagem 40 bytes
entrada CS:IP = 0000:0000 (relativo ao segmento de carga)
pilha SS:SP = 0006:0080
memoria extra: minima 192 bytes, maxima toda a livre
relocacoes: 2
  0000:0001
  0000:000E
```

`--info` também lê .EXE gerados por outros linkers (só o cabeçalho MZ é interpretado).

---

## 2. O que escrever no fonte (NASM `-f obj`)

### 2.1 Esqueleto

```nasm
bits 16

segment code                        ; codigo

..start:                            ; ponto de entrada (obrigatorio, em um so objeto)
    mov ax, data
    mov ds, ax                      ; o DOS entra com DS = ES = PSP
    mov ah, 09h
    mov dx, msg
    int 21h
    mov ax, 4C00h                   ; num .EXE termine sempre assim
    int 21h

segment data
msg: db "Ola!", 13, 10, "$"

segment stack stack                 ; pilha: SS:SP no fim deste segmento
    resb 256
```

### 2.2 Diretivas que o linker entende

| No fonte | Efeito no link |
|---|---|
| `segment NOME` | Segmento público, sem classe, alinhado a byte (padrão do NASM). |
| `segment NOME public` | Contribuições de mesmo nome **e** classe, de todos os objetos, são concatenadas. |
| `segment NOME private` | Fica separado, mesmo que outro objeto tenha um segmento com o mesmo nome. |
| `segment NOME common` | Contribuições de mesmo nome e classe se **sobrepõem** (começam no mesmo endereço; tamanho = a maior). |
| `segment NOME stack` | Como `public`, e marca a pilha do programa (ver 3.6). |
| `segment NOME class=X` | Classe do segmento: decide a ordem na imagem (ver 3.2). |
| `segment NOME align=N` | Alinhamento da contribuição: 1, 2, 4, 16 (parágrafo), 256 (página) ou 4096. |
| `segment NOME use32` | Aceito (correções de 32 bits funcionam), mas no modo real um segmento só endereça 64 KiB. |
| `group G S1 S2 ...` | Grupo: os segmentos citados compartilham um quadro (ver 3.4). |
| `..start:` | Ponto de entrada do programa (CS:IP inicial). |
| `global X` / `extern X` | Símbolos entre objetos. |
| `common X TAMANHO` | Variável comum (ver 3.5). |
| `seg X` | Segmento (quadro) de X: vira relocação no .EXE. |
| `X wrt S` / `X wrt G` | Offset de X relativo ao segmento S ou ao grupo G. |
| `call far X` / `jmp far X` / `dw X, seg X` | Ponteiro far: offset + segmento (o segmento é relocado). |

Nomes de segmento, classe e grupo são comparados **sem diferenciar maiúsculas** (como no LINK da
Microsoft); a grafia que aparece no mapa é a da primeira ocorrência.

### 2.3 Cuidados

- **DS na entrada é o PSP, não os seus dados.** Antes de usar variáveis: `mov ax, data` / `mov ds, ax`
  (ou `mov ax, dgroup`). A análise do asmdbg acusa isso (DOS005).
- **Não termine um .EXE com `ret` nem `int 20h`**: no .EXE não há o `0000` na pilha nem CS = PSP. Use
  `mov ax, 4C00h` / `int 21h`. A análise acusa (DOS004) e o emulador para explicando, em vez de travar.
- Segmento alinhado a byte não começa num parágrafo: o primeiro label dele pode ter offset diferente de
  zero dentro do quadro (o linker calcula e corrige tudo; só não presuma `offset = 0`). Se quiser que o
  segmento comece em `XXXX:0000`, use `align=16`.
- Cada segmento (e cada grupo) tem no máximo 64 KiB no modo real; acima disso o linker avisa.

---

## 3. Como o linker monta o programa

### 3.1 Junção dos segmentos

1. Cada `SEGDEF` de cada objeto é uma **contribuição**.
2. Contribuições `public`/`stack` com o mesmo nome e a mesma classe viram um segmento de saída; cada uma
   começa no próximo endereço com o seu alinhamento.
3. `common` sobrepõe as contribuições no início do segmento.
4. `private` vira um segmento de saída só dele.

### 3.2 Ordem na imagem

- Segmentos agrupados por **classe**, na ordem em que cada classe aparece pela primeira vez (objetos na
  ordem de ligação; segmentos na ordem do fonte).
- Exceções, como na ordem DOSSEG: segmentos da classe `BSS` vão depois dos demais, e o(s) segmento(s)
  `stack` por último.
- Cada segmento de saída começa alinhado pelo maior alinhamento pedido por ele (no mínimo 1 byte).

### 3.3 Quadros e offsets

- O **quadro** (valor de segmento) de um segmento é o parágrafo onde ele começa: `início >> 4`.
- O offset de um label é contado a partir desse parágrafo (`linear − quadro × 16`).
- No .EXE, todo valor de segmento é relativo ao início da imagem; o DOS (e o emulador) soma o segmento
  de carga nas posições da tabela de relocações.

### 3.4 Grupos

- O quadro do grupo é o do segmento do grupo que ficou **no menor endereço**; offsets de membros do grupo
  (o NASM já usa o grupo por padrão para símbolos de segmentos agrupados) são relativos a ele.
- Se o grupo passar de 64 KiB do quadro ao fim do último membro, o linker avisa.
- O grupo aparece no mapa (seção `Group`).

### 3.5 Variáveis comuns (`common`)

- Cada `common X N` cria X no segmento `c_common` (classe `BSS`), alinhado a 2 bytes, com o **maior**
  tamanho pedido entre os objetos.
- Se existir um grupo `DGROUP`, `c_common` entra nele (como no LINK da Microsoft): `mov ax, dgroup` /
  `mov ds, ax` também enxerga as variáveis comuns.
- Se algum objeto fizer `global X` de verdade, a definição vale e a comum é ignorada.

### 3.6 Entrada e pilha

- **Entrada**: o endereço do `..start` (registro `MODEND`). Sem `..start` em nenhum objeto, ou com mais de
  um, o link falha.
- **Pilha**: o primeiro segmento com combinação `stack`. SS = quadro dele; SP = fim dele (se passar de
  FFFFh, SP = FFFEh). Sem segmento de pilha o linker avisa e grava SS:SP = 0000:0000 (o DOS coloca a pilha
  no início do programa, o que costuma sobrescrever código: declare sempre a pilha).

### 3.7 Correções (fixups)

| Tipo | Onde aparece | O que o linker grava |
|---|---|---|
| Offset de 16 bits | `mov dx, msg`, `dw label` | offset do alvo no quadro pedido |
| Base (segmento) | `mov ax, data`, `seg X` | quadro + **relocação** no .EXE |
| Ponteiro 16:16 | `call far X`, `jmp far X` | offset e quadro + relocação do quadro |
| Byte baixo / alto | objetos de outros montadores (o NASM em 16 bits não gera) | byte baixo ou alto do offset |
| Offset de 32 bits | `dd label` com `use32`/386 | offset de 32 bits |
| Relativo ao próprio local | `call X` / `jmp X` para outro objeto | deslocamento até o alvo |

Quadros aceitos (`wrt`): segmento, grupo, o do símbolo externo, o do local da correção e o do alvo.
Alvos: segmento, grupo ou símbolo externo, com ou sem deslocamento. O valor gravado é **somado** ao que o
NASM já colocou nos dados (o deslocamento de `label+4`, por exemplo).

### 3.8 O arquivo MZ gerado

- Cabeçalho de 28 bytes + tabela de relocações, completado até um parágrafo.
- Imagem: do início até o último byte inicializado ou corrigido. Os bytes não inicializados do fim
  (`resb`/`resw` nos últimos segmentos, BSS, pilha) **não vão para o arquivo**: viram a memória extra
  mínima (`e_minalloc`), zerada pelo emulador na carga. Máxima = toda a memória livre (`FFFFh`), como
  os linkers do DOS fazem por padrão.
- Checksum 0, sem overlay.

---

## 4. O mapa (`.map`)

```
 Start  Stop   Length Name               Class

 00000H 0001EH 0001FH code
 0001FH 00025H 00007H dados              DATA
 00028H 0002FH 00008H bss                BSS
 00030H 0005FH 00030H c_common           BSS
 00060H 000DFH 00080H stack              STACK

 Origin   Group
 0001:0  DGROUP

  Address         Publics by Value

  0002:0006       outro
  0001:0040       buf_comum

Program entry point at 0000:0000
Stack at 0006:0080
```

- **Start/Stop/Length**: posição linear de cada segmento na imagem (antes de somar o segmento de carga).
- **Group**: quadro de cada grupo.
- **Publics**: `quadro:offset` de cada símbolo público e comum (do grupo, quando o símbolo é de um grupo).
- **Entry point / Stack**: CS:IP e SS:SP do cabeçalho, relativos à imagem.

Para converter para endereço de memória no emulador: o programa é carregado em `PSP + 10h` (PSP em
`0800h`, imagem a partir do segmento `0810h`); some `0810h` ao quadro.

---

## 5. Mensagens

### Erros (o link para, nada é gravado)

| Mensagem | Causa | Como corrigir |
|---|---|---|
| `simbolo externo sem definicao: X` | `extern X` (ou uso de X) sem `global X` em nenhum objeto ligado | Inclua o objeto que define X em `sources`/na linha de comando, ou faça `global X` onde ele é definido. |
| `simbolo publico X definido em mais de um objeto` | `global X` em dois objetos | Renomeie um deles ou deixe um só global. |
| `sem ponto de entrada: marque o inicio do programa com o label ..start` | Nenhum objeto tem `..start` | Coloque `..start:` na primeira instrução do programa. |
| `mais de um ponto de entrada (..start) entre os objetos` | `..start` em dois objetos | Deixe só um. |
| `segmento absoluto X (absolute=) nao suportado` | `segment X absolute=NNNN` | Carregue o segmento num registrador (`mov ax, 0B800h` / `mov es, ax`) e use offsets. |
| `FIXUPP sem registro de dados antes` | Objeto corrompido ou de um gerador fora do padrão | Remonte com o NASM. |
| `metodo de quadro N nao suportado` / `metodo de alvo N nao suportado` / `tipo de correcao N nao suportado` | Construção OMF que o NASM não gera | Simplifique a referência (sem `wrt` exótico); se for de outro montador, use o NASM. |

### Avisos (o programa é gravado)

| Mensagem | Significado |
|---|---|
| `segmento X com N bytes: passa de 64 KiB` | O modo real não alcança tudo com um só valor de segmento. Divida o segmento. |
| `grupo G com N bytes: passa de 64 KiB` | Idem para um grupo. |
| `offset fora do quadro em NNNNNh` | Uma referência de 16 bits não cabe no quadro pedido (alvo longe demais do grupo/segmento do `wrt`). |
| `publico absoluto X ignorado` | `global X` de uma constante (`X equ ...`): não há o que ligar. Use `%define`/`equ` em um include comum. |
| `sem segmento de pilha (...)` | Declare `segment stack stack` com `resb` suficiente. |

---

## 6. Carga e depuração no asmdbg

- O emulador carrega o .EXE como o DOS: PSP em `0800h`, imagem em `0810h`, relocações somadas ao segmento
  de carga, CS:IP e SS:SP do cabeçalho, **DS = ES = PSP**, memória extra zerada. Quem decide entre .COM e
  .EXE é o cabeçalho `MZ`, não a extensão.
- O depurador remonta cada fonte com listagem e liga com o mesmo linker, na mesma ordem: breakpoints,
  passos e a linha atual valem em todos os fontes e segmentos; a pilha de chamadas reconhece `call far`;
  a pilha mostrada vai de SS:SP até o fim do segmento `stack`.
- `int 20h` e `int 21h`/00h num .EXE (CS ≠ PSP) param o programa com a explicação (no DOS real o
  programa travaria).

---

## 7. Limites (o que não é suportado)

- Bibliotecas `.LIB` (o linker só recebe objetos).
- Segmentos absolutos (`absolute=`), overlays, saída `.COM` (`/tiny`): para .COM use o projeto DOS .COM
  (`nasm -f bin`).
- Registros que o NASM não gera em 16 bits: `COMDAT`, `LCOMDEF`, `LINNUM`/CodeView (informação de
  depuração é ignorada; o asmdbg usa a listagem do NASM), `IMPDEF`/`EXPDEF` (DLLs do OS/2/Windows).
- Lido mas raro no NASM: `LIDATA` (dados repetidos), `LEXTDEF`/`LPUBDEF` (símbolos locais ao objeto) —
  aceitos para objetos de outros montadores.

---

## 8. Receitas

**Vários fontes com dados compartilhados no DGROUP**

```nasm
; main.asm
bits 16
group dgroup dados bss
extern desenha
global placar
segment code
..start:
    mov ax, dgroup
    mov ds, ax
    call desenha                ; near: mesmo segmento "code" (public) do outro objeto
    mov ax, 4C00h
    int 21h
segment dados public class=DATA
placar: dw 0
segment bss public class=BSS
buffer: resb 1024
segment stack stack class=STACK
    resb 512
```

```nasm
; video.asm
bits 16
group dgroup dados
extern placar
global desenha
segment code
desenha:
    inc word [placar]           ; DS = DGROUP, como no main
    ret
segment dados public class=DATA
cor: db 0Fh
```

```toml
target = "exe"
sources = ["src/main.asm", "src/video.asm"]
output = "build/jogo.exe"
entry_points = ["..start"]
```

**Rotina em outro segmento de código (far)**

```nasm
segment code2
rotina:
    ; ...
    retf                        ; chamada com call far rotina
```

**Ponteiro far numa tabela**

```nasm
segment dados
tabela: dw rotina, seg rotina   ; offset e segmento (relocado na carga)
...
    call far [tabela]
```

**Inspecionar o que saiu**

```
asmdbg link --info build\obj\main.obj build\jogo.exe
```
