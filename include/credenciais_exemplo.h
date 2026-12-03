// Modelo das credenciais de WiFi. Pra compilar numa maquina nova: copie este arquivo para
// credenciais.h (na mesma pasta) e preencha com os dados reais. O credenciais.h fica fora do Git.
#pragma once

// Rede WiFi (hotspot) em que o teste_estagio_unico.cpp entra
#define WIFI_SSID "nome-da-rede"
#define WIFI_SENHA "senha-da-rede"

// Rede do modulos_futuros/webServerSecador.cpp (codigo antigo, nao compilado hoje)
#define WIFI_FUTURO_SSID "nome-da-rede"
#define WIFI_FUTURO_SENHA "senha-da-rede"

// Senha da rede propria (ponto de acesso) da versao em desenvolvimento, que cria a rede do
// secador (ainda fora do repositorio). Minimo 8 caracteres (WPA2).
#define AP_SENHA "senha-da-rede"
