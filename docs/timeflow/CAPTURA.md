# De qual frame é a imagem da janela

2026-12-24, Windows 11 build 26300, tela de 144 Hz. Programa: `examples/timeflowgui`, que pinta a janela com o número do frame.
**Atualização de 2026-12-25 (FX6, `MEDICAO6.md`):** a tela escurecida ou desligada causa a "imagem antiga" em janelas GDI, mas a
imagem também erra o frame com a tela ligada e a janela visível a 144 fps. O texto abaixo é o da investigação original.

Investigação da falha de `test_core_timeflow_screen.py`. **O código do asmdbg não mudou.**

## O que acontece

O TimeFlow marca cada captura com o frame que roda quando `PrintWindow` volta. O Windows responde de dois jeitos, e a máquina passou
de um para o outro durante a medição, com os mesmos programas:

| Estado | A imagem mostra o que estava valendo | Marca de hoje |
|---|---|---|
| imagem nova | cerca de 2 ms antes da volta | certa quase sempre; a 144 fps às vezes erra 1 frame |
| imagem antiga | cerca de 11 ms antes da volta (um ciclo da tela mais 4 ms) | errada em 87% a 100% das capturas, por 1 a 3 frames |

No estado "imagem antiga", a taxa de capturas também cai (34 por segundo em vez de 57, a 144 fps com 60 pedidas).

## O que decide o estado

Não descoberto. Descartado por teste: a janela estar visível ou coberta; outra janela animando na tela; a taxa de frames do programa.

**Suspeita, não provada:** a tela desligada. Ela desliga após 5 minutos sem uso nesta máquina. Em nove amostras com menos de 250 s
de ociosidade o estado foi sempre "imagem nova", mas a ociosidade não foi registrada quando apareceu a "imagem antiga". Se for isso,
quem grava usando o computador não é afetado, e só os testes rodados com a máquina ociosa falham.

## Tentativa retirada

O gravador publicava a hora de cada frame, e a captura recebia o frame de 11 ms antes da volta. No estado "imagem antiga" os acertos
foram de 0–13% para 86–100%; no estado "imagem nova" caíram para 1–3%. Um atraso fixo só troca o estado em que o TimeFlow erra. O patch está
em `spike_captura/horas-dos-frames.patch`: a parte que publica as horas serve a qualquer solução.

## Caminhos

1. Confirmar a suspeita: deixar a máquina ociosa até a tela desligar e rodar `test_core_timeflow_screen.py`; repetir com ela em uso.
2. Se a tela desligada for a causa: o teste passa a ser pulado nesse caso, e nada muda no TimeFlow.
3. Se não for: medir o Windows Graphics Capture, que entrega a hora de cada imagem e dispensa supor o atraso.

A medição por captura (`timeflow_capture_medicao.c`, que substitui `core/server/timeflow_capture.c` numa cópia do núcleo, com `dwmapi`
no link) imprime na saída de erro. Leia essa saída por arquivo: um pipe cheio trava a gravação e distorce os números.
