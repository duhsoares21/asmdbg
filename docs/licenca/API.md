# Servidor de licenças do canal do site: contrato

Fase CM7b1. O servidor fica fora deste repositório; aqui estão o que o asmdbg pergunta e o que ele aceita como resposta.
`tests/fake_license_server.py` implementa tudo isto em memória e serve de referência. A chave dele é pública: nunca usar em produção.

## O que a licença garante

- A compra é **vitalícia** para a versão major comprada. O servidor nunca responde que uma compra venceu, porque isso não existe.
- `check_by` é a data da próxima confirmação, contra chaves copiadas: 30 dias depois da resposta. Com conexão, o asmdbg confirma uma
  vez por dia e a data anda sozinha. Passados os 30 dias, ele pede conexão e volta a funcionar assim que confirmar, sem prazo final.
- `check_by: null` é a licença **permanente**: nunca mais pergunta nada. Usos: encerramento do serviço (responder `null` a todos em
  `renew` e publicar os arquivos) e o cliente que precisa trabalhar sem internet.

- Só quem **comprou** e passou dos 30 dias ainda abre e edita arquivos. Com a avaliação encerrada, a chave recusada ou os 3 dias da
  primeira abertura vencidos sem conexão, o asmdbg só mostra a janela da licença.
- A cópia da Microsoft Store não usa nada disto: `docs/msix/LOJA.md`.

## Pedidos

`POST https://SERVIDOR/v1/<ação>`, corpo e resposta em JSON (UTF-8). O asmdbg espera até 10 s em cada etapa.

| Campo | Em | Conteúdo |
|---|---|---|
| `product` | todos | `"asmdbg"` |
| `version` | todos | versão do programa, ex. `"0.8.0"` |
| `major` | todos | a major dele, número |
| `machine` | todos | SHA-256 (64 dígitos hex) do MachineGuid com um prefixo; muda quando o Windows é reinstalado |
| `nonce` | todos | 32 dígitos hex, novos a cada pedido; a resposta assinada tem de repetir |
| `key` | todos menos `trial` | a chave, sem espaços e em maiúsculas |

Nada mais é enviado: nem nome do computador, nem usuário, nem dados do projeto.

| Ação | Quando | O que o servidor faz |
|---|---|---|
| `trial` | primeira abertura, sozinho | cria a avaliação de 7 dias do computador, ou devolve a que ele já teve **com as datas originais**, mesmo encerrada |
| `activate` | o usuário digita a chave | ocupa uma vaga (até 2 computadores). Se o computador já tem a vaga, responde igual, sem ocupar outra |
| `renew` | uma vez por dia com conexão, e em "Verificar agora" | confirma a vaga e devolve um `check_by` novo. A `major` coberta vem atualizada depois de um upgrade |
| `deactivate` | o usuário desativa o computador | libera a vaga; responde `{}` |

## Respostas

- `200` com `{"license": "PAYLOAD.ASSINATURA"}` (ou `{}` em `deactivate`).
- `403` com `{"error": "código", "message": "texto opcional"}` quando a resposta é não:

| Código | Significado | Efeito no asmdbg |
|---|---|---|
| `unknown_key` | chave inexistente | mensagem; em `renew`, a licença sai do computador |
| `machine_limit` | sem vaga | mensagem |
| `revoked` | cancelada (reembolso, fraude) | mensagem; em `renew`, a licença sai do computador |
| `machine_released` | a vaga deste computador foi liberada | mensagem; em `renew`, a licença sai do computador |
| outro | | mostra `message`; a licença fica |

Qualquer outro status, ou uma resposta que não é a esperada, conta como servidor com problemas: a licença fica como estava.
**Manutenção nunca deve responder 403** com um dos códigos acima.

## O texto assinado

`PAYLOAD` é um objeto JSON em base64url sem `=`. `ASSINATURA` é ECDSA P-256 com SHA-256 sobre os caracteres de `PAYLOAD`
(o texto em base64url, não o JSON), no formato `r || s`: 32 bytes cada, big-endian, também em base64url. Não é o formato DER, que é o
padrão do OpenSSL; no WebCrypto e no Node (`dsaEncoding: "ieee-p1363"`) é o formato direto.

| Campo | Avaliação | Licença |
|---|---|---|
| `product` | `"asmdbg"` | `"asmdbg"` |
| `kind` | `"trial"` | `"license"` |
| `machine` | o do pedido | o do pedido; num arquivo permanente pode ser `"*"` (qualquer computador) |
| `nonce` | o do pedido | o do pedido; ausente num arquivo enviado ao cliente |
| `issued` | hora do servidor | hora do servidor |
| `expires` | fim da avaliação | |
| `key` | | a chave |
| `major` | | última major coberta |
| `check_by` | | próxima confirmação, ou `null`. É obrigatório: sem o campo, o asmdbg recusa a resposta |

Datas em segundos desde 1970 (UTC), números inteiros.

**Arquivo de licença** (`.license`): só o texto `PAYLOAD.ASSINATURA`. O usuário abre em Licença → Usar arquivo de licença, ou com
`asmdbg license import ARQUIVO`.

## Ligar no instalador

1. Gerar o par de chaves no servidor. A privada nunca entra neste repositório, que é público.
2. Criar `tools/license_channel.json`: `{"server": "https://...", "public_key": "X e Y em 128 dígitos hex minúsculos"}`,
   mais `update_public_key`, a chave das atualizações (`ATUALIZACAO.md`).
3. `python tools/build_dist.py`. O script diz qual servidor entrou; sem o arquivo, o instalador sai **sem licença nenhuma**.

Trocar a chave pública invalida as licenças guardadas nos computadores: guardar a privada com cópia de segurança.

## Limites conhecidos

- O código é público: quem compila do fonte não passa por licença nenhuma. É a decisão do projeto: paga quem quer o programa pronto.
- Apagar `%LOCALAPPDATA%\asmdbg\license` sem conexão recomeça os três dias da primeira abertura. A avaliação não recomeça, porque o
  servidor lembra do computador.
- Reinstalar o Windows muda o identificador e gasta outra vaga: o servidor precisa de um jeito de liberar vagas (página do cliente ou
  suporte), também para computadores perdidos.
- Cada máquina nova de CI é um computador novo: para esse uso, um arquivo permanente.

## Experimentar

```
python tests/fake_license_server.py
.venv/Scripts/python.exe -m pytest tests/test_core_license.py    (compila build/core-license-test, que usa a porta 8791)
```

Com o servidor de mentira ligado, abrir a interface com `ASMDBG_CORE=build/core-license-test/asmdbg.exe` (caminho completo). Chaves:
`TEST-0001`, `TEST-CHEIA`, `TEST-CANCELADA`.
