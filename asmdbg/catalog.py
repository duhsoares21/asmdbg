"""Catalogo de deteccoes: fonte de verdade em codigo (ID, titulo, severidade, como corrigir).

A especificacao completa (definicao, onde reporta, o que nao reporta) esta em docs/REGRAS.md;
tests/test_docs_sync.py garante que o documento, o guia (docs/GUIA.md) e o corpus listam exatamente estas
regras, com os mesmos titulos, severidades e orientacoes de correcao.
"""

from __future__ import annotations

from dataclasses import dataclass
from enum import Enum


class Severity(str, Enum):
    ERROR = "error"
    WARNING = "warning"


@dataclass(frozen=True)
class Rule:
    id: str
    title: str
    severity: Severity
    phase: str  # fase que criou a deteccao
    hint: str  # orientacao generica de correcao (a mensagem do achado traz o caso concreto)


_E, _W = Severity.ERROR, Severity.WARNING

RULES: dict[str, Rule] = {
    r.id: r
    for r in (
        Rule("STK001", "call com RSP desalinhado", _E, "F2",
             "Ajuste a pilha antes do call (sub rsp, 8 ou um push a mais) para que RSP fique múltiplo de 16; corrija no ponto de origem da cadeia."),
        Rule("STK002", "alinhamento correto por acaso (dois erros se anulam)", _W, "F2",
             "Corrija a entrada desalinhada (o call em 'related') e remova o ajuste local que a compensa, juntos."),
        Rule("STK003", "profundidade de pilha diferente entre caminhos", _E, "F2",
             "Faça cada push/sub ter o pop/add correspondente em todos os caminhos antes do ret ou da junção."),
        Rule("STK004", "salto para label de outra função", _W, "F2",
             "Duplique o trecho comum como label local da função ou transforme-o em função chamada com call."),
        Rule("STK005", "call Win64 sem shadow space de 32 bytes", _E, "F2",
             "Reserve pelo menos 32 bytes (sub rsp, 32 + alinhamento) antes de chamar funções Win64."),
        Rule("STK006", "análise de pilha inconclusiva (salto indireto ou RSP dinâmico)", _W, "F2",
             "Realinhe RSP com and rsp, -16 e restaure por rbp/leave, ou torne o destino do salto direto."),
        Rule("STK007", "escrita sobrescreve endereço de retorno salvo", _E, "pós-F9",
             "Reserve espaço com sub rsp antes de escrever argumentos/locais e use deslocamentos dentro dele."),
        Rule("STK008", "escrita abaixo da área de pilha reservada", _W, "pós-F9",
             "Reserve a área com sub rsp antes de escrever; abaixo de RSP o próximo call ou interrupção sobrescreve o dado."),
        Rule("FLAGS001", "salto condicional usa flags sobrescritas", _W, "pós-F9",
             "Mova o CMP/TEST para logo antes do Jcc ou a instrução intermediária para antes da comparação."),
        Rule("FLAGS002", "salto condicional com resultado já determinado", _W, "R2",
             "Troque o salto sempre tomado por jmp, remova o nunca tomado, ou corrija a condição que deveria ser testada."),
        Rule("ABI001", "callee-saved alterado sem restaurar", _E, "F3",
             "Salve o registrador na entrada (push ou mov para a pilha) e restaure antes de cada ret."),
        Rule("ABI002", "caller-saved usado após call como se preservado", _E, "F3",
             "Recarregue o valor depois do call ou guarde-o num registrador callee-saved/na pilha antes."),
        Rule("ABI003", "direction flag ativo em call ou retorno", _E, "pós-F9",
             "Execute cld depois da operação de string com std e antes de qualquer call/ret."),
        Rule("ABI004", "XMM6-XMM15 não preservado pela função Win64", _E, "pós-F9",
             "Salve xmm6-xmm15 usados com movdqu/movaps na pilha e restaure antes do ret."),
        Rule("PRT001", "argumento com valor de outro parâmetro/tipo incompatível", _E, "F3",
             "Passe em cada registrador de argumento o valor do tipo que o protótipo C pede."),
        Rule("PRT002", "nível de ponteiro trocado (valor vs endereço)", _E, "F3",
             "Use lea para passar o endereço do símbolo e mov para passar o conteúdo, conforme o nível do parâmetro."),
        Rule("PRT003", "int/float no banco de registradores errado", _E, "F3",
             "Passe float/double em xmm (movss/movsd) e inteiros/ponteiros nos registradores inteiros da ABI."),
        Rule("PRT004", "retorno testado com largura errada", _E, "F3",
             "Teste a largura do tipo de retorno: al para bool, eax para int, rax para ponteiro/int64."),
        Rule("RET001", "retorno indefinido em algum caminho", _E, "R2",
             "Defina rax em todos os caminhos até o ret (ex.: xor eax, eax no caminho de erro) e documente o contrato."),
        Rule("REG001", "valor escrito em registrador nunca lido", _W, "R2",
             "Remova a instrução ou use o valor onde ele era esperado (às vezes o registrador errado foi lido depois)."),
        Rule("RES001", "resultado de função falível ignorado ou usado sem verificação", _W, "R2",
             "Teste o ponteiro (test rax, rax / jz erro) logo após o call e trate a falha antes de usá-lo."),
        Rule("RES002", "recurso criado sem liberação correspondente no projeto", _W, "R2",
             "Chame a função que libera esse tipo de recurso no encerramento (ou antes de recriá-lo)."),
        Rule("CFG001", "execução continua além do fim da seção de código", _E, "R2",
             "Termine o caminho com ret ou jmp para a continuação pretendida."),
        Rule("CFG002", "função cai na função seguinte sem ret", _W, "R2",
             "Termine a função com ret/jmp, ou faça a continuação explícita com jmp/call."),
        Rule("CFG003", "código inalcançável", _W, "R2",
             "Remova o trecho ou ligue-o ao fluxo (o salto que deveria chegar nele pode estar errado)."),
        Rule("CFG004", "salto para a instrução seguinte", _W, "R2",
             "Remova o salto; se havia intenção de pular algo, o alvo está errado."),
        Rule("MEM001", "escrita maior que o símbolo", _E, "F4",
             "Use a largura do símbolo (byte/word/dword) ou aumente a declaração."),
        Rule("MEM002", "leitura maior que o símbolo", _E, "F4",
             "Leia com a largura do símbolo (movzx/movsx para estender) ou aumente a declaração."),
        Rule("MEM003", "acesso com offset constante fora do símbolo", _E, "F4",
             "Corrija o deslocamento ou a largura para ficar dentro do símbolo."),
        Rule("MEM004", "operando de memória sem tamanho: NASM assume byte", _E, "F4",
             "Escreva o tamanho explícito (byte/word/dword/qword) igual ao da declaração."),
        Rule("MEM006", "acesso ultrapassa campo de estrutura ou elemento de array", _E, "pós-F9",
             "Use a largura do campo/elemento declarado ou corrija o deslocamento."),
        Rule("MEM007", "acesso parcial a campo de estrutura", _W, "pós-F9",
             "Acesse o campo inteiro (movzx/movsx para ler parte com extensão) ou suprima se for intencional."),
        Rule("MEM008", "acesso SIMD alinhado com endereço desalinhado", _E, "pós-F9",
             "Alinhe o endereço a 16 bytes (ajuste da pilha/área local) ou use a forma não alinhada (movups/movdqu)."),
        Rule("MEM010", "acesso usa registrador diferente do índice escalado", _W, "pós-F9",
             "Use no endereço o mesmo registrador que foi multiplicado pelo tamanho do elemento."),
        Rule("MEM011", "índice vindo de dado sem verificação de limites", _W, "R2",
             "Compare o índice com o número de elementos (cmp idx, N / jae erro) antes de indexar a tabela."),
        Rule("DIV001", "divisor vindo de variável sem verificação de zero", _W, "R2",
             "Teste o divisor (test reg, reg / jz) antes de div/idiv ou garanta que a variável nunca é zero."),
        Rule("HYG001", "extern sem definição no projeto nem em bibliotecas", _E, "F4",
             "Defina o símbolo (global no .asm certo), corrija o nome ou declare-o em known_externs se vier de biblioteca."),
        Rule("HYG002", "%define apontando para símbolo não declarado", _W, "F4",
             "Corrija o nome no %define ou declare o símbolo de destino (extern/label)."),
        Rule("HYG003", "extern não usado", _W, "F4",
             "Remova a declaração extern."),
        Rule("HYG004", "global sem definição correspondente", _W, "pós-F9",
             "Defina o label na mesma unidade ou remova o global (e declare extern onde ele é definido)."),
        Rule("HYG005", "label NASM sem dois-pontos", _W, "pós-F9",
             "Acrescente ':' ao label (ou corrija a instrução que foi lida como label)."),
        Rule("HYG006", "dado definido e nunca referenciado", _W, "R2",
             "Remova o dado ou use-o onde ele deveria ser usado."),
        Rule("HYG007", "dado escrito e nunca lido", _W, "R2",
             "Remova as escritas e o dado, ou leia-o onde o valor deveria ser usado."),
        Rule("HYG008", "função do wrapper C nunca chamada", _W, "R2",
             "Remova a função do wrapper ou chame-a onde ela era necessária."),
        Rule("HYG009", "label local com o nome de um global de outra unidade", _W, "S2",
             "Se é a mesma variável/função, apague a definição local e declare extern no arquivo; se é outra, renomeie. Com o mesmo nome, o arquivo usa a cópia local e quem declara extern usa a global: o que um grava o outro não vê."),
        Rule("INC001", "include sem guarda incluído mais de uma vez", _W, "R2",
             "A correção é no próprio arquivo .inc acusado, não no .asm que faz o %include: envolva TODO o conteúdo do .inc numa guarda. Antes da primeira linha de código (comentários podem ficar acima) escreva %ifndef NOME_INC e, logo abaixo, %define NOME_INC; depois da última linha do arquivo escreva %endif. NOME_INC é só uma marca de “já incluído”: não precisa de valor nem é usado em outro lugar; use o nome do arquivo em maiúsculas (types.inc → TYPES_INC). Na primeira inclusão a marca é criada; nas seguintes o %ifndef é falso e o NASM pula o arquivo inteiro."),
        Rule("INC002", "include com dados ou código em várias unidades", _W, "R2",
             "Defina o dado/código num único .asm (global) e deixe no include só extern, equ, struc e macros."),
        Rule("SEC001", "seção desconhecida no win64 vira seção de código", _W, "S1",
             "Use section .rdata para constantes ou section .data para dados alteráveis (os dois nomes montam também no elf64); no win64 um nome que o NASM não conhece, como .rodata, vira seção de código executável."),
        Rule("SEC002", "dados caem na .text por falta de diretiva section", _W, "S1",
             "Escreva section .data (ou .rdata para constantes, .bss para res*) logo antes dos dados; se eles vêm de um .inc, coloque a diretiva dentro do próprio .inc, para não depender da seção ativa no ponto do %include."),
        Rule("BLD001", "o NASM não monta a unidade com as flags do build", _E, "S1",
             "Corrija o erro apontado; se o NASM caiu sem mensagem só com -g/-F (debug), deixe a .text como única seção executável da unidade (SEC001) ou tire dela os dados que vêm de include (SEC002)."),
        Rule("DOS001", "string do INT 21h/09h sem '$'", _E, "X5",
             "Termine a string com \"$\" (ex.: db \"Ola\", 13, 10, \"$\"); para imprimir um '$' use a função 02h caractere a caractere ou a 40h com o tamanho."),
        Rule("DOS002", "INT 21h sem a função carregada em AH", _E, "X5",
             "Carregue a função em AH (mov ah, NNh) logo antes de cada int 21h; o valor que estava em AH foi trocado pelo resultado da instrução ou interrupção anterior."),
        Rule("DOS003", "push/pop desequilibrado antes do ret", _E, "X5",
             "Faça cada push ter o pop correspondente em todos os caminhos antes do ret (ou da junção); com pilha a mais, o ret volta para o valor empilhado e não para quem chamou."),
        Rule("DOS004", "programa .COM termina sem INT 21h/4Ch ou INT 20h", _E, "X5",
             "Termine o programa principal com mov ax, 4C00h / int 21h (ou int 20h, ou ret com a pilha do início) antes dos dados e das sub-rotinas."),
        Rule("DOS005", "variável acessada com segmento que não é o do programa", _E, "X5",
             "Restaure o segmento antes de acessar as variáveis do programa (push ds / pop ds em volta do trecho, ou push cs / pop ds), ou use o prefixo cs: no acesso."),
        Rule("DOS006", "execução cai nos dados", _E, "X5",
             "Termine a rotina com ret ou jmp antes dos dados e corrija o salto que aponta para um label de dados."),
    )
}
