# Atualização do asmdbg vendido no site

Fase CM7c. A cópia da Microsoft Store é atualizada pela Store, e a compilada do código-fonte não procura nada.

## Como funciona

1. Uma vez por dia, com a janela aberta, o asmdbg lê `https://SERVIDOR/updates/MAJOR.txt` (`MAJOR` = a versão principal instalada). O usuário pode
   desligar isso em Configurações; o menu ☰ → **Procurar atualização…** procura sempre.
2. Se a versão de lá é mais nova, aparecem um aviso e um ponto no botão do menu. Nada é baixado sem o usuário pedir.
3. **Baixar e instalar** traz o instalador, confere o SHA-256 e fecha o asmdbg, perguntando antes o que falta salvar.
4. O instalador (`/update`) espera o asmdbg fechar, extrai a versão nova ao lado da antiga, troca as pastas e abre o asmdbg de novo. Se algo falhar,
   a versão instalada continua inteira. Se a EULA mudou, ele pede o aceite antes.

No terminal: `asmdbg update status|check|download|install`. O código está em `core/update` e `ui/AsmdbgSetup`.

O pedido não leva a chave, o código do computador nem dado nenhum do usuário: só o endereço acima e a versão instalada, no `User-Agent`.

## O aviso

Uma linha, `PAYLOAD.ASSINATURA`, no mesmo formato da licença (`API.md`, "O texto assinado"), com **outra chave**:

| Campo | Conteúdo |
|---|---|
| `product`, `kind` | `"asmdbg"`, `"update"` |
| `version` | `"N.N.N"`. A versão principal tem de ser a mesma do programa: a seguinte é outra compra e nunca chega como atualização |
| `url` | endereço `https://` do instalador; pode ser em outro lugar, porque o que vale é o `sha256` |
| `sha256`, `size` | do instalador; hex minúsculo e bytes |
| `notes` | o que muda, para o usuário; texto simples, uma novidade por linha |
| `issued` | quando foi assinado, em segundos (UTC); só informativo |

Sem nada publicado, o servidor responde 404, e isso não é erro. Qualquer outra resposta que não seja um aviso assinado conta como problema e não muda nada.

## A chave

Fica só no computador de quem publica (`%USERPROFILE%\.asmdbg-keys\update-key.pem`), cifrada com uma senha. O servidor de licenças não a tem: quem
invadir o site não consegue mandar um programa falso.

- **Perder a chave ou a senha**: os programas instalados não recebem mais atualização nenhuma; cada cliente teria de baixar um instalador novo à mão.
  Guarde uma cópia dos dois fora deste computador.
- **Vazar as duas**: quem as tiver, e também controlar o site, instala o que quiser nos computadores dos clientes.

## Preparar, uma vez

1. `python tools/release_update.py key` cria a chave (o openssl pede a senha) e mostra a linha `"update_public_key": "..."`.
2. Pôr essa linha em `tools/license_channel.json`, ao lado de `server` e `public_key`. **Tem de estar no primeiro instalador vendido**: um instalador
   montado sem ela nunca procura atualização.

## Publicar uma versão

1. Mudar a versão em todos os arquivos que a repetem. `build_dist.py` lista os que discordam e, com atualização ligada, não monta: um instalador
   que diz ser mais novo do que é seria instalado sem parar.
2. `python tools/build_dist.py`
3. Pôr o instalador no endereço definitivo, com a versão no nome. O Cloudflare Workers não aceita arquivos desse tamanho entre as páginas: usar, por
   exemplo, os Releases do GitHub.
4. `python tools/release_update.py sign dist/asmdbg-setup-N.N.N.exe --url https://... --notes novidades.txt` gera `dist/updates/MAJOR.txt`.
5. Copiar esse arquivo para `asmdbg-site/static/updates/` e publicar o site.
6. Conferir com a versão anterior instalada: `asmdbg update check` e `asmdbg update download`.

Para voltar atrás, publicar uma versão com número maior: o asmdbg nunca instala uma versão igual ou mais velha.

## Limites

- Quem controla o site pode esconder uma atualização (responder 404 ou um aviso antigo), mas não trocar o programa.
- O instalador ainda não tem assinatura do Windows (certificado OV). Baixado pelo asmdbg ele é conferido pela nossa assinatura; baixado pelo navegador, o
  SmartScreen pode avisar.
- A versão 0.8.0 e as anteriores não têm atualização: a primeira vem num instalador comum.
