# Política de privacidade do asmdbg

Em vigor desde 26 de dezembro de 2026. Responsável: Eduardo Soares (na Microsoft Store, Box House Games Studio).

O asmdbg funciona no seu computador. **Ele não tem telemetria, anúncios nem conta própria, e não envia o seu código, os seus
projetos, as suas gravações nem o que você digita.**

## O que fica só no seu computador

Preferências, lista de projetos recentes, documentação, ferramentas baixadas e gravações do TimeFlow ficam na pasta de dados do asmdbg, no
seu usuário do Windows. As gravações podem conter imagens da janela do programa que você gravou e valores da memória dele: confira antes
de mandar um arquivo `.tflow` a alguém. A desinstalação pela Microsoft Store apaga essa pasta; no programa do site, o desinstalador a apaga.

## Quando a internet é usada

| Quando | Com quem | O que é enviado |
|---|---|---|
| Na primeira compilação, ao instalar a documentação ou um language server | GitHub, nasm.us, nodejs.org, npm, NuGet, Go e os outros sites oficiais desses arquivos | O pedido de download. Como em todo acesso, o site recebe o seu endereço IP |
| Licença, no programa comprado no site | Servidor de licenças do asmdbg | A chave, a versão do asmdbg e um código derivado da instalação do Windows, que distingue um computador do outro. O servidor também recebe o endereço IP |
| Uma vez por dia, no programa do site, para saber se há versão nova (dá para desligar em Configurações), e ao baixar a atualização | Site do asmdbg e o lugar que guarda o instalador | A versão instalada. Como em todo acesso, eles recebem o seu endereço IP |
| Compra pelo site | Stripe, que faz a cobrança | Os dados do pagamento vão direto para a Stripe. O asmdbg recebe dela o e-mail, o valor e o número da compra, e nunca os dados do cartão |
| Envio da chave por e-mail | Resend, que entrega o e-mail | O seu e-mail e a chave |
| Visita ao site e servidor de licenças | Cloudflare, que hospeda os dois | O endereço IP e os dados técnicos de todo acesso. O site não usa cookies nem ferramentas de estatística; guarda no seu navegador só a opção de pausar animações. O país do acesso, que o Cloudflare informa, escolhe o idioma e a moeda, e não é guardado |
| Licença, no programa da Microsoft Store | Microsoft, pelo próprio Windows | O asmdbg só pergunta ao Windows se há licença. Conta, pagamento e instalação são tratados pela Microsoft, segundo a [política dela](https://privacy.microsoft.com/pt-br/privacystatement) |

Os programas que você compila e executa, os terminais e os language servers são programas separados: o que eles enviam depende deles.

## Uso, guarda e compartilhamento

Os dados da compra e da licença do site servem para entregar a chave, dar suporte, confirmar a compra ou a avaliação e evitar cópias da chave. Stripe, Resend e Cloudflare tratam dados fora do Brasil, segundo as políticas delas. A conexão é cifrada (HTTPS). Eles são
guardados enquanto a licença existir ou enquanto a lei exigir, e não são vendidos nem usados para publicidade.

O asmdbg não pede dados sensíveis e não é dirigido a crianças.

## Os seus direitos

Pela LGPD e por leis parecidas, você pode pedir acesso, correção ou exclusão dos dados da sua licença. Excluir os dados de uma licença
ativa encerra a ativação dela. Para pedir, abra uma issue em <https://github.com/duhsoares21/asmdbg/issues> dizendo só que quer
tratar de privacidade: a página é pública, então não escreva nela a chave nem dados pessoais. O contato segue por um canal privado.

## Mudanças

Mudanças nesta política aparecem nesta página, com a data. O histórico completo está no repositório.
