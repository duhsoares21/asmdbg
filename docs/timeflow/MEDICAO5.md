# Medição FX5a — regra preditiva de estado global não restaurado

Máquina: Windows 11, AMD Ryzen 7 5700G. Protótipo descartável em `docs/timeflow/spike5/predict.py`
(Python, sobre o oráculo congelado `asmdbg/`; nada em `core/` foi alterado). Uso:
`.venv/Scripts/python.exe docs/timeflow/spike5/predict.py asmdbg.toml RAIZ --only-n3 --paths`.

**Decisão recomendada: seguir para a FX5b com escopo reduzido (a versão N5 abaixo), não com a regra
como foi proposta.**

## 1. Dá para obter "0 por este caminho, 1 por aquele"?

Sim. No caso 1 (cópia do Brick Smash sem o `mov dword [ball_counter], 0` do início de `SetupBalls`), na
entrada do laço de `SetupBalls` (`src/game.asm:108`):

- caminho A: 0, valor inicial do `.bss`: menu → Enter → `GameStart` → `LoadLevel` → `SetupBalls`;
- caminho B: 1 ou mais, deixado pelo `inc` de `GameLoop` (`src/game.asm:291`): partida → fim da fase → Enter →
  `PrepareLevel` → `state_machine` → `GameStart` → `LoadLevel` → `SetupBalls`. O `state_machine` de
  `PrepareLevel` (linha 304) roda antes de ela zerar o contador (linha 326).

O protótipo mostra a vitória porque é o caminho mais curto; o relato original era pela derrota.

**Como o reinício aparece no código**: máquina de estados por variável (`current_state` e `game_started`,
comparadas com constantes) e chamadas diretas. Nenhuma chamada ou salto indireto no Brick Smash.

**Como o motor funciona**: segue o programa do entry point com um estado explícito por variável estudada
(valor como intervalo, quem a escreveu, variáveis de controle, registradores que as alimentam), com resumo
por estado de entrada em cada chamada, para o retorno só voltar a quem chamou.

## 2. Versões da regra

| Versão | O que exige |
|---|---|
| S | só estrutura: laço cujo contador é uma global que chega a ele sem ser escrita desde a entrada da função |
| N1 | a regra como proposta: índice/endereço/condição de laço com valores diferentes na entrada da função |
| N3 | S + um caminho traz constante e outro traz a sobra deixada por **outra** função |
| N4 | N3 + a sobra do próprio laço, de uma chamada anterior |
| **N5** | N4 + laço reentrado na mesma chamada, só para **contador puro**: todo incremento da global está num laço que ela mesma controla |
| V2 / V2far | função chamada de dois lugares, por um a global chega zerada por um reset, por outro com acumulado (V2far: a função não lê a global) |

## 3. Achados

| Código | S | N1 | N3 | N4 | N5 | V2 | V2far |
|---|---|---|---|---|---|---|---|
| Caso 1 (cópia com o defeito) | 1 | 4 | 1 | 1 | **1** | 6 | 17 |
| Fixture `bricksmash_c524549` (tem o defeito original) | 3 | 3 | 1 | 3 | **1** | 1 | 0 |
| Brick Smash vivo (corrigido) | 0 | 3 | 0 | 0 | **0** | 6 | 17 |
| `restartdemo` (.COM), `restartdemo64`, `restartlive64` | 1 cada | 1 cada | 1 cada | 1 cada | **1 cada** | 0 | 0 |

- Os achados de N5 são todos o defeito conhecido (`ball_counter`).
- **N1 é ruído**: no vivo acusa `total_balls`, `ball_counter_animation` e `previous_power`, que mudam de
  valor de propósito.
- **N4 erra no fixture**: 2 achados de `active_extra_balls`, que é estado do jogo (outras funções o
  decrementam fora de laço). O filtro de contador puro os remove.
- **V2/V2far**: 23 achados no vivo. Entre eles está `destroyed_bricks` (caso 2, defeito real, não zerado na
  derrota), sem nada que o separe de `total_balls`, `current_level` etc. **A N5 não encontra o caso 2**: ele é
  um acumulador, não contador de laço. Continua sendo trabalho do A × B do TimeFlow.

## 4. Projetos de terceiros

103 repositórios públicos do GitHub (12 buscas por NASM: jogos, x86-64, DOS, editores; menos de 3 MB),
clonados no scratch e apagados depois. Um deles (`szapp/Ninja`, trechos de patch) ficou de fora. Os outros
renderam 353 programas; 321 foram lidos (os demais têm include ausente, macro que o
`nasm -E` recusa ou erro do protótipo) e 202, de 82 repositórios, têm entry point em asm.

| Medida (321 programas lidos) | Valor |
|---|---|
| S (só estrutura) | 21 |
| N3 / N4 / N5 | 0 / 0 / 0 |
| variáveis em que o motor desistiu (limite de 400 mil estados) | 3 |

Numa rodada anterior da versão larga, com limite de 90 s por programa: 315 lidos, N1 39, V2 30, V2far 150.

- Li 6 dos S no fonte (gerador aleatório, busca de modo de vídeo, posição da bola...): nenhum é defeito. Só a
  estrutura não basta; a prova por valores é necessária.
- Zero achados também quer dizer **zero positivos naturais fora do Brick Smash**: a amostra mede falso
  positivo, não prova que a regra acha defeitos alheios.
- O motor alcançou 51.445 das 77.167 instruções dos programas com entry point (67 %).

### Sensibilidade por mutação

Nos mesmos 202 programas, apaguei uma a uma as inicializações de contador global logo antes do laço. Só
existem **19**, em 10 repositórios: contador de laço em memória é um padrão pouco comum.

| Resultado | Mutações |
|---|---|
| N5 acha | 5 |
| N5 acha só sem as variáveis de controle e com limite de 1,5 milhão de estados | 2 |
| só N3 acha (o filtro de contador puro descarta) | 2 |
| inofensivas, conferidas no fonte (roda uma vez, ou a sobra é igual ao valor inicial) | 4 |
| não achadas: valor inicial vem de registrador, não de constante | 3 |
| não achadas, causa não investigada (`pnp_csn`, `e820_iter_guard`, `Deger2`) | 3 |

## 5. Custo

- Brick Smash inteiro (2.122 instruções, 67 funções, 136 escalares): 1 s de leitura; análise de 0,5 s no
  vivo, 2,1 s no caso 1 e 2,7 s no fixture, em Python. A estrutura (S) escolhe as variáveis, e o motor só roda nelas.
- Versão larga (N1/V2, todas as variáveis): 25 a 79 s. Mais um motivo para não ir por ela.
- Terceiros: o programa mais lento levou 7,7 s.

**Variáveis de controle**: com ou sem elas o veredito é o mesmo no Brick Smash e em terceiros. O que muda é a
evidência: sem elas, o caminho B do caso 1 vai de `GameLoop` direto a `GameStart`, o que o programa não
faz (`game_started` = 1). Com elas o caminho é real, mas os estados dobram (61 mil → 121 mil) e o
motor desistiu em 6 das 19 mutações.

## 6. Escopo recomendado para a FX5b

1. Regra N5, severidade aviso: "contador de laço em memória que chega ao laço com a sobra de outra passagem".
   O achado mostra os dois caminhos, os dois valores, quem escreveu cada um e o laço.
2. Motor em duas etapas: S escolhe as variáveis; o motor confirma com as variáveis de controle. Se passar do limite
   de estados, não há achado (nunca mostrar um caminho não confirmado).
3. Vale para x86-64 NASM e DOS com entry point em asm.
4. Fora: acumuladores (caso 2), índices e estados que mudam de propósito (N1/V2), global escrita por ponteiro,
   valor inicial não constante.
5. Corpus: bad = `ball_counter` (sobra de outra função), sobra do próprio laço, laço interno reentrado;
   good = contador zerado antes, zerado por função chamada, `active_extra_balls` do fixture, laço que roda uma vez.

## 7. O que mudou na regra final (FX5b, LOOP001)

A medição foi refeita com a implementação em C, sobre 158 repositórios (12 buscas, até 20 cada; 534 programas
lidos de 144 repositórios): **0 achados**. Brick Smash vivo 0; caso 1, fixture e os três `restart*` em NASM, 1 cada.

- Condições novas em relação à N5: o contador muda em **toda** volta (a primeira versão em C acusou um limiar de
  velocidade no `i28v/tetris-8086`, falso); nenhuma outra saída do laço volta ao programa (cursor que para no
  meio); um laço que faz parte de uma contagem maior da mesma variável não conta a retomada como sobra.
- Mais seguro: fica de fora a variável escrita em código só alcançado por ponteiro/callback, a que aparece em
  dados como ponteiro e a global citada pelos fontes C.
- Dois laços com a mesma primeira instrução (o de dentro logo no início do de fora) agora são distintos; é o
  que acontece quando falta o reset do laço de dentro.
- Chegada repetida com um estado já visto numa volta do laço era perdida (também no protótipo); corrigido.
- Mutação refeita, agora apagando a linha no fonte: das 24 inicializações, acha 6 (`poll_i`, `row`, `tick`,
  `currentRow`, `col_counter`, `row_counter`). `cargc`, `ntoks` e `tiles_parsed`, que a N5 achava, saem de propósito:
  contam itens num laço com outra saída, a mesma forma de um cursor.
- Custo: sem diferença mensurável no tempo do `check` (Brick Smash 3,4 s antes e depois, quase tudo NASM e gcc).

## 8. Limites da medição

- As versões N3 a N5 foram ajustadas olhando o Brick Smash; os terceiros são a única amostra independente.
- **C não foi medido**: o protótipo só lê NASM. Projeto com `main` em C fica sem entry point e sem análise
  (119 dos 321 programas não têm entry point em asm; parte são bibliotecas).
- Escrita de global por C, por DLL ou por ponteiro não é vista pelo motor. O endereço tomado (`lea`, imediato)
  tira a variável da análise.
- O CWE mais próximo (CWE-665) não foi conferido aqui; fica para a FX5b.
