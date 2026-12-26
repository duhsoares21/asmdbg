<h1 align="center">ASMDBG</h1>

<p align="center">
  <b>O depurador que entende assembly.</b><br>
  Análise estática, depuração por linha <code>.asm</code> e explicação de crashes para projetos
  <b>NASM + C x86-64</b>, e agora também programas <b>DOS .COM e .EXE</b> de 16 bits, tudo numa só janela.
</p>

<p align="center">
  <a href="https://github.com/duhsoares21/asmdbg/releases/latest"><b>⬇ Baixar para Windows</b></a>
  &nbsp;·&nbsp; <a href="docs/GUIA.md">Guia completo</a>
  &nbsp;·&nbsp; <a href="docs/REGRAS.md">As 60 regras</a>
  &nbsp;·&nbsp; <a href="docs/LINKER.md">Manual do linker</a>
</p>

![Depuração de um crash: a linha que falhou, registradores, pilha de chamadas atravessando asm e a explicação](docs/screenshots/depuracao-crash.png)

---

## Por que o asmdbg

Escrever assembly que conversa com C é fácil de errar e difícil de depurar. Um `call` com a pilha
desalinhada em 8 bytes não quebra na sua linha: quebra três funções depois, dentro de uma
biblioteca, num `movaps` que você nunca escreveu. Um registrador que o `call` destruiu, um ponteiro
passado no lugar do valor, um `mov [x], 1` que o NASM montou como byte: o sintoma aparece
longe da causa.

O asmdbg encontra a causa **antes** de rodar e, se o programa cair, **explica** o crash em
português, apontando a linha `.asm` de onde ele veio.

## O que ele faz

### 🔍 Acha o bug antes de você executar

60 regras de análise estática feitas para NASM + C: pilha e alinhamento, flags, fluxo de controle,
convenção de chamada (Win64 e System V), protótipos C, recursos, memória, higiene, includes,
seções e programas DOS (.COM e .EXE). O C do projeto passa pelo próprio gcc com `-Wall -Wextra
-fanalyzer` (vazamentos, uso depois do free, NULL, estouros), e os avisos viram achados. Cada achado traz a cadeia de chamadas, a origem do problema e **como corrigir**.

![Análise estática: STK001, call com RSP desalinhado, com a cadeia GameLoop → Step → Render](docs/screenshots/analise-estatica.png)

### 🐞 Depura linha a linha no seu `.asm`

Breakpoints na margem, Entrar / Passar / Sair, disassembly, memória tipada, console do gdb. O
painel de registradores destaca o que mudou a cada passo, e o editor mostra os valores ao lado da
linha. A torre da pilha marca cada frame e cada endereço de retorno, mesmo atravessando funções em
assembly sem frame pointer.

### 💥 Explica o crash, não só mostra

Quando o programa cai, o asmdbg diz qual instrução falhou, por quê (ex.: `movaps` exige 16 bytes e
o endereço está 8 mod 16), qual `call` desalinhou a pilha e se a análise estática já tinha avisado.

### 🕹️ Programas DOS .COM e .EXE no emulador 8086 nativo

O emulador 8086/80186/386 (modo real) nativo do asmdbg roda e depura programas `.COM` e `.EXE` de 16 bits (o .EXE com
segmentos de código, dados e pilha, ligado pelo linker do próprio asmdbg a partir do `nasm -f obj`): registradores AX…DI,
segmentos e FLAGS, pilha SS:SP, endereços `CS:offset`, e a janela **Tela DOS** com o modo texto
80x25 em 16 cores ou o modo 13h (320x200, 256 cores). O que você digita nela vai direto para o
teclado do programa.

O linker de .EXE também roda sozinho (`asmdbg link a.obj b.obj -o prog.exe`, `asmdbg link --info`):
diretivas aceitas, ordem dos segmentos, grupos, `common`, mapa, mensagens e limites estão no
**[manual do linker](docs/LINKER.md)**.

Como o emulador é do próprio asmdbg, dá para **voltar no tempo**: desfazer linha por linha ou voltar
até a instrução que escreveu por último numa variável. Também há watchpoints de escrita e de leitura
(que pegam até o que o BIOS e o DOS escrevem), breakpoint numa interrupção (`INT 21h` com AH=09h, por
exemplo) e o histórico das últimas instruções executadas.

| Registradores de 16 bits e pilha SS:SP | Modo texto | Modo 13h |
|---|---|---|
| ![Registradores de 16 bits](docs/screenshots/dos-registradores.png) | ![Tela DOS em modo texto](docs/screenshots/dos-tela-texto.png) | ![Tela DOS em modo 13h](docs/screenshots/dos-modo13h.png) |

### 📚 Documentação offline, a um F1 de distância

Manual do NASM, referência C (cppreference), SDL3 e extensões, Win32 básico, os documentos técnicos
do MS-DOS 2.0 e a Ralf Brown's Interrupt List, com busca instantânea. F1 numa palavra do editor
abre a página certa, inclusive em `int 21h`.

![Aba de documentação offline](docs/screenshots/documentacao.png)

### 🧰 Zero configuração

O instalador não pede nada: o compilador (MinGW-w64 GCC), o GDB, o CMake, o Ninja e o NASM são
baixados na primeira compilação, com versão e SHA256 fixos. Crie um projeto pelo botão **Novo**
(NASM + C com CMake para Windows e/ou Linux, ou DOS .COM/.EXE) e aperte F5.

## Recursos

- Editor com realce de NASM e C, ir para a definição (F12), usos (Shift+F12) com os escopos do C (locais, parâmetros, membros, `static`) e navegação entre `.asm` e `.c`
- Análise estática com 60 regras (3 delas o gcc julgando o C), supressões por projeto e relatórios em texto, JSON e SARIF (CI, VS Code, CLion)
- Depuração com gdb/MI: breakpoints em linhas `.asm`, passos por linha e por instrução, anexar a um processo já rodando
- Explicação de crash com instrução, alinhamento, cadeia de chamadas, origem do ponteiro e DLLs carregadas; no C, a linha, os valores dela e o ponteiro NULL ou inválido
- Verificação de alinhamento da pilha em tempo de execução
- Emulador DOS (8086/80186 e 386 em modo real, INT 21h, INT 10h, INT 16h, timer, DAC do VGA) com depuração completa,
  voltar no tempo, watchpoints e breakpoints de interrupção
- Terminais integrados na pasta do projeto (PowerShell 7, Windows PowerShell e CMD), em abas
- Visual synthwave próprio, com animações que podem ser desligadas
- Linha de comando: `asmdbg check`, `asmdbg run`, `asmdbg new`, `asmdbg tools`, `asmdbg docs`

## Instalação

1. Baixe o `asmdbg-setup-<versão>.exe` em **[Releases](https://github.com/duhsoares21/asmdbg/releases/latest)**.
2. Execute. A instalação é por usuário, sem administrador, e cria o atalho no Menu Iniciar.
3. Abra o asmdbg, crie um projeto em **Novo** ou abra uma pasta existente e aperte **F5**.

Para remover, use a entrada em Aplicativos (ou o `uninstall.exe` da pasta instalada): ele apaga o
programa, as ferramentas e a documentação baixadas e as configurações. Os seus projetos não são tocados.

Requisitos: Windows de 64 bits. Na primeira compilação, cerca de 320 MB de ferramentas são
baixados.

Para usar a partir do código-fonte, rodar os testes ou ver todos os detalhes, leia o
**[guia completo](docs/GUIA.md)**.

## Exemplo em 30 segundos

```nasm
; Step chama Render (C) com a pilha 8 bytes fora do alinhamento
Step:
    sub rsp, 32         ; bug: devia ser 40
    mov ecx, 100
    call Render         ; STK001: call com RSP desalinhado (8 mod 16)
    add rsp, 32
    ret
```

O asmdbg marca a linha do `call` antes de compilar. Executando, o programa cai num `movaps` dentro
de `Render`, e o asmdbg liga o crash de volta a este `call`. O projeto completo está em
[`examples/crashdemo`](examples/crashdemo).

## Licença

O asmdbg é um programa **pago com código-fonte público**. Não é software livre nem open source. O
programa e o código seguem a [EULA do asmdbg](LICENSE.md):

- ✅ **Licença comprada**: vitalícia para a versão principal comprada e as atualizações dela, para uso
  pessoal e comercial, em até 2 computadores da mesma pessoa. Empresas: uma licença por usuário.
- ✅ **Avaliação**: 7 dias com tudo liberado; depois, é preciso comprar a licença.
- ✅ **Microsoft Store**: a licença é da sua conta Microsoft; aparelhos, pagamento e reembolso seguem as
  regras da Microsoft.
- ✅ **Código-fonte**: ler, compilar e modificar para uso próprio não comercial.
- ❌ Redistribuir o programa, o código ou versões modificadas.

O que você cria com o asmdbg é seu. Versões publicadas antes desta EULA continuam sob a licença com
que foram publicadas.

O **nome "asmdbg" e o logotipo não estão incluídos na licença**: detalhes em
[TRADEMARK.md](TRADEMARK.md). Dúvidas sobre a licença: abra uma issue.
