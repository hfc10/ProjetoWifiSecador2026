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
| Tubo do transformador (BMP180) | 6 | Pressão no tubo que vai para o transformador (por enquanto só medição) |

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

**Calor:** cada metade tem um controle de potência PI com previsão, num PWM lento de janela de
20 s, para segurar o seu sensor (meio inferior / topo) no alvo (padrão 85 °C, ajustável de 30 a
100 °C). Máximo de 60%. **Emergência a 105 °C em qualquer um dos 4 sensores** corta as duas metades
até tudo cair abaixo do alvo.

**Manual:** cada metade e as ventoinhas pelos botões da página. Resistências a 100%, com corte na
temperatura máxima do manual (padrão 50 °C). Entrar no manual apaga o ciclo pendente; voltar ao
automático desliga tudo.

**Segurança:** watchdog de 30 s; saídas desligadas no boot; sensor sem leitura nunca liga nada;
leitura do SHT40 com CRC errado é descartada; 30 min sem WiFi desligam tudo e pausam o controle
(o ESP tenta reconectar a cada 30 s). Respostas grandes da página (página, histórico, CSV) só são
enviadas se o aparelho estiver recebendo: um celular ou PC que para de responder não trava mais o
loop (antes isso fazia o watchdog reiniciar o ESP umas 4–5 h depois de ligar).

**Display 20x4:** 3 telas, trocadas pelo botão **TELA** (GPIO4). Sem mexer por 60 s, volta sozinho
para a primeira. Ao trocar, a primeira linha mostra por 1,5 s o nome e o número da tela.

1. **Situação:** estado (repouso / regenerando / ventilando / manual) com o tempo, temperatura e
   potência de cada metade, umidade contra os limites e o último ciclo. O rodapé alterna o IP e os
   ciclos feitos e, com alarme, mostra só os alarmes.
2. **Sensores:** a coluna de cima para baixo, com temperatura, umidade relativa e umidade absoluta
   (g/m³) de cada sensor.
3. **Sistema:** ciclos feitos e duração do último, pressão do tubo do transformador (desvio, ou o
   tempo formando a referência), IP (ou o alerta de WiFi), tempo ligado e temperatura da placa.

Com alarme ativo, entra uma **tela de alarmes** logo depois da primeira (3 por vez).

**LEDs:**

| LED | Fixo | Piscando (1 Hz) |
|---|---|---|
| Amarelo | Ciclo em andamento (aquecendo ou na ventilação depois) | Fora do automático: manual ou autoteste |
| Vermelho | **Falha:** emergência, sensor sem leitura, placa acima de 70 °C, resistência reprovada no autoteste | **Alerta:** ciclo esgotado, sem WiFi, reinício por watchdog/panic ou queda de tensão |

Os dois apagados = em espera. O alerta de reinício fica até alguém passar pela tela de alarmes com o
botão TELA. Ao ligar, cada LED acende 2 s, com o nome no display.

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
105 °C, faltar WiFi por 30 min (só no hotspot) ou o ESP reiniciar (não recomeça sozinho).

**Metade reprovada** vira falha (vermelho fixo) e só sai quando **essa metade** passar num
autoteste. Teste cancelado, interrompido ou sem leitura do sensor não muda o resultado anterior. A
falha fica salva na NVS: depois de queda de energia ou watchdog ela volta, e é preciso refazer o
teste. Ela só avisa, não bloqueia o automático. Como as 4 resistências de uma metade ligam juntas, o
teste não identifica qual queimou, e uma só queimada pode passar (a metade ainda aquece, mais
devagar).

### Pressão do tubo do transformador (etapa 1: só medição)

**Para que serve.** Quando o transformador esfria, o óleo contrai e ele **puxa** ar pelo secador. Se
isso acontecer durante a regeneração, o vapor quente que sai da sílica iria para dentro do
transformador. O objetivo é **travar** o secador (resistências e ventoinha desligadas) enquanto o
transformador puxa; expelindo ou parado, ele pode regenerar.

**Etapa 1 (atual): só mede e simula.** Nada é desligado. O firmware calcula tudo como se fosse
travar e mostra o que **travaria** e o que **liberaria**, para conferir com números reais antes de
ligar a trava de verdade (etapa 2).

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

**Quando travaria.**

- **Trava:** desvio abaixo de **−500 Pa** em **2 leituras seguidas**. Uma leitura errada isolada não
  trava: o contador zera na leitura seguinte.
- **Referência congelada:** enquanto travaria, a referência não muda, e leituras abaixo do limite
  nunca entram na média. Assim ela não "aprende" a pressão da puxada.
- **Libera:** quando o desvio fica acima de **−250 Pa** por **3 min seguidos**, para não ficar
  liga-desliga.

Exemplo: referência 91.580 Pa; o transformador começa a puxar e a pressão cai para 91.000
(desvio −580). Duas leituras depois, travaria. A pressão fica em 91.000 por 2 h: continua travaria,
com a referência parada em 91.580. Quando o transformador para e a pressão volta para 91.500
(desvio −80), depois de 3 min liberaria.

**Depois de um reinício** (queda de energia, watchdog, atualização pelo `/update`). A referência é
gravada na NVS (`presRef`) a cada 10 min, só quando está pronta e não está travaria. Ela só existe
depois da primeira hora de funcionamento. Ao religar, a primeira leitura é comparada com a salva:

| Primeira leitura × salva | O que faz | Por quê |
|---|---|---|
| Diferença menor que 200 Pa | Usa a salva: a referência já vale na hora | Queda rápida de energia ou atualização: nada mudou |
| **500 Pa ou mais abaixo** | **Travaria na hora**, com a salva congelada como referência | O transformador está puxando. Formar uma referência nova agora aprenderia a pressão da puxada e, 1 h depois, liberaria com ele ainda puxando |
| Qualquer outra (acima, ou só um pouco abaixo) | Descarta a salva e forma uma nova (1 h) | Não dá para saber se foi o tempo que mudou ou o transformador; acima não é perigoso |

Sem referência salva (primeira instalação), ele forma uma nova. Montar na bancada e levar para o
campo funciona sozinho: a pressão cai ~12 Pa por metro de altitude, então com mais de uns 15–20 m de
diferença a salva da bancada é descartada e ele forma outra no campo.

**Segurança: no máximo 12 h travado.** Se ficar travaria por mais de **12 h** (o transformador não
costuma puxar tanto tempo seguido; o mais provável é a pressão do tempo ter mudado durante uma falta
de energia longa), ele libera, **apaga a referência salva** e forma uma nova (1 h). Na página aparece
um evento de aviso.

**Onde aparece.**

- **Página:** cartão "Pressão do tubo" com o desvio (vermelho quando travaria), a referência ou
  "formando referência 12/60 min", há quanto tempo travaria, um gráfico do desvio e o mínimo e o
  máximo do histórico (até 24 h). Eventos: "transformador puxando ar — o secador TRAVARIA
  (simulação)", "normalizada — liberaria", "referência pronta" e "liberada pela segurança de 12 h".
- **Display:** tela 3 (Sistema): `Tubo -12 Pa  ok`, `Tubo -520 Pa TRAVARIA` ou `Tubo ref 12/60 min`.
- **Serial:** cada travaria / liberaria / referência aproveitada ou descartada.
- **CSV** (`/historico.csv`): linhas "Desvio do tubo" a cada 2 min.
- **/dados:** objeto `tubo` (pressão, referência, desvio, pronta, minutos, travaria, há quanto
  tempo, quantas vezes, liberações por tempo).

**Limitações (um sensor só).**

- **Queda lenta:** se a pressão cair devagar, a referência acompanha uma parte. No teste da lógica,
  uma queda de 600 Pa em 20 min chegou a −490 e não travou. Quedas em poucos minutos travam. O
  gráfico do desvio na etapa 1 mostra como é a queda real.
- **O limite precisa ficar abaixo da pressão de abertura da válvula:** puxando, o tubo fica perto
  dessa pressão e não muito abaixo. Se a válvula abre a ~500 Pa, um limite de −500 travaria "às
  vezes"; algo como 60–70% dela é mais seguro.
- **Ventoinha:** se ligar/desligar a ventoinha mexer na pressão do tubo, isso aparece no gráfico e a
  lógica vai precisar ignorar esses momentos.

**Etapa 2 (a fazer).** Travar de verdade: resistências e ventoinha desligadas, ciclo fica pendente
(o tempo travado não conta nas 4 h), nenhum ciclo começa travado nem com a referência ainda se
formando, sensor do tubo sem leitura trava com FALHA (vermelho fixo), aviso no display e na página e
LED vermelho piscando. Limite ajustável pela página.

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
| `LIMITE_TRAVA_PRESSAO_PA` | 500 | Desvio que travaria o secador (Pa, por enquanto só simulação); libera acima da metade |
| `LEITURAS_PARA_TRAVAR` / `TEMPO_LIBERAR_TRAVA_MS` | 2 / 3 min | Leituras seguidas para travar / tempo normal para liberar |
| `TOLERANCIA_REFERENCIA_SALVA_PA` | 200 | Ao religar, diferença máxima para reaproveitar a referência salva |
| `INTERVALO_SALVAR_REFERENCIA_MS` | 10 min | Gravação da referência na NVS |
| `TEMPO_MAXIMO_TRAVA_MS` | 12 h | Segurança: trava mais longa libera e forma referência nova |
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
| `GET /dados` | Estado atual em JSON, lido a cada 2 s: `sensores`, `ciclo` (aquecendo, tempo, pendente, esgotado, ventilação, último ciclo), `metades` (ligada, potência, emergência), `tubo` (pressão, referência, desvio, travaria), limites, rede, motivo e etapa do último reinício |
| `GET /historico` | Séries dos gráficos (a cada 30 s) e o desvio do tubo (`desvioTubo`) |
| `GET /historico.csv` | Histórico em CSV (inclui as linhas "Desvio do tubo") |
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
- Pressão do tubo, etapa 2: travar de verdade (resistências e ventoinha desligadas, ciclo pendente)
  quando o transformador puxar, com o limite escolhido a partir das medições.
- Detecção de resistência queimada e regeneração de reserva por tempo.
- Número real de ciclos da sílica (hoje 5000, valor de exemplo).
