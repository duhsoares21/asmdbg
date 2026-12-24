/*
 * analysis/catalog.c — the table of rules.
 *
 * The rows follow the order of the Python catalog, which is the order of docs/REGRAS.md:
 * stack, flags, ABI, prototypes, values, resources, control flow, memory, hygiene, includes,
 * sections and build, DOS; then the C rules, which only the C version has.
 */
#include "analysis/catalog.h"

static const CatalogRule RULES[] = {
    {
        .id = "STK001",
        .severity = CATALOG_ERROR,
        .phase = "F2",
        .title = "call com RSP desalinhado",
        .hint = "Ajuste a pilha antes do call (sub rsp, 8 ou um push a mais) para que RSP "
                "fique múltiplo de 16; corrija no ponto de origem da cadeia.",
    },
    {
        .id = "STK002",
        .severity = CATALOG_WARNING,
        .phase = "F2",
        .title = "alinhamento correto por acaso (dois erros se anulam)",
        .hint = "Corrija a entrada desalinhada (o call em 'related') e remova o ajuste local "
                "que a compensa, juntos.",
    },
    {
        .id = "STK003",
        .severity = CATALOG_ERROR,
        .phase = "F2",
        .title = "profundidade de pilha diferente entre caminhos",
        .hint = "Faça cada push/sub ter o pop/add correspondente em todos os caminhos antes do "
                "ret ou da junção.",
    },
    {
        .id = "STK004",
        .severity = CATALOG_WARNING,
        .phase = "F2",
        .title = "salto para label de outra função",
        .hint = "Duplique o trecho comum como label local da função ou transforme-o em função "
                "chamada com call.",
    },
    {
        .id = "STK005",
        .severity = CATALOG_ERROR,
        .phase = "F2",
        .title = "call Win64 sem shadow space de 32 bytes",
        .hint = "Reserve pelo menos 32 bytes (sub rsp, 32 + alinhamento) antes de chamar "
                "funções Win64.",
    },
    {
        .id = "STK006",
        .severity = CATALOG_WARNING,
        .phase = "F2",
        .title = "análise de pilha inconclusiva (salto indireto ou RSP dinâmico)",
        .hint = "Realinhe RSP com and rsp, -16 e restaure por rbp/leave, ou torne o destino do "
                "salto direto.",
    },
    {
        .id = "STK007",
        .severity = CATALOG_ERROR,
        .phase = "pós-F9",
        .title = "escrita sobrescreve endereço de retorno salvo",
        .hint = "Reserve espaço com sub rsp antes de escrever argumentos/locais e use "
                "deslocamentos dentro dele.",
    },
    {
        .id = "STK008",
        .severity = CATALOG_WARNING,
        .phase = "pós-F9",
        .title = "escrita abaixo da área de pilha reservada",
        .hint = "Reserve a área com sub rsp antes de escrever; abaixo de RSP o próximo call ou "
                "interrupção sobrescreve o dado.",
    },
    {
        .id = "FLAGS001",
        .severity = CATALOG_WARNING,
        .phase = "pós-F9",
        .title = "salto condicional usa flags sobrescritas",
        .hint = "Mova o CMP/TEST para logo antes do Jcc ou a instrução intermediária para "
                "antes da comparação.",
    },
    {
        .id = "FLAGS002",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "salto condicional com resultado já determinado",
        .hint = "Troque o salto sempre tomado por jmp, remova o nunca tomado, ou corrija a "
                "condição que deveria ser testada.",
    },
    {
        .id = "ABI001",
        .severity = CATALOG_ERROR,
        .phase = "F3",
        .title = "callee-saved alterado sem restaurar",
        .hint = "Salve o registrador na entrada (push ou mov para a pilha) e restaure antes de "
                "cada ret.",
    },
    {
        .id = "ABI002",
        .severity = CATALOG_ERROR,
        .phase = "F3",
        .title = "caller-saved usado após call como se preservado",
        .hint = "Recarregue o valor depois do call ou guarde-o num registrador callee-saved/na "
                "pilha antes.",
    },
    {
        .id = "ABI003",
        .severity = CATALOG_ERROR,
        .phase = "pós-F9",
        .title = "direction flag ativo em call ou retorno",
        .hint = "Execute cld depois da operação de string com std e antes de qualquer call/ret.",
    },
    {
        .id = "ABI004",
        .severity = CATALOG_ERROR,
        .phase = "pós-F9",
        .title = "XMM6-XMM15 não preservado pela função Win64",
        .hint = "Salve xmm6-xmm15 usados com movdqu/movaps na pilha e restaure antes do ret.",
    },
    {
        .id = "PRT001",
        .severity = CATALOG_ERROR,
        .phase = "F3",
        .title = "argumento com valor de outro parâmetro/tipo incompatível",
        .hint = "Passe em cada registrador de argumento o valor do tipo que o protótipo C pede.",
    },
    {
        .id = "PRT002",
        .severity = CATALOG_ERROR,
        .phase = "F3",
        .title = "nível de ponteiro trocado (valor vs endereço)",
        .hint = "Use lea para passar o endereço do símbolo e mov para passar o conteúdo, "
                "conforme o nível do parâmetro.",
    },
    {
        .id = "PRT003",
        .severity = CATALOG_ERROR,
        .phase = "F3",
        .title = "int/float no banco de registradores errado",
        .hint = "Passe float/double em xmm (movss/movsd) e inteiros/ponteiros nos "
                "registradores inteiros da ABI.",
    },
    {
        .id = "PRT004",
        .severity = CATALOG_ERROR,
        .phase = "F3",
        .title = "retorno testado com largura errada",
        .hint = "Teste a largura do tipo de retorno: al para bool, eax para int, rax para "
                "ponteiro/int64.",
    },
    {
        .id = "RET001",
        .severity = CATALOG_ERROR,
        .phase = "R2",
        .title = "retorno indefinido em algum caminho",
        .hint = "Defina rax em todos os caminhos até o ret (ex.: xor eax, eax no caminho de "
                "erro) e documente o contrato.",
    },
    {
        .id = "REG001",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "valor escrito em registrador nunca lido",
        .hint = "Remova a instrução ou use o valor onde ele era esperado (às vezes o "
                "registrador errado foi lido depois).",
    },
    {
        .id = "RES001",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "resultado de função falível ignorado ou usado sem verificação",
        .hint = "Teste o ponteiro (test rax, rax / jz erro) logo após o call e trate a falha "
                "antes de usá-lo.",
    },
    {
        .id = "RES002",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "recurso criado sem liberação correspondente no projeto",
        .hint = "Chame a função que libera esse tipo de recurso no encerramento (ou antes de "
                "recriá-lo).",
    },
    {
        .id = "CFG001",
        .severity = CATALOG_ERROR,
        .phase = "R2",
        .title = "execução continua além do fim da seção de código",
        .hint = "Termine o caminho com ret ou jmp para a continuação pretendida.",
    },
    {
        .id = "CFG002",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "função cai na função seguinte sem ret",
        .hint = "Termine a função com ret/jmp, ou faça a continuação explícita com jmp/call.",
    },
    {
        .id = "CFG003",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "código inalcançável",
        .hint = "Remova o trecho ou ligue-o ao fluxo (o salto que deveria chegar nele pode "
                "estar errado).",
    },
    {
        .id = "CFG004",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "salto para a instrução seguinte",
        .hint = "Remova o salto; se havia intenção de pular algo, o alvo está errado.",
    },
    {
        .id = "MEM001",
        .severity = CATALOG_ERROR,
        .phase = "F4",
        .title = "escrita maior que o símbolo",
        .hint = "Use a largura do símbolo (byte/word/dword) ou aumente a declaração.",
    },
    {
        .id = "MEM002",
        .severity = CATALOG_ERROR,
        .phase = "F4",
        .title = "leitura maior que o símbolo",
        .hint = "Leia com a largura do símbolo (movzx/movsx para estender) ou aumente a "
                "declaração.",
    },
    {
        .id = "MEM003",
        .severity = CATALOG_ERROR,
        .phase = "F4",
        .title = "acesso com offset constante fora do símbolo",
        .hint = "Corrija o deslocamento ou a largura para ficar dentro do símbolo.",
    },
    {
        .id = "MEM004",
        .severity = CATALOG_ERROR,
        .phase = "F4",
        .title = "operando de memória sem tamanho: NASM assume byte",
        .hint = "Escreva o tamanho explícito (byte/word/dword/qword) igual ao da declaração.",
    },
    {
        .id = "MEM006",
        .severity = CATALOG_ERROR,
        .phase = "pós-F9",
        .title = "acesso ultrapassa campo de estrutura ou elemento de array",
        .hint = "Use a largura do campo/elemento declarado ou corrija o deslocamento.",
    },
    {
        .id = "MEM007",
        .severity = CATALOG_WARNING,
        .phase = "pós-F9",
        .title = "acesso parcial a campo de estrutura",
        .hint = "Acesse o campo inteiro (movzx/movsx para ler parte com extensão) ou suprima "
                "se for intencional.",
    },
    {
        .id = "MEM008",
        .severity = CATALOG_ERROR,
        .phase = "pós-F9",
        .title = "acesso SIMD alinhado com endereço desalinhado",
        .hint = "Alinhe o endereço a 16 bytes (ajuste da pilha/área local) ou use a forma não "
                "alinhada (movups/movdqu).",
    },
    {
        .id = "MEM010",
        .severity = CATALOG_WARNING,
        .phase = "pós-F9",
        .title = "acesso usa registrador diferente do índice escalado",
        .hint = "Use no endereço o mesmo registrador que foi multiplicado pelo tamanho do "
                "elemento.",
    },
    {
        .id = "MEM011",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "índice vindo de dado sem verificação de limites",
        .hint = "Compare o índice com o número de elementos (cmp idx, N / jae erro) antes de "
                "indexar a tabela.",
    },
    {
        .id = "DIV001",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "divisor vindo de variável sem verificação de zero",
        .hint = "Teste o divisor (test reg, reg / jz) antes de div/idiv ou garanta que a "
                "variável nunca é zero.",
    },
    /* Follows paths from the entry point (analysis/loop_counter); only in the C version. */
    {
        .id = "LOOP001",
        .severity = CATALOG_WARNING,
        .phase = "FX5b",
        .title = "contador de laço em memória chega com a sobra de outra contagem",
        .hint = "Reinicie o contador logo antes do laço (mov dword [contador], 0), e não só num "
                "dos caminhos que chegam a ele: o valor inicial do .bss/.data só vale na "
                "primeira vez.",
    },
    {
        .id = "HYG001",
        .severity = CATALOG_ERROR,
        .phase = "F4",
        .title = "extern sem definição no projeto nem em bibliotecas",
        .hint = "Defina o símbolo (global no .asm certo), corrija o nome ou declare-o em "
                "known_externs se vier de biblioteca.",
    },
    {
        .id = "HYG002",
        .severity = CATALOG_WARNING,
        .phase = "F4",
        .title = "%define apontando para símbolo não declarado",
        .hint = "Corrija o nome no %define ou declare o símbolo de destino (extern/label).",
    },
    {
        .id = "HYG003",
        .severity = CATALOG_WARNING,
        .phase = "F4",
        .title = "extern não usado",
        .hint = "Remova a declaração extern.",
    },
    {
        .id = "HYG004",
        .severity = CATALOG_WARNING,
        .phase = "pós-F9",
        .title = "global sem definição correspondente",
        .hint = "Defina o label na mesma unidade ou remova o global (e declare extern onde ele "
                "é definido).",
    },
    {
        .id = "HYG005",
        .severity = CATALOG_WARNING,
        .phase = "pós-F9",
        .title = "label NASM sem dois-pontos",
        .hint = "Acrescente ':' ao label (ou corrija a instrução que foi lida como label).",
    },
    {
        .id = "HYG006",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "dado definido e nunca referenciado",
        .hint = "Remova o dado ou use-o onde ele deveria ser usado.",
    },
    {
        .id = "HYG007",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "dado escrito e nunca lido",
        .hint = "Remova as escritas e o dado, ou leia-o onde o valor deveria ser usado.",
    },
    {
        .id = "HYG008",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "função do wrapper C nunca chamada",
        .hint = "Remova a função do wrapper ou chame-a onde ela era necessária.",
    },
    {
        .id = "HYG009",
        .severity = CATALOG_WARNING,
        .phase = "S2",
        .title = "label local com o nome de um global de outra unidade",
        .hint = "Se é a mesma variável/função, apague a definição local e declare extern no "
                "arquivo; se é outra, renomeie. Com o mesmo nome, o arquivo usa a cópia local "
                "e quem declara extern usa a global: o que um grava o outro não vê.",
    },
    {
        .id = "INC001",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "include sem guarda incluído mais de uma vez",
        .hint = "A correção é no próprio arquivo .inc acusado, não no .asm que faz o %include: "
                "envolva TODO o conteúdo do .inc numa guarda. Antes da primeira linha de "
                "código (comentários podem ficar acima) escreva %ifndef NOME_INC e, logo "
                "abaixo, %define NOME_INC; depois da última linha do arquivo escreva %endif. "
                "NOME_INC é só uma marca de “já incluído”: não precisa de valor nem é usado em "
                "outro lugar; use o nome do arquivo em maiúsculas (types.inc → TYPES_INC). Na "
                "primeira inclusão a marca é criada; nas seguintes o %ifndef é falso e o NASM "
                "pula o arquivo inteiro.",
    },
    {
        .id = "INC002",
        .severity = CATALOG_WARNING,
        .phase = "R2",
        .title = "include com dados ou código em várias unidades",
        .hint = "Defina o dado/código num único .asm (global) e deixe no include só extern, "
                "equ, struc e macros.",
    },
    {
        .id = "SEC001",
        .severity = CATALOG_WARNING,
        .phase = "S1",
        .title = "seção desconhecida no win64 vira seção de código",
        .hint = "Use section .rdata para constantes ou section .data para dados alteráveis (os "
                "dois nomes montam também no elf64); no win64 um nome que o NASM não conhece, "
                "como .rodata, vira seção de código executável.",
    },
    {
        .id = "SEC002",
        .severity = CATALOG_WARNING,
        .phase = "S1",
        .title = "dados caem na .text por falta de diretiva section",
        .hint = "Escreva section .data (ou .rdata para constantes, .bss para res*) logo antes "
                "dos dados; se eles vêm de um .inc, coloque a diretiva dentro do próprio .inc, "
                "para não depender da seção ativa no ponto do %include.",
    },
    {
        .id = "BLD001",
        .severity = CATALOG_ERROR,
        .phase = "S1",
        .title = "o NASM não monta a unidade com as flags do build",
        .hint = "Corrija o erro apontado; se o NASM caiu sem mensagem só com -g/-F (debug), "
                "deixe a .text como única seção executável da unidade (SEC001) ou tire dela os "
                "dados que vêm de include (SEC002).",
    },
    {
        .id = "DOS001",
        .severity = CATALOG_ERROR,
        .phase = "X5",
        .title = "string do INT 21h/09h sem '$'",
        .hint = "Termine a string com \"$\" (ex.: db \"Ola\", 13, 10, \"$\"); para imprimir um "
                "'$' use a função 02h caractere a caractere ou a 40h com o tamanho.",
    },
    {
        .id = "DOS002",
        .severity = CATALOG_ERROR,
        .phase = "X5",
        .title = "INT 21h sem a função carregada em AH",
        .hint = "Carregue a função em AH (mov ah, NNh) logo antes de cada int 21h; o valor que "
                "estava em AH foi trocado pelo resultado da instrução ou interrupção anterior.",
    },
    {
        .id = "DOS003",
        .severity = CATALOG_ERROR,
        .phase = "X5",
        .title = "push/pop desequilibrado antes do ret",
        .hint = "Faça cada push ter o pop correspondente em todos os caminhos antes do ret (ou "
                "da junção); com pilha a mais, o ret volta para o valor empilhado e não para "
                "quem chamou.",
    },
    {
        .id = "DOS004",
        .severity = CATALOG_ERROR,
        .phase = "X5",
        .title = "programa .COM termina sem INT 21h/4Ch ou INT 20h",
        .hint = "Termine o programa principal com mov ax, 4C00h / int 21h (ou int 20h, ou ret "
                "com a pilha do início) antes dos dados e das sub-rotinas.",
    },
    {
        .id = "DOS005",
        .severity = CATALOG_ERROR,
        .phase = "X5",
        .title = "variável acessada com segmento que não é o do programa",
        .hint = "Restaure o segmento antes de acessar as variáveis do programa (push ds / pop "
                "ds em volta do trecho, ou push cs / pop ds), ou use o prefixo cs: no acesso.",
    },
    {
        .id = "DOS006",
        .severity = CATALOG_ERROR,
        .phase = "X5",
        .title = "execução cai nos dados",
        .hint = "Termine a rotina com ret ou jmp antes dos dados e corrija o salto que aponta "
                "para um label de dados.",
    },
    /* The C sources, judged by gcc (analysis/c_compiler); the Python version has none. */
    {
        .id = "CC001",
        .severity = CATALOG_WARNING,
        .phase = "C10a",
        .title = "aviso do compilador C",
        .hint = "Corrija o trecho do .c que o gcc aponta; se o aviso não se aplica, suprima pela "
                "opção do gcc (ex.: \"main.c:-Wunused-parameter\" = \"CC001\").",
    },
    {
        .id = "CC002",
        .severity = CATALOG_WARNING,
        .phase = "C10a",
        .title = "problema achado pelo analisador do gcc (-fanalyzer)",
        .hint = "Siga o caminho em 'related' (onde o valor nasce até onde dá errado) e corrija o "
                "ponto que falta: liberar, conferir NULL, inicializar ou limitar o tamanho.",
    },
    {
        .id = "CC003",
        .severity = CATALOG_ERROR,
        .phase = "C10a",
        .title = "fonte C não compila",
        .hint = "Corrija o erro que o gcc aponta na linha; erros seguintes costumam ser efeito "
                "do primeiro.",
    },
};

constexpr size_t RULE_COUNT = sizeof(RULES) / sizeof(RULES[0]);

const CatalogRule *catalog_find(Str id) {
    for (size_t i = 0; i < RULE_COUNT; i++) {
        if (str_equal(id, str_from_cstr(RULES[i].id))) {
            return &RULES[i];
        }
    }
    return nullptr;
}

size_t catalog_count(void) {
    return RULE_COUNT;
}

const CatalogRule *catalog_rule(size_t index) {
    return &RULES[index];
}

Str catalog_severity_name(CatalogSeverity severity) {
    return severity == CATALOG_ERROR ? STR_LIT("error") : STR_LIT("warning");
}
