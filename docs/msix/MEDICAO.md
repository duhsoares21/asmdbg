# CM7a — Medição: o asmdbg num pacote MSIX

2026-12-24, Windows 11 build 26300 (Insider), 64 bits. Scripts em `docs/msix/spike/`: `package.py` monta, registra e remove o
pacote; `scenario.py` usa o asmdbg do pacote de ponta a ponta; `in_package.py` roda os testes do repositório contra ele; `probe.c`
mostra o que um processo vê. O pacote foi registrado pelo modo de desenvolvedor, a partir de uma pasta (`Add-AppxPackage
-Register`), sem assinatura.

## Resposta

**Resolvido na CM7a2** (2026-12-24): a primeira saída da tabela está em `core/base/app_folder` e `ui/AsmdbgUI/AppFolder.cs`. O texto
abaixo descreve o código de antes.

O asmdbg funciona num MSIX, com **uma mudança obrigatória** no caminho da pasta de dados. Com o código de então, numa máquina que
nunca teve o asmdbg, baixar as ferramentas dá certo, mas **nenhum projeto compila**.

## Por que falha hoje

Duas regras do Windows, medidas com `probe.c`:

1. Uma pasta nova criada em `%LOCALAPPDATA%` por um programa do pacote vai para `%LOCALAPPDATA%\Packages\<pacote>\LocalCache\Local`.
   Só os processos do pacote a veem no caminho original.
2. Um programa de fora do pacote (cmake, gcc, gdb, o programa do usuário), iniciado por ele, roda **fora** do pacote.

O asmdbg instala em `%LOCALAPPDATA%\asmdbg\toolchain` e passa esse caminho ao cmake e ao gcc, para os quais ele não existe:
`cmake::LoadCache(). Aborting` no configure e `cannot execute 'cc1'` no TimeFlow.

O erro não aparece em quem já tem o asmdbg do site: se `%LOCALAPPDATA%\asmdbg` já existe, os arquivos novos vão para lá mesmo.
Testar só numa máquina de desenvolvimento esconderia o problema.

| Escrita por um processo do pacote | Onde vai parar |
|---|---|
| Pasta ou arquivo novo direto em `%LOCALAPPDATA%` ou `%APPDATA%` | cópia privada do pacote |
| Arquivo novo dentro de uma pasta que já existia lá, ou arquivo existente | lugar real |
| `%TEMP%`, Documentos, pasta do usuário | lugar real |
| `HKCU\Software` | cópia privada do pacote |

## Saídas testadas

| Saída | Compila, depura, grava | Capacidade restrita | Observação |
|---|---|---|---|
| Usar o caminho real (`...\Packages\<pacote>\LocalCache\Local\asmdbg`) | sim | não | **recomendada**; a desinstalação apaga tudo |
| `ExcludedDirectories` para a pasta do asmdbg | sim | `unvirtualizedResources` | só Windows 11; a pasta fica depois de desinstalar |
| Virtualização desligada | só a visibilidade foi medida | `unvirtualizedResources` | mesmo problema na desinstalação |
| Manter os filhos no pacote (política 2 no `CreateProcess`) | só o build em C foi medido | não | o programa do usuário também teria AppData e registro virtualizados |

A primeira exige que o núcleo e a UI peçam a pasta de dados a uma função só, que devolve o caminho real quando há identidade de
pacote. Hoje `%LOCALAPPDATA%\asmdbg` é montado em `docs/fetch.c`, `toolchain/packages.c`, `toolchain/language_servers.c`, `Theme.cs`,
`MainForm.TimeFlow.cs` e `Overlay.cs`. O maior caminho da toolchain fica com 228 caracteres para um usuário de 5 letras e 243 para
um de 20 (limite 260; nome de pacote suposto com 35 caracteres).

## O que foi verificado dentro do pacote

| Item | Resultado |
|---|---|
| Download da toolchain | ok: 4 pacotes baixados e extraídos (cerca de 29 s nesta máquina) |
| Download de language server (ruff) | ok |
| Criar, configurar, compilar, analisar (C e Assembly) | ok com o caminho real e com `ExcludedDirectories` |
| Recurso `.rc` (o cmake, de fora, chama o `asmdbg.exe` do pacote) | ok |
| gdb: breakpoint em C e em Assembly, avaliar, encerrar; console próprio do programa | ok |
| TimeFlow: compilar, gravar ao vivo com tela, pausar, salvar | ok; a memória compartilhada passa entre o pacote e o programa de fora |
| Testes da UI, com o terminal (ConPTY) e o cliente LSP de teste | 169 de 169 |
| `test_timeflow_ui`, `test_core_timeflow_x64` | todos passaram |
| `test_core_timeflow_screen` | 2 de 6 falham, **igual fora do pacote** (abaixo) |
| `test_core_variables`, `test_core_c_crash`, `test_core_new_project`, `test_core_server` | 33 de 33 |
| Abrir pelo Iniciar | a janela abre, com identidade de pacote |
| Associação `.tflow` pelo manifesto | registrada; o arquivo aberto por ela carrega no TimeFlow |
| Escrita na pasta de instalação | nenhuma |
| `makeappx pack` | ok: 52 MB, ainda com os testes dentro |

Os testes em Python e os da UI usaram a toolchain já instalada na máquina; a máquina limpa é o `scenario.py`.

## Consequências para as próximas fases

- **Terminal**: os shells rodam fora do pacote, então o que o usuário instala por eles vai para o lugar normal.
- **Atualização**: a pasta do pacote tem a versão no nome, e as regras de `.rc` guardam o caminho do `asmdbg.exe`. O asmdbg já
  detecta a mudança e reconfigura; um build feito por fora com o cmake falha até o projeto ser compilado de novo no asmdbg.
- **Os dois canais na mesma máquina**: com o caminho real, cada um tem a sua toolchain e as suas preferências. O `.tflow` continua
  no programa que o usuário já usava.
- `uninstall.exe` não entra no pacote.

## Não medido

- Pacote assinado e instalado em `C:\Program Files\WindowsApps`: exige administrador, para confiar num certificado de teste. Há dois
  indícios a favor: o asmdbg não escreveu na pasta de instalação, e o `winget.exe` e o `pwsh.exe` de lá abrem pelo caminho, por um processo de fora.
- Certificação da Store (o kit local também exige administrador) e a aprovação de `runFullTrust`, que qualquer das saídas precisa.
- Windows 10 e o Windows 11 estável. A regra 2 é a que mais importa conferir neles.
- Conferência com teclado e mouse de verdade; `docs build` dentro do pacote.

## Achado à parte

`test_program_faster_than_the_rate` e `test_program_slower_than_the_rate` falham nesta máquina **também sem o pacote** (duas
rodadas de cada jeito): quase toda captura mostra um frame anterior ao que o TimeFlow marca nela. Investigado em
`docs/timeflow/CAPTURA.md`.
