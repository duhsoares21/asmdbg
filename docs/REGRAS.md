# asmdbg — Especificação das regras

Documento de referência das detecções do `asmdbg check`. É a especificação: o código
(`asmdbg/catalog.py` + `asmdbg/analysis/`) implementa exatamente o que está aqui, e o corpus
(`tests/corpus/<ID>/`) prova cada linha da tabela com uma variante `bad` (o achado tem de sair)
e uma `good` (zero achados de qualquer ID).

## Como manter este documento atualizado

Qualquer mudança em regra (nova, removida, título, severidade, definição, exceção) é feita
nos quatro lugares no mesmo commit:

1. `asmdbg/catalog.py` — ID, título, severidade e orientação de correção (`hint`).
2. Este documento — linha da tabela "Regras" (título, severidade e "Como corrigir" idênticos
   ao catálogo) e,
   se mudou o comportamento, a seção do modelo correspondente.
3. `tests/corpus/<ID>/` — caso `bad`/`good` cobrindo o comportamento novo; regressões de falso
   positivo entram na variante `good`, de falso negativo na `bad`. Atualizar a tabela "Corpus".
4. `README.md` — tabela resumida de regras.

`tests/test_docs_sync.py` falha se catálogo, este documento, o guia (docs/GUIA.md) e o corpus não listarem o
mesmo conjunto de IDs com os mesmos títulos e severidades. `tests/test_corpus_integrity.py`
exige um caso por ID. Comportamentos que não cabem num caso bad/good (configuração, supressão,
agrupamento) ficam em `tests/test_rule_hardening.py`. LOOP001 e CC* só existem na versão C e têm os casos em `tests/test_core_loop_counter.py` e
`tests/test_core_c_compiler.py`. Os casos do corpus foram reduzidos a partir de bugs reais de um projeto NASM + C + SDL3.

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
- Todo achado orienta a correção: a mensagem traz o caso concreto (o que ler, o que testar, qual
  registrador ou função) e o relatório acrescenta a orientação genérica da regra ("como
  corrigir", coluna da tabela abaixo; no JSON `hint`, no SARIF `help`).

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

### Alcançabilidade (CFG001-CFG003)

Entradas: início de toda função e todo label de código cujo endereço é usado fora de
jmp/jcc/call (tabela `dq label`, `lea`, `mov reg, label`). Segue queda de fluxo, saltos diretos
(inclusive para outra unidade) e calls. Terminam o caminho: ret, jmp, ud2, hlt e call para
função conhecida que não retorna (exit, abort, ExitProcess, longjmp...).

### Flags decididas (FLAGS002)

Cada caminho carrega o conjunto de combinações possíveis de CF, ZF, SF, OF e PF desde a última
instrução que pode ter alterado as flags (qualquer instrução fora de uma lista das que
certamente preservam — mov, lea, push/pop, SSE aritmético, cvt, set/cmov... — reinicia o
conjunto). Cada Jcc separa o conjunto em tomado e não tomado; nas junções os conjuntos são
unidos. Um Jcc com um dos lados vazio em todos os caminhos tem resultado decidido.

### Liveness (REG001)

Por função, de trás para frente sobre o CFG. Vivos no `ret`: rax, rdx, xmm0, xmm1, callee-saved
da ABI da função e o que algum chamador lê depois do call (ponto fixo entre funções). Em call:
o que o destino lê — protótipo C (exato se não for variádico), conjunto vivo na entrada da
função asm chamada, ou todos os registradores de argumento + rax se desconhecido. Call externo
define rax/xmm0; os outros caller-saved que ele destrói não são tratados como mortos (se forem
lidos depois, o achado é ABI002). Tail call, salto indireto, salto para fora da função e função
com endereço tomado: tudo vivo. Escrita parcial (8/16 bits, movss reg-reg, insert) não mata o
valor anterior.

### Recursos (RES001-RES002)

Construtor = função externa com protótipo que devolve ponteiro e cujo nome (sem `_sysv`) tem
verbo de criação (Create, Open, Load, New, Alloc, Dup, Clone; malloc/calloc/strdup/fopen...).
Destrutor = função externa com verbo de liberação (Destroy, Close, Free, Delete, Release,
Unload, Dispose; free/fclose) e um parâmetro ponteiro; o par é pelo tipo apontado.
Encerramento de biblioteca documentado como destruidor de todos os objetos também libera os
tipos que a documentação lista: `MIX_Quit` → MIX_Mixer, MIX_Track, MIX_Audio, MIX_Group,
MIX_AudioDecoder (tabela `_TEARDOWN` em `analysis/resources.py`; só entra função com documentação
explícita).

### Includes (INC001-INC002)

Usa os `%include` ativos de cada unidade (resolvidos como o NASM) e o local de origem de cada
statement depois do `nasm -E`. Guarda reconhecida: primeira linha `%ifndef X`, segunda
`%define X`, última `%endif`.

### Seções e montagem real (SEC001-SEC002, BLD001)

O resto da análise usa só o `nasm -E` (pré-processamento): erro de montagem (símbolo inexistente,
operando inválido) e falhas da geração de debug não apareciam antes da compilação. O BLD001 monta
cada unidade num diretório temporário com as flags do build: `-f`/`-D`/`-I` + `build_flags`
(`-g`, `-F<formato>`, `-O<n>` do `compile_commands.json`, `nasm_flags` do asmdbg.toml ou, sem
asmdbg.toml, `-g -Fcv8` / `-g -Fdwarf` quando o CMakeLists passa esse formato ao NASM). Saída 1 do
NASM é erro com mensagem (reportado na linha que o NASM indica); sinal ou código NTSTATUS
(≥ 0xC0000000) é queda: a unidade é montada de novo sem `-g`/`-F` para separar a geração de debug.

Seções no COFF (win32/win64, conferido no objeto do NASM 3.02): só `.text` (código), `.data`,
`.rdata`, `.bss`, `.pdata` e `.xdata` têm tipo próprio; qualquer outro nome sem atributo de tipo
(`code`/`text`/`data`/`rdata`/`bss`/`info`) recebe as flags de código executável (0x60500020),
inclusive `.rodata`, `.const` e `.data$x`. No elf64 um nome desconhecido é dado somente leitura.
A unidade começa na `.text`; `struc`/`endstruc` voltam à seção corrente com um `[section]` de
expansão de macro, que não conta como diretiva escrita.

Queda conhecida (NASM 3.02, `-g -Fcv8`, código 0xC0000005 sem mensagem): duas seções executáveis
com linhas de arquivos diferentes, como a `.text` com dados vindos de um include sem seção e uma
`.rodata` do `.asm` (reduzido por delta a partir de um projeto real). A condição exata depende da
ordem das seções e dos arquivos, por isso a mensagem do BLD001 só descreve as seções da unidade
e as correções que a desfazem (SEC001 ou SEC002).

### DOS .COM (DOS001-DOS006)

Só em projeto `target = "com"` (16 bits, `nasm -f bin`), que não roda as regras de x86-64. Interpretação
abstrata por caminho dentro de cada rotina: constantes de AX..BP (número ou endereço de label), o
estado de AH (constante, definido com valor desconhecido, vindo do chamador ou destruído), a
profundidade da pilha em bytes, DS/ES/SS (segmento do programa, constante ou desconhecido) e uma
pilha simbólica para `push`/`pop` de segmentos. O programa principal começa na primeira instrução
da imagem com DS = ES = SS = segmento do programa e AH sem função; as outras rotinas (alvos de `call`,
globais e trechos órfãos que o caminho principal não alcança) começam com AH e segmentos
desconhecidos, que nunca geram achado. `int 21h` com AH = 4Ch/00h/31h e `int 20h`/`int 27h` encerram o
caminho; `call` deixa os registradores desconhecidos e mantém os segmentos.

### Contador de laço em memória (LOOP001)

Só na versão C do asmdbg (fase FX5b); vale para x86-64 e para DOS, com entry point em assembly. Medição e
motivo de cada condição: `docs/timeflow/MEDICAO5.md`. Classe pública mais próxima: CWE-665 (Improper Initialization).

Primeiro a estrutura, por variável de nome fixo (`[count]`, `[estado + 4]`): ela conta as voltas do laço (toda volta
passa por uma atualização, e um teste dela encerra o laço); toda atualização dela está num laço que ela conta
(contador puro); nenhuma outra saída do laço volta ao programa (um laço que para no meio pode ser um cursor que
continua depois); e ela pode chegar à cabeça do laço com o valor que tinha na entrada da função. Só para as que
sobram o motor (`core/analysis/loop_paths`) segue o programa desde o entry point com um estado explícito: valor da
variável (intervalo) e quem a escreveu, variáveis de controle (só recebem valores prontos e são comparadas com
constantes, como o estado do jogo) e os registradores que as levam. Comparação entre valores conhecidos decide o
salto. O retorno de uma chamada só volta a quem a fez com aquele estado. Há achado quando dois caminhos trazem
valores que se excluem: uma constante (valor inicial ou reset) e a sobra de uma contagem.

### C pelo gcc (CC001-CC003)

Só na versão C do asmdbg (fase C10a). As regras acima leem assembly; o C do projeto é julgado pelo
próprio gcc do toolchain. Cada fonte de `c_sources` é compilado de novo com as opções do build (a
entrada dele no `compile_commands.json` de `build_dir` ou de `cmake-build-*`), mais `-Wall -Wextra
-fanalyzer` (antes das opções do build, para um `-Wno-...` do projeto continuar valendo; `-Werror` sai),
numa pasta temporária. O que o gcc imprime vira achado: aviso → CC001, aviso `-Wanalyzer-*` → CC002,
erro → CC003. O objeto do achado é a opção do gcc sem o `=` final (`-Wunused-variable`), o que permite
suprimir uma classe de aviso. As notas do gcc (o caminho de eventos do `-fanalyzer`, "declarado aqui")
viram `related`. Só contam lugares dentro da raiz do projeto e fora das pastas de build. Fonte que o
build não lista é compilado só com `c_include_dirs`; se faltar um header (de biblioteca que o build
acharia), o fonte fica de fora em vez de virar CC003. O servidor guarda a última compilação de cada
fonte e só compila de novo quando o texto, as opções ou um arquivo incluído mudam. Num projeto só C
(sem unidades NASM) só estas regras rodam.

## Regras

| ID | Sev. | Título | Definição | Onde reporta | Não reporta / limites | Como corrigir |
|---|---|---|---|---|---|---|
| STK001 | erro | call com RSP desalinhado | call (ou tail call, inclusive `jmp rax`/`jmp [ptr]` com `d = 0`) para destino externo/indireto com RSP ≠ 0 mod 16 em algum contexto | o call; `chain` = funções do entry point ao destino; `origin` = primeiro call, subindo a cadeia, feito por função que entrou com `e = 8`; mensagem conta as outras cadeias | calls internos (o efeito aparece no callee) | Ajuste a pilha antes do call (sub rsp, 8 ou um push a mais) para que RSP fique múltiplo de 16; corrija no ponto de origem da cadeia. |
| STK002 | aviso | alinhamento correto por acaso (dois erros se anulam) | função que entra com `e ≠ 8` e faz calls com `r = 0` só por causa do ajuste local | um achado por função, no primeiro desses calls; `related` = call que causou a entrada desalinhada + os outros calls | — | Corrija a entrada desalinhada (o call em 'related') e remova o ajuste local que a compensa, juntos. |
| STK003 | erro | profundidade de pilha diferente entre caminhos | junção com `d` diferente, `ret` com `d ≠ 0` ou tail call com `d ≠ 0` | a junção / o `ret` / o `jmp` | `d` desconhecido (vira STK006) | Faça cada push/sub ter o pop/add correspondente em todos os caminhos antes do ret ou da junção. |
| STK004 | aviso | salto para label de outra função | jmp/jcc para label (não-local ou local `Outra.x`, mesma ou outra unidade) cujo dono é outra função e que não é início de função | o salto; objeto = label alvo (suprimível por `"arquivo:Label"`) | salto para início de função (tail call) | Duplique o trecho comum como label local da função ou transforme-o em função chamada com call. |
| STK005 | erro | call Win64 sem shadow space de 32 bytes | call para destino Win64 com menos de 32 bytes reservados por `sub rsp` desde o último push | o call | — | Reserve pelo menos 32 bytes (sub rsp, 32 + alinhamento) antes de chamar funções Win64. |
| STK006 | aviso | análise de pilha inconclusiva (salto indireto ou RSP dinâmico) | tabela de saltos (`jmp [base + idx*8]`), salto indireto com pilha não vazia, ou call/ret/tail call com RSP desconhecido | o salto / call / ret; `related` = instrução que tornou RSP desconhecido | `sub rsp, reg` realinhado por `and rsp, -16` + `leave` | Realinhe RSP com and rsp, -16 e restaure por rbp/leave, ou torne o destino do salto direto. |
| STK007 | erro | escrita sobrescreve endereço de retorno salvo | escrita via `[rsp+k]`/`[rbp+k]` (k constante, profundidade conhecida) que cobre algum dos 8 bytes do endereço de retorno | a escrita | profundidade ou deslocamento desconhecidos; escrita acima do retorno (home area/argumentos) | Reserve espaço com sub rsp antes de escrever argumentos/locais e use deslocamentos dentro dele. |
| STK008 | aviso | escrita abaixo da área de pilha reservada | escrita via `[rsp+k]`/`[rbp+k]` com algum byte abaixo do RSP atual | a escrita | red zone SysV (128 bytes) em função folha com ABI interna SysV | Reserve a área com sub rsp antes de escrever; abaixo de RSP o próximo call ou interrupção sobrescreve o dado. |
| FLAGS001 | aviso | salto condicional usa flags sobrescritas | CMP/TEST/COMIS ainda não consumido, substituído por outra instrução que escreve flags antes de um Jcc | o Jcc; `related` = instrução intermediária | depois que Jcc/setcc/cmovcc/adc consomem a comparação; Jcc só de CF após inc/dec (CF preservado) | Mova o CMP/TEST para logo antes do Jcc ou a instrução intermediária para antes da comparação. |
| FLAGS002 | aviso | salto condicional com resultado já determinado | Jcc cujo resultado já está decidido pelos Jcc anteriores sobre as mesmas flags (conjunto de combinações CF/ZF/SF/OF/PF possíveis desde o último escritor, estreitado a cada Jcc): sempre ou nunca tomado em todos os caminhos | o Jcc; `related` = instrução que definiu as flags | Jcc com os dois lados possíveis em algum caminho; instruções que podem alterar flags reiniciam o conjunto | Troque o salto sempre tomado por jmp, remova o nunca tomado, ou corrija a condição que deveria ser testada. |
| ABI001 | erro | callee-saved alterado sem restaurar | callee-saved da ABI da função com valor diferente do de entrada em algum `ret`, inclusive destruído por call a código de outra ABI | primeira escrita (ou o call que destruiu); um achado por local, listando os registradores; `related` = rets | salvo/restaurado por push/pop, `mov` em slot de pilha ou cópia em registrador | Salve o registrador na entrada (push ou mov para a pilha) e restaure antes de cada ret. |
| ABI002 | erro | caller-saved usado após call como se preservado | leitura de registrador destruído por um call em algum caminho, inclusive como argumento (int/ponteiro) de um call seguinte com protótipo conhecido; depois de call `void`, rax/xmm0 também são lixo | a leitura; objeto = registrador; `related` = o call | registrador redefinido depois do call; rax/xmm0 (retorno) | Recarregue o valor depois do call ou guarde-o num registrador callee-saved/na pilha antes. |
| ABI003 | erro | direction flag ativo em call ou retorno | DF possivelmente ativo (`std` sem `cld`) em call, ret ou tail call | a instrução de fronteira | depois de `popf` (DF desconhecido); depois de um call (a ABI garante DF limpo na volta) | Execute cld depois da operação de string com std e antes de qualquer call/ret. |
| ABI004 | erro | XMM6-XMM15 não preservado pela função Win64 | como ABI001, para xmm6-15 em função com ABI Win64 | primeira escrita (ou o call); um achado por local | salvo/restaurado por `movdqu`/`movaps` em slot de pilha | Salve xmm6-xmm15 usados com movdqu/movaps na pilha e restaure antes do ret. |
| PRT001 | erro | argumento com valor de outro parâmetro/tipo incompatível | inteiro ≠ 0 em parâmetro ponteiro, ponteiro em parâmetro inteiro, mesmo valor em dois parâmetros de tipos incompatíveis | o call; `related` = definição do valor | parâmetros variádicos | Passe em cada registrador de argumento o valor do tipo que o protótipo C pede. |
| PRT002 | erro | nível de ponteiro trocado (valor vs endereço) | `lea [s]` (endereço) vs `mov r, [s]` (conteúdo) incompatível com o nível do parâmetro; tipo do conteúdo inferido ou de `[types]`; parâmetro repassado intacto herda o tipo | o call que recebe o valor errado | tipo do conteúdo desconhecido | Use lea para passar o endereço do símbolo e mov para passar o conteúdo, conforme o nível do parâmetro. |
| PRT003 | erro | int/float no banco de registradores errado | parâmetro float/double com xmm destruído por call anterior ou nunca definido na função (e que não é argumento dela); valor float (símbolo com literal float) em registrador inteiro de argumento | o call | xmm de argumento da própria função (pode ser repasse) | Passe float/double em xmm (movss/movsd) e inteiros/ponteiros nos registradores inteiros da ABI. |
| PRT004 | erro | retorno testado com largura errada | retorno de call (em rax ou copiado para outro registrador) testado/comparado com largura errada: bool além de AL; ponteiro/int64 só em parte (inclusive cópia de 32 bits); int32 testado em 64 bits | a instrução que testa | retorno de função asm interna (sem protótipo) | Teste a largura do tipo de retorno: al para bool, eax para int, rax para ponteiro/int64. |
| RET001 | erro | retorno indefinido em algum caminho | função asm cujo rax é lido pelo chamador (resultado usado) tem caminho de `ret` em que rax não foi definido ou ficou com o lixo de um call `void` | o `ret` do caminho; objeto = rax; `related` = uso no chamador | resultado nunca usado pelos chamadores; retorno só em xmm0 | Defina rax em todos os caminhos até o ret (ex.: xor eax, eax no caminho de erro) e documente o contrato. |
| REG001 | aviso | valor escrito em registrador nunca lido | escrita de registrador por instrução cujo único efeito é escrever (mov, lea, movzx/movsx, cvt*, mov* SSE) sem leitura antes de ser sobrescrito ou de a função terminar; liveness interprocedural (ver modelo) | a instrução; objeto = registrador; mensagem cita o call seguinte que não lê o argumento | rsp/rbp; pop; instruções que também escrevem flags; função sem ponto fixo; registrador lido por chamador (saída) | Remova a instrução ou use o valor onde ele era esperado (às vezes o registrador errado foi lido depois). |
| RES001 | aviso | resultado de função falível ignorado ou usado sem verificação | ponteiro devolvido por construtor (pode ser NULL) descartado, passado como argumento ponteiro de função externa ou usado como endereço antes de test/cmp; segue cópias entre registradores e mov para/de global | o uso (ou o call, se descartado); objeto = construtor; `related` = criação | verificação em outra função; uso só por funções asm internas | Teste o ponteiro (test rax, rax / jz erro) logo após o call e trate a falha antes de usá-lo. |
| RES002 | aviso | recurso criado sem liberação correspondente no projeto | construtor de `T*` chamado no projeto e nenhum destrutor de `T*` chamado em lugar nenhum | a primeira criação; objeto = tipo; `related` = outras criações; mensagem sugere o nome provável do destrutor | liberação por função sem protótipo conhecido; objeto individual liberado ou não (o par é por tipo) | Chame a função que libera esse tipo de recurso no encerramento (ou antes de recriá-lo). |
| CFG001 | erro | execução continua além do fim da seção de código | instrução alcançável que não termina o caminho (não é ret/jmp/ud2/hlt nem call para função que não retorna) e é a última da seção ou é seguida de dados | a instrução | call para exit/abort/ExitProcess/longjmp... | Termine o caminho com ret ou jmp para a continuação pretendida. |
| CFG002 | aviso | função cai na função seguinte sem ret | instrução alcançável que cai (sem ret/jmp) no início de outra função (alvo de call, global ou entry point) | a instrução; objeto = função seguinte | label órfão (por definição não recebe queda de fluxo) | Termine a função com ret/jmp, ou faça a continuação explícita com jmp/call. |
| CFG003 | aviso | código inalcançável | instrução que nenhum caminho alcança (a partir das funções, de labels com endereço tomado e seguindo quedas, saltos e calls) | primeira instrução de cada trecho | preenchimento (nop/int3/ud2); label não-local depois de jmp vira função órfã, não código morto | Remova o trecho ou ligue-o ao fluxo (o salto que deveria chegar nele pode estar errado). |
| CFG004 | aviso | salto para a instrução seguinte | jmp/jcc cujo alvo é a próxima instrução | o salto; objeto = label alvo | — | Remova o salto; se havia intenção de pular algo, o alvo está errado. |
| MEM001 | erro | escrita maior que o símbolo | escrita em `simbolo` (offset 0, sem registrador no endereço) mais larga que o símbolo | a escrita; objeto = símbolo | — | Use a largura do símbolo (byte/word/dword) ou aumente a declaração. |
| MEM002 | erro | leitura maior que o símbolo | como MEM001, para leitura | a leitura | — | Leia com a largura do símbolo (movzx/movsx para estender) ou aumente a declaração. |
| MEM003 | erro | acesso com offset constante fora do símbolo | `simbolo + k`: com k > 0, k + largura passa do fim; com k < 0, o acesso passa do fim do símbolo onde cai (ou começa antes de qualquer símbolo da seção) | o acesso | label de fim (`x_end - 4`) cai no símbolo anterior: checado contra ele | Corrija o deslocamento ou a largura para ficar dentro do símbolo. |
| MEM004 | erro | operando de memória sem tamanho: NASM assume byte | instrução inteira com operando de memória sem `byte/word/dword/qword` cujo tamanho não vem de outro operando (imediato ou unária): o NASM 3 monta como byte sem avisar | a instrução | alvo provadamente de 1 byte (`db`/`resb`, campo `resb 1`); `push/pop/call/jmp [mem]`, `lea`, SSE | Escreva o tamanho explícito (byte/word/dword/qword) igual ao da declaração. |
| MEM006 | erro | acesso ultrapassa campo de estrutura ou elemento de array | campo de struc resolvido pelo deslocamento (`[r + S.campo + k]`): k + largura > tamanho do campo; array com base e stride comprovados no bloco que domina o acesso: largura > stride | a instrução; objeto = campo/array | campo/stride ambíguo; elemento de 1 byte (`resb`) no caso de stride | Use a largura do campo/elemento declarado ou corrija o deslocamento. |
| MEM007 | aviso | acesso parcial a campo de estrutura | acesso com tamanho explícito menor que o elemento do campo (para campo-array `resb 16`, o elemento é 1 byte) | a instrução; objeto = campo; mensagem traz a chave `[suppress]` da linha | largura vinda só de registrador (`mov al, [..]`) | Acesse o campo inteiro (movzx/movsx para ler parte com extensão) ou suprima se for intencional. |
| MEM008 | erro | acesso SIMD alinhado com endereço desalinhado | instrução que exige alinhamento (legacy SSE com operando de 128 bits, exceto movups/movupd/movdqu/lddqu/pcmpXstrX; VEX vmovaps/vmovapd/vmovdqa/vmovnt*) com endereço `[rsp+k]`/`[rbp+k]` provadamente ≠ 0 mod 16 | a instrução | endereço sem RSP/RBP rastreado; símbolos de dados (alinhamento de seção não modelado); requisito de 32/64 bytes só é provado quando o desalinhamento já aparece mod 16 | Alinhe o endereço a 16 bytes (ajuste da pilha/área local) ou use a forma não alinhada (movups/movdqu). |
| MEM010 | aviso | acesso usa registrador diferente do índice escalado | `[base + idx + S.campo]` com base de `lea [array]` e, no bloco que domina o acesso, o índice escalado pelo tamanho de S está em outro registrador | a instrução; objeto = array | o próprio índice escalado (imul/shl/lea) ou escala no endereço; acesso em label alvo de salto | Use no endereço o mesmo registrador que foi multiplicado pelo tamanho do elemento. |
| MEM011 | aviso | índice vindo de dado sem verificação de limites | `[tabela + idx*escala]` (tabela = símbolo ou base de `lea [simbolo]`) com idx carregado de um campo/elemento de outro dado, ou de variável ajustada por dec/sub (id 1-based), sem cmp/test do índice ou da memória de origem no bloco que domina o acesso | o acesso; objeto = registrador de índice; mensagem traz o número de elementos | contador simples carregado de variável sem ajuste; verificação fora do bloco dominante | Compare o índice com o número de elementos (cmp idx, N / jae erro) antes de indexar a tabela. |
| DIV001 | aviso | divisor vindo de variável sem verificação de zero | div/idiv com divisor em memória `[var]` ou registrador carregado de `[var]`, sendo var escrita em algum lugar do projeto, em .bss ou externa, sem test/cmp dela ou do registrador antes | a divisão; objeto = variável | variável de .data nunca escrita (constante); divisor imediato ou calculado | Teste o divisor (test reg, reg / jz) antes de div/idiv ou garanta que a variável nunca é zero. |
| LOOP001 | aviso | contador de laço em memória chega com a sobra de outra contagem | contador puro de um laço chega a ele, por um caminho, com uma constante e, por outro, com o que uma contagem (de outra função, ou do próprio laço numa passagem anterior) deixou | a primeira instrução do laço; objeto = a variável; `chain` = funções em andamento no caminho da sobra; `related` = quem escreveu cada valor e as chamadas da função | endereço tomado, acesso por índice, escrita alcançada só por ponteiro/callback, global citada pelos fontes C; acumuladores; laço com outra saída; projeto com `main` em C; mais de 1 milhão de passos (nada é dito) | Reinicie o contador logo antes do laço (mov dword [contador], 0), e não só num dos caminhos que chegam a ele: o valor inicial do .bss/.data só vale na primeira vez. |
| HYG001 | erro | extern sem definição no projeto nem em bibliotecas | extern não resolvido por global de outro .asm, protótipo/variável em `c_sources`/`c_include_dirs` ou `known_externs` (aceita curinga fnmatch) | a linha do extern; objeto = nome | — | Defina o símbolo (global no .asm certo), corrija o nome ou declare-o em known_externs se vier de biblioteca. |
| HYG002 | aviso | %define apontando para símbolo não declarado | `%define A B` em ramo `%if` ativo, com B identificador que não é extern, global, label, macro nem outro %define | a linha do %define; objeto = A | valores que não são um identificador simples | Corrija o nome no %define ou declare o símbolo de destino (extern/label). |
| HYG003 | aviso | extern não usado | extern sem nenhuma referência depois do pré-processamento (em nenhuma unidade que inclui a declaração) | a linha do extern; objeto = nome | — | Remova a declaração extern. |
| HYG004 | aviso | global sem definição correspondente | `global X` sem label/definição de X na unidade (inclusive X só declarado `extern`) | a declaração; objeto = nome | — | Defina o label na mesma unidade ou remova o global (e declare extern onde ele é definido). |
| HYG005 | aviso | label NASM sem dois-pontos | label sozinho na linha sem `:` (o NASM aceita como `label-orphan`, quase sempre erro de digitação) | o label; objeto = nome | label com instrução na mesma linha | Acrescente ':' ao label (ou corrija a instrução que foi lida como label). |
| HYG006 | aviso | dado definido e nunca referenciado | label em .data/.bss/.rodata sem nenhuma referência (instrução, dado, equ); global conta como usado se outra unidade declara extern ou o C cita o nome | a definição; objeto = nome | dados de include usados em alguma unidade; campos de struc | Remova o dado ou use-o onde ele deveria ser usado. |
| HYG007 | aviso | dado escrito e nunca lido | dado cujas referências são todas escritas (mov [x], ... e leitura-modificação-escrita como inc/add [x]) | a definição; objeto = nome | endereço tomado (lea, dq x, mov reg, x) conta como leitura | Remova as escritas e o dado, ou leia-o onde o valor deveria ser usado. |
| HYG008 | aviso | função do wrapper C nunca chamada | função definida em `c_sources` sem referência no asm (call, extern usado, endereço) e sem chamada no C | a linha da definição no .c; objeto = nome | funções `static` e `main` | Remova a função do wrapper ou chame-a onde ela era necessária. |
| HYG009 | aviso | label local com o nome de um global de outra unidade | label (dado ou código, não `.local`/`..@`) definido sem `global` numa unidade enquanto outra unidade define o mesmo nome com `global` | a definição local; `related` = a definição global e os `extern` das outras unidades; objeto = nome | label com `global`/`extern` na própria unidade; campos de `struc`; nenhum global com o nome (aí o `extern` cai no HYG001, que aponta a definição sem `global`) | Se é a mesma variável/função, apague a definição local e declare extern no arquivo; se é outra, renomeie. Com o mesmo nome, o arquivo usa a cópia local e quem declara extern usa a global: o que um grava o outro não vê. |
| INC001 | aviso | include sem guarda incluído mais de uma vez | o mesmo arquivo chega duas vezes à unidade por `%include` (direto ou aninhado) sem guarda `%ifndef X / %define X / %endif` | o segundo `%include`; objeto = arquivo; mensagem sugere o nome da guarda | arquivo com guarda | A correção é no próprio arquivo .inc acusado, não no .asm que faz o %include: envolva TODO o conteúdo do .inc numa guarda. Antes da primeira linha de código (comentários podem ficar acima) escreva %ifndef NOME_INC e, logo abaixo, %define NOME_INC; depois da última linha do arquivo escreva %endif. NOME_INC é só uma marca de “já incluído”: não precisa de valor nem é usado em outro lugar; use o nome do arquivo em maiúsculas (types.inc → TYPES_INC). Na primeira inclusão a marca é criada; nas seguintes o %ifndef é falso e o NASM pula o arquivo inteiro. |
| INC002 | aviso | include com dados ou código em várias unidades | include que define dados ou código (em seção real, não `struc`/`absolute`) e é incluído por duas ou mais unidades | o primeiro dado/código no include; `related` = os `%include` | include com só extern/equ/struc/macros | Defina o dado/código num único .asm (global) e deixe no include só extern, equ, struc e macros. |
| SEC001 | aviso | seção desconhecida no win64 vira seção de código | formato COFF (win32/win64) e diretiva `section` escrita com nome fora de `.text/.data/.rdata/.bss/.pdata/.xdata`, sem atributo de tipo, numa seção que recebe dados e nenhuma instrução | a diretiva `section`; objeto = nome da seção; mensagem sugere `.rdata`/`.data` e a forma com `%ifdef WIN32` | elf64; seção com atributo (`section .rodata rdata`); seção com instruções (código intencional) | Use section .rdata para constantes ou section .data para dados alteráveis (os dois nomes montam também no elf64); no win64 um nome que o NASM não conhece, como .rodata, vira seção de código executável. |
| SEC002 | aviso | dados caem na .text por falta de diretiva section | `d*`/`res*` na `.text` antes de qualquer diretiva `section` escrita na unidade, ou vindos de um include que não declara seção | o primeiro dado de cada trecho; objeto = arquivo do dado; o mesmo local em várias unidades vira um achado que lista as unidades | dado escrito no próprio .asm depois de `section .text` (tabela de saltos); `struc`/`absolute` | Escreva section .data (ou .rdata para constantes, .bss para res*) logo antes dos dados; se eles vêm de um .inc, coloque a diretiva dentro do próprio .inc, para não depender da seção ativa no ponto do %include. |
| BLD001 | erro | o NASM não monta a unidade com as flags do build | o NASM, chamado com as flags do build (inclusive `-g`/`-F`), sai com erro ou cai | erro: a linha que o NASM indica; queda: linha 1 da unidade, `related` = diretivas das seções executáveis e o primeiro dado de include nelas; objeto = arquivo da unidade | `nasm -E` falhando (é erro de configuração, exit 2); só avisos do NASM | Corrija o erro apontado; se o NASM caiu sem mensagem só com -g/-F (debug), deixe a .text como única seção executável da unidade (SEC001) ou tire dela os dados que vêm de include (SEC002). |
| DOS001 | erro | string do INT 21h/09h sem '$' | `int 21h` com AH = 09h conhecido e DX = endereço de um label de dados (`mov dx, s`, `lea dx, [s+k]`) cujos bytes (do label até o próximo label ou instrução, linhas `db` sem label incluídas) não têm `$` a partir do deslocamento | o `int 21h`; objeto = label; `related` = definição da string | DX ou AH desconhecidos; dados não calculáveis (`times`, expressão relocável) | Termine a string com "$" (ex.: db "Ola", 13, 10, "$"); para imprimir um '$' use a função 02h caractere a caractere ou a 40h com o tamanho. |
| DOS002 | erro | INT 21h sem a função carregada em AH | `int 21h` alcançado por um caminho em que AH foi destruído e não recarregado: início do programa, interrupção que devolve em AX (INT 21h 30h/36h/39h–4Fh/56h–5Ch, INT 16h 00h/01h/10h/11h, INT 10h 08h/0Fh, INT 33h) ou instrução que grava AX (`mul`, `div`, `idiv`, `imul` de 1 operando, `cbw`, `aad`, `aam`, `lodsw`, `in ax`) | o `int 21h`; objeto = ah; `related` = quem destruiu AH | AH vindo do chamador (início de sub-rotina) ou de `call`; funções que só mudam AL (02h, 09h, 01h...) preservam AH | Carregue a função em AH (mov ah, NNh) logo antes de cada int 21h; o valor que estava em AH foi trocado pelo resultado da instrução ou interrupção anterior. |
| DOS003 | erro | push/pop desequilibrado antes do ret | `ret`/`retf`/`iret` com profundidade de pilha ≠ 0 desde a entrada da rotina, ou junção com profundidades diferentes (push/pop de 16 e 32 bits, pushf/popf, pusha/popa, `sub`/`add sp, imm`, `enter`/`leave`, `mov bp, sp`/`mov sp, bp`) | o `ret` / a primeira instrução da junção; `related` = o salto que chega com a outra profundidade | SP alterado por valor desconhecido (`mov sp, reg`) | Faça cada push ter o pop correspondente em todos os caminhos antes do ret (ou da junção); com pilha a mais, o ret volta para o valor empilhado e não para quem chamou. |
| DOS004 | erro | programa .COM termina sem INT 21h/4Ch ou INT 20h | caminho do programa principal (a partir da primeira instrução da imagem) que cai, sem INT 21h AH=4Ch/00h/31h, INT 20h/27h, `ret` ou `jmp`, nos dados, no fim do código ou numa sub-rotina chamada por `call` | a última instrução do caminho; objeto = a sub-rotina em que a execução cai | AH desconhecido no último `int 21h` (pode ser a saída) | Termine o programa principal com mov ax, 4C00h / int 21h (ou int 20h, ou ret com a pilha do início) antes dos dados e das sub-rotinas. |
| DOS005 | erro | variável acessada com segmento que não é o do programa | acesso à memória de um label do programa com o segmento usado (prefixo explícito, SS para base BP, senão DS) carregado com uma constante (ex.: `mov ax, 0B800h` / `mov ds, ax`); `int 21h`/09h com DS constante | o acesso; objeto = label (ou ds) | segmento desconhecido (vindo do chamador, `lds`/`les`, memória); `push cs`/`pop ds` e `push ds`/`pop ds` restauram | Restaure o segmento antes de acessar as variáveis do programa (push ds / pop ds em volta do trecho, ou push cs / pop ds), ou use o prefixo cs: no acesso. |
| DOS006 | erro | execução cai nos dados | `jmp`/`jcc`/`call` para um label de dados, ou sub-rotina (alvo de `call`, global ou trecho órfão) cujo caminho cai nos dados ou no fim do código sem `ret`/`jmp` | o salto / a última instrução; objeto = label de dados | o programa principal (é o DOS004) | Termine a rotina com ret ou jmp antes dos dados e corrija o salto que aponta para um label de dados. |
| CC001 | aviso | aviso do compilador C | aviso do gcc com as opções do build + `-Wall -Wextra` num fonte de `c_sources` | a linha do aviso; objeto = opção do gcc; `related` = notas do gcc | lugares fora da raiz ou nas pastas de build (headers de biblioteca) | Corrija o trecho do .c que o gcc aponta; se o aviso não se aplica, suprima pela opção do gcc (ex.: "main.c:-Wunused-parameter" = "CC001"). |
| CC002 | aviso | problema achado pelo analisador do gcc (-fanalyzer) | aviso `-Wanalyzer-*` do `-fanalyzer` (vazamento, uso depois do free, NULL, estouro, valor não inicializado) | a linha do problema; objeto = opção; `related` = caminho de eventos | o que o analisador do gcc não acha (ele analisa cada fonte sozinho) | Siga o caminho em 'related' (onde o valor nasce até onde dá errado) e corrija o ponto que falta: liberar, conferir NULL, inicializar ou limitar o tamanho. |
| CC003 | erro | fonte C não compila | erro (ou erro fatal) do gcc no fonte | a linha do erro (linha 1 do fonte quando o erro não tem lugar) | fonte fora do build sem um header de biblioteca (fica de fora) | Corrija o erro que o gcc aponta na linha; erros seguintes costumam ser efeito do primeiro. |

## Supressão (`[suppress]`)

`"arquivo:alvo" = "ID[,ID]"`. `arquivo` é o caminho relativo à raiz (aceita glob fnmatch, ex.
`"src/*.asm:*"`). `alvo` é `*` (arquivo inteiro), um número de linha, o nome da função do achado
ou o objeto do achado (registrador, extern, label, campo/array — coluna "Onde reporta"; achado
agrupado como `rsi,rdi` é suprimido por qualquer um dos nomes). Chave sem `:` ou ID que não
existe no catálogo é erro de configuração (exit 2), para não suprimir nada em silêncio.

Além do `[suppress]` do `asmdbg.toml`, vale o arquivo `.asmdbg/suppress.toml` da raiz do projeto
(mesmo formato, tabela `[suppress]`), que é o que a UI escreve pelo botão direito nos achados. As
duas tabelas se somam (a mesma chave junta os IDs). Caminhos com `[`, `*` ou `?` entram escapados
(`[[]`, `[*]`, `[?]`), porque o arquivo da chave é um padrão fnmatch.

## Corpus

Variantes podem ter `markers` (arquivos .inc/.c onde o achado sai, lidos só pelos marcadores
`; EXPECT:` ou `// EXPECT:`) e `c_sources` próprios. Artefatos de recorte (dado, argumento ou
recurso que o trecho copiado não usa) ficam em `[project.suppress]` do caso, pelo nome.

| Caso | Achados esperados na variante bad | O que a variante good protege |
|---|---|---|
| STK001 | STK001 ×2 (com chain e origin), STK002 (Process_Orb) | a mesma cadeia corrigida |
| STK002 | STK002 (PlayAudio → MIX_PlayTrack_sysv) | entrada alinhada |
| STK003 | STK003 (ret de UpdateLives) | caminhos com a mesma profundidade |
| STK004 | STK004 ×3 (jae/jmp Continue; jz para Bounce.skip, local de outra função) | labels locais próprios; tail call para início de função |
| STK005 | STK005 (SDL_Log direto) | 32 bytes reservados |
| STK006 | STK006 ×2 (call com RSP dinâmico, jmp por tabela) | reserva dinâmica realinhada; tail call por ponteiro (`jmp rax`) com pilha vazia |
| STK007 | STK007 ×2 (`[rsp+8]` depois de push; `[rbp+8]`) | escritas dentro da área reservada |
| STK008 | STK008 ×2 (escrita que cruza RSP; escrita abaixo de RSP em função não folha) | red zone SysV em função folha |
| FLAGS001 | FLAGS001 ×2 (cmp + add + je; cmp + inc + jl) | dec/jnz depois de cmp/je consumidos; inc + jc; soma de 128 bits com adc; ucomiss + ja |
| FLAGS002 | FLAGS002 (jae depois de jbe sobre o mesmo ucomiss) | jbe com fallthrough útil; cmp com jl/jg (três saídas) |
| ABI001 | ABI001 (r12 em Tile) | push/pop |
| ABI002 | ABI002 (edx após AddScore) | registrador redefinido |
| ABI003 | ABI003 ×3 (call, ret e tail call com DF ativo) | cld antes do call; pushfq/std/popfq; tail call limpo |
| ABI004 | ABI004 (xmm6 temporário) | xmm6 salvo com movdqu; rbx salvo no home area por mov |
| PRT001 | PRT001 (UpdateText) | tipos certos |
| PRT002 | PRT002 ×2 (renderer; ScoreValueOutput via UpdateText) | níveis de ponteiro certos |
| PRT003 | PRT003 (ptsize em esi) | float em xmm |
| PRT004 | PRT004 ×3 (ponteiro em AL, bool em EAX, ponteiro copiado para rcx e testado em ecx) | larguras certas |
| RET001 | RET001 (caminho de erro termina com o lixo de um call void) | xor eax, eax no caminho de erro |
| REG001 | REG001 (mov ecx, 3 sobrescrito sem uso) | rep stosb lendo rax/rcx/rdi implícitos |
| RES001 | RES001 ×2 (ponteiro passado sem teste; ponteiro descartado) | test rax, rax / jz antes do uso |
| RES002 | RES002 (Thing_Create sem Thing_Destroy no projeto) | função de liberação chamada; `good_teardown`: MIX_Quit libera mixer e track |
| CFG001 | CFG001 (última instrução sem ret) | ret no fim |
| CFG002 | CFG002 (Clamp cai em Reset) | ret antes da função seguinte |
| CFG003 | CFG003 (instrução depois de jmp) | salto condicional; função alcançada só pelo endereço numa tabela |
| CFG004 | CFG004 (jmp para o label seguinte) | sem o salto |
| MEM001 | MEM001 | largura certa |
| MEM002 | MEM002 ×2 | largura certa |
| MEM003 | MEM003 | movzx byte |
| MEM004 | MEM004 ×4 (`inc`/`mov` em `dd`, `cmp` com base em registrador) | tamanhos explícitos; `cmp` com reg, `db` e campo `resb 1` |
| MEM006 | MEM006 (qword em array de dd com stride 4) | dword |
| MEM007 | MEM007 (byte em campo dword) | dword |
| MEM008 | MEM008 ×4 (movaps, vmovaps, vmovdqa, pxor com RSP 8 mod 16) | os mesmos com RSP 0 mod 16; movups/vmovups sem exigência |
| MEM010 | MEM010 (índice escalado em ecx, acesso com rax) | índice próprio escalado por imul e por shl; laço em label alvo de salto |
| MEM011 | MEM011 (id lido de campo, dec, indexa tabela) | cmp ecx, N / jae antes do acesso |
| DIV001 | DIV001 (div por variável escrita em outra função) | test/jz antes do div; divisor constante nunca escrito |
| HYG001 | HYG001 (ScoreValueTexture) | extern resolvido |
| HYG002 | HYG002 + HYG001 + HYG003 (extern com typo) | nome certo |
| HYG003 | HYG003 (IntToString) | extern usado |
| HYG004 | HYG004 | global com label |
| HYG005 | HYG005 (`.continue` sem `:`) | label com `:` |
| HYG006 | HYG006 (dado sem referência) | dado usado só pelo endereço numa tabela; dado usado só por equ ($ - msg) |
| HYG007 | HYG007 (contador só incrementado) | o contador é lido |
| HYG008 | HYG008 (função do wrapper sem chamada) | função static chamada só pelo C |
| HYG009 | HYG009 (contador em .bss sem global no menu, global em game.asm, extern no render) | extern no menu; label local de outro nome e .loop |
| INC001 | INC001 (types.inc sem guarda incluído direto e por shapes.inc) | o mesmo arquivo com %ifndef/%define/%endif |
| INC002 | INC002 (tabela de dados num include usado por duas unidades) | dado definido num .asm (global) e extern no include |
| SEC001 | SEC001 (section .rodata com string no win64) | .rdata; %ifdef WIN32 .rdata / %else .rodata; section .rodata rdata |
| SEC002 | SEC002 ×2 (dado no .asm antes de qualquer section; include sem section) | section .data antes dos dois; tabela de saltos depois de section .text no próprio .asm |
| BLD001 | BLD001 (NASM 3.02 cai com -g -Fcv8), SEC001 (.rodata), SEC002 (dado do include na .text) | .rdata no .asm e section .data no include |
| DOS001 | DOS001 (string sem `$`) | `$` na linha `db` seguinte sem label; `lea dx, [s+4]`; AH=09h reaproveitado |
| DOS002 | DOS002 ×2 (depois do INT 16h; depois do INT 21h/3Dh) | `mov ah` antes de cada int; AH=02h reaproveitado |
| DOS003 | DOS003 ×2 (push sem pop; caminho que pula o pop) | pops em todos os caminhos |
| DOS004 | DOS004 (cai na sub-rotina; `bad_dados`: cai na string) | `int 20h`; `ret` com a pilha do início |
| DOS005 | DOS005 ×2 (DS = B800h; `es:` com ES = A000h) | `push ds`/`pop ds`; `push cs`/`pop ds` |
| DOS006 | DOS006 ×2 (`jmp` para tabela; sub-rotina sem ret) | `ret` e saída antes dos dados |
