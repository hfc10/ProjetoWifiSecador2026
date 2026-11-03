# Secador de Ar Regenerativo — Firmware ESP32-S3

Firmware do secador de ar de sílica-gel para o respiro de transformadores de potência. O ESP32-S3
lê sensores de umidade e temperatura, decide quando regenerar cada um dos dois estágios de sílica e
aciona resistências e ventoinhas por TRIAC.

> **Explicação detalhada da lógica e do código:** [Explicacao_Codigo_Secador.pdf](Explicacao_Codigo_Secador.pdf)
> (para quem está começando no projeto).

## Firmwares

| Firmware | Arquivo | Uso |
|---|---|---|
| WiFi | `src/teste_wifi_servidor.cpp` | Bancada e teste de campo: página web, gráficos, modo manual, OTA. Controle de potência |
| Modbus RTU | `src/teste_modbus.cpp` | Produto final: escravo Modbus via RS-485, operado pelo painel [Software_modbus](https://github.com/hfc10/Software_modbus). Controle liga/desliga |

O controle roda no ESP; a página e o painel só leem e comandam.

## Como rodar

**Requisitos:** VS Code + extensão PlatformIO. As bibliotecas são baixadas automaticamente ou estão em `lib/`.

1. Copie `include/credenciais_exemplo.h` para `include/credenciais.h` e preencha a rede WiFi
   (o arquivo é ignorado pelo Git).
2. Ajuste `upload_port` no `platformio.ini` (hoje `COM4`).
3. Compile e grave pelo terminal, escolhendo o environment:

```
pio run -e teste_wifi_servidor -t upload
pio run -e teste_modbus -t upload
pio device monitor            # 115200 baud; mostra o IP no firmware WiFi
```

Use o terminal em vez do botão Upload do VS Code: com vários environments, o botão pode gravar o
firmware errado.

| Environment | Arquivo | Função |
|---|---|---|
| `teste_wifi_servidor` | `src/teste_wifi_servidor.cpp` | Firmware WiFi completo |
| `teste_modbus` | `src/teste_modbus.cpp` | Firmware Modbus completo |
| `teste_resistencias` | `src/Secador_Novo2026.cpp` | Liga cada resistência por botão |
| `teste_sensores` | `src/teste_sensores.cpp` | Varre o multiplexador e mostra as leituras |
| `teste_ventoinhas` | `src/teste_ventoinhas.cpp` | Liga cada ventoinha por botão |

**OTA (firmware WiFi):** `pio run -e teste_wifi_servidor`, abrir `http://<ip>/update` e enviar
`.pio/build/teste_wifi_servidor/firmware.bin`. O rodapé da página mostra a data de compilação do
firmware gravado.

## Hardware

Placa "Secador de Ar V1.1", ESP32-S3 (`esp32-s3-devkitc-1`).

| Função | Pino / endereço |
|---|---|
| Resistência Estágio 1 / Estágio 2 | GPIO14 / GPIO13 |
| Ventoinha 1 / Ventoinha 2 (teste) | GPIO12 / GPIO11 |
| LEDs | GPIO15, GPIO16 |
| LM35 (analógico) | GPIO3 |
| I2C SDA / SCL | GPIO40 / GPIO41 |
| RS-485 RX2 / TX2 | GPIO38 / GPIO37 |
| TCA9548A / SHT40 / BMP180 / LCD 20x4 | 0x70 / 0x44 / 0x77 / 0x27 |

| Sensor | Canal do mux |
|---|---|
| Estágio 1 Topo (SHT40) | 1 |
| Estágio 1 Base (SHT40) | 0 |
| Estágio 2 Topo (SHT40) | 4 |
| Estágio 2 Base (SHT40) | 2 |
| Ambiente (BMP180) | 6 |

Alimente a placa pela fonte: só pelo USB ela pode reiniciar ao ligar o WiFi.

## Lógica de controle

**Automático**
- Um estágio regenera por vez. Liga com a umidade do **topo** acima do limite de ligar (padrão 50%)
  e desliga com a umidade da **base** abaixo do limite de desligar (padrão 8%): ciclo concluído,
  contado na NVS.
- Tempo máximo de ciclo (WiFi): 6 h. Se a base não secar, o ciclo é encerrado sem contar como
  concluído, aparece um aviso na página e o estágio só volta a ligar depois que o topo secar. O tempo
  é salvo na NVS a cada 10 min e não zera com queda de energia.
- Estágio 1 tem prioridade sobre o 2.
- Ciclo em andamento fica marcado na NVS; após reboot, é retomado antes de qualquer ciclo novo.
- Nenhuma partida até todos os sensores terem sido lidos uma vez (~12 s após o boot).
- Ventoinha 1 ligada enquanto algum estágio aquece ou tem ciclo pendente.

**Calor**
- WiFi: controle de potência PI com previsão. PWM lento em janela de 20 s, alvo no topo (padrão
  85 °C, ajustável de 30 a 100 °C), máximo 60%, corte de emergência a 105 °C travado até cair
  abaixo do alvo.
- Modbus: liga/desliga, corta a 81 °C e religa a 74 °C.

**Manual:** saídas comandadas pela página ou pelo painel; resistências a 100% com corte na
temperatura máxima do manual (padrão 50 °C). Nada é gravado na NVS. Entrar no manual apaga as
marcas de ciclo pendente; voltar ao automático desliga os estágios e a Ventoinha 1.

**Segurança:** watchdog de 30 s; saídas desligadas no boot; sensor sem leitura nunca liga nada.
No WiFi, leitura do SHT40 com CRC errado é descartada, e 30 min sem conexão desliga tudo e pausa o
controle (sem WiFi o ESP tenta reconectar a cada 30 s). No Modbus, o ESP continua operando sem o
mestre.

### Parâmetros (`teste_wifi_servidor.cpp`)

| Constante | Valor | Descrição |
|---|---|---|
| `INTERVALO_LEITURA_MS` | 2000 | Lê um sensor e roda o controle |
| `PADRAO_LIMITE_LIGAR_UMIDADE` | 50 | % no topo para ligar |
| `PADRAO_LIMITE_DESLIGAR_UMIDADE` | 8 | % na base para desligar |
| `PADRAO_TEMPERATURA_MAXIMA_MANUAL` | 50 | Corte do manual (°C) |
| `PADRAO_TEMPERATURA_ALVO` | 85 | Alvo do controle de potência (°C) |
| `TEMPERATURA_EMERGENCIA` | 105 | Corte de emergência (°C) |
| `BANDA_PROPORCIONAL_C` | 10 | Banda proporcional (°C) |
| `TEMPO_INTEGRAL_S` | 900 | Tempo integral (s) |
| `TEMPO_PREVISAO_S` | 240 | Horizonte da previsão de temperatura (s) |
| `JANELA_POTENCIA_MS` | 20000 | Janela do PWM lento |
| `POTENCIA_MAXIMA` | 0.6 | Potência máxima no automático |
| `TEMPO_MAXIMO_CICLO_S` | 6 h | Encerra o ciclo se a base não secar |
| `HIST_TAMANHO` × `HIST_INTERVALO_MS` | 720 × 2 min | Histórico de 24 h (RAM) |
| `WIFI_TIMEOUT_SEGURANCA_MS` | 30 min | Desliga tudo sem WiFi |
| `POTENCIA_WIFI` | 19,5 dBm | Potência de transmissão (máximo). Reduzir alivia fonte fraca, mas perde leituras com sinal fraco |

Os `PADRAO_*` só valem enquanto o valor não foi salvo pela página.

### NVS (namespace `secador`, compartilhado pelos dois firmwares)

| Chave | Tipo | Conteúdo |
|---|---|---|
| `limLigar`, `limDesl` | float | Limites de umidade |
| `tempMax` | float | Temperatura máxima do manual |
| `tempAlvo` | float | Alvo do controle de potência |
| `cicloIncE1`, `cicloIncE2` | bool | Ciclo em andamento |
| `tempoCicE1`, `tempoCicE2` | uint | Tempo do ciclo em andamento (s), só no WiFi |
| `ciclos` | uint | Ciclos concluídos |

## Firmware WiFi: rotas HTTP

| Rota | Função |
|---|---|
| `GET /` | Página (`include/pagina_web.h`) |
| `GET /dados` | Estado atual em JSON (a página consulta a cada 2 s), incluindo o tempo de ciclo e o motivo do último reinício |
| `GET /historico` | Séries dos gráficos, resposta em chunks (a cada 30 s) |
| `GET /historico.csv` | Histórico em CSV |
| `GET /modo?manual=0\|1` | Automático / manual |
| `GET /saida-manual?id=N&estado=0\|1` | 0 = E1, 1 = E2, 2 = Ventoinha 1, 3 = Ventoinha 2. Só no manual, exceto a Ventoinha 2 |
| `GET /limites?ligar=&desligar=&temp=` | Grava limites (só no manual) |
| `GET /alvo?temp=` | Grava o alvo, 30–100 °C |
| `GET/POST /update` | OTA |

O servidor sobe mesmo se o WiFi não conectar no boot: quando a rede aparecer, a página já responde.
O rodapé da página mostra o motivo do último reinício (energia, brownout, watchdog, OTA). Durante
uma atualização OTA as saídas ficam desligadas. A página só marca "sem conexão" depois de 3 leituras
seguidas sem resposta (~6 s); uma leitura perdida isolada não gera evento.

Sem WiFi, a primeira linha do LCD mostra `Sem WiFi - motivo NN`, e o Serial registra cada
desconexão com o código (`wifi_err_reason_t` do ESP-IDF: 2/15 = sessão ou handshake recusado pelo
roteador, 201 = rede não encontrada, 202–204 = autenticação recusada).

A página calcula a umidade absoluta ("água no ar", g/m³) pela fórmula de Magnus a partir da
temperatura e da umidade de cada SHT40. Eventos e faixas de aquecimento são montados no navegador.

## Firmware Modbus: mapa de registradores

Escravo **ID 1**, **9600 baud, 8N1**, UART2. LED1 pisca a cada byte recebido; LED2 indica alarme.

**Input Registers (0x04)**, valores ×10

| End. | Conteúdo |
|---|---|
| 0–1 | E1 Topo: temperatura, umidade |
| 2–3 | E1 Base: temperatura, umidade |
| 4–5 | E2 Topo: temperatura, umidade |
| 6–7 | E2 Base: temperatura, umidade |
| 8–9 | BMP180: temperatura, pressão (hPa) |
| 10–11 | SHT25 no canal 0 (temporário) |
| 12–13 | Segundos desde a última mudança do E1 / E2 (sem ×10, satura em 65535) |

**Discrete Inputs (0x02)**

| End. | Conteúdo |
|---|---|
| 0–5 | Sensor respondendo (mesma ordem acima) |
| 6 | Alarme: falha de funcionamento |
| 7 | Alarme: fim de vida da sílica |
| 8–9 | Ciclo pendente E1 / E2 |

**Holding Registers (0x03 / 0x06 / 0x10)**

| End. | Conteúdo |
|---|---|
| 0 | 1234 fixo (teste de comunicação) |
| 1 | Ciclos concluídos |
| 2–4 | Limite de ligar, limite de desligar, temperatura máxima do manual (×10). Gravar juntos com 0x10 |

**Coils (0x01 / 0x05)**

| End. | Conteúdo |
|---|---|
| 0 | Ventoinha 1 |
| 1–2 | Resistência E1 / E2 |
| 3 | Ventoinha 2 |
| 4 | Modo manual |

No automático, os coils 0–3 refletem o estado real e escritas do mestre são sobrescritas.

## Estrutura do repositório

```
src/                 firmwares e testes (um environment por arquivo)
include/             pagina_web.h, credenciais.h (fora do Git), credenciais_exemplo.h
lib/                 BMP180, LiquidCrystal_I2C, AHT20
modulos_futuros/     código WiFi antigo para reaproveitar (não compilado)
backup_arquivos/     versões antigas (não compilado)
Explicacao_Codigo_Secador.pdf   explicação detalhada da lógica e do código
```

**Bibliotecas:** núcleo Arduino-ESP32 (`Wire`, `WiFi`, `WebServer`, `Update`, `Preferences`,
`esp_task_wdt`), as locais em `lib/` e [`emelianov/modbus-esp8266`](https://github.com/emelianov/modbus-esp8266)
(só no Modbus). O SHT40 é lido direto por I2C (comando 0xFD), sem biblioteca.

## Problemas conhecidos

| Sintoma | Causa / solução |
|---|---|
| ESP não conecta no WiFi | O LCD e o Serial mostram o código do motivo; o Serial lista as redes visíveis. A rede precisa ser 2,4 GHz e WPA2 |
| Depois de reiniciar o ESP, às vezes só reconecta reiniciando o hotspot do Windows | Intermitente, em investigação: anotar o código do LCD quando acontecer |
| Reinícios com motivo "brownout" (ou a porta COM some e volta) | Alimentação insuficiente: fonte de 12 V fraca não segura os picos do WiFi; trocar a fonte |
| `read in flex scanner failed` ao compilar | Conflito do OneDrive em `.pio`; rodar `pio run -e <env> -t clean` e excluir `.pio` da sincronização |
| Secagem empaca (água no ar igual no topo e na base) | Falta renovação de ar; conferir a entrada de ar e o sentido da ventoinha |

## Pendências

- Trava/permissão por fluxo do transformador (regenerar na expiração).
- Fim de ciclo pela diferença de água no ar entre base e topo.
- Portar para o firmware Modbus: controle de potência, tempo máximo de ciclo e CRC do SHT40.
- Número real de ciclos da sílica (hoje 5000, valor de exemplo).
- Ensaio de vazão (≥ 30 L/min para secadores acima de 5 kg).
