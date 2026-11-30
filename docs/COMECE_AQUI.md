# Comece aqui

Guia rápido pra usar o OmniPad no PS5 desbloqueado (FW 7.00 a 13.60). Com ele dá pra jogar com controles USB, com dongle 2.4G e com Bluetooth por um adaptador USB.

## 1. Baixe o arquivo

Na página de [Releases](https://github.com/jpemendonca/OmniPad-CE/releases), baixe o `OmniPad-CE.elf` da versão mais recente.

## 2. Mande pro PS5 e inicie

Serve o loader de payloads que você já usa. Só mandar o arquivo não basta: se você não iniciar, o OmniPad não roda e nada acontece. Os jeitos mais comuns:

- **Prospero Manager:** mande o `OmniPad-CE.elf` e clique em **Iniciar** (**Launch**).
- **Pendrive e payload manager:** copie o `OmniPad-CE.elf` pra raiz de um pendrive formatado em exFAT, plugue no PS5 e inicie pelo seu payload manager.
- **PLK Payload Manager:** mande o `OmniPad-CE.elf` e aperte **Launch**.

Pra atualizar sem mandar o arquivo de novo: no PLK Payload Manager, adicione `https://github.com/jpemendonca/OmniPad-CE/releases/latest/download/payloads.json` como repositório (custom repository). O OmniPad CE aparece na lista, e cada versão nova se instala por lá. Vale a partir da versão 1.7.2.

Depois de iniciar, confira o aviso no canto da tela: **"OmniPad ... ativo"**. Ele também mostra o endereço do painel. Sem esse aviso, o OmniPad não está rodando.

## 3. Conecte o controle

- **Com fio ou dongle 2.4G:** plugue numa porta USB do PS5. Aparece o aviso "OmniPad: <controle> conectado".
- **Bluetooth (DualShock 4 ou Xbox Series):**
  1. Plugue um adaptador Bluetooth USB no PS5. Foram testados o TP-Link UB500 e um genérico "CSR 4.0" comum. Aparece o aviso "adaptador Bluetooth pronto".
  2. Coloque o controle em pareamento. No DS4, segure **Share + PS** até a luz piscar rápido. No Xbox, segure o botão de parear, em cima do controle, até o logo piscar rápido.
  3. Em alguns segundos ele conecta. Da próxima vez, é só ligar o controle: **PS** no DS4, o botão **Xbox** no Xbox.

- **Adaptador sem fio Xbox da Microsoft (o "dongle" do Xbox):**
  1. Uma vez só: copie o arquivo `FW_ACC_00U.bin` pro PS5, em `/data/anypad/` (por FTP ou gerenciador de arquivos) ou na raiz de um pendrive plugado no PS5. Num PC Windows que já usou o adaptador, ele fica em `C:\Windows\System32\DriverStore\FileRepository\mt7612us.inf_amd64_*\`. O OmniPad não pode vir com esse arquivo.
  2. Plugue o adaptador no PS5.
  3. Aperte o botão do adaptador (a luz pisca) e segure o botão de parear do controle até ele conectar. Um controle já pareado antes conecta só de ligar.
  4. Por esse adaptador o controle vibra com o jogo, inclusive nos gatilhos. Controles XInput e Xbox no cabo USB também vibram, e num controle Xbox no cabo o conector de 3,5 mm funciona do mesmo jeito. Um fone ou transdutor ligado no conector de 3,5 mm do controle toca o som do jogo e o háptico do DualSense: os dois vêm ligados, e o volume de cada um fica em **Áudio no controle**, no painel. Em **Háptico DualSense**, também no painel, fica a vibração pra jogos que só mandam háptico: já vem ligada, e ali dá pra desligar ou ajustar o limiar de impacto.

- **Joy-Cons originais da Nintendo (sempre os dois juntos, como um controle só):**
  1. Segure o botão de sincronizar de um deles até aparecer o aviso pedindo o outro.
  2. Segure o botão de sincronizar do outro até conectar. Aí abre a tela de perfil.
  3. Escolha o perfil e confirme com o **B**, não com o A. Um aviso na tela lembra disso. Os botões seguem a posição do controle do PS5: B é X, A é Círculo, Y é Quadrado e X é Triângulo.
  4. Se desligar um deles, o controle sai, e o outro fica esperando. É só segurar o botão de sincronizar de novo.

O DualSense oficial continua sendo o jogador 1, sem fio, como sempre. O OmniPad não mexe no rádio Bluetooth do PS5.

## 4. Escolha o perfil

Aperte **PS** no controle novo. O PS5 mostra a tela de escolher o perfil: escolha quem vai jogar com ele. Os controles do OmniPad são os jogadores 2, 3 e 4.

## 5. Painel

- **No próprio PS5:** abra a aba **Mídia** e o ícone **OmniPad**. Ele aparece depois da primeira vez que o OmniPad rodar. Se você abrir o ícone com o OmniPad parado, aparece uma página explicando que é preciso iniciar o OmniPad primeiro, e ela abre o painel sozinha quando o OmniPad responder. Essa página só funciona depois que você abriu o ícone uma vez com o OmniPad rodando: é aí que o navegador do PS5 guarda ela.
- **No celular ou no PC:** abra `http://<IP do PS5>:8105`. O IP aparece no aviso de "ativo".

No painel você testa os botões do controle, vê se a conexão está boa, pareia ou esquece controles Bluetooth e acompanha o log.

## Mapear botões (opcional)

Ninguém precisa fazer isso: o controle já funciona como está. Se o seu não tem botão de touchpad, ou você quer trocar algum botão, aperte **Mapear botões** ao lado do desenho do controle no painel. Clique no botão do desenho e, em até 10 segundos, aperte no controle o que vai virar ele. Apertar dois juntos cria um atalho, como L3 + R3 para o touchpad. Vale para aquele modelo de controle e fica salvo. **Restaurar tudo ao padrão** desfaz tudo.

## Não funcionou?

| O que acontece | O que fazer |
|---|---|
| Nenhum aviso do OmniPad apareceu | O payload não foi iniciado. Mande de novo e clique em **Iniciar** ou **Launch** no seu loader. |
| O painel não abre no celular | O celular e o PS5 precisam estar na mesma rede. Confira o IP no aviso de "ativo". |
| O ícone da aba Mídia abre uma página de erro | O OmniPad não está rodando, e o ícone ainda não tinha sido aberto com ele rodando. Inicie o payload e abra o ícone de novo. Da próxima vez, aparece a página que explica o que fazer. |
| Controle com fio não responde | Alguns cabos só carregam, sem passar dados. Teste outro cabo. |
| GameSir G7, G7 SE ou G7 Pro não responde, ou os analógicos se mexem sozinhos | Esses controles mudam de identidade conforme o modo. Coloque no **modo PS4**: nele o PS5 vê um DualShock 4, e funciona. Como trocar o modo está no manual ou no app da GameSir. |
| Adaptador Bluetooth não aparece no painel | Tire e plugue de novo. Adaptadores Realtek que não sejam RTL8761B ainda não funcionam. |
| Segundo controle não conecta num adaptador genérico, ou com um Xbox Series conectado | Com um controle já conectado, os genéricos "CSR 4.0" não procuram sozinhos, e nenhum adaptador procura enquanto um Xbox Series estiver conectado. Toque em **Parear controle** no painel e coloque o controle em pareamento. Isso pode travar esse chip e derrubar os controles: se o aviso pedir, tire e plugue o adaptador. Pra usar dois controles Bluetooth, prefira um adaptador com chip RTL8761B, como o TP-Link UB500. |
| Aviso de que falta o FW_ACC_00U.bin | Copie o arquivo pra `/data/anypad/` ou pra raiz de um pendrive e plugue o adaptador Xbox de novo. |
| O DS4 não conecta por Bluetooth | Coloque em pareamento (**Share + PS**, luz piscando rápido) com o adaptador já plugado. |
| O DS4 pareado não volta só com PS | Coloque em pareamento de novo. Ele conecta e fica salvo outra vez. |
| Depois do repouso, o controle pede o perfil de novo | É o esperado. No repouso o OmniPad solta os controles, como o PS5 faz com o DualSense. Uns 10 segundos depois de acordar, os controles USB voltam pedindo o perfil. Os controles Bluetooth voltam quando você aperta PS. |

Se ainda assim não der certo, abra o painel e toque em **Algum problema? Envie um relatório**, na barra de status. Conte o que está acontecendo, se quiser, e toque em **Enviar**. O log e o diagnóstico vão direto pro desenvolvedor, e aparece um código curto. Cite esse código no grupo, no Reddit ou numa [issue](https://github.com/jpemendonca/OmniPad-CE/issues). Nada sai do console sem você apertar Enviar, os endereços MAC são cortados e o relatório é apagado em 90 dias.

Se preferir, toque em **Copiar diagnóstico**, no canto de cima: ele copia a versão, os controles, o Bluetooth e o fim do log num texto só, pra colar onde você for pedir ajuda.

## Iniciar sozinho

O OmniPad precisa ser iniciado de novo toda vez que o PS5 desliga ou reinicia. Se o seu loader tiver uma opção de iniciar payloads automaticamente (autoload), coloque o `OmniPad-CE.elf` nela. Aí ele já sobe junto com o PS5.
