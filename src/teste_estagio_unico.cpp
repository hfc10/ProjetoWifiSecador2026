/*
 * Secador de ar regenerativo - versao de BANCADA (ESP32-S3): entra no hotspot do PC
 *
 * Mesmo controle do secador_rede_propria.cpp (a versao final, que cria a propria rede). Aqui o ESP
 * entra no hotspot WIFI_SSID/WIFI_SENHA de include/credenciais.h, e sem WiFi por 30 min corta tudo.
 *
 * Uma coluna de silica so (sem divisoria), com 8 resistencias em 2 grupos de 4 ("metades", um TRIAC
 * cada) e 4 SHT40 por altura, de baixo pra cima: base (por onde sai o vapor na regeneracao), meio
 * inferior, meio superior e topo. Mais o BMP180 (ambiente) e o LM35 da placa.
 *
 *  - Automatico: um ciclo so, as 2 metades ligando e desligando juntas.
 *      Liga:    qualquer um dos 4 sensores acima do limite de ligar.
 *      Desliga: base abaixo do limite de desligar e nenhum sensor ainda acima do limite de ligar; ou
 *               o tempo maximo de ciclo. Depois do ciclo a ventoinha segue mais alguns minutos.
 *    Cada metade tem o seu controle de potencia (PWM lento) pelo sensor mais alto dela (metade de
 *    baixo = meio inferior, metade de cima = topo), pra segurar a temperatura alvo; a emergencia
 *    corta as duas se QUALQUER sensor passar do limite.
 *  - Manual: liga/desliga cada metade e as ventoinhas pela pagina e ajusta os limites.
 *  - Watchdog (30 s), retomada do ciclo depois de queda de energia, display 20x4, LEDs (amarelo =
 *    aquecendo, vermelho = falha/alerta), pagina web com graficos e atualizacao por OTA (/update).
 *
 * Uso: ajuste a rede/senha em include/credenciais.h e grave por USB
 * (pio run -e teste_estagio_unico -t upload) ou pelo navegador em /update com o .bin gerado por
 * "pio run -e teste_estagio_unico". O IP aparece no Monitor Serial (115200) e no display.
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
#include <esp_attr.h>
#include <lwip/sockets.h>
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
#define PINO_RES_BAIXO 14   // RES_1 (TRIAC): as 4 resistencias da metade de baixo
#define PINO_RES_CIMA 13    // RES_2 (TRIAC): as 4 resistencias da metade de cima
#define PINO_VENTOINHA 12     // RES_3 (TRIAC, Out3) - ventoinha AC
#define PINO_VENTOINHA2 11    // RES_4 (TRIAC, Out4) - segunda ventoinha AC (so manual)
// LEDs da placa (conferido na bancada: GPIO 15 = amarelo, GPIO 16 = vermelho). Ao ligar,
// testarLeds() acende um de cada vez com o nome e o pino no display.
#define PINO_LED_AQUECENDO 15   // amarelo: aceso enquanto aquece
#define PINO_LED_ALARME 16      // vermelho: fixo = FALHA, piscando = ALERTA (ver verificarAlarmes)
#define PINO_TEMP_PLACA 3     // LM35 embutido na placa (analogico)

#define TOTAL_METADES 2      // 0 = metade de baixo, 1 = metade de cima
const int PINOS_RESISTENCIA[TOTAL_METADES] = { PINO_RES_BAIXO, PINO_RES_CIMA };
const char* NOMES_METADE[TOTAL_METADES] = { "Metade de baixo", "Metade de cima" };
// Chaves do ciclo pendente na NVS (os limites, o alvo e a contagem de ciclos tem chaves proprias).
const char* CHAVE_CICLO_INCOMPLETO = "cicloUnico";
const char* CHAVE_TEMPO_CICLO = "tempoCicUni";

// Intervalos (ms)
#define INTERVALO_LEITURA_MS 2000  // le um sensor e executa o controle
#define INTERVALO_LCD_MS 500

// Limites do controle automatico. Os valores em uso ficam nas variaveis abaixo: sao ajustaveis
// pela pagina (modo manual) e salvos na NVS; os PADRAO_* valem so enquanto nada foi salvo.
#define PADRAO_LIMITE_LIGAR_UMIDADE 50       // umidade em qualquer sensor que dispara o aquecimento
#define PADRAO_LIMITE_DESLIGAR_UMIDADE 8     // umidade na base que confirma que secou
#define PADRAO_TEMPERATURA_MAXIMA_MANUAL 50  // corte do manual: sensor de controle de cada metade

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

// Tempo maximo de um ciclo no automatico: se a base nao secar em 4 h (ar que nao renova, ar de fora
// muito umido, sensor da base com problema), encerra sem contar como concluido. O tempo so corre
// com o ciclo rodando e fica salvo na NVS a cada 10 min: queda de energia no meio nao zera a conta.
#define TEMPO_MAXIMO_CICLO_S (4UL * 3600UL)  // na bancada o ciclo leva ~1-2 h
#define INTERVALO_SALVAR_TEMPO_CICLO_S 600

// Pos-ventilacao: a ventoinha continua ligada esse tempo depois que o ciclo termina, pra tirar o
// vapor que sobrou nos espacos entre os graos. No teste de bancada a agua no ar caiu 25-40% nos
// primeiros minutos; depois de ~10 min a umidade comecou a subir (o ar da sala entra por cima e a
// silica, ja esfriando, volta a absorver). 6 min fica antes disso.
#define TEMPO_POS_VENTILACAO_MS (6UL * 60UL * 1000UL)

// ============================================================================
// Estado do sistema
// ============================================================================

WebServer server(80);
LiquidCrystal_I2C lcd(0x27, 20, 4);
BMP180I2C sensorBMP(ENDERECO_BMP180);
Preferences preferencias;

// false = automatico (controlarCiclo() decide); true = manual (a pagina decide)
bool modoManual = false;

float limiteLigarUmidade = PADRAO_LIMITE_LIGAR_UMIDADE;
float limiteDesligarUmidade = PADRAO_LIMITE_DESLIGAR_UMIDADE;
float temperaturaMaximaManual = PADRAO_TEMPERATURA_MAXIMA_MANUAL;

float temperaturaAlvo = PADRAO_TEMPERATURA_ALVO;

// metadeAquecendo = grupo de resistencias em uso (no automatico as 2 juntas durante o ciclo; no
// manual cada uma pelo seu botao). A resistencia em si segue potencia[] dentro da janela (no manual
// a potencia e sempre 100%).
bool metadeAquecendo[TOTAL_METADES] = { false, false };
unsigned long ultimaMudancaAquecimentoMs = 0;  // millis() de quando o aquecimento ligou ou desligou
float potencia[TOTAL_METADES] = { 0, 0 };         // 0 a 1, aplicada na janela atual
float integralPotencia[TOTAL_METADES] = { 0, 0 }; // parte lenta (integral) do controle
bool emergencia[TOTAL_METADES] = { false, false }; // topo passou de TEMPERATURA_EMERGENCIA
float taxaSubida[TOTAL_METADES] = { 0, 0 };       // C/s do topo no ultimo minuto (pra previsao)
float tempRefTaxa[TOTAL_METADES] = { 0, 0 };
unsigned long msRefTaxa[TOTAL_METADES] = { 0, 0 };
unsigned long inicioJanelaMs = 0;
unsigned long ultimoControlePotenciaMs = 0;
bool ventoinhaLigada = false;
bool ventoinha2Ligada = false;   // ventoinha de teste: so a pagina liga (nos dois modos); o automatico nao mexe

// "Ciclo em andamento" (um so, das 2 metades juntas): vira true quando o automatico liga e so volta
// a false quando o ciclo conclui. Salvo na NVS: se o ESP reiniciar no meio (queda de energia), o
// ciclo e retomado, sem depender de algum sensor estar umido de novo. As resistencias em si nunca
// voltam ligadas sozinhas no boot (metadeAquecendo comeca sempre desligado, de proposito); so essa
// marca sobrevive. Entrar no modo manual apaga a marca.
bool cicloIncompleto = false;

// Tempo do ciclo atual (s), somado enquanto aquece no automatico; salvo na NVS junto com o ciclo em
// andamento. Zera ao comecar um ciclo novo e ao terminar.
float segundosCiclo = 0;
// Ultimo ciclo encerrado por TEMPO_MAXIMO_CICLO_S (aviso na pagina ate o proximo ciclo).
bool cicloEsgotado = false;
// Depois de encerrar pelo tempo maximo so volta a ligar quando nenhum sensor estiver acima do limite
// de ligar. Sem isso, com a silica ainda umida religaria na hora, em ciclos de 4 h.
bool travaTempoMaximo = false;
// Pos-ventilacao em andamento (ver TEMPO_POS_VENTILACAO_MS). Nao vai pra NVS: se o ESP reiniciar
// nesse meio tempo, a ventoinha so fica desligada uns minutos antes.
bool posVentilando = false;
unsigned long inicioPosVentilacaoMs = 0;

// Ultimo ciclo terminado, pro display: quanto durou, a base no fim, se esgotou o tempo e ha quanto
// tempo foi. Sem relogio (RTC): o "ha quanto tempo" conta os minutos com o secador ligado e e salvo
// na NVS a cada INTERVALO_SALVAR_DESDE_CICLO_MS, entao sobrevive a queda de energia (o tempo
// desligado nao conta). UINT32_MAX = ainda nao houve ciclo nesta placa.
#define INTERVALO_SALVAR_DESDE_CICLO_MS (10UL * 60UL * 1000UL)
uint32_t duracaoUltimoCicloS = 0;          // 0 = nenhum ciclo ainda
float umidadeBaseFimCiclo = NAN;           // base de baixo quando o ciclo terminou
bool ultimoCicloEsgotou = false;           // terminou pelo tempo maximo (nao secou)
uint32_t minutosDesdeCicloBase = UINT32_MAX;
unsigned long referenciaDesdeCicloMs = 0;
unsigned long ultimoSalvarDesdeCicloMs = 0;

uint32_t minutosDesdeUltimoCiclo() {
  if (minutosDesdeCicloBase == UINT32_MAX) return UINT32_MAX;
  return minutosDesdeCicloBase + (millis() - referenciaDesdeCicloMs) / 60000UL;
}

void registrarFimDeCiclo(uint32_t duracaoS, float umidadeBase, bool esgotou) {
  duracaoUltimoCicloS = duracaoS > 0 ? duracaoS : 1;
  umidadeBaseFimCiclo = umidadeBase;
  ultimoCicloEsgotou = esgotou;
  minutosDesdeCicloBase = 0;
  referenciaDesdeCicloMs = millis();
  ultimoSalvarDesdeCicloMs = millis();
  preferencias.putUInt("durUltCic", duracaoUltimoCicloS);
  preferencias.putBool("esgUltCic", esgotou);
  preferencias.putUInt("minDesdeCic", 0);
}

// Chamada no loop: grava o "ha quanto tempo" de vez em quando (pouca escrita na flash).
void salvarTempoDesdeCiclo() {
  if (minutosDesdeCicloBase == UINT32_MAX) return;
  if (millis() - ultimoSalvarDesdeCicloMs < INTERVALO_SALVAR_DESDE_CICLO_MS) return;
  ultimoSalvarDesdeCicloMs = millis();
  preferencias.putUInt("minDesdeCic", minutosDesdeUltimoCiclo());
}

// Ciclos de regeneracao concluidos (base secou no automatico). Chave "ciclos" da NVS: os dois
// firmwares (bancada e rede propria) continuam a mesma contagem na mesma placa.
uint32_t ciclosRegeneracao = 0;
// Referencia de vida util da silica (valor de exemplo, ate ter o numero real do fabricante). So
// aparece na pagina; o controle nao usa.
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

// Etapa em que o programa estava, gravada numa memoria que sobrevive ao reinicio por watchdog/panic
// (RTC_NOINIT: num liga-desliga de energia vem lixo, por isso tem assinatura e so e lida quando o
// motivo e watchdog ou panic). Mostra no rodape do display, no Serial e em /dados ("etapaReinicio")
// onde o loop travou.
enum EtapaPrograma : uint32_t {
  ETAPA_LOOP, ETAPA_REDE, ETAPA_SENSORES, ETAPA_CONTROLE, ETAPA_LCD,
  ETAPA_PAGINA, ETAPA_DADOS, ETAPA_HISTORICO, ETAPA_CSV, ETAPA_COMANDO, ETAPA_UPDATE, TOTAL_ETAPAS
};
const char* NOMES_ETAPA[TOTAL_ETAPAS] = {
  "loop", "rede", "sensores", "controle", "lcd",
  "pagina", "dados", "historico", "csv", "comando", "update"
};
#define ASSINATURA_ETAPA 0xE7A00000UL
RTC_NOINIT_ATTR uint32_t etapaAtual;
#define MARCAR(etapa) (etapaAtual = ASSINATURA_ETAPA | (uint32_t)(etapa))
const char* etapaWatchdog = "";  // preenchida no setup quando o reinicio foi por watchdog/panic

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

// Posicao dos SHT40 em sensores[], de baixo pra cima (usada pela logica de controle e pela pagina).
// A base e por onde sai o vapor na regeneracao: e o ultimo ponto a secar e decide o fim do ciclo.
enum IndiceSensor { S_BASE, S_MEIO_INFERIOR, S_MEIO_SUPERIOR, S_TOPO };
// Sensor que dosa a potencia de cada metade: o mais alto dela (o ar quente desce, entao e o mais
// perto das resistencias e o primeiro a esquentar).
const int SENSOR_CONTROLE[TOTAL_METADES] = { S_MEIO_INFERIOR, S_TOPO };

// O canal 3 e 7 do multiplexador nao esta disponivel na placa.
// O LM35 da placa (GPIO3, analogico) e lido direto no ADC, sem o mux; so tem temperatura.
Sensor sensores[] = {
  {"Base",          0, TIPO_SHT40,  NAN, NAN, false},
  {"Meio inferior", 1, TIPO_SHT40,  NAN, NAN, false},
  {"Meio superior", 2, TIPO_SHT40,  NAN, NAN, false},
  {"Topo",          4, TIPO_SHT40,  NAN, NAN, false},
  {"Ambiente - BMP180",       6, TIPO_BMP180, NAN, NAN, false},
  {"Placa Eletronica - LM35", 0, TIPO_LM35,   NAN, NAN, false},
};
const int TOTAL_SENSORES = sizeof(sensores) / sizeof(sensores[0]);
int indiceProximoSensor = 0;
// Vira true depois que o rodizio leu todos os sensores uma vez (~12 s apos ligar). Antes disso o
// automatico nao liga nada: um sensor ainda nao lido parece "sem leitura".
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

// Le um sensor por vez, em rodizio, para nao travar o loop lendo todos de uma vez. Com alguma
// metade aquecendo, uma leitura sim e outra nao vai pro sensor de controle dela (a cada ~4 s em vez
// de ~12 s): e a temperatura que o controle de potencia e os cortes acompanham.
void atualizarProximoSensor() {
  static bool vezDoTopo = false;
  static int proximoTopo = 0;
  vezDoTopo = !vezDoTopo;
  if (vezDoTopo) {
    for (int k = 0; k < TOTAL_METADES; k++) {
      int i = (proximoTopo + k) % TOTAL_METADES;
      if (metadeAquecendo[i]) {
        lerSensor(sensores[SENSOR_CONTROLE[i]]);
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
// Controle das metades, do ciclo e da ventoinha
// ============================================================================

bool leitoAquecendo();

// Liga/desliga uma metade e zera o controle de potencia dela. Quando o aquecimento como um todo liga
// ou desliga, marca o horario (pra "ha Xmin" na pagina). Chamar de novo com o mesmo valor nao mexe
// em nada.
void definirMetade(int i, bool valor) {
  if (metadeAquecendo[i] == valor) return;
  bool antes = leitoAquecendo();
  metadeAquecendo[i] = valor;
  if (leitoAquecendo() != antes) ultimaMudancaAquecimentoMs = millis();
  // potencia: manual liga direto em 100%; o automatico calcula no proximo controle (ate 2 s)
  potencia[i] = (valor && modoManual) ? 1.0f : 0.0f;
  integralPotencia[i] = 0;
  emergencia[i] = false;
  taxaSubida[i] = 0;
  msRefTaxa[i] = 0;  // a velocidade de subida recomeca a ser medida
}

bool leitoAquecendo() {
  for (int i = 0; i < TOTAL_METADES; i++) {
    if (metadeAquecendo[i]) return true;
  }
  return false;
}

// Liga ou desliga as 2 metades juntas (no automatico elas nunca ficam diferentes).
void definirLeito(bool valor) {
  for (int i = 0; i < TOTAL_METADES; i++) definirMetade(i, valor);
}

// Algum dos 4 SHT40 (com leitura valida) acima do limite de ligar.
bool algumSensorUmido() {
  const int IDX[] = { S_BASE, S_MEIO_INFERIOR, S_MEIO_SUPERIOR, S_TOPO };
  for (int k = 0; k < 4; k++) {
    const Sensor &s = sensores[IDX[k]];
    if (s.ok && s.umidadeOuPressao > limiteLigarUmidade) return true;
  }
  return false;
}

// Maior temperatura entre os 4 SHT40 com leitura valida (NAN se nenhum leu). O ar quente desce pela
// silica e leva calor pra baixo: a emergencia olha todos, nao so os topos que dosam a potencia.
float temperaturaMaximaLeito() {
  const int IDX[] = { S_BASE, S_MEIO_INFERIOR, S_MEIO_SUPERIOR, S_TOPO };
  float maior = NAN;
  for (int k = 0; k < 4; k++) {
    const Sensor &s = sensores[IDX[k]];
    if (s.ok && (isnan(maior) || s.temperatura > maior)) maior = s.temperatura;
  }
  return maior;
}

// Ciclo concluido: base de baixo (saida do vapor, a ultima a secar com o ar descendo) abaixo do
// limite de desligar, e nenhum outro sensor ainda acima do limite de ligar (ex.: ciclo que comecou
// pelo topo umido com a base ja seca nao termina na hora, so quando o topo tambem secar).
bool leitoSeco() {
  const Sensor &base = sensores[S_BASE];
  return base.ok && base.umidadeOuPressao < limiteDesligarUmidade && !algumSensorUmido();
}

// Grava o ciclo em andamento (marca + tempo) na NVS.
void salvarCiclo() {
  preferencias.putBool(CHAVE_CICLO_INCOMPLETO, cicloIncompleto);
  preferencias.putUInt(CHAVE_TEMPO_CICLO, (uint32_t)segundosCiclo);
}

// Ciclo terminou ou foi descartado: apaga a marca e zera o tempo.
void encerrarCiclo() {
  cicloIncompleto = false;
  segundosCiclo = 0;
  salvarCiclo();
}

// Escreve nos pinos o estado atual. Chamada a cada volta do loop(): cada resistencia fica ligada
// so a fracao potencia[] de cada janela de JANELA_POTENCIA_MS. Os LEDs ficam com atualizarLeds().
void aplicarSaidas() {
  unsigned long agora = millis();
  if (agora - inicioJanelaMs >= JANELA_POTENCIA_MS) inicioJanelaMs = agora;
  unsigned long dentroDaJanela = agora - inicioJanelaMs;
  for (int i = 0; i < TOTAL_METADES; i++) {
    bool ligada = metadeAquecendo[i] && dentroDaJanela < (unsigned long)(potencia[i] * JANELA_POTENCIA_MS);
    digitalWrite(PINOS_RESISTENCIA[i], ligada ? HIGH : LOW);
  }
  digitalWrite(PINO_VENTOINHA, ventoinhaLigada ? HIGH : LOW);
  digitalWrite(PINO_VENTOINHA2, ventoinha2Ligada ? HIGH : LOW);
}

// Corte de seguranca do modo MANUAL (teste de bancada): resistencia ligada pelo botao desliga se
// o sensor de controle da metade passar de temperaturaMaximaManual, caso o operador esqueca de
// desligar. No automatico
// quem cuida da temperatura e o controle de potencia (atualizarPotencia).
void aplicarCorteManual() {
  if (!modoManual) return;
  for (int i = 0; i < TOTAL_METADES; i++) {
    if (!metadeAquecendo[i]) continue;
    const Sensor &topo = sensores[SENSOR_CONTROLE[i]];
    if (topo.ok && topo.temperatura > temperaturaMaximaManual) definirMetade(i, false);
  }
}

// Potencia da metade i no automatico, pela temperatura do sensor de controle dela
// (SENSOR_CONTROLE: meio inferior pra metade de baixo, topo pra metade de cima):
//  - proporcional sobre a temperatura PREVISTA (atual + velocidade de subida x TEMPO_PREVISAO_S):
//    potencia maxima ate alvo - BANDA, caindo ate 0 no alvo; reduz antes de chegar;
//  - integral lenta sobre a temperatura atual, que acerta a potencia que segura o alvo;
//  - limitada a POTENCIA_MAXIMA.
// Sem leitura do topo a metade nao aquece. Emergencia: QUALQUER um dos 4 sensores acima de
// TEMPERATURA_EMERGENCIA corta a metade ate todos cairem abaixo do alvo (chamada pras 2 metades
// no mesmo controle, entao as duas cortam juntas).
void atualizarPotencia(int i, float dtSeg) {
  if (!metadeAquecendo[i]) { potencia[i] = 0; return; }
  if (modoManual) { potencia[i] = 1.0f; return; }  // manual: liga direto (aplicarCorteManual protege)

  const Sensor &topo = sensores[SENSOR_CONTROLE[i]];
  if (!topo.ok) { potencia[i] = 0; return; }

  float maisQuente = temperaturaMaximaLeito();  // inclui o proprio topo (ok acima)
  if (maisQuente >= TEMPERATURA_EMERGENCIA) emergencia[i] = true;
  else if (emergencia[i] && maisQuente < temperaturaAlvo) emergencia[i] = false;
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

// Controle automatico: um ciclo so, as 2 metades (8 resistencias) sempre juntas.
//  - Liga: primeiro um ciclo incompleto (o ESP reiniciou no meio dele - fica salvo na NVS). Senao,
//    qualquer um dos 4 sensores acima do limite de ligar. Com a silica toda junta, aquecer so uma
//    metade so muda a agua de lugar (a metade fria reabsorve o vapor da quente): por isso juntas.
//  - No meio, cada metade e dosada pelo topo dela pra segurar a temperatura alvo (atualizarPotencia).
//    Temperatura nao encerra o ciclo: acima do alvo a potencia so cai, e acima da emergencia vai a
//    zero ate esfriar.
//  - Desliga: leitoSeco() (base de baixo seca e nenhum sensor acima do limite de ligar) = ciclo
//    concluido; ou TEMPO_MAXIMO_CICLO_S = encerrado sem concluir (so religa depois que nenhum sensor
//    estiver acima do limite de ligar).
//  - A ventoinha liga enquanto estiver aquecendo ou com ciclo incompleto, e continua mais
//    TEMPO_POS_VENTILACAO_MS depois que o ciclo termina.
// So considera sensores com leitura valida (ok): sensor ausente nunca liga nada.
// No modo manual so roda o corte do manual; cada metade liga pelo seu botao.
void controlarCiclo() {
  unsigned long agora = millis();
  float dtSeg = ultimoControlePotenciaMs ? (agora - ultimoControlePotenciaMs) / 1000.0f : 0.0f;
  ultimoControlePotenciaMs = agora;

  if (modoManual) {
    aplicarCorteManual();
    for (int i = 0; i < TOTAL_METADES; i++) atualizarPotencia(i, dtSeg);
    return;
  }

  // Trava do tempo maximo: solta quando nenhum sensor estiver mais acima do limite de ligar
  if (travaTempoMaximo && !algumSensorUmido()) travaTempoMaximo = false;

  if (leitoAquecendo()) {
    // 1) Desligamento (concluido ou tempo maximo)
    bool concluido = leitoSeco();
    bool tempoEsgotado = segundosCiclo >= TEMPO_MAXIMO_CICLO_S;
    if (concluido || tempoEsgotado) {
      definirLeito(false);
      registrarFimDeCiclo((uint32_t)segundosCiclo,
                          sensores[S_BASE].ok ? sensores[S_BASE].umidadeOuPressao : NAN, !concluido);
      encerrarCiclo();
      posVentilando = true;  // nos dois casos sobra vapor quente no leito
      inicioPosVentilacaoMs = agora;
      if (concluido) {
        ciclosRegeneracao++;  // ciclo concluido: conta pra vida util da silica
        preferencias.putUInt("ciclos", ciclosRegeneracao);
      } else {
        cicloEsgotado = true;
        travaTempoMaximo = true;
      }
    }
  } else if (leituraInicialCompleta) {
    // 2) Partida, so depois que todos os sensores ja foram lidos desde que o ESP ligou
    //    (ver leituraInicialCompleta)
    if (cicloIncompleto && leitoSeco()) encerrarCiclo();  // reboot quase no fim: nada a retomar
    bool retomar = cicloIncompleto;
    bool novo = !cicloIncompleto && !travaTempoMaximo && algumSensorUmido();
    if (retomar || novo) {
      definirLeito(true);
      // Ciclo retomado continua contando o tempo de antes; ciclo novo comeca do zero.
      if (novo) {
        cicloIncompleto = true;
        segundosCiclo = 0;
        cicloEsgotado = false;
        salvarCiclo();
      }
    }
  }

  // 3) Potencia de cada metade, tempo do ciclo e ventoinha (as saidas sao escritas no loop, por
  //    aplicarSaidas)
  for (int i = 0; i < TOTAL_METADES; i++) atualizarPotencia(i, dtSeg);
  if (leitoAquecendo()) {
    float antes = segundosCiclo;
    // limitado: depois de uma pausa (sem WiFi, OTA) o dtSeg vem grande e nao e tempo de ciclo
    segundosCiclo += min(dtSeg, 10.0f);
    if ((uint32_t)(segundosCiclo / INTERVALO_SALVAR_TEMPO_CICLO_S) !=
        (uint32_t)(antes / INTERVALO_SALVAR_TEMPO_CICLO_S)) {
      salvarCiclo();
    }
  }
  // pos-ventilacao acaba no tempo, ou antes se um ciclo novo comecar (a ventoinha segue pelo ciclo)
  if (posVentilando && (agora - inicioPosVentilacaoMs >= TEMPO_POS_VENTILACAO_MS || leitoAquecendo())) {
    posVentilando = false;
  }
  ventoinhaLigada = leitoAquecendo() || cicloIncompleto || posVentilando;
}

// ============================================================================
// Rotas da pagina
// ============================================================================

// Envio de respostas grandes sem travar o loop. O TCP do ESP guarda ~5,7 KB por conexao. Depois de
// ~2,5 h ligado o /historico (pedido pela pagina a cada 30 s) passa disso, e se o aparelho para de
// responder no meio (PC que entra em repouso, celular que bloqueia ou sai da rede) cada escrita do
// WiFiClient espera ate 10 s, 3 escritas por pedaco: o loop parava 30 s ou mais e o watchdog
// reiniciava o ESP (visto na bancada: uma vez por dia, ~4-5 h depois de ligar). Agora cada pedaco so
// e escrito se o socket aceitar dados em ate ESPERA_ENVIO_MS; senao a resposta e abandonada (a pagina
// pede de novo no proximo ciclo). Quando o socket aceita, cabem pelo menos ~2,8 KB: pedacos de ate
// 2 KB vao inteiros, sem esperar.
#define ESPERA_ENVIO_MS 2000
#define TAMANHO_PEDACO_PAGINA 2048
bool respostaAbortada = false;

bool clienteAceitaDados() {
  if (respostaAbortada) return false;
  esp_task_wdt_reset();
  WiFiClient cliente = server.client();
  int fd = cliente.fd();
  if (fd < 0 || !cliente.connected()) {
    respostaAbortada = true;
    return false;
  }
  fd_set conjunto;
  FD_ZERO(&conjunto);
  FD_SET(fd, &conjunto);
  struct timeval espera = { ESPERA_ENVIO_MS / 1000, (ESPERA_ENVIO_MS % 1000) * 1000 };
  if (select(fd + 1, NULL, &conjunto, NULL, &espera) <= 0) {
    respostaAbortada = true;
    // Fecha a conexao (shutdown, sem close: o WiFiClient ainda e dono do socket). Sem isso o
    // WebServer, ao terminar o handler, ainda manda o fim da resposta em pedacos (_finalizeResponse)
    // e essas escritas esperariam os mesmos 10 s cada; com o socket fechado elas falham na hora.
    shutdown(fd, SHUT_RDWR);
    Serial.println("Envio abandonado: o aparelho parou de receber");
    return false;
  }
  return true;
}

// Manda um pedaco (tamanho 0 = fim da resposta em pedacos) se o aparelho estiver recebendo.
void enviarPedaco(const char* dados, size_t tamanho) {
  if (clienteAceitaDados()) server.sendContent(dados, tamanho);
}

// Pagina principal: include/pagina_web.h (mesmo visual do painel Modbus). Vai direto da flash em
// pedacos (a pagina tem ~120 KB), cada um so quando o aparelho estiver recebendo (ver enviarPedaco).
void handleRaiz() {
  MARCAR(ETAPA_PAGINA);
  respostaAbortada = false;
  const size_t total = sizeof(PAGINA_HTML) - 1;  // ESP32: a flash e lida direto (PROGMEM e so atributo)
  server.setContentLength(total);
  server.send(200, "text/html", "");
  for (size_t pos = 0; pos < total && !respostaAbortada; pos += TAMANHO_PEDACO_PAGINA) {
    enviarPedaco(PAGINA_HTML + pos, min((size_t)TAMANHO_PEDACO_PAGINA, total - pos));
  }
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
  MARCAR(ETAPA_DADOS);
  char json[2048];
  int pos = 0;

  pos += snprintf(json + pos, sizeof(json) - pos,
    "{\"modoManual\":%s,\"limites\":{\"ligar\":%.1f,\"desligar\":%.1f,\"temp\":%.1f,\"alvo\":%.1f},\"sensores\":[",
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

  // Ciclo (um so, das 2 metades juntas). desdeSeg: desde que o aquecimento ligou ou desligou;
  // tempoSeg: tempo do ciclo em andamento (sobrevive a reboot); pendente: ciclo a retomar;
  // esgotado: ultimo ciclo encerrado pelo tempo maximo; posVentilacaoSeg: quanto falta da
  // ventilacao depois do ciclo (0 = nao esta ventilando); ultimo*: o ultimo ciclo terminado
  // (ultimoHaMin = -1: ainda nao houve ciclo nesta placa).
  unsigned long restaVentilacao = 0;
  if (posVentilando) {
    unsigned long passado = millis() - inicioPosVentilacaoMs;
    if (passado < TEMPO_POS_VENTILACAO_MS) restaVentilacao = (TEMPO_POS_VENTILACAO_MS - passado) / 1000;
  }
  uint32_t haMin = minutosDesdeUltimoCiclo();
  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"ciclo\":{\"aquecendo\":%s,\"desdeSeg\":%lu,\"pendente\":%s,\"tempoSeg\":%lu,\"esgotado\":%s,"
    "\"posVentilacaoSeg\":%lu,\"ultimoDuracaoSeg\":%lu,\"ultimoHaMin\":%ld},",
    boolJson(leitoAquecendo()), (millis() - ultimaMudancaAquecimentoMs) / 1000, boolJson(cicloIncompleto),
    (unsigned long)segundosCiclo, boolJson(cicloEsgotado), restaVentilacao,
    (unsigned long)duracaoUltimoCicloS, haMin == UINT32_MAX ? -1L : (long)haMin);

  // Metades. potencia: % da janela em que o grupo fica ligado agora (0 em emergencia ou sem leitura).
  pos += snprintf(json + pos, sizeof(json) - pos, "\"metades\":[");
  for (int i = 0; i < TOTAL_METADES; i++) {
    pos += snprintf(json + pos, sizeof(json) - pos,
      "%s{\"nome\":\"%s\",\"ligada\":%s,\"potencia\":%d,\"emergencia\":%s}",
      (i > 0 ? "," : ""), NOMES_METADE[i], boolJson(metadeAquecendo[i]),
      metadeAquecendo[i] ? (int)(potencia[i] * 100 + 0.5f) : 0, boolJson(emergencia[i]));
  }
  pos += snprintf(json + pos, sizeof(json) - pos, "],\"ciclos\":%lu,", (unsigned long)ciclosRegeneracao);

  // Referencias do controle: a pagina desenha o termometro, as linhas dos graficos e o anel de
  // ciclos com elas (nao com valores fixos no HTML). tempReliga = alvo, tempCorte = emergencia.
  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"referencias\":{\"tempCorte\":%.1f,\"tempReliga\":%.1f,\"ciclosMaximos\":%d,\"tempoMaximoCicloSeg\":%lu},",
    TEMPERATURA_EMERGENCIA, temperaturaAlvo, CICLOS_MAXIMOS_SILICA, (unsigned long)TEMPO_MAXIMO_CICLO_S);

  pos += snprintf(json + pos, sizeof(json) - pos,
    "\"ip\":\"%s\",\"rssi\":%d,\"uptime\":%lu,\"reinicio\":\"%s\",\"etapaReinicio\":\"%s\",\"compilado\":\"%s %s\"}",
    WiFi.localIP().toString().c_str(), WiFi.RSSI(), millis() / 1000, motivoReinicio, etapaWatchdog,
    __DATE__, __TIME__);  // data/hora da compilacao: mostra na pagina qual firmware esta gravado

  server.send(200, "application/json", json);
}

// GET /historico - series de temperatura e umidade/pressao de cada sensor, para os graficos.
// Com o historico cheio (360 pontos x 6 sensores) o JSON passa de 25 KB, entao ele vai em pedacos
// de ate 1 KB em vez de montado inteiro num buffer.
static char blocoHistorico[1024];
static int posBlocoHistorico = 0;

void escreverHistorico(const char* formato, ...) {
  if (respostaAbortada) return;
  if (posBlocoHistorico > (int)sizeof(blocoHistorico) - 128) {
    enviarPedaco(blocoHistorico, posBlocoHistorico);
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
  MARCAR(ETAPA_HISTORICO);
  respostaAbortada = false;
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

  if (posBlocoHistorico > 0) enviarPedaco(blocoHistorico, posBlocoHistorico);
  enviarPedaco("", 0);  // fim da resposta em pedacos
}

// GET /historico.csv - o mesmo historico do /historico (RAM, ultimos HIST_TAMANHO pontos de cada
// sensor), em CSV pra abrir no Excel/planilha. So cobre a janela em memoria (12 h no padrao
// atual: HIST_TAMANHO * HIST_INTERVALO_MS) - nao ha cartao SD nem RTC neste firmware de teste,
// entao "segundos_atras" e relativo a agora, nao um horario real.
void handleExportarCSV() {
  MARCAR(ETAPA_CSV);
  respostaAbortada = false;
  server.sendHeader("Content-Disposition", "attachment; filename=historico.csv");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/csv", "");
  posBlocoHistorico = 0;  // usa o mesmo bloco do /historico: pedacos de ~1 KB pelo envio seguro
  escreverHistorico("sensor;tipo;segundos_atras;temperatura_C;umidade_pct_ou_pressao_Pa\n");
  for (int idx = 0; idx < TOTAL_SENSORES; idx++) {
    int n = histQuantidade[idx];
    for (int i = 0; i < n; i++) {
      unsigned long segAtras = (unsigned long)(n - 1 - i) * (HIST_INTERVALO_MS / 1000);
      escreverHistorico("%s;%s;%lu;%.2f;%.2f\n",
        sensores[idx].nome, nomeTipoSensor(sensores[idx]), segAtras,
        histTemperatura[idx][i], histUmidadePressao[idx][i]);
    }
  }
  if (posBlocoHistorico > 0) enviarPedaco(blocoHistorico, posBlocoHistorico);
  enviarPedaco("", 0);  // fim da resposta em pedacos
}

// GET /saida-manual?id=<0|1|2|3>&estado=<0|1> - liga/desliga a metade de baixo (0), a metade de
// cima (1), a Ventoinha 1 (2) ou a Ventoinha 2 (3). Metades e Ventoinha 1 so no modo manual; a Ventoinha 2
// (teste) nos dois modos.
void handleSaidaManual() {
  MARCAR(ETAPA_COMANDO);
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
      definirMetade(id, ligar);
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
  MARCAR(ETAPA_COMANDO);
  if (!server.hasArg("manual")) {
    server.send(400, "text/plain", "faltando manual");
    return;
  }
  bool novoManual = server.arg("manual").toInt() != 0;

  // Ao voltar para o automatico, parte de um estado limpo (tudo desligado): assim nunca sobram os
  // metades ligadas do manual, e nenhum cronometro antigo.
  if (modoManual && !novoManual) {
    for (int i = 0; i < TOTAL_METADES; i++) definirMetade(i, false);
    ventoinhaLigada = false;
    aplicarSaidas();  // a ventoinha 2 (teste) nao e mexida pela troca de modo
  }

  // Entrar no manual descarta ciclos pendentes: quem mexe na bancada assume o controle, e o
  // automatico nao deve retomar sozinho um ciclo antigo ao voltar.
  if (!modoManual && novoManual) {
    encerrarCiclo();
    cicloEsgotado = false;
    travaTempoMaximo = false;
    posVentilando = false;  // no manual a ventoinha e do operador
  }

  modoManual = novoManual;
  server.send(200, "text/plain", "ok");
}

// GET /limites?ligar=&desligar=&temp= - altera e salva os limites do controle automatico.
// So no modo manual, para nao mexer em limite de seguranca com o automatico rodando.
void handleLimites() {
  MARCAR(ETAPA_COMANDO);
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
  MARCAR(ETAPA_COMANDO);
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
  MARCAR(ETAPA_UPDATE);
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    Serial.printf("OTA: iniciando gravacao de %s\n", upload.filename.c_str());
    for (int i = 0; i < TOTAL_METADES; i++) digitalWrite(PINOS_RESISTENCIA[i], LOW);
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

// Rodape: IP no hotspot (o IP pode mudar; assim da pra achar a pagina sem computador). Sem WiFi
// vira alarme, com o codigo do motivo (wifi_err_reason_t: 201 = rede nao encontrada, 202 = senha).
int itensRede(String itens[], int n) {
  if (WiFi.status() == WL_CONNECTED) itens[n++] = "IP " + WiFi.localIP().toString();
  return n;
}
bool alertaRede() {
  return WiFi.status() != WL_CONNECTED;
}
String textoAlertaRede() {
  return "ALERTA sem WiFi " + String(ultimoMotivoWifi);
}

// Tela do secador. Linhas 0-2 mudam com a situacao (repouso, regenerando, ventilando, manual);
// a linha 3 (rodape) alterna a cada INTERVALO_RODAPE_MS entre a rede e os ciclos feitos, e com
// alarme ativo alterna so entre os alarmes. Detalhe de cada sensor fica na pagina web.
#define INTERVALO_RODAPE_MS 3000
#define TEMPERATURA_PLACA_ALERTA 70.0f   // LM35 da placa (caixa no sol, ventilacao ruim)

// "1h52"
String duracaoHM(uint32_t seg) {
  char b[12];
  snprintf(b, sizeof(b), "%luh%02lu", (unsigned long)(seg / 3600), (unsigned long)((seg / 60) % 60));
  return b;
}

// "25min", "3h", "4d"; "--" sem referencia
String haQuanto(uint32_t minutos) {
  if (minutos == UINT32_MAX) return "--";
  if (minutos < 60) return String(minutos) + "min";
  if (minutos < 48UL * 60UL) return String(minutos / 60) + "h";
  return String(minutos / (24UL * 60UL)) + "d";
}

String tempCurta(const Sensor &s) {
  return s.ok ? String((int)lroundf(s.temperatura)) : String("--");
}

String umidCurta(const Sensor &s) {
  return s.ok ? String((int)lroundf(s.umidadeOuPressao)) + "%" : String("--");
}

// texto a esquerda e a direita na mesma linha de 20
String alinhar(const String &esq, const String &dir) {
  String r = esq;
  while (r.length() + dir.length() < 20) r += ' ';
  return r + dir;
}

// Alarmes ativos, primeiro as falhas:
//  - FALHA = algo nao funciona (LED vermelho fixo): temperatura de emergencia, sensor sem leitura,
//    placa quente;
//  - ALERTA = funciona, mas precisa de atencao (LED vermelho piscando): ultimo ciclo esgotou o tempo
//    sem secar, sem WiFi (so no hotspot).
// O texto vai pro rodape do display. Com lista == nullptr so marca falha/alerta (pro LED, a cada volta
// do loop, sem montar texto).
void verificarAlarmes(String *lista, int maximo, int &n, bool &falha, bool &alerta) {
  n = 0;
  falha = false;
  alerta = false;
  auto marcar = [&](bool ehFalha) -> bool {  // true = montar o texto
    if (ehFalha) falha = true; else alerta = true;
    return lista != nullptr && n < maximo;
  };

  if (emergencia[0] || emergencia[1]) {
    if (marcar(true)) lista[n++] = "FALHA temp. >" + String((int)TEMPERATURA_EMERGENCIA) + "C";
  }
  if (leituraInicialCompleta) {
    const int IDX[] = { S_BASE, S_MEIO_INFERIOR, S_MEIO_SUPERIOR, S_TOPO };
    const char* NOME[] = { "base", "meio inf", "meio sup", "topo" };
    for (int k = 0; k < 4; k++) {
      if (!sensores[IDX[k]].ok && marcar(true)) lista[n++] = String("FALHA sens. ") + NOME[k];
    }
  }
  for (int i = 0; i < TOTAL_SENSORES; i++) {
    const Sensor &s = sensores[i];
    if (s.tipo == TIPO_LM35 && s.ok && s.temperatura >= TEMPERATURA_PLACA_ALERTA) {
      if (marcar(true)) lista[n++] = "FALHA placa " + String((int)s.temperatura) + "C";
    }
  }
  if (cicloEsgotado) {
    if (marcar(false)) lista[n++] = "ALERTA ciclo esgotou";
  }
  if (alertaRede()) {
    if (marcar(false)) lista[n++] = textoAlertaRede();
  }
}

// LEDs, a cada volta do loop: amarelo aceso enquanto aquece (automatico ou manual); vermelho fixo
// com FALHA, piscando (1 Hz) com ALERTA. Falha tem prioridade.
void atualizarLeds() {
  int n;
  bool falha, alerta;
  verificarAlarmes(nullptr, 0, n, falha, alerta);
  bool piscaAceso = (millis() / 500) % 2 == 0;
  digitalWrite(PINO_LED_AQUECENDO, leitoAquecendo() ? HIGH : LOW);
  digitalWrite(PINO_LED_ALARME, (falha || (alerta && piscaAceso)) ? HIGH : LOW);
}

// Teste dos LEDs ao ligar: acende um de cada vez, com o nome e o pino no display, pra conferir se a
// cor bate (ver PINO_LED_AQUECENDO / PINO_LED_ALARME).
void testarLeds() {
  const int PINOS[] = { PINO_LED_AQUECENDO, PINO_LED_ALARME };
  const char* NOMES[] = { "Teste LED AMARELO", "Teste LED VERMELHO" };
  for (int k = 0; k < 2; k++) {
    lcdLinha(1, NOMES[k]);
    lcdLinha(2, "(GPIO " + String(PINOS[k]) + ")");
    digitalWrite(PINOS[k], HIGH);
    delay(2000);
    digitalWrite(PINOS[k], LOW);
    esp_task_wdt_reset();
  }
  lcdLinha(1, "");
  lcdLinha(2, "");
}

String rodape() {
  unsigned long vez = millis() / INTERVALO_RODAPE_MS;
  String alarmes[8];
  int na;
  bool falha, alerta;
  verificarAlarmes(alarmes, 8, na, falha, alerta);
  if (na > 0) return alarmes[vez % na];
  String itens[4];
  int n = itensRede(itens, 0);
  itens[n++] = "Ciclos feitos: " + String(ciclosRegeneracao);
  if (etapaWatchdog[0]) itens[n++] = String("Reinicio WDT: ") + etapaWatchdog;
  return itens[vez % n];
}

void atualizarLCD() {
  if (millis() - ultimoLcdMs < INTERVALO_LCD_MS) return;
  ultimoLcdMs = millis();

  const Sensor &controleBaixo = sensores[SENSOR_CONTROLE[0]];
  const Sensor &controleCima = sensores[SENSOR_CONTROLE[1]];
  const Sensor &base = sensores[S_BASE];
  String l0, l1, l2;

  if (modoManual) {
    l0 = "MANUAL (pela pagina)";
    l1 = String("Baixo ") + (metadeAquecendo[0] ? "ON " : "OFF") + "  Cima " + (metadeAquecendo[1] ? "ON" : "OFF");
    l2 = String("Vent ") + (ventoinhaLigada ? "ON " : "OFF") + "  T " + tempCurta(controleBaixo) + "/" +
         tempCurta(controleCima) + "C";
  } else if (leitoAquecendo()) {
    // T e Pot: metade de baixo / metade de cima (T = sensor de controle de cada uma)
    l0 = alinhar("REGENERANDO", duracaoHM((uint32_t)segundosCiclo));
    l1 = "T " + tempCurta(controleBaixo) + "/" + tempCurta(controleCima) + "C  Pot " +
         String((int)(potencia[0] * 100 + 0.5f)) + "/" + String((int)(potencia[1] * 100 + 0.5f)) + "%";
    l2 = "Base " + umidCurta(base) + " (fim " + String((int)lroundf(limiteDesligarUmidade)) + "%)";
  } else if (posVentilando) {
    unsigned long passado = millis() - inicioPosVentilacaoMs;
    unsigned long resta = passado < TEMPO_POS_VENTILACAO_MS ? (TEMPO_POS_VENTILACAO_MS - passado) / 1000 : 0;
    char relogio[8];
    snprintf(relogio, sizeof(relogio), "%lu:%02lu", resta / 60, resta % 60);
    l0 = alinhar("VENTILANDO", relogio);
    l1 = ultimoCicloEsgotou ? "Ciclo esgotou tempo" : "Ciclo concluido";
    l2 = "Durou " + duracaoHM(duracaoUltimoCicloS) +
         (isnan(umidadeBaseFimCiclo) ? String("") : "  Base " + String((int)lroundf(umidadeBaseFimCiclo)) + "%");
  } else {
    l0 = "AUTOMATICO   Repouso";
    // sensor mais umido x limite de ligar: quanto falta pra regenerar
    float maior = NAN;
    const int IDX[] = { S_BASE, S_MEIO_INFERIOR, S_MEIO_SUPERIOR, S_TOPO };
    for (int k = 0; k < 4; k++) {
      const Sensor &s = sensores[IDX[k]];
      if (s.ok && (isnan(maior) || s.umidadeOuPressao > maior)) maior = s.umidadeOuPressao;
    }
    if (!leituraInicialCompleta) l1 = "Lendo sensores...";
    else if (isnan(maior)) l1 = "Umid --";
    else l1 = "Umid " + String((int)lroundf(maior)) + "% liga a " + String((int)lroundf(limiteLigarUmidade)) + "%";
    if (duracaoUltimoCicloS == 0) l2 = "Nenhum ciclo ainda";
    else l2 = "Ultimo " + duracaoHM(duracaoUltimoCicloS) + " ha " + haQuanto(minutosDesdeUltimoCiclo());  // "Ultimo 1h52 ha 25min"
  }

  lcdLinha(0, l0);
  lcdLinha(1, l1);
  lcdLinha(2, l2);
  lcdLinha(3, rodape());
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
  ultimaMudancaAquecimentoMs = millis();

  Serial.begin(115200);
  delay(500);
  motivoReinicio = lerMotivoReinicio();
  Serial.printf("Motivo do reinicio: %s\n", motivoReinicio);
  bool reinicioPorTravamento = strcmp(motivoReinicio, "watchdog") == 0 || strcmp(motivoReinicio, "panic") == 0;
  if (reinicioPorTravamento && (etapaAtual & 0xFFF00000UL) == ASSINATURA_ETAPA &&
      (etapaAtual & 0xFFFFFUL) < TOTAL_ETAPAS) {
    etapaWatchdog = NOMES_ETAPA[etapaAtual & 0xFFFFFUL];
    Serial.printf("Travou na etapa: %s\n", etapaWatchdog);
  }
  MARCAR(ETAPA_LOOP);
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
  cicloIncompleto = preferencias.getBool(CHAVE_CICLO_INCOMPLETO, false);
  segundosCiclo = cicloIncompleto ? preferencias.getUInt(CHAVE_TEMPO_CICLO, 0) : 0;
  ciclosRegeneracao = preferencias.getUInt("ciclos", 0);
  duracaoUltimoCicloS = preferencias.getUInt("durUltCic", 0);
  ultimoCicloEsgotou = preferencias.getBool("esgUltCic", false);
  minutosDesdeCicloBase = preferencias.getUInt("minDesdeCic", UINT32_MAX);
  referenciaDesdeCicloMs = millis();
  ultimoSalvarDesdeCicloMs = millis();

  // Tudo desligado ao iniciar
  for (int i = 0; i < TOTAL_METADES; i++) {
    pinMode(PINOS_RESISTENCIA[i], OUTPUT);
  }
  pinMode(PINO_VENTOINHA, OUTPUT);
  pinMode(PINO_LED_AQUECENDO, OUTPUT);
  pinMode(PINO_LED_ALARME, OUTPUT);
  pinMode(PINO_VENTOINHA2, OUTPUT);
  aplicarSaidas();

  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcdLinha(0, "Secador Regenerativo");
  testarLeds();
  lcdLinha(1, "Conectando WiFi...");

  Serial.println("=== SECADOR REGENERATIVO - BANCADA / HOTSPOT (4x SHT40 + BMP180, 8 resistencias) ===");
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
  MARCAR(ETAPA_REDE);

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
    MARCAR(ETAPA_SENSORES);
    atualizarProximoSensor();
    MARCAR(ETAPA_CONTROLE);
    if (!semSupervisao) controlarCiclo();
  }

  if (semSupervisao) {
    for (int i = 0; i < TOTAL_METADES; i++) definirMetade(i, false);
    ventoinhaLigada = false;
    ventoinha2Ligada = false;
  }
  aplicarSaidas();  // a cada volta: a resistencia segue a fracao de potencia dentro da janela

  if (millis() - ultimoHistoricoMs > HIST_INTERVALO_MS) {
    ultimoHistoricoMs = millis();
    registrarHistoricoSensores();
  }

  MARCAR(ETAPA_LCD);
  atualizarLeds();
  atualizarLCD();
  MARCAR(ETAPA_LOOP);
  salvarTempoDesdeCiclo();
}
