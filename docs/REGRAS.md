# asmdbg — Especificação das regras

Documento de referência das detecções do `asmdbg check`. É a especificação: o código
(`asmdbg/catalog.py` + `asmdbg/analysis/`) implementa exatamente o que está aqui, e o corpus
(`tests/corpus/<ID>/`) prova cada linha da tabela com uma variante `bad` (o achado tem de sair)
e uma `good` (zero achados de qualquer ID).

## Como manter este documento atualizado

Qualquer mudança em regra (nova, removida, título, severidade, definição, exceção) é feita
nos quatro lugares no mesmo commit:

1. `asmdbg/catalog.py` — ID, título, severidade.
2. Este documento — linha da tabela "Regras" (título e severidade idênticos ao catálogo) e,
   se mudou o comportamento, a seção do modelo correspondente.
3. `tests/corpus/<ID>/` — caso `bad`/`good` cobrindo o comportamento novo; regressões de falso
   positivo entram na variante `good`, de falso negativo na `bad`. Atualizar a tabela "Corpus".
4. `README.md` — tabela resumida de regras.

`tests/test_docs_sync.py` falha se catálogo, este documento, o README e o corpus não listarem o
mesmo conjunto de IDs com os mesmos títulos e severidades. `tests/test_corpus_integrity.py`
exige um caso por ID. Comportamentos que não cabem num caso bad/good (configuração, supressão,
agrupamento) ficam em `tests/test_rule_hardening.py`. A base de regressão num projeto real é a
cópia congelada do Brick Smash em `tests/fixtures/bricksmash_c524549` (`test_stack.py`,
`test_values.py`, `test_report.py` fixam a lista exata de achados, todos conferidos no fonte).

## Princípios

- Erro só com prova. Quando um operando, símbolo, campo, stride ou valor de registrador não pode
  ser resolvido sem ambiguidade, a regra não acusa (falso negativo é preferível a ruído).
- Análise inconclusiva de pilha vira aviso explícito (STK006), nunca silêncio nem erro.
- Uma função cujo fluxo de valores não chega a ponto fixo (limite de iterações) não gera
  achados ABI/PRT: o resultado não seria confiável.
- Um achado por problema: o mesmo ID na mesma linha só se repete para objetos diferentes
  (ex.: dois registradores lidos depois de um call). Achados relacionados são agrupados
  (STK002 por função; ABI001/ABI004 por local de escrita, listando os registradores).
- Linha reportada é sempre a do fonte original (expansão de macro vai para a linha da chamada).

## Modelos comuns

### Pilha (STK, MEM008)

`e` = RSP mod 16 na entrada da função (depois do call empurrar o retorno); o correto é 8.
`d` = bytes empilhados desde a entrada (push/pop/sub/add/enter/leave/`lea rsp`/`mov rsp, rbp`).
Antes de um call, `r = (e - d) mod 16`; o call está alinhado se `r = 0` e o callee entra com
`e' = (r - 8) mod 16`. Entry points entram com `e = 8`; funções não alcançadas por eles são
analisadas com `e = 8`. Cada (função, e) é um contexto analisado uma vez; os outros calls que
chegam ao mesmo contexto são contados para o STK001 ("e mais N cadeias").

### Função e dono

Função = label não-local em seção de código que é alvo de `call`, declarado `global`, entry
point, ou órfão (a instrução anterior não cai nele e a função anterior não salta para ele).
Dono de um label (inclusive local `.x`, cujo nome completo é `Pai.x`) = a função cujo início o
precede no fonte. Salto para o início de outra função com `d = 0` é tail call.

### ABI

- Destino externo (não definido em nenhum .asm): `[[abi_rule]]` que case com o nome
  (fnmatch), senão `default_abi`.
- Função asm do projeto (como callee e como definição): `[[abi_rule]]` que case com o nome,
  senão `internal_abi`. Assim `main` chamado pela CRT do Windows é configurado como
  `match = "main", abi = "win64"` e tem de preservar rsi/rdi/xmm6-15 mesmo com código interno
  SysV. A detecção automática da UI cria essa regra quando a ABI interna difere da padrão.
- `call` indireto é tratado como destino externo com `default_abi`.

### Fluxo de valores (ABI001-002, PRT)

Por função, ponto fixo sobre o CFG. Cada registrador guarda a origem do valor (entrada, imediato,
endereço/conteúdo de símbolo, retorno de call, destruído por call, desconhecido). Slots de pilha
guardam valores salvos por `push` e por `mov`/`movdqu`/`movaps` em `[rsp+k]`/`[rbp+k]` (64 bits
para GPR, 128 para xmm); uma escrita que sobrepõe o slot o invalida. Call externo destrói os
caller-saved da ABI do destino; call interno destrói o que a função realmente destrói (ponto
fixo entre funções); registrador escrito de propósito por função asm interna é saída dela.

### Bloco que domina o acesso (MEM006 stride, MEM010)

As regras de array olham até 16 statements antes do acesso, parando em `jmp`/`call`/`ret` e em
label alvo de salto (outro caminho entra ali, então o que vem antes não vale para o acesso).
A base do array vem de `lea reg, [array]`; o stride, de `imul`, `shl`/`sal` por imediato ou
`lea r, [i*N]` / `[i + i*N]`, ou da escala do endereço.

### Largura do acesso (MEM, STK007-008)

Tamanho explícito (`byte`..`oword`) > instrução escalar SSE/AVX (`ss` = 4, `sd` = 8, `movq` = 8…)
> registrador vetorial da instrução packed (xmm = 16, ymm = 32) > registrador GPR da instrução.
O registrador de endereço (base/índice) nunca define a largura. Instruções de largura variável
(`pinsr*`, `pmovzx*`, gathers) ficam sem largura e não são checadas.

## Regras

| ID | Sev. | Título | Definição | Onde reporta | Não reporta / limites |
|---|---|---|---|---|---|
| STK001 | erro | call com RSP desalinhado | call (ou tail call, inclusive `jmp rax`/`jmp [ptr]` com `d = 0`) para destino externo/indireto com RSP ≠ 0 mod 16 em algum contexto | o call; `chain` = funções do entry point ao destino; `origin` = primeiro call, subindo a cadeia, feito por função que entrou com `e = 8`; mensagem conta as outras cadeias | calls internos (o efeito aparece no callee) |
| STK002 | aviso | alinhamento correto por acaso (dois erros se anulam) | função que entra com `e ≠ 8` e faz calls com `r = 0` só por causa do ajuste local | um achado por função, no primeiro desses calls; `related` = call que causou a entrada desalinhada + os outros calls | — |
| STK003 | erro | profundidade de pilha diferente entre caminhos | junção com `d` diferente, `ret` com `d ≠ 0` ou tail call com `d ≠ 0` | a junção / o `ret` / o `jmp` | `d` desconhecido (vira STK006) |
| STK004 | aviso | salto para label de outra função | jmp/jcc para label (não-local ou local `Outra.x`, mesma ou outra unidade) cujo dono é outra função e que não é início de função | o salto; objeto = label alvo (suprimível por `"arquivo:Label"`) | salto para início de função (tail call) |
| STK005 | erro | call Win64 sem shadow space de 32 bytes | call para destino Win64 com menos de 32 bytes reservados por `sub rsp` desde o último push | o call | — |
| STK006 | aviso | análise de pilha inconclusiva (salto indireto ou RSP dinâmico) | tabela de saltos (`jmp [base + idx*8]`), salto indireto com pilha não vazia, ou call/ret/tail call com RSP desconhecido | o salto / call / ret; `related` = instrução que tornou RSP desconhecido | `sub rsp, reg` realinhado por `and rsp, -16` + `leave` |
| STK007 | erro | escrita sobrescreve endereço de retorno salvo | escrita via `[rsp+k]`/`[rbp+k]` (k constante, profundidade conhecida) que cobre algum dos 8 bytes do endereço de retorno | a escrita | profundidade ou deslocamento desconhecidos; escrita acima do retorno (home area/argumentos) |
| STK008 | aviso | escrita abaixo da área de pilha reservada | escrita via `[rsp+k]`/`[rbp+k]` com algum byte abaixo do RSP atual | a escrita | red zone SysV (128 bytes) em função folha com ABI interna SysV |
| FLAGS001 | aviso | salto condicional usa flags sobrescritas | CMP/TEST/COMIS ainda não consumido, substituído por outra instrução que escreve flags antes de um Jcc | o Jcc; `related` = instrução intermediária | depois que Jcc/setcc/cmovcc/adc consomem a comparação; Jcc só de CF após inc/dec (CF preservado) |
| ABI001 | erro | callee-saved alterado sem restaurar | callee-saved da ABI da função com valor diferente do de entrada em algum `ret`, inclusive destruído por call a código de outra ABI | primeira escrita (ou o call que destruiu); um achado por local, listando os registradores; `related` = rets | salvo/restaurado por push/pop, `mov` em slot de pilha ou cópia em registrador |
| ABI002 | erro | caller-saved usado após call como se preservado | leitura de registrador destruído por um call em algum caminho | a leitura; objeto = registrador; `related` = o call | registrador redefinido depois do call; rax/xmm0 (retorno) |
| ABI003 | erro | direction flag ativo em call ou retorno | DF possivelmente ativo (`std` sem `cld`) em call, ret ou tail call | a instrução de fronteira | depois de `popf` (DF desconhecido); depois de um call (a ABI garante DF limpo na volta) |
| ABI004 | erro | XMM6-XMM15 não preservado pela função Win64 | como ABI001, para xmm6-15 em função com ABI Win64 | primeira escrita (ou o call); um achado por local | salvo/restaurado por `movdqu`/`movaps` em slot de pilha |
| PRT001 | erro | argumento com valor de outro parâmetro/tipo incompatível | inteiro ≠ 0 em parâmetro ponteiro, ponteiro em parâmetro inteiro, mesmo valor em dois parâmetros de tipos incompatíveis | o call; `related` = definição do valor | parâmetros variádicos |
| PRT002 | erro | nível de ponteiro trocado (valor vs endereço) | `lea [s]` (endereço) vs `mov r, [s]` (conteúdo) incompatível com o nível do parâmetro; tipo do conteúdo inferido ou de `[types]`; parâmetro repassado intacto herda o tipo | o call que recebe o valor errado | tipo do conteúdo desconhecido |
| PRT003 | erro | int/float no banco de registradores errado | parâmetro float/double com xmm destruído por call anterior ou nunca definido na função (e que não é argumento dela); valor float (símbolo com literal float) em registrador inteiro de argumento | o call | xmm de argumento da própria função (pode ser repasse) |
| PRT004 | erro | retorno testado com largura errada | retorno de call (em rax ou copiado para outro registrador) testado/comparado com largura errada: bool além de AL; ponteiro/int64 só em parte (inclusive cópia de 32 bits); int32 testado em 64 bits | a instrução que testa | retorno de função asm interna (sem protótipo) |
| MEM001 | erro | escrita maior que o símbolo | escrita em `simbolo` (offset 0, sem registrador no endereço) mais larga que o símbolo | a escrita; objeto = símbolo | — |
| MEM002 | erro | leitura maior que o símbolo | como MEM001, para leitura | a leitura | — |
| MEM003 | erro | acesso com offset constante fora do símbolo | `simbolo + k`: com k > 0, k + largura passa do fim; com k < 0, o acesso passa do fim do símbolo onde cai (ou começa antes de qualquer símbolo da seção) | o acesso | label de fim (`x_end - 4`) cai no símbolo anterior: checado contra ele |
| MEM004 | erro | operando de memória sem tamanho: NASM assume byte | instrução inteira com operando de memória sem `byte/word/dword/qword` cujo tamanho não vem de outro operando (imediato ou unária): o NASM 3 monta como byte sem avisar | a instrução | alvo provadamente de 1 byte (`db`/`resb`, campo `resb 1`); `push/pop/call/jmp [mem]`, `lea`, SSE |
| MEM006 | erro | acesso ultrapassa campo de estrutura ou elemento de array | campo de struc resolvido pelo deslocamento (`[r + S.campo + k]`): k + largura > tamanho do campo; array com base e stride comprovados no bloco que domina o acesso: largura > stride | a instrução; objeto = campo/array | campo/stride ambíguo; elemento de 1 byte (`resb`) no caso de stride |
| MEM007 | aviso | acesso parcial a campo de estrutura | acesso com tamanho explícito menor que o elemento do campo (para campo-array `resb 16`, o elemento é 1 byte) | a instrução; objeto = campo; mensagem traz a chave `[suppress]` da linha | largura vinda só de registrador (`mov al, [..]`) |
| MEM008 | erro | acesso SIMD alinhado com endereço desalinhado | instrução que exige alinhamento (legacy SSE com operando de 128 bits, exceto movups/movupd/movdqu/lddqu/pcmpXstrX; VEX vmovaps/vmovapd/vmovdqa/vmovnt*) com endereço `[rsp+k]`/`[rbp+k]` provadamente ≠ 0 mod 16 | a instrução | endereço sem RSP/RBP rastreado; símbolos de dados (alinhamento de seção não modelado); requisito de 32/64 bytes só é provado quando o desalinhamento já aparece mod 16 |
| MEM010 | aviso | acesso usa registrador diferente do índice escalado | `[base + idx + S.campo]` com base de `lea [array]` e, no bloco que domina o acesso, o índice escalado pelo tamanho de S está em outro registrador | a instrução; objeto = array | o próprio índice escalado (imul/shl/lea) ou escala no endereço; acesso em label alvo de salto |
| HYG001 | erro | extern sem definição no projeto nem em bibliotecas | extern não resolvido por global de outro .asm, protótipo/variável em `c_sources`/`c_include_dirs` ou `known_externs` (aceita curinga fnmatch) | a linha do extern; objeto = nome | — |
| HYG002 | aviso | %define apontando para símbolo não declarado | `%define A B` em ramo `%if` ativo, com B identificador que não é extern, global, label, macro nem outro %define | a linha do %define; objeto = A | valores que não são um identificador simples |
| HYG003 | aviso | extern não usado | extern sem nenhuma referência depois do pré-processamento (em nenhuma unidade que inclui a declaração) | a linha do extern; objeto = nome | — |
| HYG004 | aviso | global sem definição correspondente | `global X` sem label/definição de X na unidade (inclusive X só declarado `extern`) | a declaração; objeto = nome | — |
| HYG005 | aviso | label NASM sem dois-pontos | label sozinho na linha sem `:` (o NASM aceita como `label-orphan`, quase sempre erro de digitação) | o label; objeto = nome | label com instrução na mesma linha |

## Supressão (`[suppress]`)

`"arquivo:alvo" = "ID[,ID]"`. `arquivo` é o caminho relativo à raiz (aceita glob fnmatch, ex.
`"src/*.asm:*"`). `alvo` é `*` (arquivo inteiro), um número de linha, o nome da função do achado
ou o objeto do achado (registrador, extern, label, campo/array — coluna "Onde reporta"; achado
agrupado como `rsi,rdi` é suprimido por qualquer um dos nomes). Chave sem `:` ou ID que não
existe no catálogo é erro de configuração (exit 2), para não suprimir nada em silêncio.

## Corpus

| Caso | Achados esperados na variante bad | O que a variante good protege |
|---|---|---|
| STK001 | STK001 ×2 (com chain e origin), STK002 (Process_Ball) | a mesma cadeia corrigida |
| STK002 | STK002 (PlayAudio → MIX_PlayTrack_sysv) | entrada alinhada |
| STK003 | STK003 (ret de UpdateLives) | caminhos com a mesma profundidade |
| STK004 | STK004 ×3 (jae/jmp Continue; jz para Bounce.skip, local de outra função) | labels locais próprios; tail call para início de função |
| STK005 | STK005 (SDL_Log direto) | 32 bytes reservados |
| STK006 | STK006 ×2 (call com RSP dinâmico, jmp por tabela) | reserva dinâmica realinhada; tail call por ponteiro (`jmp rax`) com pilha vazia |
| STK007 | STK007 ×2 (`[rsp+8]` depois de push; `[rbp+8]`) | escritas dentro da área reservada |
| STK008 | STK008 ×2 (escrita que cruza RSP; escrita abaixo de RSP em função não folha) | red zone SysV em função folha |
| FLAGS001 | FLAGS001 ×2 (cmp + add + je; cmp + inc + jl) | dec/jnz depois de cmp/je consumidos; inc + jc; soma de 128 bits com adc; ucomiss + ja |
| ABI001 | ABI001 (r12 em Brick) | push/pop |
| ABI002 | ABI002 (edx após AddScore) | registrador redefinido |
| ABI003 | ABI003 ×3 (call, ret e tail call com DF ativo) | cld antes do call; pushfq/std/popfq; tail call limpo |
| ABI004 | ABI004 (xmm6 temporário) | xmm6 salvo com movdqu; rbx salvo no home area por mov |
| PRT001 | PRT001 (UpdateText) | tipos certos |
| PRT002 | PRT002 ×2 (renderer; ScoreValueOutput via UpdateText) | níveis de ponteiro certos |
| PRT003 | PRT003 (ptsize em esi) | float em xmm |
| PRT004 | PRT004 ×3 (ponteiro em AL, bool em EAX, ponteiro copiado para rcx e testado em ecx) | larguras certas |
| MEM001 | MEM001 | largura certa |
| MEM002 | MEM002 ×2 | largura certa |
| MEM003 | MEM003 | movzx byte |
| MEM004 | MEM004 ×4 (`inc`/`mov` em `dd`, `cmp` com base em registrador) | tamanhos explícitos; `cmp` com reg, `db` e campo `resb 1` |
| MEM006 | MEM006 (qword em array de dd com stride 4) | dword |
| MEM007 | MEM007 (byte em campo dword) | dword |
| MEM008 | MEM008 ×4 (movaps, vmovaps, vmovdqa, pxor com RSP 8 mod 16) | os mesmos com RSP 0 mod 16; movups/vmovups sem exigência |
| MEM010 | MEM010 (índice escalado em ecx, acesso com rax) | índice próprio escalado por imul e por shl; laço em label alvo de salto |
| HYG001 | HYG001 (ScoreValueTexture) | extern resolvido |
| HYG002 | HYG002 + HYG001 + HYG003 (extern com typo) | nome certo |
| HYG003 | HYG003 (IntToString) | extern usado |
| HYG004 | HYG004 | global com label |
| HYG005 | HYG005 (`.continue` sem `:`) | label com `:` |
