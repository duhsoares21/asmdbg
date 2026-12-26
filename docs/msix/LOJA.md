# asmdbg na Microsoft Store

Fase CM7b2. Produto `9PG0X994PLHG`, identidade em `tools/store_identity.json`.

## Montar o pacote

```
python tools/build_store.py --package-version 1.0.0.0
```

Sai `dist/asmdbg-store-1.0.0.0.msix`, sem assinatura: a Store assina. A versão do pacote não pode começar em 0 (regra da Store) e cada
envio precisa de uma maior que a anterior. Com o produto em 1.x, sem a opção vale a versão dele.

`--register` instala o pacote neste computador pelo modo de desenvolvedor e `--remove` o tira. **Remova antes de instalar pela Store.**

## Como a licença funciona

- O núcleo compilado com `ASMDBG_STORE_ID` pergunta ao Windows (`StoreContext.GetAppLicenseAsync`, `core/base/store_app`). Não há servidor
  nosso, chave nem prazo de 30 dias: o uso sem conexão segue a regra da Microsoft.
- Avaliação encerrada: o Windows não abre o programa e oferece a compra. Se ela termina com o asmdbg aberto, o núcleo bloqueia o trabalho.
- Se o Windows não responder, um pacote que veio da Store continua funcionando, porque o Windows já conferiu a licença para abrir.
- O botão da janela Licença abre a página do produto na Store; na volta, o asmdbg confere de novo.

Medido em 2026-12-26 com o pacote registrado por fora da Store:

- A consulta funciona pela interface, pelo servidor e pela linha de comando (`asmdbg` no terminal).
- Sem licença, o Windows responde `IsActive` falso, `IsTrial` **verdadeiro** e fim no ano 9999. Por isso "avaliação encerrada" exige a data vencida.
- A consulta leva de 1,2 a 1,6 s. O servidor pergunta numa thread, a cada minuto; os comandos usam a última resposta.

## Preencher no Partner Center

**Preço e disponibilidade**
- Visibilidade: **Público privado**, com um grupo que tenha a sua conta Microsoft pessoal. Só dá para usar enquanto o produto nunca foi público.
- Preço: um valor pago. Teste gratuito: **Por tempo limitado, 7 dias**.

**Propriedades**
- Categoria: Ferramentas de desenvolvimento.
- Política de privacidade: `https://github.com/duhsoares21/asmdbg/blob/main/docs/licenca/PRIVACIDADE.md` (funciona depois do push).
- Site e suporte: `https://github.com/duhsoares21/asmdbg` e `https://github.com/duhsoares21/asmdbg/issues`.

**Listagem (português do Brasil)**
- A política 10.2.4 pede que a dependência apareça **no começo** da descrição. Sugestão:

  > Na primeira compilação, o asmdbg baixa as ferramentas que usa (GCC, GDB, CMake, Ninja e NASM; cerca de 320 MB de download e 830 MB
  > instalados), dos endereços oficiais e com verificação de integridade. É preciso internet nessa hora.
  >
  > IDE para NASM e C no Windows: análise que aponta erros de pilha, ABI e memória antes de compilar, depuração, emulador para
  > programas de DOS e o TimeFlow, que grava a execução para rever depois.

- Termos de licença adicionais: o texto do `LICENSE.md`.
- Pelo menos uma captura de tela.

**Opções de envio: por que `runFullTrust`** (em inglês, é lido pela certificação)

> asmdbg is a desktop IDE and debugger (Win32/.NET) packaged as MSIX. It needs full trust to run the compiler and debugger as child
> processes, build and debug the user's own programs in folders the user chooses, and host terminals. It installs no drivers or services
> and does not elevate.

**Notas para certificação**

> No account or sign-in is needed. To test: click "Novo", create a C project, then press F5. The first build downloads the pinned toolchain
> (about 320 MB) from official sources; each file is checked against a fixed SHA-256. The program compiles and runs the user's own source code.

## Conferir no app publicado

1. `python tools/build_store.py --remove`.
2. Abrir o link do produto com a conta do grupo e escolher o teste gratuito. Menu → Licença deve dizer "Em avaliação", com 7 dias.
3. Num terminal, `asmdbg license status --json`: `state` = `trial` e `until` daqui a 7 dias. **É a primeira vez que uma avaliação de verdade
   é lida.**
4. Criar, compilar, analisar, depurar e gravar com o TimeFlow. Repetir sem internet.
5. Comprar pelo botão da janela Licença e voltar ao asmdbg: "Licença ativa", sem reiniciar.
6. Com outra conta do grupo, deixar os 7 dias passarem: o Windows deve oferecer a compra em vez de abrir.

## Upgrades de versão principal

Decisão do usuário: complementos duráveis no mesmo produto; uma versão nova nunca tira nem muda recursos da anterior. Consequências para a
primeira versão que tiver um upgrade:

- Todos recebem a atualização. Os recursos novos perguntam pelo complemento (`StoreAppLicense.AddOnLicenses`); os antigos, não.
- **A decidir então**: quem compra o asmdbg pela primeira vez já na 2.x paga o produto e o complemento? Na Store os dois são compras
  separadas. Saídas: baixar o preço do produto quando o complemento sair, ou liberar os recursos novos pela data da compra.
- Ainda não há código para isso, porque não há recurso que dependa dele.

## Não verificado

- Avaliação ativa, compra e uso sem conexão: só no app publicado.
- Certificação, e o pacote assinado instalado em `WindowsApps`.
- A borda amarela na janela gravada pelo TimeFlow: num pacote, tirá-la pede a capacidade `graphicsCaptureWithoutBorder`, que não foi declarada.
