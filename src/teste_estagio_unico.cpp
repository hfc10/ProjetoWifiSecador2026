/*
 * Secador de ar regenerativo - versao de BANCADA (ESP32-S3): entra no hotspot do PC
 *
 * Mesmo controle do secador_rede_propria.cpp (a versao final, que cria a propria rede). Aqui o ESP
 * entra no hotspot WIFI_SSID/WIFI_SENHA de include/credenciais.h, e sem WiFi por 30 min corta tudo.
 *
 * Uma coluna de silica so (sem divisoria), com 8 resistencias em 2 grupos de 4 ("metades", um TRIAC
 * cada) e 4 SHT40 por altura, de baixo pra cima: base (por onde sai o vapor na regeneracao), meio
 * inferior, meio superior e topo. Mais o BMP180 (no tubo que vai pro transformador) e o LM35 da placa.
 *
 *  - Automatico: um ciclo so, as 2 metades ligando e desligando juntas.
 *      Liga:    um dos 2 sensores do meio acima do limite de ligar (o topo fica fora: o ar de fora
 *               entra direto nele e ele marca mais umidade que a silica).
 *      Desliga: base abaixo do limite de desligar e nenhum sensor do meio ainda acima do limite de
 *               ligar; ou
 *               o tempo maximo de ciclo. Depois do ciclo a ventoinha segue mais alguns minutos.
 *    Cada metade tem o seu controle de potencia (PWM lento) pelo sensor mais alto dela (metade de
 *    baixo = meio inferior, metade de cima = topo), pra segurar a temperatura alvo; a emergencia
 *    corta as duas se QUALQUER sensor passar do limite.
 *  - Manual: liga/desliga cada metade e as ventoinhas pela pagina e ajusta os limites.
 *  - Trava por pressao: no automatico, com o transformador puxando ar pelo tubo (BMP180 no tubo), a
 *    regeneracao para e o ciclo fica pendente (ver processarPressaoTubo e bloqueioPressao).
 *  - Watchdog (30 s), retomada do ciclo depois de queda de energia, display 20x4 com 3 telas (botao
 *    TELA, IO4), autoteste (botao TESTE, IO5), LEDs (amarelo = ciclo / manual, vermelho = falha /
 *    alerta), pagina web com graficos e atualizacao por OTA (/update).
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
#define PINO_LED_AQUECENDO 15   // amarelo: fixo = ciclo em andamento, piscando = manual/autoteste
#define PINO_LED_ALARME 16      // vermelho: fixo = FALHA, piscando = ALERTA (ver verificarAlarmes)
#define PINO_TEMP_PLACA 3     // LM35 embutido na placa (analogico)
// Botoes (por enquanto nos 2 primeiros previstos na placa). Fecham pro GND ao apertar, com o pull-up
// interno; se o botao da placa for pro 3,3 V, trocar BOTAO_APERTADO pra HIGH (usa o pull-down).
#define PINO_BOTAO_TELA 4         // TELA: cada toque passa a tela do display
#define PINO_BOTAO_AUTOTESTE 5    // TESTE: segurar 3 s inicia o autoteste; um toque cancela
#define BOTAO_APERTADO LOW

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
#define PADRAO_LIMITE_LIGAR_UMIDADE 50       // umidade num sensor do meio que dispara o aquecimento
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

// Autoteste em andamento (ver executarAutoteste): o automatico fica parado e a pagina nao mexe nas
// saidas enquanto ele roda.
bool autotesteAtivo = false;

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
// Reinicio por travamento (watchdog/panic) ou queda de tensao (brownout): ALERTA (LED vermelho
// piscando) ate alguem ver a tela de alarmes e passar pra proxima com o botao TELA.
bool alertaReinicio = false;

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
  {"Tubo do transformador - BMP180", 6, TIPO_BMP180, NAN, NAN, false},  // ver processarPressaoTubo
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

#define S_TUBO 4  // indice do BMP180 do tubo do transformador em sensores[]
void processarPressaoTubo();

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
  if (indiceProximoSensor == S_TUBO) processarPressaoTubo();
  indiceProximoSensor = (indiceProximoSensor + 1) % TOTAL_SENSORES;
  if (indiceProximoSensor == 0) leituraInicialCompleta = true;
}

// ============================================================================
// Pressao do tubo do transformador (BMP180) e a trava do automatico
// ============================================================================
// O BMP180 fica numa caixinha vedada sobre um furo no tubo que vai pro transformador, acima da
// valvula. Quando o transformador PUXA ar, a pressao no tubo cai abaixo da do ambiente ate a valvula
// abrir; regenerando nessa hora, o vapor quente iria pro transformador. Por isso, no AUTOMATICO, a
// regeneracao fica travada enquanto ele puxa (ver bloqueioPressao e controlarCiclo): resistencias e
// ventoinha desligadas e o ciclo pendente, retomado quando liberar. No manual a trava nao atua (so
// aviso); o autoteste respeita (ver executarAutoteste).
//
// >>> VALORES PRA AJUSTAR DEPOIS DE MEDIR (aqui e no secador_rede_propria.cpp): <<<
//     LIMITE_TRAVA_PRESSAO_PA (trava abaixo de -limite; libera acima de -limite/2),
//     LEITURAS_PARA_TRAVAR, TEMPO_LIBERAR_TRAVA_MS, MINUTOS_REFERENCIA_PRESSAO,
//     TOLERANCIA_REFERENCIA_SALVA_PA e TEMPO_MAXIMO_TRAVA_MS, logo abaixo.
// Sem sensor no ambiente, a referencia e a propria pressao do tubo: a media dos ultimos
// MINUTOS_REFERENCIA_PRESSAO minutos (uma media por minuto). Ela acompanha a variacao do tempo
// (horas), nao a puxada (minutos). Desvio = pressao agora - referencia.
//  - Trava: desvio abaixo de -LIMITE_TRAVA_PRESSAO_PA em LEITURAS_PARA_TRAVAR leituras seguidas;
//    libera depois de TEMPO_LIBERAR_TRAVA_MS com o desvio acima de -LIMITE/2. Enquanto travado (ou
//    com leitura abaixo do limite ainda sem confirmar) a referencia fica congelada: nao aprende a
//    pressao da puxada. (No codigo, "travariaPressao" = transformador puxando, em qualquer modo.)
//  - Sem referencia pronta (1a hora) ou sem leitura do tubo, o automatico tambem nao regenera.
//  - A referencia vai pra NVS a cada INTERVALO_SALVAR_REFERENCIA_MS (nao enquanto travaria). Ao
//    ligar, a 1a leitura e comparada com a salva:
//      * a menos de TOLERANCIA_REFERENCIA_SALVA_PA: a salva ja vale (queda rapida de energia, OTA);
//      * LIMITE_TRAVA_PRESSAO_PA ou mais ABAIXO: o transformador esta puxando - trava na hora,
//        com a salva congelada como referencia (sem isso a referencia nova aprenderia a pressao da
//        puxada e, 1 h depois, liberaria com ele ainda puxando);
//      * qualquer outra diferenca (acima, ou so um pouco abaixo): descarta e forma uma nova.
//  - Seguranca pra nao travar pra sempre: travado por mais de TEMPO_MAXIMO_TRAVA_MS libera, apaga a
//    referencia (pode ser o tempo que mudou durante uma falta de energia longa), forma outra (a
//    regeneracao segue bloqueada nessa 1 h) e deixa um ALERTA ate alguem ver a tela de alarmes.
#define MINUTOS_REFERENCIA_PRESSAO 60
#define LIMITE_TRAVA_PRESSAO_PA 500.0f
#define LEITURAS_PARA_TRAVAR 2
#define TEMPO_LIBERAR_TRAVA_MS (3UL * 60UL * 1000UL)
#define TOLERANCIA_REFERENCIA_SALVA_PA 200.0f
#define INTERVALO_SALVAR_REFERENCIA_MS (10UL * 60UL * 1000UL)
#define TEMPO_MAXIMO_TRAVA_MS (12UL * 3600UL * 1000UL)

float mediasMinutoPressao[MINUTOS_REFERENCIA_PRESSAO];
int quantMediasPressao = 0;        // posicoes validas (enche de 0 em diante; depois e um anel)
int posMediaPressao = 0;           // proxima posicao a gravar
double somaMinutoPressao = 0;
int leiturasMinutoPressao = 0;
unsigned long inicioMinutoPressaoMs = 0;
float referenciaPressao = NAN;     // provisoria ate ficar pronta
bool referenciaPressaoPronta = false;
float desvioPressao = NAN;         // NAN = sem leitura do tubo
bool travariaPressao = false;
int leiturasAbaixoPressao = 0;
unsigned long acimaDesdeMsPressao = 0;
uint32_t vezesTravariaPressao = 0; // desde que o ESP ligou
float referenciaPressaoSalva = NAN;  // da NVS ("presRef"), lida no setup
bool primeiraLeituraPressao = true;
unsigned long ultimoSalvarReferenciaMs = 0;
unsigned long inicioTravaPressaoMs = 0;
uint32_t liberacoesPorTempoPressao = 0;  // travas soltas pelo TEMPO_MAXIMO_TRAVA_MS desde que ligou
bool alertaTravaLonga = false;   // ALERTA ate passar pela tela de alarmes com o botao TELA

void recalcularReferenciaPressao() {
  if (quantMediasPressao == 0) {
    referenciaPressao = NAN;
    return;
  }
  double soma = 0;
  for (int k = 0; k < quantMediasPressao; k++) soma += mediasMinutoPressao[k];
  referenciaPressao = soma / quantMediasPressao;
  if (quantMediasPressao >= MINUTOS_REFERENCIA_PRESSAO) referenciaPressaoPronta = true;
}

// Preenche a lista dos 60 minutos com a referencia salva (ela passa a valer na hora).
void usarReferenciaSalva() {
  for (int k = 0; k < MINUTOS_REFERENCIA_PRESSAO; k++) mediasMinutoPressao[k] = referenciaPressaoSalva;
  quantMediasPressao = MINUTOS_REFERENCIA_PRESSAO;
  posMediaPressao = 0;
  recalcularReferenciaPressao();
}

// Comeca a formar uma referencia do zero (leva MINUTOS_REFERENCIA_PRESSAO).
void descartarReferenciaPressao() {
  quantMediasPressao = 0;
  posMediaPressao = 0;
  referenciaPressao = NAN;
  referenciaPressaoPronta = false;
  somaMinutoPressao = 0;
  leiturasMinutoPressao = 0;
  inicioMinutoPressaoMs = millis();
  leiturasAbaixoPressao = 0;
}

void iniciarTravaPressao(const char *motivo) {
  travariaPressao = true;
  inicioTravaPressaoMs = millis();
  acimaDesdeMsPressao = 0;
  vezesTravariaPressao++;
  Serial.printf("Pressao do tubo: TRAVADO (%s, desvio %.0f Pa)\n", motivo, desvioPressao);
}

void adicionarMediaMinutoPressao(float media) {
  mediasMinutoPressao[posMediaPressao] = media;
  posMediaPressao = (posMediaPressao + 1) % MINUTOS_REFERENCIA_PRESSAO;
  if (quantMediasPressao < MINUTOS_REFERENCIA_PRESSAO) quantMediasPressao++;
  recalcularReferenciaPressao();
}

// ----------------------------------------------------------------------------
// Tendencia da pressao do tubo (1a derivada): calculo e estado (o uso no controle e a fase 2, abaixo)
// ----------------------------------------------------------------------------
// A cada minuto entra a media das leituras daquele minuto (todas, inclusive travado: a referencia
// congela, a tendencia nao). A inclinacao e a reta de minimos quadrados pelas ultimas
// JANELA_TENDENCIA_MIN medias, com o tempo real de cada uma (x em minutos, y em Pa):
//   inclinacao = soma((x - xm) * (y - ym)) / soma((x - xm)^2) * 60   ->  Pa/h
// Estado calculado do transformador (o primeiro que valer, de cima pra baixo):
//   PUXANDO    trava da pressao ativa
//   CALCULANDO menos de JANELA_TENDENCIA_MIN minutos de leitura
//   ESFRIANDO  inclinacao <= -LIMITE_INCLINACAO_PA_H por MINUTOS_CONFIRMAR_TENDENCIA minutos seguidos
//   AQUECENDO  inclinacao >= +LIMITE_INCLINACAO_PA_H por MINUTOS_CONFIRMAR_TENDENCIA minutos seguidos
//              (ESFRIANDO/AQUECENDO so saem quando a inclinacao voltar pra menos da metade do limite)
//   EXPELINDO  depois de AQUECENDO, parou de subir tendo subido NIVEL_EXPELINDO_PA ou mais (parado em
//              cima); sai quando confirmar outro estado ou perder metade da subida
//   ESTAVEL    nenhum dos outros
// Antecipacao: quando a trava dispara pela puxada, se o estado passou por ESFRIANDO nas ultimas
// JANELA_ANTECIPACAO_MS, guarda quantos minutos antes a tendencia avisou; senao conta uma trava
// sem aviso. E o numero que decide se vale usar a tendencia no controle (fase 2).
// >>> VALORES PRA AJUSTAR DEPOIS DE MEDIR (aqui e no secador_rede_propria.cpp) <<<
#define JANELA_TENDENCIA_MIN 15
#define LIMITE_INCLINACAO_PA_H 150.0f
#define MINUTOS_CONFIRMAR_TENDENCIA 5
#define NIVEL_EXPELINDO_PA 300.0f
#define JANELA_ANTECIPACAO_MS (6UL * 3600UL * 1000UL)

#define TUBO_CALCULANDO 0
#define TUBO_ESTAVEL 1
#define TUBO_AQUECENDO 2
#define TUBO_EXPELINDO 3
#define TUBO_ESFRIANDO 4
#define TUBO_PUXANDO 5
const char* NOMES_ESTADO_TUBO[] = { "calculando", "estavel", "aquecendo", "expelindo", "esfriando", "puxando" };
const char* CURTOS_ESTADO_TUBO[] = { "calc.", "ESTAVEL", "AQUECE", "EXPELE", "ESFRIA", "PUXANDO" };

float mediasTendencia[JANELA_TENDENCIA_MIN];
unsigned long temposTendenciaMs[JANELA_TENDENCIA_MIN];
int quantMediasTendencia = 0;      // posicoes validas (enche de 0 em diante; depois e um anel)
int posMediasTendencia = 0;        // proxima posicao a gravar (com o anel cheio, a mais antiga)
double somaMinutoTendencia = 0;
int leiturasMinutoTendencia = 0;
float inclinacaoPressao = NAN;     // Pa/h; NAN = calculando
int estadoTubo = TUBO_CALCULANDO;
unsigned long estadoSeguroDesdeMs = 0;  // desde quando esta em ESTAVEL/AQUECENDO/EXPELINDO
int minutosCaindo = 0;             // minutos seguidos com inclinacao <= -limite
int minutosSubindo = 0;            // minutos seguidos com inclinacao >= +limite
bool esfriandoMarcado = false;     // passou por ESFRIANDO e ainda nao travou
unsigned long inicioEsfriandoMs = 0;
float pressaoInicioSubida = NAN;   // onde a subida comecou (ver atualizarEstadoTubo)
int antecipacaoMin = -1;           // ultima antecipacao (min); -1 = nenhuma ainda
uint32_t travasComAviso = 0;       // desde que o ESP ligou
uint32_t travasSemAviso = 0;

// Reta de minimos quadrados pelas medias da janela; resultado em Pa/h.
void calcularInclinacaoPressao() {
  if (quantMediasTendencia < JANELA_TENDENCIA_MIN) {
    inclinacaoPressao = NAN;
    return;
  }
  int inicio = posMediasTendencia;
  unsigned long t0 = temposTendenciaMs[inicio];
  double somaX = 0, somaY = 0;
  for (int k = 0; k < JANELA_TENDENCIA_MIN; k++) {
    int i = (inicio + k) % JANELA_TENDENCIA_MIN;
    somaX += (temposTendenciaMs[i] - t0) / 60000.0;
    somaY += mediasTendencia[i];
  }
  double xm = somaX / JANELA_TENDENCIA_MIN;
  double ym = somaY / JANELA_TENDENCIA_MIN;
  double num = 0, den = 0;
  for (int k = 0; k < JANELA_TENDENCIA_MIN; k++) {
    int i = (inicio + k) % JANELA_TENDENCIA_MIN;
    double dx = (temposTendenciaMs[i] - t0) / 60000.0 - xm;
    num += dx * (mediasTendencia[i] - ym);
    den += dx * dx;
  }
  inclinacaoPressao = den > 0 ? num / den * 60.0 : NAN;
}

void adicionarMediaMinutoTendencia(float media, unsigned long agora) {
  mediasTendencia[posMediasTendencia] = media;
  temposTendenciaMs[posMediasTendencia] = agora;
  posMediasTendencia = (posMediasTendencia + 1) % JANELA_TENDENCIA_MIN;
  if (quantMediasTendencia < JANELA_TENDENCIA_MIN) quantMediasTendencia++;
  calcularInclinacaoPressao();
  if (isnan(inclinacaoPressao)) {
    minutosCaindo = 0;
    minutosSubindo = 0;
  } else {
    minutosCaindo = inclinacaoPressao <= -LIMITE_INCLINACAO_PA_H ? minutosCaindo + 1 : 0;
    minutosSubindo = inclinacaoPressao >= LIMITE_INCLINACAO_PA_H ? minutosSubindo + 1 : 0;
  }
}

// Sensor sem leitura: a reta comeca de novo quando ele voltar.
void zerarTendencia() {
  quantMediasTendencia = 0;
  posMediasTendencia = 0;
  somaMinutoTendencia = 0;
  leiturasMinutoTendencia = 0;
  inclinacaoPressao = NAN;
  minutosCaindo = 0;
  minutosSubindo = 0;
  estadoTubo = TUBO_CALCULANDO;
  esfriandoMarcado = false;
  pressaoInicioSubida = NAN;
}

// Ultima media de minuto da tendencia (menos ruido que a leitura solta); NAN se ainda nao tem.
float ultimaMediaTendencia() {
  if (quantMediasTendencia == 0) return NAN;
  return mediasTendencia[(posMediasTendencia + JANELA_TENDENCIA_MIN - 1) % JANELA_TENDENCIA_MIN];
}

// Estados em que o transformador nao esta indo puxar ar
bool estadoSeguro(int estado) {
  return estado == TUBO_ESTAVEL || estado == TUBO_AQUECENDO || estado == TUBO_EXPELINDO;
}

void atualizarEstadoTubo(unsigned long agora) {
  float meioLimite = LIMITE_INCLINACAO_PA_H / 2;
  float pressaoMinuto = ultimaMediaTendencia();
  float subida = isnan(pressaoInicioSubida) ? NAN : pressaoMinuto - pressaoInicioSubida;
  int novo = TUBO_ESTAVEL;
  if (travariaPressao) novo = TUBO_PUXANDO;
  else if (isnan(inclinacaoPressao)) novo = TUBO_CALCULANDO;
  else if (estadoTubo == TUBO_ESFRIANDO && inclinacaoPressao <= -meioLimite) novo = TUBO_ESFRIANDO;
  else if (estadoTubo == TUBO_AQUECENDO && inclinacaoPressao >= meioLimite) novo = TUBO_AQUECENDO;
  else if (minutosCaindo >= MINUTOS_CONFIRMAR_TENDENCIA) novo = TUBO_ESFRIANDO;
  else if (minutosSubindo >= MINUTOS_CONFIRMAR_TENDENCIA) novo = TUBO_AQUECENDO;
  else if (estadoTubo == TUBO_AQUECENDO && subida >= NIVEL_EXPELINDO_PA) novo = TUBO_EXPELINDO;
  else if (estadoTubo == TUBO_EXPELINDO && subida >= NIVEL_EXPELINDO_PA / 2) novo = TUBO_EXPELINDO;
  if (novo == estadoTubo) return;
  // base da subida: a media mais antiga da janela (a subida ja vinha antes de confirmar)
  if (novo == TUBO_AQUECENDO) pressaoInicioSubida = mediasTendencia[posMediasTendencia];
  if (novo == TUBO_ESFRIANDO) {
    esfriandoMarcado = true;
    inicioEsfriandoMs = agora;
  }
  if (novo == TUBO_AQUECENDO || novo == TUBO_EXPELINDO) esfriandoMarcado = false;
  if (estadoSeguro(novo) && !estadoSeguro(estadoTubo)) estadoSeguroDesdeMs = agora;
  estadoTubo = novo;
  Serial.printf("Pressao do tubo: %s (inclinacao %.0f Pa/h, desvio %.0f Pa)\n",
                NOMES_ESTADO_TUBO[novo], inclinacaoPressao, desvioPressao);
}

// Chamada quando a trava dispara pela puxada: a tendencia avisou antes?
void registrarAntecipacao(unsigned long agora) {
  if (esfriandoMarcado && agora - inicioEsfriandoMs <= JANELA_ANTECIPACAO_MS) {
    antecipacaoMin = (int)((agora - inicioEsfriandoMs) / 60000UL);
    travasComAviso++;
    Serial.printf("Pressao do tubo: a tendencia avisou %d min antes da trava\n", antecipacaoMin);
  } else {
    travasSemAviso++;
    Serial.println("Pressao do tubo: trava sem aviso da tendencia");
  }
  esfriandoMarcado = false;
}

// ----------------------------------------------------------------------------
// Tendencia no controle (FASE 2): escolhe a hora de regenerar. So no automatico.
// ----------------------------------------------------------------------------
// A trava de -500 Pa (bloqueioPressao) continua por baixo de tudo, como ultima protecao.
//  - Comecar ou retomar um ciclo (tendenciaPermiteComecar):
//      AQUECENDO / EXPELINDO / ESTAVEL -> na hora (o perigo e so o transformador puxar)
//      ESTAVEL depois de uma pausa  -> so com TEMPO_RETOMAR_APOS_PAUSA_MS seguidos fora de
//                                      ESFRIANDO (evita pausa/retoma com a queda oscilando)
//      ESFRIANDO / CALCULANDO -> espera
//      esperando ha PRAZO_MAXIMO_ESPERA_MS -> comeca em qualquer estado (so a trava segura), pra
//                                silica nao saturar esperando; esse ciclo nao pausa por ESFRIANDO
//  - Regenerando e o estado vira ESFRIANDO: pausa (resistencias desligam, a ventoinha segue
//    TEMPO_POS_VENTILACAO_MS pra tirar o vapor antes da puxada) e o ciclo fica pendente.
// USAR_TENDENCIA_NO_CONTROLE false volta a fase 1 (so medicao).
#define USAR_TENDENCIA_NO_CONTROLE true
#define TEMPO_RETOMAR_APOS_PAUSA_MS (15UL * 60UL * 1000UL)
#define PRAZO_MAXIMO_ESPERA_MS (6UL * 3600UL * 1000UL)

#define PERMITE_NAO 0
#define PERMITE_HORA_BOA 1
#define PERMITE_ESTAVEL 2
#define PERMITE_PRAZO 3

unsigned long esperaTendenciaDesdeMs = 0;  // 0 = nao esta esperando
bool aguardandoTendencia = false;  // automatico querendo regenerar e a tendencia segurando
bool pausadoPorTendencia = false;  // o ciclo pendente foi pausado por ESFRIANDO
bool cicloPorPrazo = false;        // ciclo comecou pelo prazo: nao pausa por ESFRIANDO
uint32_t pausasPorTendencia = 0;   // desde que o ESP ligou
uint32_t partidasPorPrazo = 0;

// Marca desde quando o automatico quer regenerar sem estar aquecendo.
void atualizarEsperaTendencia(unsigned long agora, bool querRegenerar, bool aquecendo) {
  if (!querRegenerar || aquecendo) esperaTendenciaDesdeMs = 0;
  else if (esperaTendenciaDesdeMs == 0) esperaTendenciaDesdeMs = agora ? agora : 1;
}

unsigned long esperaTendenciaMs(unsigned long agora) {
  return esperaTendenciaDesdeMs ? agora - esperaTendenciaDesdeMs : 0;
}

int tendenciaPermiteComecar(unsigned long agora) {
  if (!USAR_TENDENCIA_NO_CONTROLE) return PERMITE_HORA_BOA;
  unsigned long esperando = esperaTendenciaMs(agora);
  if (estadoTubo == TUBO_AQUECENDO || estadoTubo == TUBO_EXPELINDO) return PERMITE_HORA_BOA;
  if (estadoTubo == TUBO_ESTAVEL &&
      (!pausadoPorTendencia || agora - estadoSeguroDesdeMs >= TEMPO_RETOMAR_APOS_PAUSA_MS)) {
    return PERMITE_ESTAVEL;
  }
  if (esperando >= PRAZO_MAXIMO_ESPERA_MS) return PERMITE_PRAZO;
  return PERMITE_NAO;
}

bool tendenciaPedePausa() {
  return USAR_TENDENCIA_NO_CONTROLE && estadoTubo == TUBO_ESFRIANDO && !cicloPorPrazo;
}

// Motivo curto da espera (display e /dados); "" = nao esta esperando
const char* motivoEsperaTendencia() {
  if (!aguardandoTendencia) return "";
  if (estadoTubo == TUBO_ESFRIANDO) return "esfriando";
  if (estadoTubo == TUBO_CALCULANDO) return "tendencia";
  if (estadoTubo == TUBO_PUXANDO) return "puxando";
  return "pausa";  // ESTAVEL esperando TEMPO_RETOMAR_APOS_PAUSA_MS depois de uma pausa
}

// Segundos seguidos fora de ESFRIANDO/PUXANDO/CALCULANDO (0 se nao esta)
unsigned long seguroHaSeg(unsigned long agora) {
  return estadoSeguro(estadoTubo) ? (agora - estadoSeguroDesdeMs) / 1000UL : 0;
}

// Chamada a cada leitura do BMP180 do tubo (rodizio dos sensores: ~12 s, ~24 s aquecendo).
void processarPressaoTubo() {
  const Sensor &tubo = sensores[S_TUBO];
  unsigned long agora = millis();
  if (!tubo.ok) {
    desvioPressao = NAN;
    leiturasAbaixoPressao = 0;
    zerarTendencia();
    return;
  }
  float pressao = tubo.umidadeOuPressao;

  // 1a leitura depois de ligar: compara com a referencia salva (ver o comentario do inicio da secao)
  bool travarAoReligar = false;
  if (primeiraLeituraPressao) {
    primeiraLeituraPressao = false;
    inicioMinutoPressaoMs = agora;
    float diferenca = isnan(referenciaPressaoSalva) ? NAN : pressao - referenciaPressaoSalva;
    if (!isnan(diferenca) && fabsf(diferenca) < TOLERANCIA_REFERENCIA_SALVA_PA) {
      usarReferenciaSalva();
      Serial.printf("Pressao do tubo: referencia salva aproveitada (%.0f Pa)\n", referenciaPressao);
    } else if (!isnan(diferenca) && diferenca <= -LIMITE_TRAVA_PRESSAO_PA) {
      usarReferenciaSalva();
      travarAoReligar = true;
    } else {
      Serial.printf("Pressao do tubo: formando referencia nova (%d min)\n", MINUTOS_REFERENCIA_PRESSAO);
    }
  }

  desvioPressao = isnan(referenciaPressao) ? NAN : pressao - referenciaPressao;
  if (travarAoReligar) iniciarTravaPressao("religou com a pressao bem abaixo da salva");

  // Seguranca: trava longa demais libera e forma uma referencia nova
  if (travariaPressao && agora - inicioTravaPressaoMs >= TEMPO_MAXIMO_TRAVA_MS) {
    travariaPressao = false;
    liberacoesPorTempoPressao++;
    descartarReferenciaPressao();
    preferencias.remove("presRef");  // a salva tambem pode estar errada
    desvioPressao = NAN;
    alertaTravaLonga = true;
    Serial.println("Pressao do tubo: travado ha mais de 12 h - liberado, formando referencia nova");
  }

  // Trava (so com a referencia pronta)
  if (referenciaPressaoPronta) {
    if (desvioPressao < -LIMITE_TRAVA_PRESSAO_PA) leiturasAbaixoPressao++;
    else leiturasAbaixoPressao = 0;
    if (!travariaPressao && leiturasAbaixoPressao >= LEITURAS_PARA_TRAVAR) {
      registrarAntecipacao(agora);
      iniciarTravaPressao("transformador puxando");
    } else if (travariaPressao) {
      if (desvioPressao > -LIMITE_TRAVA_PRESSAO_PA / 2) {
        if (acimaDesdeMsPressao == 0) acimaDesdeMsPressao = agora;
        else if (agora - acimaDesdeMsPressao >= TEMPO_LIBERAR_TRAVA_MS) {
          travariaPressao = false;
          Serial.printf("Pressao do tubo: liberado (desvio %.0f Pa)\n", desvioPressao);
        }
      } else {
        acimaDesdeMsPressao = 0;
      }
    }
  }

  // Media do minuto -> referencia (congelada enquanto travado)
  if (!travariaPressao && leiturasAbaixoPressao == 0) {
    somaMinutoPressao += pressao;
    leiturasMinutoPressao++;
  }
  // ... e -> tendencia (todas as leituras)
  somaMinutoTendencia += pressao;
  leiturasMinutoTendencia++;
  if (agora - inicioMinutoPressaoMs >= 60000UL) {
    inicioMinutoPressaoMs = agora;
    if (leiturasMinutoPressao > 0) adicionarMediaMinutoPressao(somaMinutoPressao / leiturasMinutoPressao);
    somaMinutoPressao = 0;
    leiturasMinutoPressao = 0;
    adicionarMediaMinutoTendencia(somaMinutoTendencia / leiturasMinutoTendencia, agora);
    somaMinutoTendencia = 0;
    leiturasMinutoTendencia = 0;
  }
  atualizarEstadoTubo(agora);

  if (referenciaPressaoPronta && !travariaPressao &&
      agora - ultimoSalvarReferenciaMs >= INTERVALO_SALVAR_REFERENCIA_MS) {
    ultimoSalvarReferenciaMs = agora;
    preferencias.putFloat("presRef", referenciaPressao);
  }
}

// O automatico pode regenerar? Nao com o transformador puxando, sem leitura do tubo ou com a
// referencia ainda se formando (1a hora sem referencia salva, ou depois da seguranca de 12 h).
bool bloqueioPressao() {
  return travariaPressao || !sensores[S_TUBO].ok || !referenciaPressaoPronta;
}

// Motivo curto do bloqueio (display); "" = nao bloqueia
const char* motivoBloqueioPressao() {
  if (!sensores[S_TUBO].ok) return "sem sensor";
  if (travariaPressao) return "tubo puxa";
  if (!referenciaPressaoPronta) return "ref.tubo";
  return "";
}

// "tubo" do /dados (NAN vira null)
int escreverTuboJson(char *destino, size_t tamanho) {
  char pressao[16], referencia[16], desvio[16], inclinacao[16], antecipacao[16];
  const Sensor &tubo = sensores[S_TUBO];
  if (tubo.ok) snprintf(pressao, sizeof(pressao), "%.0f", tubo.umidadeOuPressao); else strcpy(pressao, "null");
  if (!isnan(referenciaPressao)) snprintf(referencia, sizeof(referencia), "%.0f", referenciaPressao); else strcpy(referencia, "null");
  if (!isnan(desvioPressao)) snprintf(desvio, sizeof(desvio), "%.0f", desvioPressao); else strcpy(desvio, "null");
  if (!isnan(inclinacaoPressao)) snprintf(inclinacao, sizeof(inclinacao), "%.0f", inclinacaoPressao); else strcpy(inclinacao, "null");
  if (antecipacaoMin >= 0) snprintf(antecipacao, sizeof(antecipacao), "%d", antecipacaoMin); else strcpy(antecipacao, "null");
  return snprintf(destino, tamanho,
    "\"tubo\":{\"pressaoPa\":%s,\"referenciaPa\":%s,\"desvioPa\":%s,\"referenciaPronta\":%s,"
    "\"minutosReferencia\":%d,\"minutosNecessarios\":%d,\"travaria\":%s,\"vezesTravaria\":%lu,\"limitePa\":%.0f,"
    "\"travaDesdeSeg\":%lu,\"travaMaximaSeg\":%lu,\"liberacoesPorTempo\":%lu,\"bloqueiaRegeneracao\":%s,"
    "\"inclinacaoPaH\":%s,\"estado\":\"%s\",\"limiteInclinacaoPaH\":%.0f,\"minutosTendencia\":%d,"
    "\"janelaTendenciaMin\":%d,\"antecipacaoMin\":%s,\"travasComAviso\":%lu,\"travasSemAviso\":%lu,"
    "\"usaTendencia\":%s,\"aguardandoTendencia\":%s,\"motivoEspera\":\"%s\",\"esperaSeg\":%lu,"
    "\"retomarAposPausaSeg\":%lu,\"seguroHaSeg\":%lu,\"prazoEsperaSeg\":%lu,\"pausadoPorTendencia\":%s,\"cicloPorPrazo\":%s,"
    "\"pausasPorTendencia\":%lu,\"partidasPorPrazo\":%lu},",
    pressao, referencia, desvio, referenciaPressaoPronta ? "true" : "false", quantMediasPressao,
    MINUTOS_REFERENCIA_PRESSAO, travariaPressao ? "true" : "false", (unsigned long)vezesTravariaPressao,
    LIMITE_TRAVA_PRESSAO_PA, travariaPressao ? (millis() - inicioTravaPressaoMs) / 1000UL : 0UL,
    TEMPO_MAXIMO_TRAVA_MS / 1000UL, (unsigned long)liberacoesPorTempoPressao,
    (!modoManual && bloqueioPressao()) ? "true" : "false",
    inclinacao, NOMES_ESTADO_TUBO[estadoTubo], LIMITE_INCLINACAO_PA_H, quantMediasTendencia,
    JANELA_TENDENCIA_MIN, antecipacao, (unsigned long)travasComAviso, (unsigned long)travasSemAviso,
    USAR_TENDENCIA_NO_CONTROLE ? "true" : "false", aguardandoTendencia ? "true" : "false",
    motivoEsperaTendencia(), esperaTendenciaMs(millis()) / 1000UL, TEMPO_RETOMAR_APOS_PAUSA_MS / 1000UL,
    seguroHaSeg(millis()),
    PRAZO_MAXIMO_ESPERA_MS / 1000UL, pausadoPorTendencia ? "true" : "false", cicloPorPrazo ? "true" : "false",
    (unsigned long)pausasPorTendencia, (unsigned long)partidasPorPrazo);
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
float histDesvio[HIST_TAMANHO];  // desvio da pressao do tubo (Pa); NAN = sem leitura/referencia
float histInclinacao[HIST_TAMANHO];  // tendencia da pressao do tubo (Pa/h); NAN = calculando
int histQuantDesvio = 0;           // vale pros dois (gravados juntos)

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
  if (histQuantDesvio == HIST_TAMANHO) {
    memmove(histDesvio, histDesvio + 1, (HIST_TAMANHO - 1) * sizeof(float));
    memmove(histInclinacao, histInclinacao + 1, (HIST_TAMANHO - 1) * sizeof(float));
    histQuantDesvio--;
  }
  histInclinacao[histQuantDesvio] = inclinacaoPressao;
  histDesvio[histQuantDesvio++] = desvioPressao;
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

// Algum dos 2 SHT40 do meio (com leitura valida) acima do limite de ligar. O topo fica fora: o ar
// de fora entra direto nele, e ele marca mais umidade que a silica (ligaria sem precisar). A base
// tambem: ela decide o fim do ciclo.
bool meioUmido() {
  const int IDX[] = { S_MEIO_INFERIOR, S_MEIO_SUPERIOR };
  for (int k = 0; k < 2; k++) {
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
// limite de desligar, e nenhum sensor do meio ainda acima do limite de ligar (ex.: ciclo que comecou
// pelo meio umido com a base ja seca nao termina na hora, so quando o meio tambem secar).
bool leitoSeco() {
  const Sensor &base = sensores[S_BASE];
  return base.ok && base.umidadeOuPressao < limiteDesligarUmidade && !meioUmido();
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
  pausadoPorTendencia = false;
  cicloPorPrazo = false;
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
//    um dos 2 sensores do meio acima do limite de ligar. Com a silica toda junta, aquecer so uma
//    metade so muda a agua de lugar (a metade fria reabsorve o vapor da quente): por isso juntas.
//  - No meio, cada metade e dosada pelo topo dela pra segurar a temperatura alvo (atualizarPotencia).
//    Temperatura nao encerra o ciclo: acima do alvo a potencia so cai, e acima da emergencia vai a
//    zero ate esfriar.
//  - Desliga: leitoSeco() (base de baixo seca e nenhum sensor do meio acima do limite de ligar) = ciclo
//    concluido; ou TEMPO_MAXIMO_CICLO_S = encerrado sem concluir (so religa depois que nenhum sensor
//    estiver acima do limite de ligar).
//  - A ventoinha liga enquanto estiver aquecendo ou com ciclo incompleto, e continua mais
//    TEMPO_POS_VENTILACAO_MS depois que o ciclo termina.
//  - Trava por pressao (bloqueioPressao): transformador puxando ar, tubo sem leitura ou referencia
//    ainda se formando. Desliga resistencias e ventoinha (inclusive na pos-ventilacao, cujo tempo
//    continua correndo), o ciclo fica pendente (o tempo dele nao corre) e nenhum ciclo comeca; ao
//    liberar, o ciclo pendente e retomado.
//  - Tendencia (fase 2, ver tendenciaPermiteComecar): escolhe a hora de comecar/retomar e pausa o
//    ciclo quando o transformador comeca a esfriar. A trava acima continua valendo por baixo.
// So considera sensores com leitura valida (ok): sensor ausente nunca liga nada.
// No modo manual so roda o corte do manual; cada metade liga pelo seu botao.
void controlarCiclo() {
  unsigned long agora = millis();
  float dtSeg = ultimoControlePotenciaMs ? (agora - ultimoControlePotenciaMs) / 1000.0f : 0.0f;
  ultimoControlePotenciaMs = agora;

  if (modoManual) {
    aguardandoTendencia = false;
    aplicarCorteManual();
    for (int i = 0; i < TOTAL_METADES; i++) atualizarPotencia(i, dtSeg);
    return;
  }

  // Trava do tempo maximo: solta quando nenhum sensor do meio estiver mais acima do limite de ligar
  if (travaTempoMaximo && !meioUmido()) travaTempoMaximo = false;

  // Trava por pressao: para de aquecer na hora; cicloIncompleto continua true (ciclo pendente)
  bool travadoPressao = bloqueioPressao();
  if (travadoPressao && leitoAquecendo()) definirLeito(false);

  // Tendencia (fase 2): transformador comecou a esfriar -> pausa antes da puxada. As resistencias
  // desligam e a ventoinha segue TEMPO_POS_VENTILACAO_MS tirando o vapor; o ciclo fica pendente.
  if (!travadoPressao && leitoAquecendo() && tendenciaPedePausa()) {
    definirLeito(false);
    posVentilando = true;
    inicioPosVentilacaoMs = agora;
    pausadoPorTendencia = true;
    pausasPorTendencia++;
    Serial.printf("Tendencia: transformador esfriando (%.0f Pa/h) - regeneracao pausada\n", inclinacaoPressao);
  }
  bool querRegenerar = cicloIncompleto || (!travaTempoMaximo && meioUmido());
  atualizarEsperaTendencia(agora, querRegenerar, leitoAquecendo());
  aguardandoTendencia = false;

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
  } else if (leituraInicialCompleta && !travadoPressao) {
    // 2) Partida, so depois que todos os sensores ja foram lidos desde que o ESP ligou
    //    (ver leituraInicialCompleta) e sem trava por pressao
    if (cicloIncompleto && leitoSeco()) encerrarCiclo();  // reboot quase no fim: nada a retomar
    bool retomar = cicloIncompleto;
    bool novo = !cicloIncompleto && !travaTempoMaximo && meioUmido();
    int permite = (retomar || novo) ? tendenciaPermiteComecar(agora) : PERMITE_NAO;
    aguardandoTendencia = (retomar || novo) && permite == PERMITE_NAO;
    if (permite != PERMITE_NAO) {
      definirLeito(true);
      pausadoPorTendencia = false;
      cicloPorPrazo = permite == PERMITE_PRAZO;
      if (cicloPorPrazo) {
        partidasPorPrazo++;
        Serial.println("Tendencia: prazo de espera vencido - regenerando sem hora boa");
      }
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
  // ventoinha: aquecendo ou ventilando (fim de ciclo ou pausa da tendencia); parada esperando
  ventoinhaLigada = !travadoPressao && (leitoAquecendo() || posVentilando);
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
  static char json[3072];  // static: fora da pilha do loop (o JSON passa de 2 KB)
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

  // Pressao do tubo do transformador e a trava do automatico
  pos += escreverTuboJson(json + pos, sizeof(json) - pos);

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
  // desvio da pressao do tubo, um ponto a cada intervaloSeg (mais antigo primeiro); null = sem referencia
  escreverHistorico("],\"desvioTubo\":[");
  for (int i = 0; i < histQuantDesvio; i++) {
    if (isnan(histDesvio[i])) escreverHistorico("%snull", (i > 0 ? "," : ""));
    else escreverHistorico("%s%.0f", (i > 0 ? "," : ""), histDesvio[i]);
  }
  // tendencia da pressao do tubo (Pa/h), mesmos pontos do desvio; null = calculando
  escreverHistorico("],\"inclinacaoTubo\":[");
  for (int i = 0; i < histQuantDesvio; i++) {
    if (isnan(histInclinacao[i])) escreverHistorico("%snull", (i > 0 ? "," : ""));
    else escreverHistorico("%s%.0f", (i > 0 ? "," : ""), histInclinacao[i]);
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
  for (int i = 0; i < histQuantDesvio; i++) {
    if (isnan(histDesvio[i])) continue;
    unsigned long segAtras = (unsigned long)(histQuantDesvio - 1 - i) * (HIST_INTERVALO_MS / 1000);
    escreverHistorico("Desvio do tubo;Pa;%lu;;%.0f\n", segAtras, histDesvio[i]);
  }
  for (int i = 0; i < histQuantDesvio; i++) {
    if (isnan(histInclinacao[i])) continue;
    unsigned long segAtras = (unsigned long)(histQuantDesvio - 1 - i) * (HIST_INTERVALO_MS / 1000);
    escreverHistorico("Tendencia do tubo;Pa/h;%lu;;%.0f\n", segAtras, histInclinacao[i]);
  }
  if (posBlocoHistorico > 0) enviarPedaco(blocoHistorico, posBlocoHistorico);
  enviarPedaco("", 0);  // fim da resposta em pedacos
}

// GET /saida-manual?id=<0|1|2|3>&estado=<0|1> - liga/desliga a metade de baixo (0), a metade de
// cima (1), a Ventoinha 1 (2) ou a Ventoinha 2 (3). Metades e Ventoinha 1 so no modo manual; a Ventoinha 2
// (teste) nos dois modos.
void handleSaidaManual() {
  MARCAR(ETAPA_COMANDO);
  if (autotesteAtivo) {
    server.send(409, "text/plain", "autoteste em andamento");
    return;
  }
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
  if (autotesteAtivo) {
    server.send(409, "text/plain", "autoteste em andamento");
    return;
  }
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
// Autoteste (botao TESTE, IO5, segurado 3 s)
// ============================================================================
// Confere o que da pra conferir sozinho, uma etapa por vez, com o andamento no display:
//  1. LEDs: amarelo e depois vermelho (confira se acenderam);
//  2. sensores: os 4 SHT40 com leitura;
//  3. ventoinha: liga alguns segundos (confira se gira - nao ha sensor de giro);
//  4. metade de baixo e 5. metade de cima: liga a metade (com a ventoinha) e espera o sensor de
//     controle dela subir AUTOTESTE_SUBIDA_C. Se nao subir em AUTOTESTE_TEMPO_RESISTENCIA_MS:
//     resistencia queimada, TRIAC ou fio solto. Baixo primeiro: o ar quente desce, entao aquecer a
//     de cima antes esquentaria o sensor da de baixo e mascararia o teste dela.
// Enquanto roda, o automatico fica parado (um ciclo em andamento continua depois, de onde parou) e
// a pagina nao mexe nas saidas. Um toque no TESTE cancela; qualquer sensor na emergencia encerra.
// Respeita a pressao do tubo: com o transformador puxando ar ("travaria", ver processarPressaoTubo)
// nao comeca, e se a puxada comecar no meio ele para (aquecer ou ventilar nessa hora mandaria vapor
// pro transformador). Com a referencia ainda se formando (1a hora) ele funciona normal, pra dar pra
// testar na instalacao.
// Metade reprovada vira FALHA (LED vermelho fixo) e so sai quando ESSA metade passar num autoteste:
// teste cancelado, interrompido ou sem leitura do sensor nao mexe no resultado anterior. Fica salva
// na NVS (gravada so quando muda), entao volta depois de queda de energia ou watchdog. Nao bloqueia o
// automatico: so avisa. Sensor sem leitura ja e FALHA pelos alarmes normais.
#define AUTOTESTE_TEMPO_LED_MS 1500
#define AUTOTESTE_TEMPO_VENTOINHA_MS 8000
#define AUTOTESTE_SUBIDA_C 3.0f
#define AUTOTESTE_TEMPO_RESISTENCIA_MS (5UL * 60UL * 1000UL)
#define AUTOTESTE_TEMPO_RESULTADO_MS (2UL * 60UL * 1000UL)  // resultado no display (ou ate tocar TELA)

enum EtapaAutoteste { AT_LEDS, AT_SENSORES, AT_VENTOINHA, AT_RES_BAIXO, AT_RES_CIMA, TOTAL_ETAPAS_AUTOTESTE };
int etapaAutoteste = AT_LEDS;
unsigned long inicioEtapaAutotesteMs = 0;
float temperaturaInicialAutoteste = NAN;   // do sensor de controle, ao ligar a metade
bool autotesteComFalha = false;
bool falhaResistencia[TOTAL_METADES] = { false, false };  // reprovada no autoteste (NVS)
const char* CHAVE_FALHA_RESISTENCIA[TOTAL_METADES] = { "falhaResBx", "falhaResCi" };
// Tela do resultado: titulo, sensores, metade de baixo, metade de cima
String resultadoAutoteste[4];
bool mostrandoResultadoAutoteste = false;
unsigned long fimAutotesteMs = 0;

const char* NOME_CURTO_METADE[TOTAL_METADES] = { "baixo", "cima" };
const char* NOME_CURTO_SENSOR[4] = { "base", "meio inf", "meio sup", "topo" };  // indice = IndiceSensor

// "+4.2" / "-0.3"
String comSinal(float valor) {
  return (valor >= 0 ? "+" : "") + String(valor, 1);
}

// Resultado de uma metade no autoteste: grava na NVS so quando muda.
void definirFalhaResistencia(int i, bool falhou) {
  if (falhaResistencia[i] == falhou) return;
  falhaResistencia[i] = falhou;
  preferencias.putBool(CHAVE_FALHA_RESISTENCIA[i], falhou);
}

void desligarSaidasAutoteste() {
  definirLeito(false);
  ventoinhaLigada = false;
}

void entrarEtapaAutoteste(int etapa) {
  desligarSaidasAutoteste();
  etapaAutoteste = etapa;
  inicioEtapaAutotesteMs = millis();
  if (etapa == AT_VENTOINHA) ventoinhaLigada = true;
  if (etapa == AT_RES_BAIXO || etapa == AT_RES_CIMA) {
    int i = etapa - AT_RES_BAIXO;
    const Sensor &s = sensores[SENSOR_CONTROLE[i]];
    temperaturaInicialAutoteste = s.ok ? s.temperatura : NAN;
    ventoinhaLigada = true;  // como num ciclo: o ar leva o calor ate o sensor
    if (s.ok) {
      definirMetade(i, true);
      potencia[i] = 1.0f;    // direto, sem o controle de potencia (o automatico esta parado)
    }
  }
}

// Texto curto do desvio do tubo pro display: "Tubo -530 Pa"
String textoDesvioTubo() {
  if (isnan(desvioPressao)) return "Tubo: sem leitura";
  return String("Tubo ") + (desvioPressao >= 0 ? "+" : "") + String((int)lroundf(desvioPressao)) + " Pa";
}

void iniciarAutoteste() {
  if (travariaPressao) {
    // transformador puxando: nem comeca (mostra o motivo na tela de resultado)
    resultadoAutoteste[0] = "AUTOTESTE BLOQUEADO";
    resultadoAutoteste[1] = "Transf. puxando ar";
    resultadoAutoteste[2] = textoDesvioTubo();
    resultadoAutoteste[3] = "Tente mais tarde";
    mostrandoResultadoAutoteste = true;
    fimAutotesteMs = millis();
    ultimoLcdMs = 0;
    Serial.println("Autoteste: bloqueado - transformador puxando ar pelo tubo");
    return;
  }
  autotesteAtivo = true;
  posVentilando = false;
  mostrandoResultadoAutoteste = false;
  autotesteComFalha = false;
  for (int k = 0; k < 4; k++) resultadoAutoteste[k] = "";
  Serial.println("Autoteste: iniciado");
  entrarEtapaAutoteste(AT_LEDS);
}

// Fim ou cancelamento: desliga tudo e devolve o controle (o automatico retoma um ciclo pendente).
// O proximo controle de potencia comeca com dtSeg = 0: senao a integral somaria o tempo do teste.
void encerrarAutoteste(const String &titulo) {
  desligarSaidasAutoteste();
  autotesteAtivo = false;
  ultimoControlePotenciaMs = 0;
  resultadoAutoteste[0] = titulo;
  mostrandoResultadoAutoteste = true;
  fimAutotesteMs = millis();
  ultimoLcdMs = 0;  // mostra o resultado ja
  Serial.printf("Autoteste: %s | %s | %s | %s\n", resultadoAutoteste[0].c_str(), resultadoAutoteste[1].c_str(),
                resultadoAutoteste[2].c_str(), resultadoAutoteste[3].c_str());
}

void cancelarAutoteste() {
  encerrarAutoteste("AUTOTESTE CANCELADO");
}

// Chamada a cada volta do loop enquanto o autoteste roda (os sensores continuam no rodizio normal;
// com uma metade ligada, o sensor de controle dela e lido a cada ~4 s).
void executarAutoteste() {
  unsigned long tempo = millis() - inicioEtapaAutotesteMs;

  // Transformador comecou a puxar ar: para (a etapa em andamento nao conta, nem como falha)
  if (travariaPressao) {
    resultadoAutoteste[3] = "Parou: transf. puxa";
    encerrarAutoteste("AUTOTESTE PARADO");
    return;
  }

  float maisQuente = temperaturaMaximaLeito();
  if (!isnan(maisQuente) && maisQuente >= TEMPERATURA_EMERGENCIA) {
    autotesteComFalha = true;
    resultadoAutoteste[3] = "Parou: temp. >" + String((int)TEMPERATURA_EMERGENCIA) + "C";
    encerrarAutoteste("AUTOTESTE FALHOU");
    return;
  }

  switch (etapaAutoteste) {
    case AT_LEDS:
      if (tempo >= 2 * AUTOTESTE_TEMPO_LED_MS) entrarEtapaAutoteste(AT_SENSORES);
      break;

    case AT_SENSORES: {
      // logo depois de ligar o ESP espera a primeira volta do rodizio (ate 30 s)
      if (tempo < 2000 || (!leituraInicialCompleta && tempo < 30000)) break;
      int ruins = 0;
      int primeiro = 0;
      for (int k = S_BASE; k <= S_TOPO; k++) {
        if (!sensores[k].ok && ruins++ == 0) primeiro = k;
      }
      if (ruins == 0) resultadoAutoteste[1] = "Sensores OK";
      else if (ruins == 1) resultadoAutoteste[1] = String("FALHA sens. ") + NOME_CURTO_SENSOR[primeiro];
      else resultadoAutoteste[1] = String(ruins) + " sensores sem leit.";
      if (ruins > 0) autotesteComFalha = true;
      entrarEtapaAutoteste(AT_VENTOINHA);
      break;
      
    }

    case AT_VENTOINHA:
      if (tempo >= AUTOTESTE_TEMPO_VENTOINHA_MS) entrarEtapaAutoteste(AT_RES_BAIXO);
      break;

    case AT_RES_BAIXO:
    case AT_RES_CIMA: {
      int i = etapaAutoteste - AT_RES_BAIXO;
      const Sensor &s = sensores[SENSOR_CONTROLE[i]];
      String &resultado = resultadoAutoteste[2 + i];
      bool terminou = false;
      if (isnan(temperaturaInicialAutoteste)) {
        // sem o sensor de controle nao da pra saber se aqueceu (a metade nem liga): nao testada,
        // o resultado anterior dela continua
        resultado = String("Res.") + NOME_CURTO_METADE[i] + " sem sensor";
        autotesteComFalha = true;
        terminou = true;
      } else if (s.ok && s.temperatura - temperaturaInicialAutoteste >= AUTOTESTE_SUBIDA_C) {
        resultado = String("Res.") + NOME_CURTO_METADE[i] + " OK " + comSinal(s.temperatura - temperaturaInicialAutoteste) + "C";
        definirFalhaResistencia(i, false);
        terminou = true;
      } else if (tempo >= AUTOTESTE_TEMPO_RESISTENCIA_MS) {
        if (s.ok) {
          resultado = String("FALHA res.") + NOME_CURTO_METADE[i] + " " + comSinal(s.temperatura - temperaturaInicialAutoteste);
          definirFalhaResistencia(i, true);
        } else {
          // o sensor parou de ler no meio: nao da pra concluir, o resultado anterior continua
          resultado = String("Res.") + NOME_CURTO_METADE[i] + " s/ leitura";
        }
        autotesteComFalha = true;
        terminou = true;
      }
      if (terminou) {
        if (etapaAutoteste == AT_RES_BAIXO) entrarEtapaAutoteste(AT_RES_CIMA);
        else encerrarAutoteste(autotesteComFalha ? "AUTOTESTE FALHOU" : "AUTOTESTE OK");
      }
      break;
    }
  }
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

// Display: 3 telas trocadas pelo botao TELA (IO4), mais a de alarmes, que so entra na volta com
// alarme ativo (logo depois da principal). Sem tocar no botao por TEMPO_VOLTAR_TELA_MS, volta
// sozinho pra principal. Ao trocar, a 1a linha mostra o nome e o numero da tela por TEMPO_TITULO_MS.
//  1. Situacao: muda com o estado (repouso, regenerando, ventilando, manual); a linha de baixo
//     (rodape) alterna a cada INTERVALO_RODAPE_MS entre a rede e os ciclos feitos, e com alarme
//     ativo alterna so entre os alarmes.
//  2. Sensores: a coluna de cima pra baixo - temperatura, umidade relativa e absoluta (g/m3).
//  3. Sistema: ciclos, pressao do tubo do transformador, rede, tempo ligado e temperatura da placa.
// O autoteste tem tela propria enquanto roda, e o resultado fica ate tocar TELA.
#define INTERVALO_RODAPE_MS 3000
#define TEMPO_VOLTAR_TELA_MS 60000UL
#define TEMPO_TITULO_MS 1500
#define TEMPO_DICA_MS 2500
#define MAXIMO_ALARMES 12
enum Tela { TELA_SITUACAO, TELA_ALARMES, TELA_SENSORES, TELA_SISTEMA };
const char* NOMES_TELA[] = { "SITUACAO", "ALARMES", "SENSORES", "SISTEMA" };
const char* NUMERO_TELA[] = { "1/3", "", "2/3", "3/3" };
Tela telaAtual = TELA_SITUACAO;
unsigned long ultimoToqueTelaMs = 0;
bool mostrandoTitulo = false;
unsigned long tituloDesdeMs = 0;
String dicaTexto;               // aviso rapido na linha de baixo (ex.: "Segure 3s: autoteste")
unsigned long dicaDesdeMs = 0;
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
//    placa quente, resistencia reprovada no autoteste;
//  - ALERTA = funciona, mas precisa de atencao (LED vermelho piscando): ultimo ciclo esgotou o tempo
//    sem secar, sem WiFi (so no hotspot), reinicio por travamento ou queda de tensao.
// O texto vai pro rodape e pra tela de alarmes. Com lista == nullptr so marca falha/alerta (pro LED,
// a cada volta do loop, sem montar texto).
String textoAlertaReinicio() {
  if (strcmp(motivoReinicio, "brownout") == 0) return "ALERTA queda tensao";
  String t = strcmp(motivoReinicio, "panic") == 0 ? "ALERTA panic" : "ALERTA WDT";
  if (etapaWatchdog[0]) t += String(" ") + etapaWatchdog;
  return t;
}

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
  for (int i = 0; i < TOTAL_METADES; i++) {
    if (falhaResistencia[i] && marcar(true)) lista[n++] = String("FALHA resist. ") + NOME_CURTO_METADE[i];
  }
  // tubo sem leitura: o automatico nao regenera (nao da pra saber se o transformador esta puxando)
  if (leituraInicialCompleta && !sensores[S_TUBO].ok && marcar(true)) lista[n++] = "FALHA sens. tubo";
  if (cicloEsgotado) {
    if (marcar(false)) lista[n++] = "ALERTA ciclo esgotou";
  }
  if (alertaRede()) {
    if (marcar(false)) lista[n++] = textoAlertaRede();
  }
  if (alertaReinicio) {
    if (marcar(false)) lista[n++] = textoAlertaReinicio();
  }
  // Transformador puxando SEGURANDO uma regeneracao (no automatico, com ciclo pendente, ventilacao
  // ou o meio pedindo pra secar). So puxar, com nada pra regenerar, e normal (toda noite) e nao
  // vira alarme.
  if (!modoManual && travariaPressao && (cicloIncompleto || posVentilando || meioUmido())) {
    if (marcar(false)) lista[n++] = "ALERTA transf. puxa";
  }
  if (alertaTravaLonga) {
    if (marcar(false)) lista[n++] = "ALERTA trava 12h";
  }
}

// LEDs, a cada volta do loop:
//  - amarelo fixo = ciclo em andamento (aquecendo ou na ventilacao depois); piscando = fora do
//    automatico (modo manual ou autoteste);
//  - vermelho fixo = FALHA, piscando = ALERTA (falha tem prioridade).
// Piscando = 1 Hz. Na etapa dos LEDs do autoteste, acende um de cada vez.
void atualizarLeds() {
  if (autotesteAtivo && etapaAutoteste == AT_LEDS) {
    bool amarelo = millis() - inicioEtapaAutotesteMs < AUTOTESTE_TEMPO_LED_MS;
    digitalWrite(PINO_LED_AQUECENDO, amarelo ? HIGH : LOW);
    digitalWrite(PINO_LED_ALARME, amarelo ? LOW : HIGH);
    return;
  }
  int n;
  bool falha, alerta;
  verificarAlarmes(nullptr, 0, n, falha, alerta);
  bool piscaAceso = (millis() / 500) % 2 == 0;
  bool foraDoAutomatico = modoManual || autotesteAtivo;
  bool cicloEmAndamento = leitoAquecendo() || posVentilando;
  digitalWrite(PINO_LED_AQUECENDO, (foraDoAutomatico ? piscaAceso : cicloEmAndamento) ? HIGH : LOW);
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
  String alarmes[MAXIMO_ALARMES];
  int na;
  bool falha, alerta;
  verificarAlarmes(alarmes, MAXIMO_ALARMES, na, falha, alerta);
  if (na > 0) return alarmes[vez % na];
  String itens[4];
  int n = itensRede(itens, 0);
  itens[n++] = "Ciclos feitos: " + String(ciclosRegeneracao);
  return itens[vez % n];
}

// Umidade absoluta (g/m3) pela formula de Magnus - a mesma da pagina.
float umidadeAbsoluta(float temperatura, float umidadeRelativa) {
  float saturacao = 6.112f * expf(17.62f * temperatura / (243.12f + temperatura));
  return 216.7f * (umidadeRelativa / 100.0f) * saturacao / (273.15f + temperatura);
}

// "5h12" ate 1 dia, depois "3d04h"
String tempoLigado() {
  unsigned long seg = millis() / 1000;
  if (seg < 86400UL) return duracaoHM(seg);
  char b[16];
  snprintf(b, sizeof(b), "%lud%02luh", seg / 86400UL, (seg / 3600UL) % 24UL);
  return b;
}

String textoTubo();  // tela 3, mais abaixo

// Tela 1: situacao (muda com o estado do secador)
void telaSituacao(String l[4]) {
  const Sensor &controleBaixo = sensores[SENSOR_CONTROLE[0]];
  const Sensor &controleCima = sensores[SENSOR_CONTROLE[1]];
  const Sensor &base = sensores[S_BASE];

  if (modoManual) {
    l[0] = "MANUAL (pela pagina)";
    l[1] = String("Baixo ") + (metadeAquecendo[0] ? "ON " : "OFF") + "  Cima " + (metadeAquecendo[1] ? "ON" : "OFF");
    l[2] = String("Vent ") + (ventoinhaLigada ? "ON " : "OFF") + "  T " + tempCurta(controleBaixo) + "/" +
           tempCurta(controleCima) + "C";
  } else if (leituraInicialCompleta && bloqueioPressao() &&
             (travariaPressao || cicloIncompleto || posVentilando || meioUmido())) {
    // Trava por pressao segurando (ou podendo segurar) uma regeneracao
    bool travadoDeVerdade = travariaPressao || !sensores[S_TUBO].ok;
    l[0] = alinhar(travadoDeVerdade ? "TRAVADO" : "AGUARDANDO", motivoBloqueioPressao());
    l[1] = textoTubo();
    if (cicloIncompleto) l[2] = "Ciclo pendente " + duracaoHM((uint32_t)segundosCiclo);
    else if (posVentilando) l[2] = "Ventilacao parada";
    else l[2] = "Silica pede secagem";
  } else if (leitoAquecendo()) {
    // T e Pot: metade de baixo / metade de cima (T = sensor de controle de cada uma)
    l[0] = alinhar("REGENERANDO", duracaoHM((uint32_t)segundosCiclo));
    l[1] = "T " + tempCurta(controleBaixo) + "/" + tempCurta(controleCima) + "C  Pot " +
           String((int)(potencia[0] * 100 + 0.5f)) + "/" + String((int)(potencia[1] * 100 + 0.5f)) + "%";
    l[2] = "Base " + umidCurta(base) + " (fim " + String((int)lroundf(limiteDesligarUmidade)) + "%)";
  } else if (posVentilando) {
    unsigned long passado = millis() - inicioPosVentilacaoMs;
    unsigned long resta = passado < TEMPO_POS_VENTILACAO_MS ? (TEMPO_POS_VENTILACAO_MS - passado) / 1000 : 0;
    char relogio[8];
    snprintf(relogio, sizeof(relogio), "%lu:%02lu", resta / 60, resta % 60);
    l[0] = alinhar("VENTILANDO", relogio);
    if (pausadoPorTendencia) {
      l[1] = "Pausa: transf.esfria";
      l[2] = "Ciclo pendente " + duracaoHM((uint32_t)segundosCiclo);
    } else {
      l[1] = ultimoCicloEsgotou ? "Ciclo esgotou tempo" : "Ciclo concluido";
      l[2] = "Durou " + duracaoHM(duracaoUltimoCicloS) +
             (isnan(umidadeBaseFimCiclo) ? String("") : "  Base " + String((int)lroundf(umidadeBaseFimCiclo)) + "%");
    }
  } else if (aguardandoTendencia) {
    // Querendo regenerar, esperando a hora boa pela tendencia da pressao (fase 2)
    l[0] = alinhar("AGUARDANDO", motivoEsperaTendencia());
    l[1] = textoTubo();
    if (estadoSeguro(estadoTubo)) {
      l[2] = "Estavel " + String(seguroHaSeg(millis()) / 60) + "/" + String(TEMPO_RETOMAR_APOS_PAUSA_MS / 60000UL) + " min";
    } else {
      l[2] = "Espera " + duracaoHM(esperaTendenciaMs(millis()) / 1000UL) + " de " +
             duracaoHM(PRAZO_MAXIMO_ESPERA_MS / 1000UL);
    }
  } else {
    l[0] = "AUTOMATICO   Repouso";
    // sensor do meio mais umido x limite de ligar: quanto falta pra regenerar
    float maior = NAN;
    const int IDX[] = { S_MEIO_INFERIOR, S_MEIO_SUPERIOR };
    for (int k = 0; k < 2; k++) {
      const Sensor &s = sensores[IDX[k]];
      if (s.ok && (isnan(maior) || s.umidadeOuPressao > maior)) maior = s.umidadeOuPressao;
    }
    if (!leituraInicialCompleta) l[1] = "Lendo sensores...";
    else if (isnan(maior)) l[1] = "Meio --";
    else l[1] = "Meio " + String((int)lroundf(maior)) + "% liga a " + String((int)lroundf(limiteLigarUmidade)) + "%";
    if (duracaoUltimoCicloS == 0) l[2] = "Nenhum ciclo ainda";
    else l[2] = "Ultimo " + duracaoHM(duracaoUltimoCicloS) + " ha " + haQuanto(minutosDesdeUltimoCiclo());  // "Ultimo 1h52 ha 25min"
  }
  l[3] = rodape();
}

// Tela de alarmes: 3 por vez, alternando a cada INTERVALO_RODAPE_MS se tiver mais
void telaAlarmes(String l[4]) {
  String alarmes[MAXIMO_ALARMES];
  int n;
  bool falha, alerta;
  verificarAlarmes(alarmes, MAXIMO_ALARMES, n, falha, alerta);
  if (n == 0) {
    l[0] = "ALARMES";
    l[1] = "Nenhum alarme ativo";
    return;
  }
  int paginas = (n + 2) / 3;
  int p = (millis() / INTERVALO_RODAPE_MS) % paginas;
  l[0] = "ALARMES (" + String(n) + ")";
  if (paginas > 1) l[0] = alinhar(l[0], String(p + 1) + "/" + String(paginas));
  for (int k = 0; k < 3 && p * 3 + k < n; k++) l[1 + k] = alarmes[p * 3 + k];
}

// Tela 2: a coluna de cima pra baixo, como no desenho da pagina. "Topo   62C  12%  15g"
void telaSensores(String l[4]) {
  const int ORDEM[4] = { S_TOPO, S_MEIO_SUPERIOR, S_MEIO_INFERIOR, S_BASE };
  const char* NOMES[4] = { "Topo", "M.sup", "M.inf", "Base" };
  for (int k = 0; k < 4; k++) {
    const Sensor &s = sensores[ORDEM[k]];
    char b[32];
    if (!s.ok) {
      snprintf(b, sizeof(b), "%-5s  %s", NOMES[k], leituraInicialCompleta ? "sem leitura" : "lendo...");
    } else {
      snprintf(b, sizeof(b), "%-5s%4ldC%4ld%%%4ldg", NOMES[k], lroundf(s.temperatura), lroundf(s.umidadeOuPressao),
               lroundf(umidadeAbsoluta(s.temperatura, s.umidadeOuPressao)));
    }
    l[k] = b;
  }
}

// Linha do tubo do transformador, alternando a cada INTERVALO_RODAPE_MS com a tendencia:
// "Tubo -12 Pa  ESTAVEL" / "Tendencia -210 Pa/h"; formando a referencia, "Tubo ref 12/60 min".
String textoTubo() {
  if (!sensores[S_TUBO].ok) return "Tubo: sem leitura";
  if (!isnan(inclinacaoPressao) && (millis() / INTERVALO_RODAPE_MS) % 2 == 1) {
    return String("Tendencia ") + (inclinacaoPressao >= 0 ? "+" : "") +
           String((int)lroundf(inclinacaoPressao)) + " Pa/h";
  }
  if (!referenciaPressaoPronta) {
    return "Tubo ref " + String(quantMediasPressao) + "/" + String(MINUTOS_REFERENCIA_PRESSAO) + " min";
  }
  String desvio = (desvioPressao >= 0 ? "+" : "") + String((int)lroundf(desvioPressao)) + " Pa";
  return alinhar("Tubo " + desvio, CURTOS_ESTADO_TUBO[estadoTubo]);
}

// Tela 3: sistema
void telaSistema(String l[4]) {
  String ultimo = duracaoUltimoCicloS ? duracaoHM(duracaoUltimoCicloS) : String("--");
  l[0] = alinhar("Ciclos " + String(ciclosRegeneracao), "ult " + ultimo);
  l[1] = textoTubo();  // os limites de ligar/desligar ja aparecem na tela 1
  if (alertaRede()) {
    l[2] = textoAlertaRede();
  } else {
    String itens[4];
    int n = itensRede(itens, 0);
    l[2] = n > 0 ? itens[(millis() / INTERVALO_RODAPE_MS) % n] : String("");
  }
  String placa = "--";
  for (int i = 0; i < TOTAL_SENSORES; i++) {
    if (sensores[i].tipo == TIPO_LM35 && sensores[i].ok) placa = String((int)lroundf(sensores[i].temperatura)) + "C";
  }
  l[3] = alinhar("Ligado " + tempoLigado(), "Pl " + placa);
}

// Tela do autoteste em andamento
void telaAutoteste(String l[4]) {
  const char* NOMES[TOTAL_ETAPAS_AUTOTESTE] = { "LEDs", "Sensores", "Ventoinha", "Metade de baixo", "Metade de cima" };
  unsigned long tempo = millis() - inicioEtapaAutotesteMs;
  l[0] = alinhar("AUTOTESTE", String(etapaAutoteste + 1) + "/" + String(TOTAL_ETAPAS_AUTOTESTE));
  l[1] = NOMES[etapaAutoteste];
  switch (etapaAutoteste) {
    case AT_LEDS:
      l[2] = tempo < AUTOTESTE_TEMPO_LED_MS ? "Amarelo aceso?" : "Vermelho aceso?";
      break;
    case AT_SENSORES:
      l[2] = "Lendo...";
      break;
    case AT_VENTOINHA:
      l[2] = "Esta girando?";
      break;
    default: {
      int i = etapaAutoteste - AT_RES_BAIXO;
      const Sensor &s = sensores[SENSOR_CONTROLE[i]];
      unsigned long resta = tempo < AUTOTESTE_TEMPO_RESISTENCIA_MS ? (AUTOTESTE_TEMPO_RESISTENCIA_MS - tempo) / 1000 : 0;
      char relogio[8];
      snprintf(relogio, sizeof(relogio), "%lu:%02lu", resta / 60, resta % 60);
      l[1] = alinhar(NOMES[etapaAutoteste], relogio);
      if (s.ok && !isnan(temperaturaInicialAutoteste)) {
        l[2] = String(i == 0 ? "M.inf " : "Topo ") + tempCurta(s) + "C  " +
               comSinal(s.temperatura - temperaturaInicialAutoteste) + "C";
      } else {
        l[2] = "Sem leitura";
      }
      break;
    }
  }
  l[3] = "TESTE: cancela";
}

void atualizarLCD() {
  if (millis() - ultimoLcdMs < INTERVALO_LCD_MS) return;
  ultimoLcdMs = millis();

  if (telaAtual != TELA_SITUACAO && millis() - ultimoToqueTelaMs >= TEMPO_VOLTAR_TELA_MS) telaAtual = TELA_SITUACAO;
  if (mostrandoResultadoAutoteste && millis() - fimAutotesteMs >= AUTOTESTE_TEMPO_RESULTADO_MS) {
    mostrandoResultadoAutoteste = false;
  }

  String l[4];
  if (autotesteAtivo) {
    telaAutoteste(l);
  } else if (mostrandoResultadoAutoteste) {
    for (int k = 0; k < 4; k++) l[k] = resultadoAutoteste[k];
  } else {
    switch (telaAtual) {
      case TELA_ALARMES: telaAlarmes(l); break;
      case TELA_SENSORES: telaSensores(l); break;
      case TELA_SISTEMA: telaSistema(l); break;
      default: telaSituacao(l); break;
    }
    if (mostrandoTitulo && millis() - tituloDesdeMs < TEMPO_TITULO_MS) {
      l[0] = alinhar(String("> ") + NOMES_TELA[telaAtual], NUMERO_TELA[telaAtual]);
    } else {
      mostrandoTitulo = false;
    }
  }
  if (dicaTexto.length() > 0) {
    if (millis() - dicaDesdeMs < TEMPO_DICA_MS) l[3] = dicaTexto;
    else dicaTexto = "";
  }
  for (int k = 0; k < 4; k++) lcdLinha(k, l[k]);
}

// ============================================================================
// Botoes
// ============================================================================
// TELA (IO4): cada toque passa a tela (situacao -> alarmes, se houver -> sensores -> sistema). Saindo
// da tela de alarmes, o alerta de reinicio e dado como visto. Com o resultado do autoteste na tela,
// o toque so fecha o resultado.
// TESTE (IO5): segurar TEMPO_SEGURAR_AUTOTESTE_MS inicia o autoteste; um toque com ele rodando
// cancela. Um botao que ja esta apertado ao ligar (travado ou com a ligacao invertida) e ignorado
// ate ser visto solto: assim nunca dispara o autoteste sozinho.
#define TEMPO_DEBOUNCE_MS 50
#define TEMPO_SEGURAR_AUTOTESTE_MS 3000

enum EventoBotao { BOTAO_NADA, BOTAO_APERTOU, BOTAO_SOLTOU_RAPIDO, BOTAO_SEGUROU };

struct Botao {
  uint8_t pino;
  bool leitura;            // ultima leitura do pino (true = apertado)
  unsigned long mudouMs;   // quando a leitura mudou (debounce)
  bool apertado;           // estado sem o repique do contato
  unsigned long apertouMs;
  bool segurouAvisado;     // BOTAO_SEGUROU ja saiu neste aperto
  bool liberado;           // ja foi visto solto desde que o ESP ligou
};
Botao botaoTela = { PINO_BOTAO_TELA, false, 0, false, 0, false, false };
Botao botaoAutoteste = { PINO_BOTAO_AUTOTESTE, false, 0, false, 0, false, false };

EventoBotao lerBotao(Botao &b) {
  unsigned long agora = millis();
  bool leitura = digitalRead(b.pino) == BOTAO_APERTADO;
  if (leitura != b.leitura) {
    b.leitura = leitura;
    b.mudouMs = agora;
  }
  if (agora - b.mudouMs < TEMPO_DEBOUNCE_MS) return BOTAO_NADA;  // ainda repicando

  if (!leitura) {
    bool estavaApertado = b.apertado;
    bool valia = b.liberado;
    b.apertado = false;
    b.liberado = true;
    return (estavaApertado && valia && !b.segurouAvisado) ? BOTAO_SOLTOU_RAPIDO : BOTAO_NADA;
  }
  if (!b.liberado) return BOTAO_NADA;
  if (!b.apertado) {
    b.apertado = true;
    b.apertouMs = agora;
    b.segurouAvisado = false;
    return BOTAO_APERTOU;
  }
  if (!b.segurouAvisado && agora - b.apertouMs >= TEMPO_SEGURAR_AUTOTESTE_MS) {
    b.segurouAvisado = true;
    return BOTAO_SEGUROU;
  }
  return BOTAO_NADA;
}

void mostrarDica(const String &texto) {
  dicaTexto = texto;
  dicaDesdeMs = millis();
  ultimoLcdMs = 0;
}

void avancarTela() {
  ultimoToqueTelaMs = millis();
  ultimoLcdMs = 0;  // redesenha ja
  if (mostrandoResultadoAutoteste) {
    mostrandoResultadoAutoteste = false;
    telaAtual = TELA_SITUACAO;
    return;
  }
  int n;
  bool falha, alerta;
  verificarAlarmes(nullptr, 0, n, falha, alerta);
  switch (telaAtual) {
    case TELA_SITUACAO: telaAtual = (falha || alerta) ? TELA_ALARMES : TELA_SENSORES; break;
    case TELA_ALARMES:
      alertaReinicio = false;  // visto
      alertaTravaLonga = false;
      telaAtual = TELA_SENSORES;
      break;
    case TELA_SENSORES: telaAtual = TELA_SISTEMA; break;
    default: telaAtual = TELA_SITUACAO; break;
  }
  mostrandoTitulo = telaAtual != TELA_ALARMES;  // a de alarmes ja tem titulo
  tituloDesdeMs = millis();
}

void tratarBotoes() {
  if (lerBotao(botaoTela) == BOTAO_APERTOU && !autotesteAtivo) avancarTela();

  EventoBotao e = lerBotao(botaoAutoteste);
  if (autotesteAtivo) {
    if (e == BOTAO_SOLTOU_RAPIDO) cancelarAutoteste();
  } else if (e == BOTAO_SEGUROU) {
    dicaTexto = "";
    iniciarAutoteste();
    ultimoLcdMs = 0;
  } else if (e == BOTAO_APERTOU) {
    mostrarDica("Segure 3s: autoteste");
  }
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
  alertaReinicio = reinicioPorTravamento || strcmp(motivoReinicio, "brownout") == 0;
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
  for (int i = 0; i < TOTAL_METADES; i++) {
    falhaResistencia[i] = preferencias.getBool(CHAVE_FALHA_RESISTENCIA[i], false);
  }
  referenciaPressaoSalva = preferencias.getFloat("presRef", NAN);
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
  pinMode(PINO_BOTAO_TELA, BOTAO_APERTADO == LOW ? INPUT_PULLUP : INPUT_PULLDOWN);
  pinMode(PINO_BOTAO_AUTOTESTE, BOTAO_APERTADO == LOW ? INPUT_PULLUP : INPUT_PULLDOWN);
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
    if (!autotesteAtivo && !semSupervisao) controlarCiclo();
  }
  if (autotesteAtivo) executarAutoteste();

  if (semSupervisao) {
    if (autotesteAtivo) cancelarAutoteste();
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
  tratarBotoes();
  atualizarLeds();
  atualizarLCD();
  MARCAR(ETAPA_LOOP);
  salvarTempoDesdeCiclo();
}
