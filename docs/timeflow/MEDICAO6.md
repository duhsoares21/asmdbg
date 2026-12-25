# FX6: captura pelo Windows Graphics Capture (WGC)

2026-12-25, Windows 11 build 26300, RTX 4060, um monitor de 144 Hz. Só medição: **o código do asmdbg não mudou.**
Código e dados em `spike6/`: `alvo.c` (programa que pinta o número do frame), `captura.c` (WGC e PrintWindow de outro
processo), `medir.py`, `resultados.jsonl` (160 gravações de 2,5 s; 14.971 imagens do WGC e 5.783 do PrintWindow).

## Resposta curta

- O WGC funciona e é melhor que o `PrintWindow` em custo, taxa e acerto do frame.
- **A hora que ele informa não resolve o frame certo.** É a hora prevista para a imagem aparecer na tela, em geral uns 5 ms
  depois de ela chegar. O tempo entre pintar e essa hora varia com o tipo de janela, de 0 a 28 ms.
- A melhor marca simples foi a **hora de chegada** da imagem, comparada com a hora em que o programa **acabou de pintar**.
- A suspeita da tela desligada está confirmada, mas é só uma das causas do erro.

## Perguntas da fase

| Pergunta | Resposta medida |
|---|---|
| Funciona de outro processo, com a janela coberta? | Sim, em C puro com o mingw do asmdbg. Nenhuma falha; o recorte da área do cliente saiu certo em todas as imagens |
| GDI e Direct3D? | Sim: GDI, Direct3D 11 e SDL3 (renderizador `direct3d11`) |
| Custo por imagem | 0,7 ms (mediana) até os pixels na memória; `PrintWindow` 15 ms |
| Taxa | Janela visível: até 144/s. Atrás de outra: 65 a 144/s. `PrintWindow` pedindo 60/s: em geral 30 a 36/s |
| Programa a 10 fps | WGC pega todos os frames; `PrintWindow` pega metade (5,2/s) |
| Afeta o programa? | Não se viu: o fps ficou igual nos dois métodos |
| Processador | Média de 8% de um núcleo recebendo todas as imagens; `PrintWindow` 2%. Medida grosseira |
| Início | Cerca de 0,3 s até a primeira imagem |
| Borda | Aparece uma borda vermelha de 3 pontos. `IsBorderRequired = false` tirou, sem pergunta ao usuário |
| Windows mínimo | 10 versão 1903 para capturar por janela; 10.0.20348 (na prática, Windows 11) para tirar a borda (documentação da Microsoft) |

O Windows limita a 16 ms entre imagens: a 144 Hz isso deu 48/s com a janela atrás de outra. `MinUpdateInterval = 1 ms` tira o limite, mas
só existe a partir do build 26100 (24H2).

## Qual frame a imagem mostra

Porcentagem média de imagens com o frame exato; entre parênteses, com erro de até 1 frame. "Marcador" = último frame que começou;
"pintura" = último que acabou de pintar.

| Regra | Tela ligada (112 gravações) | Tela escurecida ou desligada (48) |
|---|---|---|
| `PrintWindow`, marcador na volta (**hoje**) | 70% (89%) | 47% (83%) |
| WGC, marcador na chegada | 84% (91%) | 72% (87%) |
| WGC, marcador na hora informada menos um ciclo da tela | 76% (99%) | 54% (95%) |
| WGC, pintura na chegada | **86% (100%)** | **72% (92%)** |
| WGC, pintura na hora informada menos um ciclo | 86% (100%) | 53% (94%) |

A média esconde os casos ruins. Com a tela ligada:

- **SDL a 144 fps com vsync:** `PrintWindow` erra tudo por 2 ou 3 frames. WGC com a pintura na chegada também erra tudo, mas por 1.
- **SDL a 144 fps sem vsync, janela visível:** `PrintWindow` erra quase tudo por 1; WGC na chegada acerta 99%.
- **Janela GDI a 144 fps:** a hora informada menos um ciclo acerta 100%.
- **SDL sem vsync, janela visível:** a mesma conta erra a maioria. Por isso nenhum desconto fixo serve para os dois. Escolher a conta pela
  diferença entre hora e chegada também não serve: funcionou nos dados usados para ajustar e errou 99% numa gravação nova.
- **60 fps ou menos:** WGC na chegada acerta 96% a 100%.
- **Lógica antes de pintar** (4 ms num frame de 7 ms): o marcador fica no topo do frame, então a imagem do frame anterior recebe o número do
  novo. Com o WGC, usar a hora da pintura levou de 37% para 83% (janela atrás) e de 71% para 100% (visível).

Direct3D direto, sem SDL, visível, a 144 fps sem vsync: numa gravação a imagem estava 4 frames atrasada. A fila fica dentro do Direct3D, e nenhuma
hora vista de fora a revela.

## Tela desligada

O estado da tela foi lido do Windows em cada gravação. Em janelas GDI, com a tela escurecida ou desligada, a imagem do `PrintWindow` ficou com cerca de 24 ms
de idade (8 ms com ela ligada) e o acerto a 144 fps caiu para perto de 0%. `test_program_faster_than_the_rate` e `test_program_slower_than_the_rate`
falharam juntos nesse estado. Com SDL o estado da tela quase não mudou o `PrintWindow`.

O erro também existe com a tela ligada: janela visível a 144 fps já erra por 1 frame.

## Recomendação

1. **Trocar para o WGC**, com o `PrintWindow` como reserva onde ele não existir.
2. **O gravador publica a hora em que cada frame acabou de ser apresentado** (a volta da chamada que mostra o frame, que a sugestão do marcador já
   procura) e a captura usa a chegada. O patch de `spike_captura/` já publica a hora do começo do frame.
3. **Tratar a marca como "até 1 frame de diferença"** na janela e nos testes, e pular os testes de captura com a tela desligada.

Frame exato em qualquer programa pede copiar a imagem de dentro dele, no `Present`. O gravador já roda dentro do programa, mas isso é trabalho por
API gráfica (Direct3D, OpenGL, Vulkan) e **não foi medido**.

## Não medido

Outra placa de vídeo, outra taxa de tela, Windows 10, dois monitores, OpenGL e Vulkan, janela minimizada ou redimensionada, HDR, um jogo real, e a borda
dentro do pacote MSIX (a documentação pede a capacidade `graphicsCaptureWithoutBorder` e o consentimento do usuário).

## Na FX6b (implementado, 2026-12-25)

A regra "pintura na chegada" foi para o produto. Diferenças em relação ao que está acima:

- **O erro de até 1 frame não é garantido acima de 100 fps.** Com o exemplo `timeflowgui` a 144 fps e a tela ligada, 18 gravações
  (2.226 imagens): 89,5% exatas, 1,3% a 1 frame, 9,1% a 2 e 2 imagens a 3. Uma imagem pode levar uns 20 ms para chegar. A diferença entre a
  hora informada pelo Windows e a chegada é igual nas certas e nas erradas, então não serve para corrigir. A 60 fps ou menos, até 1 frame.
- **Com a tela escurecida ou desligada** a mesma janela a 144 fps fica quase sempre 2 frames atrasada (WGC e `PrintWindow`), e a 60 fps, 1.
- **Fechar a captura de uma janela que acabou de sumir pode travar** dentro do Windows (vários travamentos em séries de até 45 gravações). Esperar
  300 ms antes resolveu. O fechamento roda numa thread própria, com limite de 3 s, e ao Parar a captura termina antes do programa.
- **Desligar o Windows Runtime a cada captura derrubou o `asmdbg.exe`**: o Windows descarregou `GraphicsCapture.dll` com uma thread dela rodando.
  Ele agora fica ligado até o fim do processo.
- Depois dessas correções: 180 gravações seguidas (parando, com o programa terminando sozinho e terminando durante a abertura) sem travar nem cair.
