/*
 * Secador de Ar - monitoramento e controle via WiFi (ESP32-S3)
 *
 *  - Le 4x SHT40 (topo/base dos 2 estagios) e 1x BMP180 (ambiente) pelo multiplexador I2C TCA9548A.
 *  - Modo AUTOMATICO: regenera UM estagio por vez, do topo umido ate a base secar; no meio a
 *    resistencia e dosada (controle de potencia) pra segurar o topo na temperatura alvo, com corte
 *    de emergencia fixo. A ventoinha acompanha; ciclo interrompido por reboot retoma com prioridade.
 *  - Watchdog (30s): reinicia o ESP sozinho se o loop() travar por qualquer motivo.
 *  - Modo MANUAL: liga/desliga estagios e ventoinha direto pela pagina e ajusta os limites.
 *  - Pagina web com leituras, graficos de tendencia e atualizacao de firmware por OTA (/update).
 *
 * Uso: ajuste a rede/senha em include/credenciais.h e grave por USB na primeira vez
 * (pio run -e teste_wifi_servidor -t upload). Depois, atualize pelo navegador em /update com o .bin
 * gerado por "pio run -e teste_wifi_servidor". O IP aparece no Monitor Serial (115200).
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <LiquidCrystal_I2C.h>
#include <BMP180I2C.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include "credenciais.h"
#include "pagina_web.h"

// ============================================================================
// Configuracao
// ============================================================================

// Rede e senha ficam em include/credenciais.h (fora do Git; modelo em credenciais_exemplo.h)
const char* SSID_HOTSPOT = WIFI_SSID;
const char* SENHA_HOTSPOT = WIFI_SENHA;

// Potencia de transmissao do WiFi (maximo). Reduzir (ex.: WIFI_POWER_17dBm, metade) diminui os picos
// de corrente e alivia fonte fraca, mas na bancada a 17 dBm a pagina passou a perder leituras: o
// problema de brownout se resolve na fonte, nao aqui.
#define POTENCIA_WIFI WIFI_POWER_19_5dBm

// Enderecos I2C
#define ENDERECO_MUX 0x70    // TCA9548A (A0/A1/A2 aterrados)
#define ENDERECO_SHT40 0x44
#define ENDERECO_BMP180 0x77

// Pinos de saida (esquematico "Secador de Ar V1.1")
#define PINO_RES_ESTAGIO1 14  // RES_1 (TRIAC)
#define PINO_RES_ESTAGIO2 13  // RES_2 (TRIAC)
#define PINO_VENTOINHA 12     // RES_3 (TRIAC, Out3) - ventoinha AC
#define PINO_VENTOINHA2 11    // RES_4 (TRIAC, Out4) - segunda ventoinha AC (so manual)
#define PINO_LED1 15          // indica Estagio 1 aquecendo
#define PINO_LED2 16          // indica Estagio 2 aquecendo
#define PINO_TEMP_PLACA 3     // LM35 embutido na placa (analogico)

#define TOTAL_ESTAGIOS 2
const int PINOS_RESISTENCIA[TOTAL_ESTAGIOS] = { PINO_RES_ESTAGIO1, PINO_RES_ESTAGIO2 };
const int PINOS_LED[TOTAL_ESTAGIOS] = { PINO_LED1, PINO_LED2 };
const char* CHAVE_CICLO_INCOMPLETO[TOTAL_ESTAGIOS] = { "cicloIncE1", "cicloIncE2" };
const char* CHAVE_TEMPO_CICLO[TOTAL_ESTAGIOS] = { "tempoCicE1", "tempoCicE2" };

// Intervalos (ms)
#define INTERVALO_LEITURA_MS 2000  // le um sensor e executa o controle
#define INTERVALO_LCD_MS 500

// Limites do controle automatico. Os valores em uso ficam nas variaveis abaixo: sao ajustaveis
// pela pagina (modo manual) e salvos na NVS; os PADRAO_* valem so enquanto nada foi salvo.
#define PADRAO_LIMITE_LIGAR_UMIDADE 50       // umidade no topo que dispara o aquecimento
#define PADRAO_LIMITE_DESLIGAR_UMIDADE 8     // umidade na base que confirma que secou
#define PADRAO_TEMPERATURA_MAXIMA_MANUAL 50  // corte de seguranca no modo manual: temperatura do topo

// Controle de potencia do automatico. Os sensores do topo ficam colados na placa de aluminio das
// resistencias e a manta segura o calor: liga/desliga ate um limite passava do ponto (~5 C depois
// de desligar) e demorava demais pra esfriar, deixando a resistencia quase sempre desligada. Agora
// a resistencia e dosada numa janela de JANELA_POTENCIA_MS (ex.: 40% = 8 s ligada e 12 s
// desligada) pra segurar o topo na temperatura alvo:
//  - abaixo de alvo - BANDA_PROPORCIONAL_C: potencia maxima; chegando no alvo ela cai aos poucos;
//  - correcao lenta (integral) acerta a potencia que segura a temperatura parada no alvo;
//  - acima de TEMPERATURA_EMERGENCIA corta na hora (so volta quando cair abaixo do alvo).
// O alvo e ajustavel pela pagina em qualquer modo (salvo na NVS); a emergencia e fixa.
#define PADRAO_TEMPERATURA_ALVO 85.0f
#define TEMPERATURA_ALVO_MINIMA 30.0f
#define TEMPERATURA_EMERGENCIA 105.0f        // SHT40 aguenta 125 C: sobra folga
#define TEMPERATURA_ALVO_MAXIMA (TEMPERATURA_EMERGENCIA - 5.0f)
#define BANDA_PROPORCIONAL_C 10.0f
#define TEMPO_INTEGRAL_S 900.0f              // 1 C de erro por 15 min muda a potencia em 10%
#define JANELA_POTENCIA_MS 20000UL
// O sensor sente o calor da chapinha com atraso de alguns minutos: a parte proporcional olha pra
// temperatura prevista daqui a TEMPO_PREVISAO_S (pela velocidade de subida no ultimo minuto) e
// reduz antes de chegar. E a potencia do automatico vai no maximo a POTENCIA_MAXIMA: a 100% a
// chapinha acumula calor demais e passa do alvo; segurar a temperatura com a manta pede pouco.
#define TEMPO_PREVISAO_S 240.0f
#define JANELA_TAXA_MS 60000UL
#define POTENCIA_MAXIMA 0.6f

// Tempo maximo de um ciclo no automatico: se a base nao secar em 6 h (ar que nao renova, ar de fora
// muito umido, sensor da base com problema), encerra sem contar como concluido e libera o outro
// estagio. O tempo so corre com o ciclo rodando e fica salvo na NVS a cada 10 min: queda de energia
// no meio nao zera a conta.
#define TEMPO_MAXIMO_CICLO_S (6UL * 3600UL)
#define INTERVALO_SALVAR_TEMPO_CICLO_S 600

// ============================================================================
// Estado do sistema
// ============================================================================

WebServer server(80);
LiquidCrystal_I2C lcd(0x27, 20, 4);
BMP180I2C sensorBMP(ENDERECO_BMP180);
Preferences preferencias;

// false = automatico (controlarEstagios() decide); true = manual (a pagina decide)
bool modoManual = false;

float limiteLigarUmidade = PADRAO_LIMITE_LIGAR_UMIDADE;
float limiteDesligarUmidade = PADRAO_LIMITE_DESLIGAR_UMIDADE;
float temperaturaMaximaManual = PADRAO_TEMPERATURA_MAXIMA_MANUAL;

float temperaturaAlvo = PADRAO_TEMPERATURA_ALVO;

// estagioAquecendo = ciclo de regeneracao em andamento (no manual: resistencia ligada pelo botao).
// A resistencia em si segue potencia[] dentro da janela (no manual a potencia e sempre 100%).
bool estagioAquecendo[TOTAL_ESTAGIOS] = { false, false };
unsigned long ultimaMudancaEstagioMs[TOTAL_ESTAGIOS] = { 0, 0 };  // millis() da ultima vez que ligou/desligou
float potencia[TOTAL_ESTAGIOS] = { 0, 0 };         // 0 a 1, aplicada na janela atual
float integralPotencia[TOTAL_ESTAGIOS] = { 0, 0 }; // parte lenta (integral) do controle
bool emergencia[TOTAL_ESTAGIOS] = { false, false }; // topo passou de TEMPERATURA_EMERGENCIA
float taxaSubida[TOTAL_ESTAGIOS] = { 0, 0 };       // C/s do topo no ultimo minuto (pra previsao)
float tempRefTaxa[TOTAL_ESTAGIOS] = { 0, 0 };
unsigned long msRefTaxa[TOTAL_ESTAGIOS] = { 0, 0 };
unsigned long inicioJanelaMs = 0;
unsigned long ultimoControlePotenciaMs = 0;
bool ventoinhaLigada = false;
bool ventoinha2Ligada = false;   // ventoinha de teste: so a pagina liga (nos dois modos); o automatico nao mexe

// "Ciclo em andamento": vira true quando o automatico liga um estagio e so volta a false quando a
// base dele seca (ciclo concluido). Salvo na NVS: se o ESP reiniciar no meio (queda de energia), o
// ciclo e retomado com prioridade, sem depender do topo estar umido de novo (o topo seca antes da
// base e nao voltaria a pedir sozinho). A resistencia em si nunca volta ligada sozinha no boot
// (estagioAquecendo comeca sempre desligado, de proposito); so essa marca sobrevive. Entrar no
// modo manual apaga as marcas.
bool cicloIncompleto[TOTAL_ESTAGIOS] = { false, false };

// Tempo do ciclo atual (s), somado enquanto o estagio aquece no automatico; salvo na NVS junto com
// o ciclo em andamento. Zera ao comecar um ciclo novo e ao terminar.
float segundosCiclo[TOTAL_ESTAGIOS] = { 0, 0 };
// Ultimo ciclo do estagio encerrado por TEMPO_MAXIMO_CICLO_S (aviso na pagina ate o proximo ciclo).
bool cicloEsgotado[TOTAL_ESTAGIOS] = { false, false };
// Depois de encerrar pelo tempo maximo o estagio so volta a ligar quando o topo tiver secado (abaixo
// do limite de ligar). Sem isso, com o topo ainda umido ele religaria na hora, em ciclos de 6 h.
bool travaTempoMaximo[TOTAL_ESTAGIOS] = { false, false };

// Ciclos de regeneracao concluidos (base secou no automatico). Mesma chave "ciclos" da NVS que o
// teste_modbus.cpp usa: na mesma placa os dois firmwares continuam a mesma contagem.
uint32_t ciclosRegeneracao = 0;
// Referencia de vida util da silica (mesmo valor de exemplo do teste_modbus.cpp, ate ter o numero
// real do fabricante). So aparece na pagina; o controle nao usa.
#define CICLOS_MAXIMOS_SILICA 5000

unsigned long ultimaLeituraMs = 0;
unsigned long ultimoLcdMs = 0;
unsigned long ultimoHistoricoMs = 0;

// Se ficar sem WiFi por mais que isso, corta as resistencias por seguranca (ninguem estaria
// supervisionando pela pagina). 30 min: queda curta do roteador/hotspot nao interrompe a secagem,
// e a temperatura continua protegida sem WiFi (emergencia, POTENCIA_MAXIMA e TEMPO_MAXIMO_CICLO_S).
// No dia que trocar pra Modbus, e so trocar a condicao "sem WiFi" por "mestre Modbus sem perguntar
// nada ha um tempo" - a logica de corte continua a mesma.
#define WIFI_TIMEOUT_SEGURANCA_MS (30UL * 60UL * 1000UL)
unsigned long ultimoWifiOkMs = 0;

// Motivo do ultimo reinicio (energia, watchdog, brownout...), lido no setup e mostrado na pagina.
const char* motivoReinicio = "outro";

// Codigo da ultima desconexao do WiFi (wifi_err_reason_t do ESP-IDF; ex.: 15 = handshake recusado,
// 201 = rede nao encontrada, 202 = senha/autenticacao recusada). Vai pro Serial e pro LCD.
volatile uint8_t ultimoMotivoWifi = 0;

// ============================================================================
// Sensores
// ============================================================================

enum TipoSensor { TIPO_SHT40, TIPO_BMP180, TIPO_LM35 };

struct Sensor {
  const char* nome;
  uint8_t canal;            // canal do multiplexador
  TipoSensor tipo;
  float temperatura;        // C
  float umidadeOuPressao;   // umidade (%) no SHT40, pressao (Pa) no BMP180
  bool ok;                  // ultima leitura valida
};

// Posicao dos sensores dos estagios em sensores[] (usada pela logica de controle)
enum IndiceSensor { E1_TOPO, E1_BASE, E2_TOPO, E2_BASE };

// O canal 3 do multiplexador nao esta disponivel na placa.
// O LM35 da placa (GPIO3, analogico) e lido direto no ADC, sem o mux; so tem temperatura.
Sensor sensores[] = {
  {"Estagio 1 - Topo",      1, TIPO_SHT40,  NAN, NAN, false},
  {"Estagio 1 - Base",      0, TIPO_SHT40,  NAN, NAN, false},
  {"Estagio 2 - Topo",      4, TIPO_SHT40,  NAN, NAN, false},
  {"Estagio 2 - Base",      2, TIPO_SHT40,  NAN, NAN, false},
  {"Ambiente - BMP180",     6, TIPO_BMP180, NAN, NAN, false},
  {"Placa Eletronica - LM35", 0, TIPO_LM35, NAN, NAN, false},
};
const int TOTAL_SENSORES = sizeof(sensores) / sizeof(sensores[0]);
int indiceProximoSensor = 0;
// Vira true depois que o rodizio leu todos os sensores uma vez (~12 s apos ligar). Antes disso o
// automatico nao liga nenhum estagio: um sensor ainda nao lido parece "sem leitura", e um ciclo
// pendente de antes da queda de energia perderia a vez pro outro estagio.
bool leituraInicialCompleta = false;

// Liga somente o canal informado no multiplexador (o registrador e sobrescrito, os demais desligam).
bool selecionarCanalMux(uint8_t canal) {
  Wire.beginTransmission(ENDERECO_MUX);
  Wire.write(1 << canal);
  return Wire.endTransmission() == 0;
}

// Confere se algum dispositivo responde no endereco, antes de chamar a biblioteca do sensor.
bool dispositivoPresente(uint8_t endereco) {
  Wire.beginTransmission(endereco);
  return Wire.endTransmission() == 0;
}

// CRC-8 do SHT40 (polinomio 0x31, inicio 0xFF, conforme a ficha tecnica): confere os 2 bytes de um valor.
uint8_t crcSHT40(uint8_t msb, uint8_t lsb) {
  uint8_t crc = 0xFF;
  uint8_t dados[2] = { msb, lsb };
  for (int i = 0; i < 2; i++) {
    crc ^= dados[i];
    for (int bit = 0; bit < 8; bit++) crc = (crc & 0x80) ? (crc << 1) ^ 0x31 : (crc << 1);
  }
  return crc;
}

// SHT40: comando de alta precisao (0xFD); temperatura e umidade voltam juntas em 6 bytes, cada
// valor seguido do seu CRC. Byte corrompido no I2C (ruido do TRIAC, fio longo) descarta a leitura,
// como nas bibliotecas da Sensirion e da Adafruit.
bool lerSHT40(float &temperatura, float &umidade) {
  Wire.beginTransmission(ENDERECO_SHT40);
  Wire.write(0xFD);
  if (Wire.endTransmission() != 0) return false;
  delay(10);  // tempo maximo de conversao (~8,2 ms)
  if (Wire.requestFrom((int)ENDERECO_SHT40, 6) != 6) return false;

  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();
  if (crcSHT40(b[0], b[1]) != b[2] || crcSHT40(b[3], b[4]) != b[5]) return false;
  uint16_t rawTemp = (b[0] << 8) | b[1];
  uint16_t rawUmid = (b[3] << 8) | b[4];

  temperatura = -45.0 + 175.0 * ((float)rawTemp / 65535.0);
  umidade = -6.0 + 125.0 * ((float)rawUmid / 65535.0);
  if (umidade < 0) umidade = 0;
  if (umidade > 100) umidade = 100;
  return true;
}

// BMP180 (pela biblioteca, modo de maxima resolucao): temperatura (C) e pressao (Pa).
void lerBMP180(float &temperatura, float &pressao) {
  sensorBMP.setSamplingMode(BMP180MI::MODE_UHR);

  unsigned long inicio = millis();
  sensorBMP.measureTemperature();
  do { delay(20); server.handleClient(); } while (!sensorBMP.hasValue() && millis() - inicio < 800);
  temperatura = sensorBMP.getTemperature();

  inicio = millis();
  sensorBMP.measurePressure();
  do { delay(20); server.handleClient(); } while (!sensorBMP.hasValue() && millis() - inicio < 800);
  pressao = sensorBMP.getPressure();
}

// LM35 da propria placa: 10 mV/C, leitura direta no ADC (sem passar pelo mux). analogReadMilliVolts
// usa a calibracao de fabrica do ADC (mais preciso que converter o analogRead com 3,3 V fixo).
void lerLM35(float &temperatura) {
  temperatura = analogReadMilliVolts(PINO_TEMP_PLACA) / 10.0f;
}

// Le um sensor pelo seu canal do mux. Sensor ausente ou sem resposta fica com ok = false.
void lerSensor(Sensor &s) {
  if (s.tipo == TIPO_LM35) {
    lerLM35(s.temperatura);
    s.umidadeOuPressao = 0;  // LM35 nao tem segundo valor; sem isso ficava NAN e quebrava o JSON
    s.ok = true;
    return;
  }

  bool ok = false;

  if (selecionarCanalMux(s.canal)) {
    if (s.tipo == TIPO_SHT40) {
      ok = dispositivoPresente(ENDERECO_SHT40) && lerSHT40(s.temperatura, s.umidadeOuPressao);
    } else if (dispositivoPresente(ENDERECO_BMP180) && sensorBMP.begin()) {
      lerBMP180(s.temperatura, s.umidadeOuPressao);
      ok = true;
    }
  }

  s.ok = ok;
}

// Le um sensor por vez, em rodizio, para nao travar o loop lendo todos de uma vez. Com algum
// estagio aquecendo, uma leitura sim e outra nao vai pro topo dele (a cada ~4 s em vez de ~12 s):
// e a temperatura que o controle de potencia e os cortes acompanham.
void atualizarProximoSensor() {
  static bool vezDoTopo = false;
  static int proximoTopo = 0;
  vezDoTopo = !vezDoTopo;
  if (vezDoTopo) {
    for (int k = 0; k < TOTAL_ESTAGIOS; k++) {
      int i = (proximoTopo + k) % TOTAL_ESTAGIOS;
      if (estagioAquecendo[i]) {
        lerSensor(sensores[i == 0 ? E1_TOPO : E2_TOPO]);
        proximoTopo = i + 1;
        return;
      }
    }
  }
  lerSensor(sensores[indiceProximoSensor]);
  indiceProximoSensor = (indiceProximoSensor + 1) % TOTAL_SENSORES;
  if (indiceProximoSensor == 0) leituraInicialCompleta = true;
}

// ============================================================================
// Historico (graficos de tendencia)
// ============================================================================

// 1 ponto a cada 2 min, 720 pontos = 24 h de historico (RAM: 6 sensores * 720 * 2 valores * 4 bytes
// = ~35 KB, tranquilo pro ESP32-S3). Cobre um dia inteiro de teste de campo sem perder pontos.
#define HIST_TAMANHO 720
#define HIST_INTERVALO_MS 120000

float histTemperatura[TOTAL_SENSORES][HIST_TAMANHO];
float histUmidadePressao[TOTAL_SENSORES][HIST_TAMANHO];
int histQuantidade[TOTAL_SENSORES] = {0};

// Guarda um ponto no historico do sensor; quando enche, descarta o mais antigo.
void registrarPontoHistorico(int idx, float temperatura, float umidadeOuPressao) {
  int &n = histQuantidade[idx];
  if (n == HIST_TAMANHO) {
    for (int i = 1; i < HIST_TAMANHO; i++) {
      histTemperatura[idx][i - 1] = histTemperatura[idx][i];
      histUmidadePressao[idx][i - 1] = histUmidadePressao[idx][i];
    }
    n = HIST_TAMANHO - 1;
  }
  histTemperatura[idx][n] = temperatura;
  histUmidadePressao[idx][n] = umidadeOuPressao;
  n++;
}

// Registra a ultima leitura de cada sensor com leitura valida.
void registrarHistoricoSensores() {
  for (int i = 0; i < TOTAL_SENSORES; i++) {
    if (sensores[i].ok) {
      registrarPontoHistorico(i, sensores[i].temperatura, sensores[i].umidadeOuPressao);
    }
  }
}

// ============================================================================
// Controle dos estagios e da ventoinha
// ============================================================================

// Muda o estado de um estagio e marca quando mudou (pra "ha Xmin" na pagina). So mexe no
// timestamp se o valor realmente mudou - chamar de novo com o mesmo valor nao reseta o relogio.
void definirEstagio(int i, bool valor) {
  if (estagioAquecendo[i] != valor) {
    estagioAquecendo[i] = valor;
    ultimaMudancaEstagioMs[i] = millis();
    // potencia: manual liga direto em 100%; o automatico calcula no proximo controle (ate 2 s)
    potencia[i] = (valor && modoManual) ? 1.0f : 0.0f;
    integralPotencia[i] = 0;
    emergencia[i] = false;
    taxaSubida[i] = 0;
    msRefTaxa[i] = 0;  // a velocidade de subida recomeca a ser medida
  }
}

bool algumEstagioAquecendo() {
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    if (estagioAquecendo[i]) return true;
  }
  return false;
}

bool algumCicloIncompleto() {
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    if (cicloIncompleto[i]) return true;
  }
  return false;
}

// Grava o ciclo em andamento do estagio (marca + tempo) na NVS.
void salvarCiclo(int i) {
  preferencias.putBool(CHAVE_CICLO_INCOMPLETO[i], cicloIncompleto[i]);
  preferencias.putUInt(CHAVE_TEMPO_CICLO[i], (uint32_t)segundosCiclo[i]);
}

// Ciclo terminou ou foi descartado: apaga a marca e zera o tempo.
void encerrarCiclo(int i) {
  cicloIncompleto[i] = false;
  segundosCiclo[i] = 0;
  salvarCiclo(i);
}

// Escreve nos pinos o estado atual. Chamada a cada volta do loop(): cada resistencia fica ligada
// so a fracao potencia[] de cada janela de JANELA_POTENCIA_MS. O LED mostra o ciclo em andamento.
void aplicarSaidas() {
  unsigned long agora = millis();
  if (agora - inicioJanelaMs >= JANELA_POTENCIA_MS) inicioJanelaMs = agora;
  unsigned long dentroDaJanela = agora - inicioJanelaMs;
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    bool ligada = estagioAquecendo[i] && dentroDaJanela < (unsigned long)(potencia[i] * JANELA_POTENCIA_MS);
    digitalWrite(PINOS_RESISTENCIA[i], ligada ? HIGH : LOW);
    digitalWrite(PINOS_LED[i], estagioAquecendo[i] ? HIGH : LOW);
  }
  digitalWrite(PINO_VENTOINHA, ventoinhaLigada ? HIGH : LOW);
  digitalWrite(PINO_VENTOINHA2, ventoinha2Ligada ? HIGH : LOW);
}

// Corte de seguranca do modo MANUAL (teste de bancada): resistencia ligada pelo botao desliga se
// o topo passar de temperaturaMaximaManual, caso o operador esqueca de desligar. No automatico
// quem cuida da temperatura e o controle de potencia (atualizarPotencia).
void aplicarCorteManual() {
  if (!modoManual) return;
  Sensor* sensorTopo[TOTAL_ESTAGIOS] = { &sensores[E1_TOPO], &sensores[E2_TOPO] };
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    if (!estagioAquecendo[i]) continue;
    const Sensor &topo = *sensorTopo[i];
    if (topo.ok && topo.temperatura > temperaturaMaximaManual) definirEstagio(i, false);
  }
}

// Potencia do estagio i no automatico, pela temperatura do topo (sensor na placa das resistencias):
//  - proporcional sobre a temperatura PREVISTA (atual + velocidade de subida x TEMPO_PREVISAO_S):
//    potencia maxima ate alvo - BANDA, caindo ate 0 no alvo; reduz antes de chegar;
//  - integral lenta sobre a temperatura atual, que acerta a potencia que segura o alvo;
//  - limitada a POTENCIA_MAXIMA.
// Sem leitura do topo nao aquece; acima da emergencia corta ate cair abaixo do alvo.
void atualizarPotencia(int i, float dtSeg) {
  if (!estagioAquecendo[i]) { potencia[i] = 0; return; }
  if (modoManual) { potencia[i] = 1.0f; return; }  // manual: liga direto (aplicarCorteManual protege)

  const Sensor &topo = sensores[i == 0 ? E1_TOPO : E2_TOPO];
  if (!topo.ok) { potencia[i] = 0; return; }

  if (topo.temperatura >= TEMPERATURA_EMERGENCIA) emergencia[i] = true;
  else if (emergencia[i] && topo.temperatura < temperaturaAlvo) emergencia[i] = false;
  if (emergencia[i]) { potencia[i] = 0; return; }

  // velocidade de subida, medida a cada minuto
  unsigned long agora = millis();
  if (msRefTaxa[i] == 0) {
    msRefTaxa[i] = agora;
    tempRefTaxa[i] = topo.temperatura;
  } else if (agora - msRefTaxa[i] >= JANELA_TAXA_MS) {
    taxaSubida[i] = (topo.temperatura - tempRefTaxa[i]) / ((agora - msRefTaxa[i]) / 1000.0f);
    msRefTaxa[i] = agora;
    tempRefTaxa[i] = topo.temperatura;
  }
  float prevista = topo.temperatura + taxaSubida[i] * TEMPO_PREVISAO_S;

  float erro = (temperaturaAlvo - prevista) / BANDA_PROPORCIONAL_C;
  float erroAtual = (temperaturaAlvo - topo.temperatura) / BANDA_PROPORCIONAL_C;
  float saida = erro + integralPotencia[i];
  // a integral so acumula quando a saida nao esta travada no maximo ou em 0 no sentido do erro
  // (senao, depois de um aquecimento longo, ela passaria do ponto ao chegar no alvo)
  bool travadaEmCima = saida >= POTENCIA_MAXIMA && erroAtual > 0;
  bool travadaEmBaixo = saida <= 0.0f && erroAtual < 0;
  if (!travadaEmCima && !travadaEmBaixo) {
    integralPotencia[i] = constrain(integralPotencia[i] + erroAtual * dtSeg / TEMPO_INTEGRAL_S, 0.0f, POTENCIA_MAXIMA);
  }
  potencia[i] = constrain(erro + integralPotencia[i], 0.0f, POTENCIA_MAXIMA);
}

// Controle automatico, sempre UM estagio por vez: enquanto um regenera, o outro fica de guarda.
//  - O ciclo vai do topo umido ate a base secar; no meio a resistencia e dosada pra segurar o topo
//    na temperatura alvo (atualizarPotencia). Temperatura nao encerra o ciclo: acima do alvo a
//    potencia so cai, e acima da emergencia vai a zero ate esfriar.
//  - Desliga: base abaixo do limite (ciclo concluido) ou TEMPO_MAXIMO_CICLO_S de ciclo (encerrado
//    sem concluir; o estagio so volta a ligar depois que o topo secar).
//  - Liga: primeiro um ciclo incompleto (o ESP reiniciou no meio dele - fica salvo na NVS), sem
//    depender do topo estar umido de novo. Senao, um estagio com o topo umido, dando preferencia
//    ao Estagio 1 (ver 2b). Um estagio que acabou de secar a base nao religa no mesmo ciclo.
//  - A ventoinha liga enquanto qualquer estagio estiver aquecendo ou com ciclo incompleto.
// So considera sensores com leitura valida (ok): sensor ausente nunca liga nada.
// No modo manual so roda o corte do manual; os dois estagios podem ficar ligados juntos.
void controlarEstagios() {
  unsigned long agora = millis();
  float dtSeg = ultimoControlePotenciaMs ? (agora - ultimoControlePotenciaMs) / 1000.0f : 0.0f;
  ultimoControlePotenciaMs = agora;

  if (modoManual) {
    aplicarCorteManual();
    for (int i = 0; i < TOTAL_ESTAGIOS; i++) atualizarPotencia(i, dtSeg);
    return;
  }

  Sensor* sensorTopo[TOTAL_ESTAGIOS] = { &sensores[E1_TOPO], &sensores[E2_TOPO] };
  Sensor* sensorBase[TOTAL_ESTAGIOS] = { &sensores[E1_BASE], &sensores[E2_BASE] };
  bool desligadoAgora[TOTAL_ESTAGIOS] = { false, false };

  // Trava do tempo maximo: solta quando o topo do estagio secar
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    if (travaTempoMaximo[i] && sensorTopo[i]->ok && sensorTopo[i]->umidadeOuPressao < limiteLigarUmidade) {
      travaTempoMaximo[i] = false;
    }
  }

  // 1) Desligamentos (base seca = ciclo concluido; tempo maximo = encerrado sem concluir)
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    if (!estagioAquecendo[i]) continue;
    const Sensor &base = *sensorBase[i];

    bool baseSeca = base.ok && base.umidadeOuPressao < limiteDesligarUmidade;
    bool tempoEsgotado = segundosCiclo[i] >= TEMPO_MAXIMO_CICLO_S;

    if (baseSeca || tempoEsgotado) {
      definirEstagio(i, false);
      desligadoAgora[i] = true;
      encerrarCiclo(i);  // nao e mais prioridade
      if (baseSeca) {
        ciclosRegeneracao++;  // ciclo concluido: conta pra vida util da silica
        preferencias.putUInt("ciclos", ciclosRegeneracao);
      } else {
        cicloEsgotado[i] = true;
        travaTempoMaximo[i] = true;
      }
    }
  }

  // 2) Partida: so se nenhum estagio estiver aquecendo e todos os sensores ja tiverem sido lidos
  //    desde que o ESP ligou (ver leituraInicialCompleta)
  if (leituraInicialCompleta && !algumEstagioAquecendo()) {
    int escolhido = -1;

    // 2a) Prioridade: retomar um ciclo incompleto (o controle de potencia cuida da temperatura).
    //     Com os dois pendentes, o Estagio 1 primeiro (mesmo motivo do 2b).
    for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
      if (!cicloIncompleto[i] || desligadoAgora[i]) continue;
      const Sensor &base = *sensorBase[i];
      if (base.ok && base.umidadeOuPressao < limiteDesligarUmidade) {
        // a base ja esta seca (ex: reboot quase no fim do ciclo): nada a retomar
        encerrarCiclo(i);
        continue;
      }
      if (sensorTopo[i]->ok) {  // sem o sensor do topo nao da pra controlar: nao bloqueia o outro
        escolhido = i;
        break;  // so um estagio aquece por vez
      }
    }

    // 2b) Sem ciclo incompleto pra retomar: liga um estagio com o topo umido. Se os dois quiserem,
    //     o Estagio 1 vai primeiro: ele e o estagio principal (o ar que o transformador puxa entra
    //     por baixo, entao a umidade fica quase toda nele) e o Estagio 2 e reserva, raramente
    //     molha. Custo, so quando os dois estao umidos juntos: a regeneracao do E2 depois manda a
    //     umidade dele pro E1 recem-seco (a ventoinha sopra pra baixo), e o E1 faz mais um ciclo.
    if (escolhido < 0) {
      for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
        if (cicloIncompleto[i]) continue;  // esses so entram pela prioridade acima
        if (travaTempoMaximo[i]) continue;  // encerrado pelo tempo maximo e o topo ainda nao secou
        const Sensor &topo = *sensorTopo[i];
        bool quer = topo.ok && topo.umidadeOuPressao > limiteLigarUmidade;
        if (quer && !desligadoAgora[i]) {
          escolhido = i;
          break;
        }
      }
    }

    if (escolhido >= 0) {
      definirEstagio(escolhido, true);
      // Ciclo em andamento: se o ESP reiniciar (queda de energia) no meio, retoma com prioridade.
      // Fica marcado ate a base secar. So no automatico - o manual nunca grava nada.
      // Ciclo retomado continua contando o tempo de antes; ciclo novo comeca do zero.
      if (!cicloIncompleto[escolhido]) {
        cicloIncompleto[escolhido] = true;
        segundosCiclo[escolhido] = 0;
        cicloEsgotado[escolhido] = false;
        salvarCiclo(escolhido);
      }
    }
  }

  // 3) Potencia de cada estagio, tempo do ciclo e ventoinha (as saidas sao escritas no loop, por
  //    aplicarSaidas)
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    atualizarPotencia(i, dtSeg);
    if (estagioAquecendo[i]) {
      float antes = segundosCiclo[i];
      // limitado: depois de uma pausa (sem WiFi, OTA) o dtSeg vem grande e nao e tempo de ciclo
      segundosCiclo[i] += min(dtSeg, 10.0f);
      if ((uint32_t)(segundosCiclo[i] / INTERVALO_SALVAR_TEMPO_CICLO_S) !=
          (uint32_t)(antes / INTERVALO_SALVAR_TEMPO_CICLO_S)) {
        salvarCiclo(i);
      }
    }
  }
  ventoinhaLigada = algumEstagioAquecendo() || algumCicloIncompleto();
}

// ============================================================================
// Rotas da pagina
// ============================================================================

// Pagina principal: include/pagina_web.h (mesmo visual do painel Modbus). send_P manda direto da
// flash em pedacos - a pagina tem ~120 KB e nao cabe bem copiada inteira pra RAM.
void handleRaiz() {
  server.send_P(200, "text/html", PAGINA_HTML);
}

const char* boolJson(bool valor) {
  return valor ? "true" : "false";
}

const char* nomeTipoSensor(const Sensor &s) {
  if (s.tipo == TIPO_BMP180) return "BMP180";
  if (s.tipo == TIPO_LM35) return "LM35";
  return "SHT40";
}

// GET /dados - estado atual em JSON (as chaves sao o contrato com o JavaScript da pagina).
// Sensor sem leitura valida vai com 0, pois NaN nao e JSON valido.
void handleDados() {
  char json[2048];
  int pos = 0;

  pos += snprintf(json + pos, sizeof(json) - pos,
    "{\"modoManual\":%s,\"limites\":{\"ligar\":%.1f,\"desligar\":%.1f,\"temp\":%.1f,\"alvo\":%.1f},\"extras\":[",
    boolJson(modoManual), limiteLigarUmidade, limiteDesligarUmidade, temperaturaMaximaManual, temperaturaAlvo);
  for (int i = 0; i < TOTAL_SENSORES; i++) {
    const Sensor &s = sensores[i];
    pos += snprintf(json + pos, sizeof(json) - pos,
      "%s{\"nome\":\"%s\",\"tipo\":\"%s\",\"ok\":%s,\"valor1\":%.2f,\"valor2\":%.2f}",
      (i > 0 ? "," : ""), s.nome, nomeTipoSensor(s), boolJson(s.ok),
      s.ok ? s.temperatura : 0.0f,
      s.ok ? s.umidadeOuPressao : 0.0f);
  }
  pos += snprintf(json + pos, sizeof(json) - pos, "],");

  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"ventoinhas\":[{\"nome\":\"Ventoinha 1\",\"ligada\":%s},{\"nome\":\"Ventoinha 2\",\"ligada\":%s}],",
    boolJson(ventoinhaLigada), boolJson(ventoinha2Ligada));

  // potencia: % da janela em que a resistencia fica ligada agora (0 se emergencia ou sem leitura).
  // tempoCicloSeg: tempo do ciclo em andamento (sobrevive a reboot); esgotado: ultimo ciclo
  // encerrado pelo tempo maximo.
  pos += snprintf(json + pos, sizeof(json) - pos, "\"estagios\":[");
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    pos += snprintf(json + pos, sizeof(json) - pos,
      "%s{\"nome\":\"Estagio %d\",\"aquecendo\":%s,\"desdeSeg\":%lu,\"potencia\":%d,\"emergencia\":%s,"
      "\"tempoCicloSeg\":%lu,\"esgotado\":%s}",
      (i > 0 ? "," : ""), i + 1, boolJson(estagioAquecendo[i]), (millis() - ultimaMudancaEstagioMs[i]) / 1000,
      estagioAquecendo[i] ? (int)(potencia[i] * 100 + 0.5f) : 0, boolJson(emergencia[i]),
      (unsigned long)segundosCiclo[i], boolJson(cicloEsgotado[i]));
  }
  pos += snprintf(json + pos, sizeof(json) - pos, "],");

  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"cicloIncompleto\":[%s,%s],\"ciclos\":%lu,",
    boolJson(cicloIncompleto[0]), boolJson(cicloIncompleto[1]), (unsigned long)ciclosRegeneracao);

  // Referencias do controle: a pagina desenha o termometro, as linhas dos graficos e o anel de
  // ciclos com elas (nao com valores fixos no HTML). tempReliga = alvo, tempCorte = emergencia.
  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"referencias\":{\"tempCorte\":%.1f,\"tempReliga\":%.1f,\"ciclosMaximos\":%d,\"tempoMaximoCicloSeg\":%lu},",
    TEMPERATURA_EMERGENCIA, temperaturaAlvo, CICLOS_MAXIMOS_SILICA, (unsigned long)TEMPO_MAXIMO_CICLO_S);

  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"ip\":\"%s\",\"rssi\":%d,\"uptime\":%lu,\"reinicio\":\"%s\",\"compilado\":\"%s %s\"}",
    WiFi.localIP().toString().c_str(), WiFi.RSSI(), millis() / 1000, motivoReinicio,
    __DATE__, __TIME__);  // data/hora da compilacao: mostra na pagina qual firmware esta gravado

  server.send(200, "application/json", json);
}

// GET /historico - series de temperatura e umidade/pressao de cada sensor, para os graficos.
// Com o historico cheio (360 pontos x 6 sensores) o JSON passa de 25 KB, entao ele vai em pedacos
// de ate 1 KB em vez de montado inteiro num buffer.
static char blocoHistorico[1024];
static int posBlocoHistorico = 0;

void escreverHistorico(const char* formato, ...) {
  if (posBlocoHistorico > (int)sizeof(blocoHistorico) - 128) {
    server.sendContent(blocoHistorico, posBlocoHistorico);
    posBlocoHistorico = 0;
  }
  int livre = sizeof(blocoHistorico) - posBlocoHistorico;
  va_list args;
  va_start(args, formato);
  int n = vsnprintf(blocoHistorico + posBlocoHistorico, livre, formato, args);
  va_end(args);
  if (n > 0) posBlocoHistorico += (n < livre ? n : livre - 1);
}

void handleHistorico() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");
  posBlocoHistorico = 0;

  escreverHistorico("{\"intervaloSeg\":%d,\"series\":[", HIST_INTERVALO_MS / 1000);
  for (int idx = 0; idx < TOTAL_SENSORES; idx++) {
    escreverHistorico("%s{\"nome\":\"%s\",\"tipo\":\"%s\",\"valor1\":[",
      (idx > 0 ? "," : ""), sensores[idx].nome, nomeTipoSensor(sensores[idx]));
    for (int i = 0; i < histQuantidade[idx]; i++) {
      escreverHistorico("%s%.2f", (i > 0 ? "," : ""), histTemperatura[idx][i]);
    }
    escreverHistorico("],\"valor2\":[");
    for (int i = 0; i < histQuantidade[idx]; i++) {
      escreverHistorico("%s%.2f", (i > 0 ? "," : ""), histUmidadePressao[idx][i]);
    }
    escreverHistorico("]}");
  }
  escreverHistorico("]}");

  if (posBlocoHistorico > 0) server.sendContent(blocoHistorico, posBlocoHistorico);
  server.sendContent("");  // fim da resposta em pedacos
}

// GET /historico.csv - o mesmo historico do /historico (RAM, ultimos HIST_TAMANHO pontos de cada
// sensor), em CSV pra abrir no Excel/planilha. So cobre a janela em memoria (12 h no padrao
// atual: HIST_TAMANHO * HIST_INTERVALO_MS) - nao ha cartao SD nem RTC neste firmware de teste,
// entao "segundos_atras" e relativo a agora, nao um horario real.
void handleExportarCSV() {
  server.sendHeader("Content-Disposition", "attachment; filename=historico.csv");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/csv", "");
  server.sendContent("sensor;tipo;segundos_atras;temperatura_C;umidade_pct_ou_pressao_Pa\n");

  char linha[96];
  for (int idx = 0; idx < TOTAL_SENSORES; idx++) {
    int n = histQuantidade[idx];
    for (int i = 0; i < n; i++) {
      unsigned long segAtras = (unsigned long)(n - 1 - i) * (HIST_INTERVALO_MS / 1000);
      snprintf(linha, sizeof(linha), "%s;%s;%lu;%.2f;%.2f\n",
        sensores[idx].nome, nomeTipoSensor(sensores[idx]), segAtras,
        histTemperatura[idx][i], histUmidadePressao[idx][i]);
      server.sendContent(linha);
    }
  }
}

// GET /saida-manual?id=<0|1|2|3>&estado=<0|1> - liga/desliga Estagio 1 (0), Estagio 2 (1),
// Ventoinha 1 (2) ou Ventoinha 2 (3). Estagios e Ventoinha 1 so no modo manual; a Ventoinha 2
// (teste) nos dois modos.
void handleSaidaManual() {
  if (!server.hasArg("id") || !server.hasArg("estado")) {
    server.send(400, "text/plain", "faltando id ou estado");
    return;
  }

  int id = server.arg("id").toInt();
  // Ventoinha 2 (teste) tambem responde no automatico; o resto so no manual
  if (!modoManual && id != 3) {
    server.send(409, "text/plain", "sistema em modo automatico");
    return;
  }
  bool ligar = server.arg("estado").toInt() != 0;

  switch (id) {
    case 0:
    case 1:
      definirEstagio(id, ligar);
      break;
    case 2:
      ventoinhaLigada = ligar;
      break;
    case 3:
      ventoinha2Ligada = ligar;
      break;
    default:
      server.send(400, "text/plain", "id invalido");
      return;
  }

  aplicarSaidas();
  server.send(200, "text/plain", "ok");
}

// GET /modo?manual=<0|1> - troca entre automatico (0) e manual (1).
void handleModo() {
  if (!server.hasArg("manual")) {
    server.send(400, "text/plain", "faltando manual");
    return;
  }
  bool novoManual = server.arg("manual").toInt() != 0;

  // Ao voltar para o automatico, parte de um estado limpo (tudo desligado): assim nunca sobram os
  // dois estagios ligados do manual, e nenhum cronometro antigo.
  if (modoManual && !novoManual) {
    for (int i = 0; i < TOTAL_ESTAGIOS; i++) definirEstagio(i, false);
    ventoinhaLigada = false;
    aplicarSaidas();  // a ventoinha 2 (teste) nao e mexida pela troca de modo
  }

  // Entrar no manual descarta ciclos pendentes: quem mexe na bancada assume o controle, e o
  // automatico nao deve retomar sozinho um ciclo antigo ao voltar.
  if (!modoManual && novoManual) {
    for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
      encerrarCiclo(i);
      cicloEsgotado[i] = false;
      travaTempoMaximo[i] = false;
    }
  }

  modoManual = novoManual;
  server.send(200, "text/plain", "ok");
}

// GET /limites?ligar=&desligar=&temp= - altera e salva os limites do controle automatico.
// So no modo manual, para nao mexer em limite de seguranca com o automatico rodando.
void handleLimites() {
  if (!modoManual) {
    server.send(409, "text/plain", "so e possivel alterar os limites no modo manual");
    return;
  }
  if (!server.hasArg("ligar") || !server.hasArg("desligar") || !server.hasArg("temp")) {
    server.send(400, "text/plain", "faltando ligar, desligar ou temp");
    return;
  }

  float ligar = server.arg("ligar").toFloat();
  float desligar = server.arg("desligar").toFloat();
  float temp = server.arg("temp").toFloat();

  if (ligar < 0 || ligar > 100 || desligar < 0 || desligar > 100) {
    server.send(400, "text/plain", "umidade deve estar entre 0 e 100");
    return;
  }
  if (desligar >= ligar) {
    server.send(400, "text/plain", "umidade de desligar precisa ser menor que a de ligar");
    return;
  }
  if (temp < 0 || temp > 125) {
    server.send(400, "text/plain", "temperatura deve estar entre 0 e 125 C");
    return;
  }

  limiteLigarUmidade = ligar;
  limiteDesligarUmidade = desligar;
  temperaturaMaximaManual = temp;
  preferencias.putFloat("limLigar", ligar);
  preferencias.putFloat("limDesl", desligar);
  preferencias.putFloat("tempMax", temp);
  server.send(200, "text/plain", "ok");
}

// GET /alvo?temp= - temperatura alvo do controle de potencia (topo). Vale em qualquer modo, pra
// ajustar durante um ciclo sem precisar interromper; a emergencia continua fixa no firmware.
void handleAlvo() {
  if (!server.hasArg("temp")) {
    server.send(400, "text/plain", "faltando temp");
    return;
  }
  float alvo = server.arg("temp").toFloat();
  if (alvo < TEMPERATURA_ALVO_MINIMA || alvo > TEMPERATURA_ALVO_MAXIMA) {
    char msg[80];
    snprintf(msg, sizeof(msg), "o alvo deve ficar entre %.0f e %.0f C", TEMPERATURA_ALVO_MINIMA, TEMPERATURA_ALVO_MAXIMA);
    server.send(400, "text/plain", msg);
    return;
  }
  temperaturaAlvo = alvo;
  preferencias.putFloat("tempAlvo", alvo);
  server.send(200, "text/plain", "ok");
}

// ============================================================================
// Atualizacao de firmware por OTA
// ============================================================================

// Pagina de upload do .bin (OTA)
const char* PAGINA_UPDATE =
  "<!DOCTYPE html><html lang='pt'><head><meta charset='UTF-8'>"
  "<meta name='viewport' content='width=device-width, initial-scale=1.0'>"
  "<title>Atualizar firmware</title>"
  "<style>"
  "  body { font-family: Arial, sans-serif; background: #101a2b; color: #eaf1ff;"
  "    display: flex; align-items: center; justify-content: center; min-height: 100vh; margin: 0; }"
  "  .card { background: rgba(255,255,255,0.06); border: 1px solid rgba(255,255,255,0.12);"
  "    border-radius: 20px; padding: 48px 40px; width: 420px; text-align: center; }"
  "  h2 { font-size: 26px; margin: 0 0 12px; }"
  "  input[type='file'] { width: 100%; margin: 20px 0; color: #eaf1ff; font-size: 16px; }"
  "  input[type='submit'] { background: #3b82f6; color: #fff; border: none; border-radius: 10px;"
  "    padding: 16px; width: 100%; font-size: 20px; font-weight: 600; cursor: pointer; }"
  "  a { color: #62c4ff; font-size: 16px; }"
  "</style></head><body>"
  "<div class='card'>"
  "  <h2>Atualizar firmware</h2>"
  "  <p style='font-size:16px; color:#8ea2c7;'>Escolha o .bin gerado pelo PlatformIO</p>"
  "  <form method='POST' action='/update' enctype='multipart/form-data'>"
  "    <input type='file' name='firmware' accept='.bin'>"
  "    <input type='submit' value='Enviar e atualizar'>"
  "  </form>"
  "  <p style='margin-top:20px;'><a href='/'>&larr; voltar</a></p>"
  "</div></body></html>";

void handleUpdatePagina() {
  server.send(200, "text/html", PAGINA_UPDATE);
}

// Recebe o .bin em pedacos e grava na particao OTA. O envio inteiro acontece dentro de uma volta
// do loop(): as saidas sao desligadas no inicio (nada fica ligado sem controle) e cada pedaco
// recebido avisa o watchdog (WiFi lento no campo passaria dos 30 s). Se falhar, o loop volta e
// aplicarSaidas() restaura o estado.
void handleUpdateUpload() {
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    Serial.printf("OTA: iniciando gravacao de %s\n", upload.filename.c_str());
    for (int i = 0; i < TOTAL_ESTAGIOS; i++) digitalWrite(PINOS_RESISTENCIA[i], LOW);
    digitalWrite(PINO_VENTOINHA, LOW);
    digitalWrite(PINO_VENTOINHA2, LOW);
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      Update.printError(Serial);
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    esp_task_wdt_reset();
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(Serial);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (Update.end(true)) {
      Serial.printf("OTA: gravacao concluida (%u bytes) - reiniciando\n", upload.totalSize);
    } else {
      Update.printError(Serial);
    }
  }
}

// Resposta final do upload: mostra o resultado e, se deu certo, reinicia o ESP e volta para a
// pagina principal depois de 5 s.
void handleUpdateResultado() {
  bool ok = !Update.hasError();

  String pagina =
    "<!DOCTYPE html><html lang='pt'><head><meta charset='UTF-8'>"
    "<meta name='viewport' content='width=device-width, initial-scale=1.0'>"
    "<title>Atualizacao " + String(ok ? "concluida" : "falhou") + "</title>"
    "<style>"
    "  body { font-family: Arial, sans-serif; background: #101a2b; color: #eaf1ff;"
    "    display: flex; align-items: center; justify-content: center; min-height: 100vh; margin: 0; }"
    "  .card { background: rgba(255,255,255,0.06); border: 1px solid rgba(255,255,255,0.12);"
    "    border-radius: 20px; padding: 48px 40px; width: 420px; text-align: center; }"
    "  .icone { font-size: 64px; margin-bottom: 16px; }"
    "  h2 { margin: 0 0 12px; font-size: 26px; }"
    "  p { color: #8ea2c7; font-size: 16px; }"
    "  a { color: #62c4ff; font-size: 16px; }"
    "</style></head><body>"
    "<div class='card'>";

  if (ok) {
    pagina +=
      "  <div class='icone'>&#9989;</div>"
      "  <h2>Atualizacao concluida!</h2>"
      "  <p>Reiniciando...</p>";
  } else {
    pagina +=
      "  <div class='icone'>&#10060;</div>"
      "  <h2>Falha na atualizacao</h2>"
      "  <p>O firmware nao foi gravado. Tente novamente.</p>"
      "  <p style='margin-top:20px;'><a href='/update'>&larr; voltar</a></p>";
  }

  pagina += "</div>";

  if (ok) {
    pagina +=
      "<script>"
      "setTimeout(() => { window.location = '/'; }, 5000);"
      "</script>";
  }

  pagina += "</body></html>";

  server.send(200, "text/html", pagina);
  delay(500);
  if (ok) ESP.restart();
}

// ============================================================================
// LCD 20x4
// ============================================================================

// Escreve uma linha do LCD completando com espacos, para apagar sobra do texto anterior.
void lcdLinha(uint8_t linha, const String &texto) {
  String s = texto;
  while (s.length() < 20) s += ' ';
  if (s.length() > 20) s = s.substring(0, 20);
  lcd.setCursor(0, linha);
  lcd.print(s);
}

void lcdLinhaSensor(uint8_t linha, const Sensor &s) {
  if (!s.ok) {
    lcdLinha(linha, String(s.nome) + ": sem sensor");
  } else if (s.tipo != TIPO_SHT40) {
    lcdLinha(linha, String(s.nome) + " " + String(s.temperatura, 1) + "C");
  } else {
    lcdLinha(linha, String(s.nome) + " " + String(s.temperatura, 1) + "C " +
                    String(s.umidadeOuPressao, 0) + "%");
  }
}

// Linha 0: modo. Linhas 1-2: dois sensores em rodizio. Linha 3: estagios e ventoinha.
// IP e sinal WiFi ficam so na pagina web.
void atualizarLCD() {
  if (millis() - ultimoLcdMs < INTERVALO_LCD_MS) return;
  ultimoLcdMs = millis();

  // sem WiFi a linha 0 mostra o motivo (diagnostico no campo, sem computador)
  if (WiFi.status() == WL_CONNECTED) {
    lcdLinha(0, "Secador - " + String(modoManual ? "MANUAL" : "AUTOMATICO"));
  } else {
    lcdLinha(0, "Sem WiFi - motivo " + String(ultimoMotivoWifi));
  }

  int ultimoLido = (indiceProximoSensor + TOTAL_SENSORES - 1) % TOTAL_SENSORES;
  lcdLinhaSensor(1, sensores[ultimoLido]);
  lcdLinhaSensor(2, sensores[(ultimoLido + 1) % TOTAL_SENSORES]);

  // estagio aquecendo mostra a potencia (ex.: "E1:42%"), parado mostra OFF
  String estado[TOTAL_ESTAGIOS];
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    estado[i] = estagioAquecendo[i] ? String((int)(potencia[i] * 100 + 0.5f)) + "%" : "OFF";
  }
  lcdLinha(3, "E1:" + estado[0] + " E2:" + estado[1] +
              " V:" + String(ventoinhaLigada ? "1" : "0") + String(ventoinha2Ligada ? "1" : "0"));
}

// ============================================================================
// Watchdog
// ============================================================================
// Reinicia o ESP sozinho se o loop() travar (WiFi pendurado, I2C travado, sensor sem responder,
// etc.) por mais de WDT_TIMEOUT_MS sem chamar esp_task_wdt_reset() - importante aqui porque um
// travamento com uma resistencia ligada nao teria mais nenhuma checagem de seguranca rodando.
#define WDT_TIMEOUT_MS 30000

#if ESP_ARDUINO_VERSION_MAJOR >= 3
esp_task_wdt_config_t configuracaoWatchdog = {
  .timeout_ms = WDT_TIMEOUT_MS,
  .idle_core_mask = 0,
  .trigger_panic = true
};
#endif

void inicializarWatchdog() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_deinit();
  if (esp_task_wdt_init(&configuracaoWatchdog) != ESP_OK) {
    // Fallback: alguma build especifica do core 3.x pode nao aceitar o struct - tenta a
    // assinatura antiga (timeout em segundos, bool panico).
    esp_task_wdt_init(WDT_TIMEOUT_MS / 1000, true);
  }
#else
  esp_task_wdt_init(WDT_TIMEOUT_MS / 1000, true);
#endif
  esp_task_wdt_add(NULL);
}

// ============================================================================
// Setup e loop
// ============================================================================

const char* nomeSegurancaWifi(wifi_auth_mode_t modo) {
  switch (modo) {
    case WIFI_AUTH_OPEN: return "aberta";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    default: return "outra";
  }
}

// Quando nao conecta: diz o motivo (rede nao encontrada x senha recusada) e lista as redes que o
// ESP enxerga. Rede ausente da lista = desligada ou em 5 GHz (o ESP32-S3 so ve 2,4 GHz).
void diagnosticarFalhaWifi() {
  wl_status_t status = WiFi.status();
  if (status == WL_NO_SSID_AVAIL) {
    Serial.println("Motivo: rede NAO encontrada (desligada, nome diferente ou em 5 GHz)");
    lcdLinha(2, "Rede nao encontrada");
  } else if (status == WL_CONNECT_FAILED) {
    Serial.println("Motivo: rede encontrada, mas a conexao foi RECUSADA (senha ou tipo de seguranca)");
    lcdLinha(2, "Senha recusada?");
  } else {
    Serial.printf("Motivo: sem resposta a tempo (status %d)\n", status);
    lcdLinha(2, "Confira SSID/senha");
  }

  Serial.println("Redes que o ESP enxerga (nome | sinal | canal | seguranca):");
  int total = WiFi.scanNetworks();
  for (int i = 0; i < total; i++) {
    Serial.printf("  %s | %d dBm | canal %d | %s%s\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i),
                  WiFi.channel(i), nomeSegurancaWifi(WiFi.encryptionType(i)),
                  WiFi.SSID(i) == SSID_HOTSPOT ? "   <-- a rede configurada" : "");
  }
  if (total <= 0) Serial.println("  (nenhuma rede encontrada)");
  WiFi.scanDelete();
}

// Motivo do reinicio em uma palavra (a pagina traduz). "energia" inclui o botao reset e a gravacao
// por USB, que no ESP32-S3 aparecem do mesmo jeito.
const char* lerMotivoReinicio() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "energia";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_TASK_WDT:
    case ESP_RST_INT_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_SW: return "software";
    default: return "outro";
  }
}

void setup() {
  ultimaMudancaEstagioMs[0] = millis();
  ultimaMudancaEstagioMs[1] = millis();

  Serial.begin(115200);
  delay(500);
  motivoReinicio = lerMotivoReinicio();
  Serial.printf("Motivo do reinicio: %s\n", motivoReinicio);
  Wire.begin(40, 41);  // SDA=IO40, SCL=IO41

  inicializarWatchdog();
  ultimoWifiOkMs = millis();  // da a folga inicial de WIFI_TIMEOUT_SEGURANCA_MS pra conectar

  // Limites salvos na NVS (ou os padroes, se nada foi salvo)
  preferencias.begin("secador", false);
  limiteLigarUmidade = preferencias.getFloat("limLigar", PADRAO_LIMITE_LIGAR_UMIDADE);
  limiteDesligarUmidade = preferencias.getFloat("limDesl", PADRAO_LIMITE_DESLIGAR_UMIDADE);
  temperaturaMaximaManual = preferencias.getFloat("tempMax", PADRAO_TEMPERATURA_MAXIMA_MANUAL);
  temperaturaAlvo = constrain(preferencias.getFloat("tempAlvo", PADRAO_TEMPERATURA_ALVO),
                              TEMPERATURA_ALVO_MINIMA, TEMPERATURA_ALVO_MAXIMA);

  // Ciclo em andamento sobrevive a reboot: se o ESP caiu no meio de um ciclo, a prioridade de
  // retomada nao se perde (mas a resistencia em si comeca sempre desligada abaixo, por seguranca -
  // so a prioridade e restaurada).
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    cicloIncompleto[i] = preferencias.getBool(CHAVE_CICLO_INCOMPLETO[i], false);
    segundosCiclo[i] = cicloIncompleto[i] ? preferencias.getUInt(CHAVE_TEMPO_CICLO[i], 0) : 0;
  }
  ciclosRegeneracao = preferencias.getUInt("ciclos", 0);

  // Tudo desligado ao iniciar
  for (int i = 0; i < TOTAL_ESTAGIOS; i++) {
    pinMode(PINOS_RESISTENCIA[i], OUTPUT);
    pinMode(PINOS_LED[i], OUTPUT);
  }
  pinMode(PINO_VENTOINHA, OUTPUT);
  pinMode(PINO_VENTOINHA2, OUTPUT);
  aplicarSaidas();

  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcdLinha(0, "Secador Regen - Teste");
  lcdLinha(1, "Conectando WiFi...");

  Serial.println("=== TESTE WIFI / SERVIDOR (4x SHT40 + BMP180) ===");
  Serial.print("Conectando no hotspot: ");
  Serial.println(SSID_HOTSPOT);

  // Cada desconexao (ou tentativa recusada) chega aqui com o codigo do motivo
  WiFi.onEvent([](WiFiEvent_t evento, WiFiEventInfo_t info) {
    ultimoMotivoWifi = info.wifi_sta_disconnected.reason;
    Serial.printf("[%lu s] WiFi desconectado, motivo %u\n", millis() / 1000, ultimoMotivoWifi);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  WiFi.mode(WIFI_STA);
  WiFi.begin(SSID_HOTSPOT, SENHA_HOTSPOT);
  WiFi.setTxPower(POTENCIA_WIFI);

  unsigned long inicioTentativa = millis();
  const unsigned long TIMEOUT_WIFI_MS = 15000;

  while (WiFi.status() != WL_CONNECTED && (millis() - inicioTentativa) < TIMEOUT_WIFI_MS) {
    delay(500);
    Serial.print(".");
  }

  // O servidor sobe sempre, com ou sem WiFi: se a rede so aparecer depois (energia voltou antes do
  // roteador/hotspot), o ESP reconecta sozinho e a pagina ja responde, sem precisar reiniciar.
  server.on("/", HTTP_GET, handleRaiz);
  server.on("/dados", HTTP_GET, handleDados);
  server.on("/historico", HTTP_GET, handleHistorico);
  server.on("/historico.csv", HTTP_GET, handleExportarCSV);
  server.on("/saida-manual", HTTP_GET, handleSaidaManual);
  server.on("/modo", HTTP_GET, handleModo);
  server.on("/limites", HTTP_GET, handleLimites);
  server.on("/alvo", HTTP_GET, handleAlvo);
  server.on("/update", HTTP_GET, handleUpdatePagina);
  server.on("/update", HTTP_POST, handleUpdateResultado, handleUpdateUpload);
  server.begin();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nConectado!");
    Serial.print("IP do ESP32: ");
    Serial.println(WiFi.localIP());
    Serial.println("Abra esse IP no navegador do PC pra confirmar.");
    Serial.println("Servidor web iniciado na porta 80");
  } else {
    Serial.println("\nFalha ao conectar - confira SSID/senha e se o hotspot esta ligado");
    Serial.println("O ESP continua tentando; a pagina responde assim que a rede conectar.");
    lcdLinha(1, "Falha ao conectar");
    diagnosticarFalhaWifi();
  }
}

void loop() {
  // Sempre, independente do WiFi - so cuida de travamento de codigo de verdade (I2C travado,
  // sensor sem responder, etc.).
  esp_task_wdt_reset();

  bool wifiOk = WiFi.status() == WL_CONNECTED;
  if (wifiOk) ultimoWifiOkMs = millis();
  // O ESP reconecta sozinho na maioria das quedas, mas nem todo motivo dispara a nova tentativa:
  // sem WiFi, tenta de novo a cada 30 s.
  static unsigned long ultimaTentativaWifiMs = 0;
  if (!wifiOk && millis() - ultimaTentativaWifiMs > 30000) {
    ultimaTentativaWifiMs = millis();
    WiFi.reconnect();
  }
  // Sem supervisao externa ha tempo demais: ninguem consegue ver nem desligar uma resistencia pela
  // pagina, entao corta tudo por seguranca e o controle fica parado (nada religa sozinho). Volta ao
  // normal assim que o WiFi reconectar. Antes dos 60 s o controle segue rodando normalmente,
  // inclusive o controle de temperatura.
  bool semSupervisao = !wifiOk && (millis() - ultimoWifiOkMs > WIFI_TIMEOUT_SEGURANCA_MS);

  if (wifiOk) server.handleClient();

  if (millis() - ultimaLeituraMs > INTERVALO_LEITURA_MS) {
    ultimaLeituraMs = millis();
    atualizarProximoSensor();
    if (!semSupervisao) controlarEstagios();
  }

  if (semSupervisao) {
    for (int i = 0; i < TOTAL_ESTAGIOS; i++) definirEstagio(i, false);
    ventoinhaLigada = false;
    ventoinha2Ligada = false;
  }
  aplicarSaidas();  // a cada volta: a resistencia segue a fracao de potencia dentro da janela

  if (millis() - ultimoHistoricoMs > HIST_INTERVALO_MS) {
    ultimoHistoricoMs = millis();
    registrarHistoricoSensores();
  }

  atualizarLCD();
}
