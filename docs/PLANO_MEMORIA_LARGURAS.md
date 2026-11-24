# Plano: diagnósticos de largura de acesso à memória

## Objetivo

Detectar acessos de memória cujo tamanho não combina com o símbolo ou campo acessado; explicar a evidência e o efeito provável; permitir que o desenvolvedor suprima casos intencionais sem desativar as demais regras.

O plano separa os diagnósticos por intenção. A resolução do operando é uma camada compartilhada, implementada primeiro e validada antes de ativar regras novas.

## Estado atual

- MEM001–MEM003 verificam alguns acessos que ultrapassam o tamanho de símbolos identificados por nome e offset constante.
- MEM004 alerta quando o tamanho do operando não está explícito e não pode ser inferido dos demais operandos.
- A configuração `[suppress]` já suprime IDs por arquivo e função, por exemplo `"src/arquivo.asm:Funcao" = "MEM006"`.
- MEM006/MEM007 foram adicionadas para campos de `struc` identificados sem ambiguidade. O resolvedor não infere largura de elemento em arrays indexados por registrador, pois o stride nem sempre está disponível na instrução de acesso.

## Princípios

1. O registrador usado para calcular o endereço não determina a largura do dado. Em `[r9 + rax]`, `rax` pode ser índice; a largura deve vir da instrução, do registrador que transporta o dado ou de um especificador explícito.
2. Um `dd`/`resd` declara 4 bytes por elemento; não prova que todo acesso precisa consumir os 4 bytes. Acessos parciais podem ser intencionais.
3. Campos de `struc` são identificados pela expressão de deslocamento do campo, não por qualquer identificador que apareça no operando.
4. Quando símbolo, elemento ou campo não puder ser resolvido sem ambiguidade, não emitir diagnóstico de incompatibilidade.
5. Cada regra nova deve ter casos positivos e negativos no corpus, incluindo acesso legítimo parcial e endereço indexado.

## Regras propostas

### MEM006 — acesso ultrapassa campo

Detectar leitura ou escrita cuja largura excede o tamanho do campo de estrutura resolvido. A regra inicial cobre um único campo simbólico no deslocamento de um operando com registrador-base/índice. MEM001–MEM003 continuam cuidando dos símbolos e offsets já suportados.

Mensagem deve identificar operação, largura acessada, nome do símbolo/campo, tamanho declarado e recomendação baseada nessa declaração. Exemplo: acesso de 8 bytes ao campo `BallDefinition.collision`, declarado como 4 bytes; a escrita também alcança os bytes seguintes. Recomendar `dword` somente se essa largura resultar da declaração e da semântica da instrução.

### MEM007 — escrita parcial potencialmente intencional

Aviso de menor severidade para escrita explicitamente menor que um campo de estrutura resolvido. Explicar o tamanho declarado e o tamanho acessado; deixar claro que pode ser intencional. A primeira versão restringe-se a escritas com tamanho explícito para evitar inundar o Brick Smash com usos comuns de subregistradores.

Não presumir erro nem recomendar ampliar o acesso automaticamente. Usar `[suppress]` por arquivo/função para marcar exceções conscientes, por exemplo:

```toml
[suppress]
"src/arquivo.asm:Funcao" = "MEM007"
```

O mecanismo existente também aceita `"src/arquivo.asm:*"` para suprimir o ID em todo o arquivo. A mensagem do achado deve mencionar esse caminho de configuração.

## Etapas de implementação

### 1. Casos mínimos de referência

Criar fixtures para símbolo escalar, array com stride, campo de estrutura, campo seguido por outro campo, base em registrador, índice em registrador, `dd` usado como sequência de elementos e acesso legítimo a subcampo/byte. Incluir explicitamente:

```asm
lea r9, [bricks_hits]
mov eax, [render_brick_counter]
imul eax, 4
cmp dword [r9 + rax], 0
```

Esse caso deve permanecer válido: `rax` calcula o endereço; `dword` determina a largura lida. Uma variante `qword` só deve ser sinalizada se a declaração de `bricks_hits` e a semântica de elemento confirmarem que cruza o limite esperado.

### 2. Resolvedor de operandos

Adicionar uma representação interna do alvo de memória com símbolo-base, campo opcional, offset constante, indexação/stride conhecido, tamanho total e tamanho de elemento. Resolver separadamente expressões como `symbol + CONSTANTE`, `base_reg + displacement simbólico` e `base_reg + index_reg * scale + displacement simbólico`.

Não inferir um campo só porque o operando contém um símbolo de estrutura: confirmar que a expressão codifica aquele campo e que a base corresponde ao objeto/array esperado. Distinguir o símbolo de deslocamento `SDL_FRect.x` do objeto `paddle_rect`.

### 3. MEM006

Aplicar aos casos de tamanho explícito e resolução inequívoca. A implementação acompanha `lea` da base e `imul` do índice no bloco local, compara a largura da operação com o stride conhecido e cobre também deslocamentos simbólicos de campos de `struc`. Reaproveitar as regras existentes sem duplicar achados; preservar localização e severidade estabelecidas. Fixtures genéricas cobrem arrays `dd`, `dword` válido, `qword` inválido e campo `dword`.

### 4. MEM007

Habilitar avisos de acesso menor somente nos alvos resolvidos sem ambiguidade. Cobrir leituras e escritas parciais; não inferir erro apenas porque um registrador de 8 bits acessa parte de uma variável `dd`. Adicionar supressão por ID ao corpus/configuração e verificar que outros IDs continuam ativos.

### 5. Integração e compatibilidade

Registrar IDs e severidades no catálogo; atualizar documentação de regras e sintaxe `[suppress]`; garantir que texto, JSON, SARIF e UI exibam mensagem, localização, severidade e justificativa. Manter MEM004 independente: ausência de tamanho e incompatibilidade de tamanho são situações diferentes.

### 6. Validação

- Rodar os testes específicos do parser/resolvedor e os casos bons/ruins de MEM006/MEM007.
- Confirmar que MEM001–MEM004 mantêm seus resultados existentes nos casos já cobertos.
- Analisar `examples/crashdemo` e o Brick Smash, revisar individualmente novos achados e falsos positivos.
- Usar o bug conhecido de `BallDefinition.collision` como cenário de regressão: acesso de 8 bytes deve ser apontado como atravessando o campo de 4 bytes se a expressão for resolvida; o aviso deve sugerir limitar a escrita ao campo.
- Testar supressão de MEM007 por arquivo/função sem ocultar MEM006 ou outras regras.

## Critérios de conclusão

- O exemplo indexado `cmp dword [r9 + rax], 0` não é classificado como `qword` por causa de `rax`.
- A resolução não confunde `SDL_FRect.x` com `paddle_rect` nem atribui tamanhos de campos não relacionados.
- MEM006 detecta ultrapassagem de campo/símbolo apenas com evidência suficiente e recomenda tamanho compatível com a declaração.
- MEM007 explica acessos parciais, tem severidade de aviso e pode ser suprimido seletivamente.
- As regras antigas preservam seus resultados cobertos e a suíte/corpus não apresenta regressões sem explicação.
