# Secador de Ar Regenerativo — Firmware ESP32-S3

Firmware do secador de ar de sílica-gel para o respiro de transformadores de potência. Uma coluna
de sílica só (estágio único), com 8 resistências em duas metades e 4 sensores de umidade ao longo
da altura. O ESP32-S3 decide quando regenerar, dosa o calor de cada metade, aciona resistências e
ventoinha por TRIAC e serve uma página web com leituras, gráficos e comandos.

> A explicação em PDF ([Explicacao_Codigo_Secador.pdf](Explicacao_Codigo_Secador.pdf)) ainda
> descreve a versão antiga, de dois estágios.

## Firmware

O firmware é o **`src/teste_estagio_unico.cpp`** (environment `teste_estagio_unico`). Ele entra na
rede WiFi configurada em `include/credenciais.h` (hoje o hotspot do PC) e serve a página
`include/pagina_web.h`.

Uma versão que cria a **própria rede WiFi** do secador (`Secador-XXXX`, sem depender de roteador,
com portal cativo) está em desenvolvimento e ainda fica fora do repositório. Ela tem o mesmo
controle, display, LEDs e página, mas precisa de uma fonte de 5 V mais forte (ver "Hardware").

## Como rodar

**Requisitos:** VS Code + extensão PlatformIO. As bibliotecas estão em `lib/` ou vêm com o núcleo.

1. Copie `include/credenciais_exemplo.h` para `include/credenciais.h` e preencha a rede WiFi. O
   arquivo fica fora do Git.
2. Ajuste `upload_port` no `platformio.ini` (hoje `COM4`).
3. Compile e grave pelo terminal:

```
pio run -e teste_estagio_unico -t upload
pio device monitor            # 115200 baud; mostra o IP
```

Se o Windows bloquear o `pio.exe` (Controle de Aplicativo / Smart App Control), use o Python do
próprio PlatformIO: `~/.platformio/penv/Scripts/python.exe -m platformio run -e teste_estagio_unico -t upload`.

**OTA:** `pio run -e teste_estagio_unico`, abrir `http://<ip>/update` e enviar
`.pio/build/teste_estagio_unico/firmware.bin`. O IP aparece no Serial e no rodapé do display. O
rodapé da página mostra a data de compilação do firmware gravado.

| Environment | Arquivo | Função |
|---|---|---|
| `teste_estagio_unico` | `src/teste_estagio_unico.cpp` | Firmware do secador |
| `teste_resistencias` | `src/Secador_Novo2026.cpp` | Liga cada resistência por botão |
| `teste_sensores` | `src/teste_sensores.cpp` | Varre o multiplexador e mostra as leituras |
| `teste_ventoinhas` | `src/teste_ventoinhas.cpp` | Liga cada ventoinha por botão |

## Hardware

Placa "Secador de Ar V1.1", ESP32-S3 (`esp32-s3-devkitc-1`).

| Função | Pino / endereço |
|---|---|
| Resistências metade de baixo / metade de cima (4 cada) | GPIO14 / GPIO13 |
| Ventoinha 1 / saída 4 (teste, futura válvula) | GPIO12 / GPIO11 |
| LED amarelo (ciclo / manual) / LED vermelho (alarme) | GPIO15 / GPIO16 |
| Botão TELA / botão TESTE (fecham para o GND, pull-up interno) | GPIO4 / GPIO5 |
| Botões BT3–BT4 (pads na placa, sem função) | GPIO6–7 |
| LM35 (analógico) | GPIO3 |
| I2C SDA / SCL | GPIO40 / GPIO41 |
| RS-485 RX2 / TX2 | GPIO38 / GPIO37 |
| TCA9548A / SHT40 / BMP180 / LCD 20x4 | 0x70 / 0x44 / 0x77 / 0x27 |

| Sensor (de baixo pra cima) | Canal do mux | Papel no controle |
|---|---|---|
| Base (SHT40) | 0 | Por onde sai o vapor: decide o fim do ciclo |
| Meio inferior (SHT40) | 1 | Liga o ciclo; dosa a potência da metade de baixo |
| Meio superior (SHT40) | 2 | Liga o ciclo |
| Topo (SHT40) | 4 | Dosa a potência da metade de cima (não liga o ciclo: recebe o ar de fora direto) |
| Tubo do transformador (BMP180) | 6 | Pressão no tubo que vai para o transformador: trava a regeneração quando ele puxa ar |

**Caminho do ar na regeneração:** a ventoinha, embaixo, joga o ar para os lados; ele sobe pelo vão
entre o tubo maior e o tubo da sílica, entra por cima da sílica, desce por ela e o vapor sai por
baixo.

**Fonte:** a fonte de 5 V da placa V1.1 está no limite. Com o WiFi do ESP como cliente (este
firmware) funciona; com o ESP criando a própria rede (rádio sempre ligado) o display pisca e o ESP
reinicia. A próxima placa precisa de 5 V e 1–2 A, regulador de 3,3 V de 800 mA ou mais e
capacitores junto do módulo.

## Lógica de controle

**Automático** (um ciclo só, as duas metades sempre juntas)
- **Liga** quando um dos **2 sensores do meio** passa do limite de ligar (padrão 50%). O topo fica
  fora: o ar de fora entra direto nele, e ele marca mais umidade que a sílica.
- **Desliga** quando a **base** fica abaixo do limite de desligar (padrão 8%) e nenhum sensor do meio
  está acima do limite de ligar: ciclo concluído, contado na NVS. Depois a ventoinha segue **6 min**
  para tirar o vapor que sobrou.
- **Tempo máximo de 4 h:** se a base não secar, o ciclo é encerrado sem contar, o LED vermelho pisca
  e o ciclo só volta a ligar depois que nenhum sensor do meio estiver acima do limite de ligar.
- O ciclo em andamento fica marcado na NVS: depois de queda de energia ou watchdog ele é retomado.
- Nenhuma partida até todos os sensores terem sido lidos uma vez (~12 s após o boot).
- **Trava pela pressão do tubo:** com o transformador puxando ar, o sensor do tubo sem leitura ou a
  referência de pressão ainda se formando, resistências e ventoinha ficam desligadas e nenhum ciclo
  começa. Um ciclo em andamento fica pendente e é retomado ao liberar (ver
  [Pressão do tubo](#pressão-do-tubo-do-transformador)).
- **Tendência da pressão:** com o transformador esfriando, nenhum ciclo começa, e um ciclo em
  andamento é pausado antes de ele puxar ar. A trava acima continua como última proteção (ver
  [Tendência da pressão do tubo](#tendência-da-pressão-do-tubo)).

**Calor:** cada metade tem um controle de potência PI com previsão, num PWM lento de janela de
20 s, para segurar o seu sensor (meio inferior / topo) no alvo (padrão 85 °C, ajustável de 30 a
100 °C). Máximo de 60%. **Emergência a 105 °C em qualquer um dos 4 sensores** corta as duas metades
até tudo cair abaixo do alvo.

**Manual:** cada metade e as ventoinhas pelos botões da página. Resistências a 100%, com corte na
temperatura máxima do manual (padrão 50 °C). Entrar no manual apaga o ciclo pendente; voltar ao
automático desliga tudo. **A trava pela pressão do tubo não atua no manual**: quem está no manual
comanda as saídas (a página só mostra o desvio do tubo).

**Segurança:** watchdog de 30 s; saídas desligadas no boot; sensor sem leitura nunca liga nada;
leitura do SHT40 com CRC errado é descartada; 30 min sem WiFi desligam tudo e pausam o controle
(o ESP tenta reconectar a cada 30 s). Respostas grandes da página (página, histórico, CSV) só são
enviadas se o aparelho estiver recebendo: um celular ou PC que para de responder não trava mais o
loop (antes isso fazia o watchdog reiniciar o ESP umas 4–5 h depois de ligar).

**Display 20x4:** 3 telas, trocadas pelo botão **TELA** (GPIO4). Sem mexer por 60 s, volta sozinho
para a primeira. Ao trocar, a primeira linha mostra por 1,5 s o nome e o número da tela.

1. **Situação:** estado (repouso / regenerando / ventilando / manual / travado) com o tempo,
   temperatura e potência de cada metade, umidade contra os limites e o último ciclo. Quando a
   pressão do tubo segura uma regeneração, mostra `TRAVADO   tubo puxa` (ou `sem sensor`) ou
   `AGUARDANDO  ref.tubo`, o desvio do tubo e o motivo (ciclo pendente, ventilação parada ou sílica
   pedindo secagem). Esperando pela tendência, mostra `AGUARDANDO` com o motivo (`esfriando`,
   `tendencia` ou `pausa`) e o tempo de espera. O rodapé alterna o IP e os ciclos feitos e, com
   alarme, mostra só os alarmes.
2. **Sensores:** a coluna de cima para baixo, com temperatura, umidade relativa e umidade absoluta
   (g/m³) de cada sensor.
3. **Sistema:** ciclos feitos e duração do último, pressão do tubo do transformador (desvio e estado,
   alternando com a tendência em Pa/h, ou o tempo formando a referência), IP (ou o alerta de WiFi), tempo ligado e temperatura da placa.

Com alarme ativo, entra uma **tela de alarmes** logo depois da primeira (3 por vez).

**LEDs:**

| LED | Fixo | Piscando (1 Hz) |
|---|---|---|
| Amarelo | Ciclo em andamento (aquecendo ou na ventilação depois) | Fora do automático: manual ou autoteste |
| Vermelho | **Falha:** emergência, sensor sem leitura (inclusive o do tubo), placa acima de 70 °C, resistência reprovada no autoteste | **Alerta:** ciclo esgotado, sem WiFi, reinício por watchdog/panic ou queda de tensão, transformador puxando ar segurando uma regeneração, trava do tubo liberada pela segurança de 12 h |

Os dois apagados = em espera. Os alertas de reinício e de trava de 12 h ficam até alguém passar pela
tela de alarmes com o botão TELA. Ao ligar, cada LED acende 2 s, com o nome no display.

**Autoteste** (segurar o botão **TESTE**, GPIO5, por 3 s; um toque cancela):

1. LEDs: amarelo e depois vermelho.
2. Sensores: os 4 SHT40 precisam ter leitura.
3. Ventoinha: liga 8 s (conferir se gira).
4. Metade de baixo e 5. metade de cima: liga a metade com a ventoinha e espera o sensor de controle
   dela subir 3 °C, em até 5 min. Se não subir: resistência, TRIAC ou fio.

Enquanto roda, o automático fica parado (um ciclo em andamento continua depois) e a página não mexe
nas saídas. O resultado fica no display por 2 min ou até tocar TELA. Um botão já apertado ao ligar é
ignorado até ser solto, para nunca disparar o autoteste sozinho.

O autoteste para antes do fim se: você der um toque no TESTE (cancela), algum sensor passar de
105 °C, o transformador começar a puxar ar (ver abaixo), faltar WiFi por 30 min (só no hotspot) ou
o ESP reiniciar (não recomeça sozinho).

**Autoteste e pressão do tubo:** com o transformador puxando ar (trava do tubo ativa), o autoteste
**não começa**: o display mostra `AUTOTESTE BLOQUEADO` com o desvio do tubo. Se a puxada começar no
meio, ele **para** (`AUTOTESTE PARADO`), e a etapa em andamento não conta, nem como falha. Aquecer ou
ventilar nessa hora mandaria vapor para o transformador. Com a referência de pressão ainda se
formando (primeira hora) ou o sensor do tubo sem leitura, o autoteste funciona normal, para dar para
testar na instalação.

**Metade reprovada** vira falha (vermelho fixo) e só sai quando **essa metade** passar num
autoteste. Teste cancelado, interrompido ou sem leitura do sensor não muda o resultado anterior. A
falha fica salva na NVS: depois de queda de energia ou watchdog ela volta, e é preciso refazer o
teste. Ela só avisa, não bloqueia o automático. Como as 4 resistências de uma metade ligam juntas, o
teste não identifica qual queimou, e uma só queimada pode passar (a metade ainda aquece, mais
devagar).

### Pressão do tubo do transformador

**Para que serve.** Quando o transformador esfria, o óleo contrai e ele **puxa** ar pelo secador. Se
isso acontecer durante a regeneração, o vapor quente que sai da sílica iria para dentro do
transformador. Por isso o secador **trava** (resistências e ventoinha desligadas) enquanto o
transformador puxa; expelindo ou parado, ele pode regenerar.

**O que a trava faz (só no automático).**

| Situação | Resistências e ventoinha | Ciclo |
|---|---|---|
| Transformador puxando ar | Desligadas na hora (inclusive na ventilação depois do ciclo) | Em andamento fica **pendente**: o tempo dele não corre (não conta nas 4 h) e ele é retomado quando liberar. Nenhum ciclo novo começa |
| Referência ainda se formando (primeira hora) | Desligadas | Nenhum ciclo começa; um pendente espera a referência ficar pronta |
| Sensor do tubo sem leitura | Desligadas | Igual: sem saber se o transformador puxa, não regenera. FALHA no display (vermelho fixo) |
| Manual | Não atua | — |

A ventilação de 6 min depois do ciclo continua contando o tempo enquanto está travada: se a trava
durar mais que isso, ela simplesmente acaba sem ventilar.

Repouso com a sílica seca não é afetado: a trava só aparece no display e no LED quando ela está
**segurando** uma regeneração (ciclo pendente, ventilação parada ou meio acima do limite de ligar).
Assim o transformador puxando de noite, com nada para secar, não acende alarme.

**O sensor.** O BMP180 (canal 6 do mux) fica numa caixinha vedada sobre um furo pequeno no tubo que
vai para o transformador, acima da válvula. A válvula só abre com uma diferença de pressão: quando o
transformador puxa, a pressão no tubo cai abaixo da do ambiente até a válvula abrir. A caixinha
precisa ser bem vedada (saída dos fios com silicone), senão o sensor mede o ar da caixa.

**Referência: a média da última hora.** Não há sensor no ambiente para comparar, então a referência
é a própria pressão do tubo:

1. O sensor é lido a cada ~12 s (~24 s enquanto aquece, porque os sensores de controle têm
   prioridade).
2. A cada minuto, a média das leituras daquele minuto entra numa lista com os últimos 60 minutos
   (o minuto mais antigo sai).
3. A **referência** é a média dessa lista. Ela fica **pronta** depois de 60 minutos de leitura.

A janela de 1 h acompanha a mudança da pressão do tempo, que leva horas, mas não acompanha a puxada,
que acontece em minutos. Uma janela menor (ex.: 20 min) formaria mais rápido, mas "seguiria" uma
queda lenta e deixaria de travar.

**Desvio** = pressão agora − referência. Negativo = abaixo do normal (puxando).

**Quando trava.**

- **Trava:** desvio abaixo de **−500 Pa** em **2 leituras seguidas**. Uma leitura errada isolada não
  trava: o contador zera na leitura seguinte.
- **Referência congelada:** enquanto travado, a referência não muda, e leituras abaixo do limite
  nunca entram na média. Assim ela não "aprende" a pressão da puxada.
- **Libera:** quando o desvio fica acima de **−250 Pa** (metade do limite) por **3 min seguidos**.
  São 3 min **medindo dentro do permitido** (~15 leituras), não só 3 min de relógio: qualquer leitura
  de −250 ou menos zera a contagem. Liberar na metade do limite, e não no próprio limite, evita
  trava/solta com a pressão oscilando perto dos −500.

Exemplo: referência 91.580 Pa; o transformador começa a puxar e a pressão cai para 91.000
(desvio −580). Duas leituras depois, trava. A pressão fica em 91.000 por 2 h: continua travado,
com a referência parada em 91.580. Quando o transformador para e a pressão volta para 91.500
(desvio −80), depois de 3 min libera e o ciclo pendente é retomado.

**Depois de um reinício** (queda de energia, watchdog, atualização pelo `/update`). A referência é
gravada na NVS (`presRef`) a cada 10 min, só quando está pronta e não está travada. Ela só existe
depois da primeira hora de funcionamento. Ao religar, a primeira leitura é comparada com a salva:

| Primeira leitura × salva | O que faz | Por quê |
|---|---|---|
| Diferença menor que 200 Pa | Usa a salva: a referência já vale na hora | Queda rápida de energia ou atualização: nada mudou |
| **500 Pa ou mais abaixo** | **Trava na hora**, com a salva congelada como referência | O transformador está puxando. Formar uma referência nova agora aprenderia a pressão da puxada e, 1 h depois, liberaria com ele ainda puxando |
| Qualquer outra (acima, ou só um pouco abaixo) | Descarta a salva e forma uma nova (1 h) | Não dá para saber se foi o tempo que mudou ou o transformador; acima não é perigoso |

Formando referência nova, a regeneração espera 1 h (ver a tabela da trava). Sem referência salva
(primeira instalação), ele forma uma nova; como a sílica vem seca, não há o que regenerar nessa
primeira hora. Montar na bancada e levar para o campo funciona sozinho: a pressão cai ~12 Pa por metro de altitude, então com mais de uns 15–20 m de
diferença a salva da bancada é descartada e ele forma outra no campo.

**Segurança: no máximo 12 h travado.** Não é outra trava: é uma saída para a mesma trava não ficar
presa. O normal é ela soltar sozinha pela pressão (regra dos 3 min). O relógio de 12 h começa quando
a trava ativa (se soltar e travar de novo, recomeça; depois de um reinício que já trava, conta de
quando religou). Se ficar travado por mais de **12 h** (o transformador não costuma puxar tanto tempo seguido; o mais provável é a pressão do tempo ter mudado durante uma falta
de energia longa), ele libera, **apaga a referência salva** e forma uma nova (1 h, sem regenerar).
Fica o alerta `ALERTA trava 12h` (vermelho piscando) até passar pela tela de alarmes, e um evento na
página.

**Limitações (um sensor só).**

- **Queda lenta:** se a pressão cair devagar, a referência acompanha uma parte. No teste da lógica,
  uma queda de 600 Pa em 20 min chegou a −490 e não travou. Quedas em poucos minutos travam. O
  gráfico do desvio mostra como é a queda real.
- **O limite precisa ficar abaixo da pressão de abertura da válvula:** puxando, o tubo fica perto
  dessa pressão e não muito abaixo. Se a válvula abre a ~500 Pa, um limite de −500 travaria "às
  vezes"; algo como 60–70% dela é mais seguro.
- **Ventoinha:** se ligar/desligar a ventoinha mexer na pressão do tubo, isso aparece no gráfico e a
  lógica vai precisar ignorar esses momentos.
- **Valores ainda não medidos em campo:** 500 Pa, 2 leituras e 3 min são valores iniciais. Conferir
  com o gráfico do desvio e ajustar (ver [Parâmetros](#parâmetros-teste_estagio_unicocpp)).

### Tendência da pressão do tubo

**Objetivo.** A trava atua quando o transformador já está puxando ar. A tendência (primeira
derivada da pressão do tubo) identifica se ele está **aquecendo ou esfriando**, para o automático
não começar e parar **antes** de a válvula abrir para dentro. A trava de −500 Pa
continua por baixo, como última proteção. Só atua no automático.

**Princípio.** Com a válvula fechada, o tubo e o espaço de gás do transformador formam um volume
fechado, e a pressão acompanha o volume do óleo:

| Pressão do tubo | Transformador |
|---|---|
| Subindo | Aquecendo (vai expelir) |
| Parada em cima, depois de subir | Expelindo ou perto disso |
| Descendo | Esfriando (vai puxar) |
| Parada embaixo, abaixo do limite da trava | Puxando |

A tendência e o nível são usados juntos, porque com a válvula aberta a pressão para no limite e a
derivada fica perto de zero mesmo com ar passando.

**Cálculo.**

1. A cada minuto, a média das leituras daquele minuto entra numa janela com os últimos **15
   minutos**. Todas as leituras entram, inclusive com a trava ativa (a referência congela, a
   tendência não).
2. A **inclinação** é a reta de mínimos quadrados pelos 15 pontos, usando o instante real de cada
   média, convertida para **Pa/h**. Usar todos os pontos, e não só o primeiro e o último, reduz o
   efeito do ruído do sensor.
3. Fica disponível 15 min depois de ligar ou de o sensor voltar a ler.

**Estados calculados** (vale o primeiro da lista que se aplicar):

| Estado | Condição |
|---|---|
| Puxando | Trava da pressão ativa |
| Calculando | Menos de 15 min de leitura |
| Esfriando | Inclinação ≤ −150 Pa/h por 5 min seguidos |
| Aquecendo | Inclinação ≥ +150 Pa/h por 5 min seguidos |
| Expelindo | Depois de "aquecendo", parou de subir tendo subido 300 Pa ou mais. Sai ao confirmar outro estado ou ao perder metade da subida |
| Estável | Nenhum dos anteriores |

"Esfriando" e "aquecendo" só terminam quando a inclinação volta para menos da metade do limite
(75 Pa/h), para não alternar com a pressão oscilando perto dos 150.

**Limite de 150 Pa/h.** Separa a variação do tempo atmosférico da variação causada pelo
transformador. Dias normais variam cerca de 10–50 Pa/h e frentes frias 100–300 Pa/h. A velocidade do
transformador ainda não foi medida. O limite precisa ficar acima da maior variação atmosférica do
local e abaixo da variação típica do transformador.

**Antecipação.** Quando a trava dispara pela puxada, o firmware verifica se o estado passou por
"esfriando" nas 6 h anteriores. Se passou, registra quantos minutos antes o aviso veio; se não,
conta uma trava sem aviso. Esse número mostra quanto a tendência antecipa a puxada:

- poucos minutos ou travas sem aviso: o ganho é pequeno, e quem protege é a trava;
- dezenas de minutos ou mais: a pausa pela tendência acontece bem antes da puxada.

**Registro.** Inclinação a cada 2 min no histórico (24 h, RAM) e no CSV ("Tendência do tubo", Pa/h);
estado, inclinação e antecipação em `/dados`; mudanças de estado e antecipação no Serial; estado e
inclinação na tela 3 do display.

**Avaliação recomendada.**

1. **Bancada (sem transformador):** a inclinação mostra o ruído do sensor e o tempo atmosférico. O
   estado deve ficar quase sempre em "estável". A maior inclinação observada, principalmente com
   chuva ou frente fria, define o piso do limite.
2. **Bancada com regeneração:** verificar se ventoinha e resistências alteram a pressão do tubo.
3. **Transformador:** comparar o perfil diário (subida, platô, descida, puxada) com as inclinações
   e conferir a antecipação registrada.

**Uso no controle (automático).** Com a sílica pedindo secagem (ou um ciclo pendente):

| Estado | Começar ou retomar o ciclo | Durante o ciclo |
|---|---|---|
| Aquecendo / Expelindo / Estável | Na hora | Continua |
| Esfriando | Espera | **Pausa**: resistências desligam, a ventoinha segue 6 min tirando o vapor e o ciclo fica pendente |
| Calculando | Espera (15 min depois de ligar) | — |
| Puxando | Trava de −500 Pa (resistências e ventoinha desligadas) | Trava |

- **Prazo máximo de espera: 6 h.** Se o transformador continuar esfriando, o ciclo começa assim
  mesmo, para a sílica não saturar esperando. Esse ciclo não pausa por "esfriando"; só a trava o
  interrompe.
- **Retomar depois de uma pausa:** aquecendo ou expelindo retoma na hora; estável só depois de
  **15 min seguidos** fora de "esfriando", para o ciclo não pausar e retomar várias vezes com a
  queda oscilando perto do limite. O tempo de pausa não conta nas 4 h.
- O perigo é só o transformador puxar ar, por isso o estável não espera uma hora "melhor":
  esperar só atrasaria a regeneração.
- Esperar pela tendência não é alarme: o display mostra `AGUARDANDO` com o motivo e o tempo de
  espera, e o LED amarelo fica apagado.
- `USAR_TENDENCIA_NO_CONTROLE` em `false` desliga o uso no controle; a tendência continua sendo
  calculada e registrada.

**Valores iniciais.** Limite, tempo para retomar e prazo ainda não foram medidos em campo. Com
limite baixo demais, variações do tempo atmosférico atrasam a regeneração (sem risco, porque a trava
continua); com limite alto demais, a tendência deixa de antecipar e quem protege é a trava.

### Parâmetros (`teste_estagio_unico.cpp`)

| Constante | Valor | Descrição |
|---|---|---|
| `INTERVALO_LEITURA_MS` | 2000 | Lê um sensor e roda o controle |
| `PADRAO_LIMITE_LIGAR_UMIDADE` | 50 | % num sensor do meio para ligar |
| `PADRAO_LIMITE_DESLIGAR_UMIDADE` | 8 | % na base para desligar |
| `PADRAO_TEMPERATURA_MAXIMA_MANUAL` | 50 | Corte do manual (°C) |
| `PADRAO_TEMPERATURA_ALVO` | 85 | Alvo do controle de potência (°C) |
| `TEMPERATURA_EMERGENCIA` | 105 | Corte de emergência, qualquer sensor (°C) |
| `BANDA_PROPORCIONAL_C` / `TEMPO_INTEGRAL_S` | 10 / 900 | Controle PI |
| `TEMPO_PREVISAO_S` | 240 | Horizonte da previsão de temperatura (s) |
| `JANELA_POTENCIA_MS` / `POTENCIA_MAXIMA` | 20000 / 0,6 | PWM lento |
| `TEMPO_MAXIMO_CICLO_S` | 4 h | Encerra o ciclo se a base não secar |
| `TEMPO_POS_VENTILACAO_MS` | 6 min | Ventoinha depois do ciclo |
| `HIST_TAMANHO` × `HIST_INTERVALO_MS` | 720 × 2 min | Histórico de 24 h (RAM) |
| `ESPERA_ENVIO_MS` | 2000 | Espera máxima por um aparelho lento antes de abandonar a resposta |
| `TEMPERATURA_PLACA_ALERTA` | 70 | Falha "placa quente" (LM35, °C) |
| `AUTOTESTE_SUBIDA_C` / `AUTOTESTE_TEMPO_RESISTENCIA_MS` | 3 / 5 min | Subida mínima de cada metade no autoteste |
| `TEMPO_VOLTAR_TELA_MS` | 60 s | Display volta sozinho para a tela 1 |
| `MINUTOS_REFERENCIA_PRESSAO` | 60 | Janela da referência de pressão do tubo (min) |
| `LIMITE_TRAVA_PRESSAO_PA` | 500 | Desvio (Pa, para baixo) que trava a regeneração; libera acima da metade (−250) |
| `LEITURAS_PARA_TRAVAR` / `TEMPO_LIBERAR_TRAVA_MS` | 2 / 3 min | Leituras seguidas para travar / tempo normal para liberar |
| `TOLERANCIA_REFERENCIA_SALVA_PA` | 200 | Ao religar, diferença máxima para reaproveitar a referência salva |
| `INTERVALO_SALVAR_REFERENCIA_MS` | 10 min | Gravação da referência na NVS |
| `TEMPO_MAXIMO_TRAVA_MS` | 12 h | Segurança: trava mais longa libera e forma referência nova |
| `JANELA_TENDENCIA_MIN` | 15 | Minutos usados no cálculo da inclinação da pressão |
| `LIMITE_INCLINACAO_PA_H` | 150 | Inclinação (Pa/h) para "esfriando" / "aquecendo"; sai abaixo da metade |
| `MINUTOS_CONFIRMAR_TENDENCIA` | 5 | Minutos seguidos acima do limite para confirmar o estado |
| `NIVEL_EXPELINDO_PA` | 300 | Subida mínima (Pa) para "expelindo" |
| `JANELA_ANTECIPACAO_MS` | 6 h | Tempo máximo entre "esfriando" e a trava para contar como aviso |
| `USAR_TENDENCIA_NO_CONTROLE` | true | A tendência decide a hora de regenerar (`false` = só medição) |
| `TEMPO_RETOMAR_APOS_PAUSA_MS` | 15 min | Depois de uma pausa por esfriamento, tempo estável antes de retomar |
| `PRAZO_MAXIMO_ESPERA_MS` | 6 h | Depois disso começa em qualquer estado (só a trava segura) |
| `WIFI_TIMEOUT_SEGURANCA_MS` | 30 min | Desliga tudo sem WiFi |
| `POTENCIA_WIFI` | 19,5 dBm | Potência de transmissão (máximo) |

Os `PADRAO_*` só valem enquanto o valor não foi salvo pela página.

### NVS (namespace `secador`)

| Chave | Tipo | Conteúdo |
|---|---|---|
| `limLigar`, `limDesl`, `tempMax`, `tempAlvo` | float | Limites e alvo |
| `cicloUnico`, `tempoCicUni` | bool, uint | Ciclo em andamento e o tempo dele (s) |
| `ciclos` | uint | Ciclos concluídos |
| `durUltCic`, `esgUltCic`, `minDesdeCic` | uint, bool, uint | Último ciclo: duração (s), se esgotou o tempo, minutos desde que terminou |
| `falhaResBx`, `falhaResCi` | bool | Metade de baixo / de cima reprovada no autoteste |
| `presRef` | float | Referência de pressão do tubo (Pa) |

## Página web e rotas HTTP

A página mostra o desenho da coluna (nível da sílica pela umidade mais alta, ventoinha, resistências
de cada metade e, se quiser, o caminho do ar), o cartão de regeneração, a tendência dos 4 sensores,
os cartões de cada sensor, alarmes e eventos. Ela calcula a umidade absoluta ("água no ar", g/m³)
pela fórmula de Magnus. Eventos e faixas de aquecimento são montados no navegador, a partir do que a
página viu desde que abriu.

| Rota | Função |
|---|---|
| `GET /` | Página (`include/pagina_web.h`) |
| `GET /dados` | Estado atual em JSON, lido a cada 2 s: `sensores`, `ciclo` (aquecendo, tempo, pendente, esgotado, ventilação, último ciclo), `metades` (ligada, potência, emergência), `tubo` (pressão, referência, desvio, travado, se bloqueia a regeneração, tendência, estado, antecipação), limites, rede, motivo e etapa do último reinício |
| `GET /historico` | Séries dos gráficos (a cada 30 s), o desvio (`desvioTubo`) e a tendência (`inclinacaoTubo`) do tubo |
| `GET /historico.csv` | Histórico em CSV (inclui as linhas "Desvio do tubo" e "Tendência do tubo") |
| `GET /modo?manual=0\|1` | Automático / manual |
| `GET /saida-manual?id=N&estado=0\|1` | 0 = metade de baixo, 1 = metade de cima, 2 = Ventoinha 1, 3 = Ventoinha 2. Só no manual, exceto a Ventoinha 2 |
| `GET /limites?ligar=&desligar=&temp=` | Grava limites (só no manual) |
| `GET /alvo?temp=` | Grava o alvo, 30–100 °C |
| `GET/POST /update` | OTA |

Se o watchdog disparar, o ESP guarda **em que etapa travou** (página, histórico, sensores,
controle, display...). Ela aparece como alerta no display (`ALERTA WDT ...`), no Serial e em
`/dados` (`etapaReinicio`). Sem WiFi, o rodapé do display mostra `ALERTA sem WiFi NN` com o código
do motivo (`wifi_err_reason_t`: 201 = rede não encontrada, 202–204 = autenticação recusada).

## Estrutura do repositório

```
src/                 firmware e testes (um environment por arquivo)
include/             pagina_web.h, credenciais.h (fora do Git), credenciais_exemplo.h
lib/                 BMP180, LiquidCrystal_I2C, AHT20
modulos_futuros/     código WiFi antigo para reaproveitar (não compilado)
backup_arquivos/     versões antigas (não compilado)
```

Os firmwares de **dois estágios** (`teste_wifi_servidor.cpp`, WiFi, e `teste_modbus.cpp`, escravo
Modbus RTU) foram retirados. Eles continuam no histórico do Git (commit `a722f6c` e anteriores).

## Problemas conhecidos

| Sintoma | Causa / solução |
|---|---|
| ESP não conecta no WiFi | O display e o Serial mostram o código do motivo; o Serial lista as redes visíveis. A rede precisa ser 2,4 GHz e WPA2 |
| Display piscando, ESP reiniciando por "brownout" | Fonte de 5 V fraca. Trocar a fonte, ou USB ajudando a alimentar |
| `pio.exe` bloqueado pelo Windows | Usar `python -m platformio` (ver "Como rodar") |
| `read in flex scanner failed` ao compilar | Conflito do OneDrive em `.pio`; rodar `pio run -e <env> -t clean` e excluir `.pio` da sincronização |

## Pendências

- Pinos definitivos dos botões (hoje TELA e TESTE estão nos pads de GPIO4 e GPIO5).
- Versão com a rede própria do secador, depois da fonte nova.
- Relés de contato seco (falha fail-safe, regenerando, saturação) e Modbus RTU para o SCADA.
- Pressão do tubo: medir a puxada real e ajustar `LIMITE_TRAVA_PRESSAO_PA` e os tempos da trava.
- Tendência da pressão: medir na bancada e no transformador e ajustar `LIMITE_INCLINACAO_PA_H`,
  `TEMPO_RETOMAR_APOS_PAUSA_MS` e `PRAZO_MAXIMO_ESPERA_MS`; deixar os limites ajustáveis pela página.
- Detecção de resistência queimada e regeneração de reserva por tempo.
- Número real de ciclos da sílica (hoje 5000, valor de exemplo).
