// Pagina principal do secador (servida em "/" pelos dois firmwares: secador_rede_propria e
// teste_estagio_unico). Visual nascido do painel Modbus (repositorio Software_modbus), adaptado pra
// uma coluna de silica so: 4 sensores por altura e 2 metades de resistencias. O JavaScript le /dados
// e /historico do ESP; o que o firmware nao guarda (eventos, faixas de aquecimento da tendencia,
// alarme reconhecido) e montado no navegador, desde que a pagina abriu.
// Fica em flash (PROGMEM) e vai em pedacos de 2 KB (handleRaiz), sem copiar a pagina pra RAM.
#pragma once
#include <pgmspace.h>

const char PAGINA_HTML[] PROGMEM = R"PAGINA(
<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Painel WiFi - Secador de Ar</title>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Oxanium:wght@500;600;700&family=IBM+Plex+Sans:wght@400;500;600;700&family=IBM+Plex+Mono:wght@400;500;600&display=swap">
<style>
  :root {
    color-scheme: dark;
    --bg: #0c131c;
    --panel: #131d29;
    --panel-2: #182333;
    --line: #263547;
    --ink: #e7edf3;
    --ink-dim: #a3b3c5;
    --accent: #ff8a3d;
    --accent-2: #3ddc97;
    --danger: #ff5d72;
    --silica-dry: #4fa8e8;
    --silica-wet: #e8709f;
    /* series do grafico de tendencia, ordem fixa (validada pra daltonismo e contraste no fundo dos paineis) */
    --serie-1: #3987e5;
    --serie-2: #d95926;
    --serie-3: #199e70;
    --serie-4: #c98500;
    --font-display: 'Oxanium', 'Segoe UI', sans-serif;
    --font-body: 'IBM Plex Sans', 'Segoe UI', sans-serif;
    --font-mono: 'IBM Plex Mono', 'Consolas', monospace;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0; min-height: 100vh; background: var(--bg); color: var(--ink);
    font-family: var(--font-body); padding-inline: 20px; padding-block: 20px 40px;
  }
  .num { font-family: var(--font-mono); font-variant-numeric: tabular-nums; }
  .wrap { max-width: 1320px; margin: 0 auto; }

  header {
    display: flex; align-items: center; justify-content: space-between; gap: 16px;
    flex-wrap: wrap; margin-bottom: 18px;
  }
  .titulo-bloco { display: flex; align-items: baseline; gap: 12px; flex-wrap: wrap; }
  .titulo-bloco h1 {
    font-family: var(--font-display); font-size: 22px; font-weight: 700;
    letter-spacing: .3px; margin: 0; text-wrap: balance;
  }
  .titulo-bloco .subtitulo { color: var(--ink-dim); font-size: 13px; }
  .status-linha { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; }
  .pill {
    display: inline-flex; align-items: center; gap: 7px; padding: 7px 13px;
    border-radius: 999px; font-size: 13px; font-weight: 600; border: 1px solid var(--line);
    background: var(--panel); transition: background .4s ease, border-color .4s ease, color .4s ease;
  }
  .pill .ponto { width: 7px; height: 7px; border-radius: 50%; background: var(--ink-dim); flex: none; }
  .pill.ok { color: var(--accent-2); border-color: color-mix(in srgb, var(--accent-2) 40%, var(--line)); }
  .pill.ok .ponto { background: var(--accent-2); box-shadow: 0 0 6px var(--accent-2); }
  .pill.erro { color: var(--danger); border-color: color-mix(in srgb, var(--danger) 40%, var(--line)); }
  .pill.erro .ponto { background: var(--danger); box-shadow: 0 0 6px var(--danger); }
  .pill.mudou { animation: flashPill .9s ease; }
  @keyframes flashPill {
    0% { box-shadow: 0 0 0 0 currentColor; }
    45% { box-shadow: 0 0 12px 2px currentColor; }
    100% { box-shadow: 0 0 0 0 transparent; }
  }

  /* ---------- barra de status (estado geral numa linha, legivel de longe) ---------- */
  .barra-status {
    display: flex; align-items: stretch; flex-wrap: wrap; margin-bottom: 18px; overflow: hidden;
    background: var(--panel); border: 1px solid var(--line); border-radius: 14px;
  }
  .status-bloco {
    display: flex; flex-direction: column; justify-content: center; gap: 3px;
    padding: 12px 20px; border-right: 1px solid var(--line);
  }
  .status-bloco:last-child { border-right: none; }
  /* textos da barra numa linha so; se a tela for estreita demais, a atividade termina em "..."
     (texto inteiro no title) em vez de quebrar */
  .status-bloco .status-valor, .status-bloco .status-detalhe, .status-bloco .status-rotulo { white-space: nowrap; }
  .status-bloco.cresce { flex: 1 1 0; min-width: 0; }
  .status-bloco.cresce .status-valor { display: block; overflow: hidden; text-overflow: ellipsis; }
  .status-rotulo { font-size: 11.5px; font-weight: 700; text-transform: uppercase; letter-spacing: .8px; color: var(--ink-dim); }
  .status-valor { display: flex; align-items: center; gap: 8px; font-size: 16px; font-weight: 700; }
  .status-geral { min-width: 210px; transition: background .4s ease; }
  .status-geral .status-valor { font-family: var(--font-display); font-size: 19px; letter-spacing: .6px; }
  .status-geral .status-detalhe { font-size: 13px; font-weight: 500; color: var(--ink-dim); }
  .status-geral.normal { background: color-mix(in srgb, var(--accent-2) 10%, var(--panel)); }
  .status-geral.normal .status-valor { color: var(--accent-2); }
  .status-geral.atencao { background: color-mix(in srgb, var(--danger) 14%, var(--panel)); }
  .status-geral.atencao .status-valor { color: var(--danger); }
  .status-geral.atencao.piscando { animation: piscarStatus 1.6s ease-in-out infinite; }
  @keyframes piscarStatus { 50% { background: color-mix(in srgb, var(--danger) 30%, var(--panel)); } }
  .status-modo.manual .status-valor { color: var(--accent); }
  .status-relogio { align-items: flex-end; }
  .status-relogio .status-valor { font-family: var(--font-mono); font-size: 21px; font-variant-numeric: tabular-nums; }
  /* tela media (ex.: 1024): a atividade desce para uma linha propria, com a largura toda */
  @media (min-width: 761px) and (max-width: 1150px) {
    .status-bloco.cresce { order: 1; flex: 1 1 100%; border-right: none; border-top: 1px solid var(--line); }
    .status-relogio { flex: 1 1 auto; }
  }
  @media (max-width: 760px) {
    .status-bloco .status-valor, .status-bloco .status-detalhe { white-space: normal; }
    .status-bloco.cresce .status-valor { overflow: visible; }
    .status-bloco, .status-bloco.cresce { flex: 1 1 100%; border-right: none; border-bottom: 1px solid var(--line); }
    .status-bloco:last-child { border-bottom: none; }
    .status-relogio { align-items: flex-start; }
  }
  body.toque .status-rotulo { font-size: 12px; }
  body.toque .status-valor { font-size: 18px; }
  body.toque .status-geral .status-valor { font-size: 23px; }
  body.toque .status-geral .status-detalhe { font-size: 14px; }
  body.toque .status-relogio .status-valor { font-size: 25px; }

  .grade {
    display: grid; grid-template-columns: minmax(280px, 480px) 1fr; gap: 22px;
    align-items: start;
  }
  @media (max-width: 860px) { .grade { grid-template-columns: 1fr; } }
  /* sem isso uma coluna do grid cresce ate o conteudo mais largo e vaza da tela no celular */
  .grade > *, .inferior > * { min-width: 0; }

  .painel {
    background: var(--panel); border: 1px solid var(--line); border-radius: 14px;
    padding: 20px; margin-bottom: 18px;
  }
  .painel-titulo {
    font-size: 13px; font-weight: 700; text-transform: uppercase; letter-spacing: 1.1px;
    color: var(--ink-dim); margin: 0 0 14px;
  }

  .processo { display: flex; flex-direction: column; align-items: center; gap: 6px; }
  .processo svg { width: 100%; max-width: 300px; height: auto; }
  .legenda-cor {
    display: flex; gap: 18px; flex-wrap: wrap; justify-content: center;
    font-size: 15px; font-weight: 600; color: var(--ink); margin-top: 6px;
  }
  .legenda-cor span { display: inline-flex; align-items: center; gap: 7px; }
  .legenda-cor i { width: 13px; height: 13px; border-radius: 4px; display: inline-block; }
  .botao-fluxo { margin-top: 4px; font-size: 12px; padding: 5px 12px; }
  /* caminho do ar no desenho (linhas e textos): o botao botaoFluxo esconde */
  #desenhoProcesso.sem-fluxo .fluxo-ar { display: none; }
  /* etiquetas de leitura ao vivo dentro do desenho */
  .etiqueta-svg rect { fill: var(--panel); fill-opacity: .82; stroke: var(--line); stroke-width: 1; }
  .etiqueta-svg text { font-family: var(--font-mono); font-size: 13px; font-weight: 600; fill: var(--ink); }
  .etiqueta-svg .etq-nome { font-family: var(--font-body); font-size: 10px; font-weight: 700; letter-spacing: .6px; fill: var(--ink-dim); }
  .etiqueta-svg .etq-quente { fill: var(--accent); }
  .etiqueta-svg .etq-corte { fill: var(--danger); }
  .etiqueta-svg .etq-off { font-family: var(--font-body); font-style: italic; font-weight: 400; fill: var(--ink-dim); }

  .ciclo-card {
    border: 1px solid var(--line); border-radius: 12px; padding: 12px 14px;
    background: var(--panel-2); margin-top: 16px;
  }
  .ciclo-card .cabecalho { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 6px; margin-bottom: 10px; }
  .ciclo-card .nome { font-size: 14px; font-weight: 600; white-space: nowrap; }
  .ciclo-card .chips { display: flex; flex-wrap: wrap; gap: 6px; }
  .ciclo-info { font-size: 12.5px; color: var(--ink-dim); margin-top: 10px; }
  .metades-linha { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin-top: 12px; }
  @media (max-width: 520px) { .metades-linha { grid-template-columns: 1fr; } }
  .estado-chip {
    font-size: 11.5px; font-weight: 700; text-transform: uppercase; letter-spacing: .4px;
    padding: 3px 9px; border-radius: 999px; background: var(--panel); border: 1px solid var(--line);
    color: var(--ink-dim); white-space: nowrap;
  }
  .estado-chip.erro { color: var(--danger); border-color: color-mix(in srgb, var(--danger) 45%, var(--line)); }
  .estado-chip.aquecendo { color: var(--accent); border-color: color-mix(in srgb, var(--accent) 45%, var(--line)); }
  .barra-saturacao { height: 7px; border-radius: 999px; background: var(--panel); border: 1px solid var(--line); overflow: hidden; }
  .barra-saturacao > i { display: block; height: 100%; border-radius: 999px; transition: width 1.1s ease, background 1.1s ease; }
  /* umidade mais alta e da base, com o marcador do limite do automatico */
  .medida + .medida { margin-top: 10px; }
  .medida-cab { display: flex; justify-content: space-between; margin-bottom: 5px; font-size: 13px; color: var(--ink-dim); }
  .medida-cab b { color: var(--ink); font-family: var(--font-mono); font-weight: 600; }
  .trilho-limite { position: relative; }
  .marca-limite {
    position: absolute; top: -3px; width: 3px; height: 13px; border-radius: 2px;
    background: var(--ink); box-shadow: 0 0 0 2px var(--panel-2); transform: translateX(-50%);
    transition: left .6s ease;
  }
  .medida-nota { font-size: 12px; font-weight: 500; color: var(--ink-dim); margin-top: 4px; min-height: 1em; }
  .medida-nota.alerta { color: var(--accent); }
  .medida-nota.ok { color: var(--accent-2); }
  .toggle-botao.mini {
    width: 100%; justify-content: center; font-size: 12.5px; padding: 6px 10px;
  }

  .coluna-direita { display: flex; flex-direction: column; }
  /* 3 cartoes lado a lado; em tela estreita viram 2 (ou 1) em vez de espremer o texto */
  .linha-topo-direita { display: grid; grid-template-columns: repeat(auto-fit, minmax(190px, 1fr)); gap: 14px; }
  body.toque .linha-topo-direita { grid-template-columns: repeat(auto-fit, minmax(220px, 1fr)); }

  .tile-grande { display: flex; flex-direction: column; gap: 4px; }
  .tile-grande .rotulo { font-size: 12.5px; color: var(--ink-dim); font-weight: 600; text-transform: uppercase; letter-spacing: .6px; }
  .tile-grande .valor { font-family: var(--font-display); font-size: 30px; font-weight: 700; line-height: 1.1; }
  .tile-grande .valor .unid { font-size: 15px; font-weight: 600; color: var(--ink-dim); margin-left: 3px; }
  .tile-grande .nota { font-size: 12.5px; font-weight: 500; color: var(--ink-dim); }

  .anel-progresso { position: relative; width: 78px; height: 78px; margin: 2px 0; }
  .anel-progresso svg { width: 100%; height: 100%; transform: rotate(-90deg); }
  .anel-fundo { fill: none; stroke: var(--line); stroke-width: 8; }
  .anel-frente {
    fill: none; stroke: var(--accent-2); stroke-width: 8; stroke-linecap: round;
    stroke-dasharray: 263.9; stroke-dashoffset: 263.9;
    transition: stroke-dashoffset 1s ease, stroke .4s ease;
  }
  .anel-valor {
    position: absolute; inset: 0; display: flex; flex-direction: column;
    align-items: center; justify-content: center;
  }
  .anel-valor .valor { font-family: var(--font-display); font-size: 17px; font-weight: 700; line-height: 1; }
  .anel-valor .anel-unid { font-size: 10.5px; color: var(--ink-dim); margin-top: 2px; }

  @keyframes shimmer { 0% { background-position: -200% 0; } 100% { background-position: 200% 0; } }
  .skel {
    border-radius: 6px; background: linear-gradient(90deg, var(--panel-2) 25%, var(--line) 37%, var(--panel-2) 63%);
    background-size: 400% 100%; animation: shimmer 1.4s ease infinite;
  }
  .skel-nome { width: 60%; height: 11px; margin-bottom: 10px; }
  .skel-valor { width: 80%; height: 26px; margin-bottom: 10px; }
  .skel-linha { width: 50%; height: 14px; }

  .toggle-botao {
    border: 1px solid var(--line); background: var(--panel-2); color: var(--ink);
    font-family: var(--font-body); font-weight: 600; font-size: 13.5px;
    padding: 8px 14px; border-radius: 9px; cursor: pointer; display: inline-flex; align-items: center; gap: 8px;
  }
  .toggle-botao.ligado { background: color-mix(in srgb, var(--accent-2) 16%, var(--panel-2)); color: var(--accent-2); border-color: color-mix(in srgb, var(--accent-2) 45%, var(--line)); }
  .toggle-botao .ponto { width: 7px; height: 7px; border-radius: 50%; background: var(--ink-dim); }
  .toggle-botao.ligado .ponto { background: var(--accent-2); }
  .toggle-botao:disabled { opacity: .45; cursor: not-allowed; }

  /* comando enviado, esperando a leitura do ESP confirmar: o ponto vira um indicador girando */
  .toggle-botao.enviando, .toggle-modo.enviando { cursor: progress; }
  .toggle-botao.enviando .ponto, .toggle-modo.enviando .ponto {
    display: inline-block; flex: none; width: 11px; height: 11px; background: none; box-shadow: none;
    border: 2px solid currentColor; border-right-color: transparent; animation: girar .8s linear infinite;
  }
  /* bloqueado (automatico ou sem conexao): continua clicavel pra explicar o motivo */
  .toggle-botao.bloqueado, .toggle-modo.bloqueado { opacity: .72; cursor: not-allowed; }
  .toggle-botao.bloqueado::after, .toggle-modo.bloqueado::after {
    content: ''; flex: none; width: 12px; height: 12px; background: currentColor;
    -webkit-mask: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'%3E%3Cpath d='M5 7V5a3 3 0 0 1 6 0v2h.5A1.5 1.5 0 0 1 13 8.5v5a1.5 1.5 0 0 1-1.5 1.5h-7A1.5 1.5 0 0 1 3 13.5v-5A1.5 1.5 0 0 1 4.5 7H5zm1.5 0h3V5a1.5 1.5 0 0 0-3 0v2z'/%3E%3C/svg%3E") center / contain no-repeat;
    mask: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'%3E%3Cpath d='M5 7V5a3 3 0 0 1 6 0v2h.5A1.5 1.5 0 0 1 13 8.5v5a1.5 1.5 0 0 1-1.5 1.5h-7A1.5 1.5 0 0 1 3 13.5v-5A1.5 1.5 0 0 1 4.5 7H5zm1.5 0h3V5a1.5 1.5 0 0 0-3 0v2z'/%3E%3C/svg%3E") center / contain no-repeat;
  }

  /* ---------- controle: modo, ventoinha 2, limites ---------- */
  .controle-linha { display: flex; align-items: center; justify-content: space-between; gap: 12px; flex-wrap: wrap; margin-bottom: 14px; }
  .controle-linha:last-of-type { margin-bottom: 0; }
  .controle-rotulo { font-size: 14px; color: var(--ink-dim); font-weight: 600; }
  .toggle-modo {
    border: 1px solid var(--line); background: var(--panel-2); color: var(--ink-dim);
    font-family: var(--font-body); font-weight: 700; font-size: 13.5px; text-transform: uppercase; letter-spacing: .4px;
    padding: 8px 14px; border-radius: 9px; cursor: pointer; display: inline-flex; align-items: center; gap: 8px;
  }
  .toggle-modo.manual { color: var(--accent); border-color: color-mix(in srgb, var(--accent) 45%, var(--line)); background: color-mix(in srgb, var(--accent) 14%, var(--panel-2)); }
  .toggle-modo .ponto { display: none; border-radius: 50%; }
  .aviso-automatico { font-size: 12.5px; font-weight: 500; color: var(--ink-dim); margin-top: 2px; }
  .ciclo-pendente-chip {
    display: inline-flex; align-items: center; gap: 6px; font-size: 11.5px; font-weight: 700;
    text-transform: uppercase; letter-spacing: .3px; padding: 3px 9px; border-radius: 999px;
    color: var(--accent); border: 1px solid color-mix(in srgb, var(--accent) 45%, var(--line));
    background: color-mix(in srgb, var(--accent) 12%, var(--panel-2)); white-space: nowrap;
  }
  .limites-form { display: grid; grid-template-columns: repeat(3, 1fr); gap: 10px; }
  @media (max-width: 520px) { .limites-form { grid-template-columns: 1fr; } }
  .limite-campo { display: flex; flex-direction: column; gap: 4px; }
  .limite-campo label { font-size: 12px; color: var(--ink-dim); font-weight: 600; white-space: nowrap; }
  .limite-campo input {
    background: var(--panel-2); border: 1px solid var(--line); border-radius: 8px; color: var(--ink);
    font-family: var(--font-mono); font-size: 14px; padding: 8px 10px; width: 100%;
  }
  .limite-campo input:focus { outline: none; border-color: var(--accent); }
  .limites-rodape { display: flex; align-items: center; gap: 12px; margin-top: 12px; flex-wrap: wrap; }
  .botao-salvar {
    border: none; background: var(--accent); color: #1a1005; font-family: var(--font-body);
    font-weight: 700; font-size: 13.5px; padding: 9px 16px; border-radius: 9px; cursor: pointer;
  }
  .botao-salvar:disabled { opacity: .5; cursor: not-allowed; }
  .limites-status { font-size: 13px; color: var(--ink-dim); }
  .limites-status.erro { color: var(--danger); }
  .limites-status.ok { color: var(--accent-2); }
  body.toque .toggle-modo { font-size: 15px; padding: 12px 18px; }
  body.toque .limite-campo input { font-size: 16px; padding: 11px 12px; }
  body.toque .botao-salvar { font-size: 14.5px; padding: 12px 18px; }

  /* ---------- alarmes e eventos (faixa inferior, largura toda) ---------- */
  .inferior { display: grid; grid-template-columns: minmax(300px, 1fr) 1.5fr; gap: 22px; align-items: start; }
  @media (max-width: 860px) { .inferior { grid-template-columns: 1fr; } }
  .subtitulo-secao { display: flex; align-items: center; justify-content: space-between; gap: 10px; min-height: 32px; margin-bottom: 10px; }
  .subtitulo-secao h3 { margin: 0; font-size: 14.5px; font-weight: 700; color: var(--ink); }

  .alarmes-lista { display: flex; flex-direction: column; gap: 8px; }
  .alarme-item {
    /* sem espaco, o botao Reconhecer desce para a linha de baixo em vez de quebrar o texto */
    display: flex; flex-wrap: wrap; align-items: center; gap: 10px; padding: 10px 13px; border-radius: 10px;
    border: 1px solid var(--line); font-size: 12.5px; background: var(--panel-2);
    transition: background .3s ease, border-color .3s ease;
  }
  .alarme-item .faixa { width: 6px; height: 6px; border-radius: 50%; background: var(--accent-2); flex: none; }
  .alarme-item .txt { flex: 1 1 auto; }
  .alarme-item .txt .t1 { font-weight: 600; font-size: 14px; color: var(--ink-dim); }
  .alarme-item .txt .t2 { color: var(--ink-dim); font-size: 13px; margin-top: 2px; }
  .alarme-item.critico {
    padding: 12px 14px; gap: 11px;
    background: color-mix(in srgb, var(--danger) 14%, var(--panel-2));
    border-color: color-mix(in srgb, var(--danger) 55%, var(--line));
  }
  .alarme-item.critico:not(.reconhecido) { animation: pulsarAlarme 1.6s ease-in-out infinite; }
  .alarme-item.critico .faixa { width: 4px; height: auto; align-self: stretch; border-radius: 3px; background: var(--danger); }
  .alarme-item.critico .txt .t1 { color: var(--danger); font-weight: 700; font-size: 14px; }
  @keyframes pulsarAlarme {
    0%, 100% { box-shadow: 0 0 0 0 color-mix(in srgb, var(--danger) 35%, transparent); }
    50% { box-shadow: 0 0 0 5px color-mix(in srgb, var(--danger) 0%, transparent); }
  }
  .botao-reconhecer {
    flex: none; border: 1px solid var(--danger); background: var(--danger); color: #1c0509;
    font-family: var(--font-body); font-weight: 700; font-size: 13px; padding: 7px 12px;
    border-radius: 8px; cursor: pointer;
  }
  .botao-reconhecer:disabled { opacity: .6; cursor: progress; }
  .selo-reconhecido {
    flex: none; font-size: 11.5px; font-weight: 700; text-transform: uppercase; letter-spacing: .4px;
    color: var(--ink-dim); border: 1px solid var(--line); border-radius: 999px; padding: 3px 9px;
  }
  body.toque .botao-reconhecer { font-size: 15px; padding: 12px 16px; }
  body.toque .alarme-item .txt .t2 { font-size: 13.5px; }

  /* ---------- tendencia do processo ---------- */
  .tendencia-topo { display: flex; align-items: center; justify-content: space-between; gap: 12px; flex-wrap: wrap; margin-bottom: 12px; }
  .tendencia-topo .painel-titulo { margin: 0; }
  .tendencia-controles { display: flex; gap: 10px; flex-wrap: wrap; }
  .seletor.compacto button { font-size: 13px; padding: 6px 12px; }
  body.toque .seletor.compacto button { font-size: 14.5px; padding: 11px 16px; }
  .legenda-tendencia { display: flex; flex-wrap: wrap; gap: 4px 18px; margin-bottom: 8px; }
  .legenda-item {
    display: inline-flex; align-items: center; gap: 7px; padding: 4px 2px; border: none; background: none;
    font-family: var(--font-body); font-size: 14px; color: var(--ink); cursor: pointer;
  }
  .legenda-item i { width: 16px; height: 3px; border-radius: 2px; flex: none; }
  .legenda-item b { font-family: var(--font-mono); font-weight: 600; color: var(--ink-dim); font-variant-numeric: tabular-nums; }
  .legenda-item.oculta { opacity: .45; text-decoration: line-through; }
  .legenda-ajuda { font-size: 12.5px; color: var(--ink-dim); align-self: center; }
  body.toque .legenda-item { font-size: 15px; padding: 8px 4px; }
  .grafico-tendencia { position: relative; height: 330px; }
  .grafico-tendencia canvas { position: absolute; inset: 0; width: 100%; height: 100%; display: block; touch-action: pan-y; }
  body.toque .grafico-tendencia { height: 380px; }

  /* ---------- ajustes e PIN ---------- */
  .modal-caixa.caixa-ajustes { width: min(640px, 100%); }
  .ajustes-secao + .ajustes-secao { margin-top: 20px; padding-top: 18px; border-top: 1px solid var(--line); }
  .ajustes-secao h3 { margin: 0 0 6px; font-size: 14px; }
  .ajustes-texto { margin: 0 0 14px; font-size: 13.5px; line-height: 1.5; color: var(--ink-dim); }
  .ajustes-texto code { font-family: var(--font-mono); color: var(--ink); }
  body.toque .ajustes-texto { font-size: 15px; }
  .modal-caixa.caixa-pin { width: min(340px, 100%); text-align: center; }
  .caixa-pin h2 { margin: 0; font-family: var(--font-display); font-size: 20px; }
  .pin-pontos { display: flex; justify-content: center; gap: 12px; min-height: 16px; margin: 16px 0 6px; }
  .pin-pontos i { width: 14px; height: 14px; border-radius: 50%; border: 2px solid var(--ink-dim); }
  .pin-pontos i.cheio { background: var(--ink); border-color: var(--ink); }
  .pin-erro { min-height: 18px; font-size: 13px; color: var(--danger); }
  .teclado-pin { display: grid; grid-template-columns: repeat(3, 1fr); gap: 10px; margin: 8px 0 14px; }
  .teclado-pin button {
    height: 58px; border: 1px solid var(--line); border-radius: 12px; background: var(--panel-2); color: var(--ink);
    font-family: var(--font-mono); font-size: 21px; font-weight: 600; cursor: pointer;
  }
  .teclado-pin button:active { background: var(--line); }
  .teclado-pin .tecla-acao { font-family: var(--font-body); font-size: 14px; color: var(--ink-dim); }
  .teclado-pin .tecla-ok { border: none; background: var(--accent); color: #1a1005; font-family: var(--font-body); font-size: 15px; font-weight: 700; }

  .sensores-grade { display: grid; grid-template-columns: repeat(auto-fit, minmax(200px, 1fr)); gap: 12px; }
  .sensor-tile {
    border: 1px solid var(--line); border-radius: 12px; padding: 14px 16px; background: var(--panel-2);
    border-left: 3px solid var(--accent);
  }
  .sensor-tile.tipo-bmp { border-left-color: #a78bfa; }
  .sensor-tile.erro { border-left-color: var(--danger); }
  .sensor-tile .nome { font-size: 12.5px; color: var(--ink-dim); font-weight: 600; text-transform: uppercase; letter-spacing: .4px; margin-bottom: 8px; }
  .sensor-tile .valor-principal {
    font-family: var(--font-mono); font-size: 26px; font-weight: 700; color: var(--ink); line-height: 1.15;
  }
  .sensor-tile .valor-principal.off { font-size: 15px; font-weight: 400; font-style: italic; color: var(--ink-dim); }
  .sensor-tile .linha { display: flex; justify-content: space-between; align-items: baseline; font-size: 14px; margin-top: 6px; }
  .sensor-tile .linha .r { color: var(--ink-dim); font-size: 13.5px; font-weight: 500; }
  .sensor-tile .linha .v { font-family: var(--font-mono); font-weight: 600; font-size: 15px; }
  .sensor-tile .linha .v.off { color: var(--ink-dim); font-style: italic; font-weight: 400; font-size: 13px; }
  .sensor-tile .mini-graf { width: 100%; height: 34px; display: block; margin-top: 10px; }

  .termo { margin-top: 10px; }
  .termo-trilho {
    position: relative; height: 6px; border-radius: 999px;
    background: linear-gradient(90deg,
      var(--accent-2) 0%, var(--accent-2) 62.5%, var(--accent) 62.5%, var(--accent) 81.25%,
      var(--danger) 81.25%, var(--danger) 100%);
    opacity: .9;
  }
  .termo-ponteiro {
    position: absolute; top: -3px; width: 4px; height: 12px; border-radius: 2px;
    background: var(--ink); box-shadow: 0 0 0 2px var(--panel-2); transform: translateX(-50%);
    transition: left .6s ease;
  }
  .termo-marcas { position: relative; height: 13px; margin-top: 5px; font-family: var(--font-mono); font-size: 11.5px; color: var(--ink-dim); }
  .termo-marcas span { position: absolute; transform: translateX(-50%); white-space: nowrap; }

  .link-rodape { color: var(--ink-dim); text-decoration: underline; text-underline-offset: 3px; }
  .link-rodape:hover { color: var(--ink); }

  [hidden] { display: none !important; }

  /* ---------- eventos recentes ---------- */
  .eventos-lista { display: flex; flex-direction: column; max-height: 340px; overflow-y: auto; }
  .evento { display: flex; align-items: baseline; gap: 10px; padding: 8px 2px; border-bottom: 1px solid var(--line); font-size: 14px; }
  .evento:last-child { border-bottom: none; }
  .evento .ponto { width: 7px; height: 7px; border-radius: 50%; background: var(--accent-2); flex: none; align-self: center; }
  .evento.aviso .ponto { background: var(--accent); }
  .evento.alarme .ponto { background: var(--danger); }
  .evento .hora { font-family: var(--font-mono); font-size: 13px; color: var(--ink-dim); flex: none; }
  .evento .msg { flex: 1; }
  .evento.alarme .msg { color: var(--danger); font-weight: 600; }
  .evento-vazio { font-size: 14px; color: var(--ink-dim); }
  body.toque .evento { font-size: 14.5px; padding: 11px 2px; }
  body.toque .evento .hora { font-size: 14px; }

  /* ---------- grafico grande (clique num cartao de sensor) ---------- */
  .sensor-tile[data-idx] { cursor: pointer; transition: border-color .2s ease, transform .15s ease; }
  .sensor-tile[data-idx]:hover { border-color: var(--ink-dim); transform: translateY(-1px); }
  .modal {
    position: fixed; inset: 0; z-index: 60; display: flex; align-items: center; justify-content: center;
    padding: 20px; background: rgba(4, 8, 13, .72);
  }
  .modal-caixa {
    width: min(900px, 100%); max-height: 100%; overflow-y: auto; background: var(--panel);
    border: 1px solid var(--line); border-radius: 16px; padding: 20px; box-shadow: 0 24px 60px rgba(0,0,0,.5);
  }
  .modal-topo { display: flex; align-items: center; justify-content: space-between; gap: 12px; margin-bottom: 14px; }
  .modal-topo h2 { margin: 0; font-family: var(--font-display); font-size: 20px; }
  .modal-controles { display: flex; flex-wrap: wrap; gap: 10px 18px; margin-bottom: 14px; }
  .seletor { display: inline-flex; border: 1px solid var(--line); border-radius: 10px; overflow: hidden; }
  .seletor button {
    border: none; background: var(--panel-2); color: var(--ink-dim); cursor: pointer;
    font-family: var(--font-body); font-weight: 600; font-size: 13px; padding: 9px 15px;
  }
  .seletor button + button { border-left: 1px solid var(--line); }
  .seletor button.ativo { background: color-mix(in srgb, var(--accent) 18%, var(--panel-2)); color: var(--ink); }
  .modal-grafico { position: relative; height: 340px; border: 1px solid var(--line); border-radius: 12px; background: var(--panel-2); }
  .modal-grafico canvas { position: absolute; inset: 0; width: 100%; height: 100%; display: block; }
  .tooltip-grafico {
    position: absolute; pointer-events: none; padding: 7px 11px; border-radius: 8px; font-size: 13px;
    background: var(--bg); border: 1px solid var(--line); white-space: nowrap; z-index: 2;
  }
  .modal-resumo { display: flex; flex-wrap: wrap; gap: 8px 22px; margin-top: 12px; font-size: 13px; color: var(--ink-dim); }
  .modal-resumo b { color: var(--ink); font-family: var(--font-mono); font-weight: 600; }
  body.toque .seletor button { font-size: 15px; padding: 13px 20px; }
  body.toque .modal-grafico { height: 400px; }
  footer { margin-top: 20px; font-size: 13px; color: var(--ink-dim); display: flex; gap: 14px; flex-wrap: wrap; }

  @keyframes girar { from { transform: rotate(0deg); } to { transform: rotate(360deg); } }
  @keyframes fluirAr { to { stroke-dashoffset: -32; } }
  @keyframes pulsarBrasa { 0%, 100% { opacity: 1; } 50% { opacity: .45; } }
  #brasaBaixo.ligada, #brasaCima.ligada { animation: pulsarBrasa 1.4s ease-in-out infinite; }

  .toast-lista {
    position: fixed; top: 16px; right: 16px; z-index: 50;
    display: flex; flex-direction: column; gap: 8px; max-width: 320px;
  }
  .toast {
    display: flex; align-items: flex-start; gap: 10px; padding: 12px 14px; border-radius: 10px;
    background: color-mix(in srgb, var(--danger) 16%, var(--panel)); border: 1px solid color-mix(in srgb, var(--danger) 55%, var(--line));
    box-shadow: 0 8px 24px rgba(0,0,0,.35); font-size: 13px; color: var(--ink);
    animation: entraToast .3s ease, saiToast .4s ease 4.6s forwards;
  }
  .toast .toast-icone { font-size: 16px; line-height: 1; flex: none; }
  /* ---------- banner de conexao perdida (bem mais visivel que o pill do topo) ---------- */
  .banner-conexao {
    display: flex; align-items: flex-start; gap: 12px; padding: 14px 18px; border-radius: 12px;
    margin: 0 auto 18px; max-width: 1320px;
    background: color-mix(in srgb, var(--danger) 16%, var(--panel));
    border: 1px solid color-mix(in srgb, var(--danger) 55%, var(--line));
    animation: pulsarAlarme 1.8s ease-in-out infinite;
  }
  .banner-icone { font-size: 20px; line-height: 1.3; flex: none; }
  .banner-titulo { font-weight: 700; font-size: 15px; color: var(--danger); }
  .banner-corpo { font-size: 13.5px; color: var(--ink-dim); margin-top: 2px; }
  body.toque .banner-titulo { font-size: 18px; }
  body.toque .banner-corpo { font-size: 14.5px; }
  .toast .toast-titulo { font-weight: 700; color: var(--danger); }
  .toast .toast-corpo { color: var(--ink-dim); font-size: 13px; margin-top: 2px; }
  .toast.bloqueio { background: var(--panel-2); border-color: var(--ink-dim); }
  .toast.bloqueio .toast-titulo { color: var(--ink); }
  body.toque .toast { font-size: 15px; }
  body.toque .toast .toast-corpo { font-size: 14px; }

  /* confirmacao antes de comandos sensiveis (ligar resistencia no manual) */
  .caixa-confirmar { width: min(440px, 100%); }
  .caixa-confirmar h2 { margin: 0 0 8px; font-family: var(--font-display); font-size: 19px; }
  .caixa-confirmar p { margin: 0; color: var(--ink-dim); font-size: 13.5px; line-height: 1.5; }
  .confirmar-botoes { display: flex; justify-content: flex-end; gap: 10px; margin-top: 18px; flex-wrap: wrap; }
  body.toque .caixa-confirmar h2 { font-size: 23px; }
  body.toque .caixa-confirmar p { font-size: 16px; }
  @keyframes entraToast { from { transform: translateX(24px); opacity: 0; } to { transform: translateX(0); opacity: 1; } }
  @keyframes saiToast { to { transform: translateX(24px); opacity: 0; } }
  .ferramenta-botao {
    border: 1px solid var(--line); background: var(--panel); color: var(--ink-dim);
    font-family: var(--font-body); font-weight: 600; font-size: 13px; cursor: pointer;
    padding: 7px 13px; border-radius: 999px; transition: color .2s ease, border-color .2s ease;
  }
  .ferramenta-botao:hover, .ferramenta-botao.ativo { color: var(--ink); border-color: var(--ink-dim); }

  /* Modo toque (HMI): alvos de toque maiores e textos mais legiveis a distancia */
  body.toque { padding-inline: 28px; }
  body.toque .ferramenta-botao { font-size: 15px; padding: 12px 20px; }
  body.toque .pill { font-size: 14.5px; padding: 11px 18px; }
  body.toque .painel-titulo { font-size: 13.5px; }
  body.toque .toggle-botao { font-size: 16px; padding: 14px 20px; min-height: 52px; border-radius: 12px; }
  body.toque .toggle-botao.mini { font-size: 15px; padding: 14px 10px; min-height: 52px; }
  body.toque .ciclo-card .nome { font-size: 16px; }
  body.toque .estado-chip { font-size: 12.5px; padding: 5px 12px; }
  body.toque .medida-cab { font-size: 14px; }
  body.toque .medida-nota { font-size: 13px; }
  body.toque .processo svg { max-width: 360px; }
  body.toque .tile-grande .rotulo { font-size: 13px; }
  body.toque .tile-grande .valor { font-size: 38px; }
  body.toque .tile-grande .anel-valor .valor { font-size: 18px; }  /* tem que caber dentro do anel */
  body.toque .tile-grande .nota { font-size: 13px; }
  body.toque .alarme-item { font-size: 15px; padding: 12px 18px; }
  body.toque .alarme-item .txt .t1 { font-size: 15px; }
  body.toque .sensor-tile .nome { font-size: 13px; }
  body.toque .sensor-tile .valor-principal { font-size: 32px; }
  body.toque .sensor-tile .linha .r { font-size: 13.5px; }
  body.toque .sensor-tile .linha .v { font-size: 17px; }
  body.toque .termo-marcas { font-size: 12px; }
  body.toque .legenda-cor { font-size: 17px; }

  @media (prefers-reduced-motion: reduce) {
    * { animation-duration: .001ms !important; transition-duration: .2s !important; }
  }
</style>
</head>
<body>
<div class="toast-lista" id="toastLista"></div>

<div class="modal" id="modalGrafico" hidden>
  <div class="modal-caixa" role="dialog" aria-modal="true" aria-labelledby="modalTitulo">
    <div class="modal-topo">
      <h2 id="modalTitulo">--</h2>
      <button class="ferramenta-botao" id="modalFechar" type="button">Fechar</button>
    </div>
    <div class="modal-controles">
      <div class="seletor" id="seletorMetrica">
        <button type="button" data-metrica="v1" class="ativo">Temperatura</button>
        <button type="button" data-metrica="v2" id="botaoMetrica2">Umidade</button>
        <button type="button" data-metrica="v3" id="botaoMetrica3" title="Umidade absoluta: gramas de água por m³ de ar">Água no ar</button>
      </div>
      <div class="seletor" id="seletorPeriodo">
        <button type="button" data-horas="1" class="ativo">1 h</button>
        <button type="button" data-horas="6">6 h</button>
        <button type="button" data-horas="12">12 h</button>
        <button type="button" data-horas="24">24 h</button>
      </div>
    </div>
    <div class="modal-grafico">
      <canvas id="canvasGrafico"></canvas>
      <div class="tooltip-grafico" id="tooltipGrafico" hidden></div>
    </div>
    <div class="modal-resumo" id="modalResumo"></div>
  </div>
</div>

<div class="modal" id="modalConfirmar" hidden>
  <div class="modal-caixa caixa-confirmar" role="alertdialog" aria-modal="true" aria-labelledby="confirmarTitulo" aria-describedby="confirmarTexto">
    <h2 id="confirmarTitulo">--</h2>
    <p id="confirmarTexto"></p>
    <div class="confirmar-botoes">
      <button class="ferramenta-botao" id="confirmarCancelar" type="button">Cancelar</button>
      <button class="botao-salvar" id="confirmarOk" type="button">Confirmar</button>
    </div>
  </div>
</div>
<div class="wrap">
  <header>
    <div class="titulo-bloco">
      <h1>Secador de Ar &mdash; Painel WiFi</h1>
      <span class="subtitulo" id="subtitulo">WiFi &middot; bancada de testes</span>
    </div>
    <div class="status-linha">
      <span class="pill" id="pillConexao"><span class="ponto"></span><span id="pillConexaoTxt">lendo o ESP32...</span></span>
      <span class="pill" id="pillAtualizado">&#9200; <span id="pillAtualizadoTxt">--</span></span>
      <button class="ferramenta-botao" id="botaoAjustes" type="button">Ajustes</button>
      <button class="ferramenta-botao" id="botaoToque" type="button">Modo toque</button>
      <button class="ferramenta-botao" id="botaoTelaCheia" type="button">Tela cheia</button>
    </div>
  </header>

  <div class="barra-status" role="status">
    <div class="status-bloco status-geral" id="statusGeral">
      <span class="status-rotulo">Estado geral</span>
      <span class="status-valor"><span id="statusGeralIcone" aria-hidden="true">&#8230;</span><span id="statusGeralTxt">--</span></span>
      <span class="status-detalhe" id="statusGeralDetalhe">aguardando leitura</span>
    </div>
    <div class="status-bloco status-modo" id="statusModo">
      <span class="status-rotulo">Modo</span>
      <span class="status-valor" id="statusModoTxt">--</span>
    </div>
    <div class="status-bloco cresce">
      <span class="status-rotulo">Atividade</span>
      <span class="status-valor" id="statusAtividade">--</span>
    </div>
    <div class="status-bloco status-relogio">
      <span class="status-rotulo" id="statusData">--</span>
      <span class="status-valor" id="statusHora">--:--:--</span>
    </div>
  </div>

  <div class="banner-conexao" id="bannerConexao" hidden>
    <span class="banner-icone">&#9888;&#65039;</span>
    <div class="banner-texto">
      <div class="banner-titulo">Sem resposta do ESP32 (WiFi)</div>
      <div class="banner-corpo" id="bannerConexaoCorpo">Confira se o ESP32 está ligado e se este aparelho está na mesma rede (ou na rede do secador). Na versão de bancada, depois de 30 min sem WiFi ele desliga resistências e ventoinhas por segurança.</div>
    </div>
  </div>

  <div class="grade">
    <!-- ==================== coluna esquerda: processo ==================== -->
    <div>
      <div class="painel">
        <div class="painel-titulo">Processo</div>
        <div class="processo">
          <svg id="desenhoProcesso" viewBox="0 -40 300 585" xmlns="http://www.w3.org/2000/svg">
            <defs>
              <clipPath id="clipColuna"><rect x="75" y="16" width="150" height="390" rx="12"/></clipPath>
            </defs>

            <!-- tubo maior (por fora): o ar da ventoinha sobe pelo vao entre ele e o tubo da silica -->
            <rect x="40" y="-24" width="220" height="500" rx="18" fill="none" stroke="var(--line)" stroke-width="2"/>

            <ellipse cx="150" cy="16" rx="75" ry="14" fill="var(--panel-2)" stroke="var(--line)" stroke-width="2"/>
            <rect x="75" y="16" width="150" height="390" rx="12" fill="var(--panel-2)" stroke="var(--line)" stroke-width="2"/>

            <!-- nivel da silica: sobe ate a umidade mais alta (50% = metade da coluna), na cor dela -->
            <g clip-path="url(#clipColuna)">
              <rect id="fillColuna" x="75" y="406" width="150" height="0" fill="var(--silica-dry)" opacity=".55"/>
            </g>
            <rect x="75" y="16" width="150" height="390" rx="12" fill="none" stroke="var(--line)" stroke-width="2"/>

            <!-- onde termina uma metade de resistencias e comeca a outra (nao ha divisoria) -->
            <line x1="75" y1="211" x2="225" y2="211" stroke="var(--line)" stroke-width="1.5" stroke-dasharray="4 5"/>
            <text transform="translate(276 113.5) rotate(90)" text-anchor="middle" font-family="IBM Plex Sans" font-size="11" font-weight="600" fill="var(--ink-dim)">metade de cima</text>
            <text transform="translate(276 308.5) rotate(90)" text-anchor="middle" font-family="IBM Plex Sans" font-size="11" font-weight="600" fill="var(--ink-dim)">metade de baixo</text>

            <!-- caminho do ar com a ventoinha ligada: entra por baixo, a ventoinha joga pros lados, sobe
                 pelo vao entre os tubos, entra por cima da silica, desce por ela e o vapor sai por baixo -->
            <path id="fluxoEntrada" class="fluxo-ar" d="M150 532 L150 474" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>
            <path id="fluxoSobeEsq" class="fluxo-ar" d="M128 448 L57 448 L57 -6 L108 -6 L108 30" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>
            <path id="fluxoSobeDir" class="fluxo-ar" d="M172 448 L243 448 L243 -6 L192 -6 L192 30" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>
            <path id="fluxoEsquerda" class="fluxo-ar" d="M108 40 L108 396" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>
            <path id="fluxoDireita" class="fluxo-ar" d="M192 40 L192 396" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>
            <path id="vaporEsquerda" class="fluxo-ar" d="M95 418 L95 532" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>
            <path id="vaporDireita" class="fluxo-ar" d="M205 418 L205 532" stroke="var(--ink-dim)" stroke-width="2.5" stroke-dasharray="5 8" stroke-linecap="round" stroke-linejoin="round" fill="none" opacity="0"/>

            <!-- resistencias de cada metade -->
            <rect id="brasaCima" x="94" y="109.5" width="112" height="8" rx="4" fill="var(--line)"/>
            <rect id="brasaBaixo" x="94" y="304.5" width="112" height="8" rx="4" fill="var(--line)"/>

            <ellipse cx="150" cy="406" rx="75" ry="14" fill="var(--panel-2)" stroke="var(--line)" stroke-width="2"/>

            <!-- ventoinha embaixo, soprando pra cima (o grupo de dentro gira em torno do proprio centro) -->
            <g transform="translate(0 253)">
            <g id="grupoVentoinha" style="transform-origin: 150px 195px;">
              <circle cx="150" cy="195" r="22" fill="var(--panel)" stroke="var(--ink-dim)" stroke-width="2"/>
              <path d="M150 177 A18 18 0 0 1 168 195 L150 195 Z" fill="var(--ink-dim)"/>
              <path d="M150 213 A18 18 0 0 1 132 195 L150 195 Z" fill="var(--ink-dim)"/>
              <path d="M132 177 A18 18 0 0 1 150 159 L150 195 Z" fill="var(--ink-dim)" opacity=".55" transform="rotate(180 150 195)"/>
            </g>
            </g>

            <text class="fluxo-ar" x="150" y="544" text-anchor="middle" font-family="IBM Plex Sans" font-size="11" font-weight="600" fill="var(--ink-dim)">entrada de ar</text>
            <text class="fluxo-ar" x="95" y="544" text-anchor="middle" font-family="IBM Plex Sans" font-size="11" font-weight="600" fill="var(--ink-dim)">vapor</text>
            <text class="fluxo-ar" x="205" y="544" text-anchor="middle" font-family="IBM Plex Sans" font-size="11" font-weight="600" fill="var(--ink-dim)">vapor</text>

            <g class="etiqueta-svg">
              <rect x="71" y="54" width="158" height="22" rx="6"/>
              <text x="150" y="69" text-anchor="middle"><tspan class="etq-nome">TOPO</tspan><tspan id="svgS3T" dx="6">--</tspan><tspan id="svgS3U" dx="5"></tspan></text>
            </g>
            <g class="etiqueta-svg">
              <rect x="71" y="151" width="158" height="22" rx="6"/>
              <text x="150" y="166" text-anchor="middle"><tspan class="etq-nome">MEIO SUP.</tspan><tspan id="svgS2T" dx="6">--</tspan><tspan id="svgS2U" dx="5"></tspan></text>
            </g>
            <g class="etiqueta-svg">
              <rect x="71" y="249" width="158" height="22" rx="6"/>
              <text x="150" y="264" text-anchor="middle"><tspan class="etq-nome">MEIO INF.</tspan><tspan id="svgS1T" dx="6">--</tspan><tspan id="svgS1U" dx="5"></tspan></text>
            </g>
            <g class="etiqueta-svg">
              <rect x="71" y="346" width="158" height="22" rx="6"/>
              <text x="150" y="361" text-anchor="middle"><tspan class="etq-nome">BASE</tspan><tspan id="svgS0T" dx="6">--</tspan><tspan id="svgS0U" dx="5"></tspan></text>
            </g>
          </svg>
          <div class="legenda-cor">
            <span><i style="background:var(--silica-dry)"></i>Sílica seca</span>
            <span><i style="background:var(--silica-wet)"></i>Sílica saturada</span>
          </div>
          <button class="ferramenta-botao botao-fluxo" id="botaoFluxo" type="button" aria-pressed="true">Ocultar caminho do ar</button>
        </div>

        <div class="ciclo-card">
          <div class="cabecalho"><span class="nome">Regeneração</span><span class="chips"><span class="estado-chip" id="chipCiclo">--</span><span class="ciclo-pendente-chip" id="chipPendente" hidden>ciclo pendente</span></span></div>
          <div class="medida">
            <div class="medida-cab"><span id="rotuloMaior">Umidade do meio</span><b id="valorSatMaior" class="num">--%</b></div>
            <div class="trilho-limite">
              <div class="barra-saturacao"><i id="barraMaior" style="width:0%;background:var(--silica-dry)"></i></div>
              <span class="marca-limite" id="marcaMaior" hidden></span>
            </div>
            <div class="medida-nota" id="notaMaior"></div>
          </div>
          <div class="medida">
            <div class="medida-cab"><span>Umidade da base</span><b id="valorSatBase" class="num">--%</b></div>
            <div class="trilho-limite">
              <div class="barra-saturacao"><i id="barraBase" style="width:0%;background:var(--silica-dry)"></i></div>
              <span class="marca-limite" id="marcaBase" hidden></span>
            </div>
            <div class="medida-nota" id="notaBase"></div>
          </div>
          <div class="ciclo-info" id="cicloInfo">--</div>
          <div class="metades-linha">
            <div class="metade-bloco">
              <div class="medida-cab"><span>Metade de baixo</span><b id="potenciaBaixo" class="num">--</b></div>
              <button class="toggle-botao mini" id="botaoResistBaixo" type="button"><span class="ponto"></span><span class="rotulo-botao">--</span></button>
            </div>
            <div class="metade-bloco">
              <div class="medida-cab"><span>Metade de cima</span><b id="potenciaCima" class="num">--</b></div>
              <button class="toggle-botao mini" id="botaoResistCima" type="button"><span class="ponto"></span><span class="rotulo-botao">--</span></button>
            </div>
          </div>
        </div>
      </div>

      <div class="painel">
        <div class="painel-titulo">Controle</div>
        <div class="controle-linha">
          <div>
            <span class="controle-rotulo">Modo de operação</span>
            <div class="aviso-automatico" id="avisoModo">No automático o ESP decide sozinho; resistências e Ventoinha 1 ficam bloqueadas.</div>
          </div>
          <button class="toggle-modo" id="botaoModo" type="button"><span class="ponto"></span><span class="rotulo-botao">--</span></button>
        </div>
        <div class="controle-linha">
          <span class="controle-rotulo">Ventoinha 2 (TRIAC 4, teste)</span>
          <button class="toggle-botao" id="botaoVentoinha2" type="button"><span class="ponto"></span><span class="rotulo-botao">--</span></button>
        </div>
      </div>
    </div>

    <!-- ==================== coluna direita ==================== -->
    <div class="coluna-direita">
      <div class="painel">
        <div class="linha-topo-direita">
          <div class="tile-grande">
            <span class="rotulo">Ciclos de sílica</span>
            <div class="anel-progresso">
              <svg viewBox="0 0 100 100">
                <circle class="anel-fundo" cx="50" cy="50" r="42"/>
                <circle class="anel-frente" id="anelCiclos" cx="50" cy="50" r="42"/>
              </svg>
              <div class="anel-valor">
                <span class="valor num" id="valorCiclos">--</span>
                <span class="anel-unid" id="anelMaximo">/ 5000</span>
              </div>
            </div>
            <span class="nota" id="notaCiclos">regenerações desde a instalação</span>
          </div>
          <div class="tile-grande" title="Desvio = pressão no tubo do transformador menos a média da última hora. Bem negativo = transformador puxando ar.">
            <span class="rotulo">Pressão do tubo</span>
            <span class="valor num" id="valorDesvioTubo">--<span class="unid">Pa</span></span>
            <span class="nota" id="notaTubo">BMP180</span>
            <span class="nota" id="notaTendenciaTubo" title="Tendência = quanto a pressão do tubo sobe ou desce por hora (reta pelos últimos 15 min). No automático, escolhe a hora de regenerar; a trava continua como última proteção."></span>
            <canvas id="graficoTubo" title="Desvio (Pa)" style="width:100%;height:32px;display:block;margin-top:4px"></canvas>
            <canvas id="graficoTendenciaTubo" title="Tendência (Pa/h)" style="width:100%;height:32px;display:block;margin-top:2px"></canvas>
            <span class="nota" id="notaTubo24h"></span>
          </div>
          <div class="tile-grande">
            <span class="rotulo">Ventoinha 1</span>
            <button class="toggle-botao" id="botaoVentoinha" type="button"><span class="ponto"></span><span class="rotulo-botao">--</span></button>
          </div>
        </div>
      </div>

      <div class="painel">
        <div class="tendencia-topo">
          <div class="painel-titulo">Tendência do processo</div>
          <div class="tendencia-controles">
            <div class="seletor compacto" id="seletorTendMetrica">
              <button type="button" data-metrica="v2" class="ativo">Umidade</button>
              <button type="button" data-metrica="v3" title="Umidade absoluta: gramas de água por m³ de ar">Água no ar</button>
              <button type="button" data-metrica="v1">Temperatura</button>
            </div>
            <div class="seletor compacto" id="seletorTendPeriodo">
              <button type="button" data-horas="1" class="ativo">1 h</button>
              <button type="button" data-horas="6">6 h</button>
              <button type="button" data-horas="12">12 h</button>
              <button type="button" data-horas="24">24 h</button>
            </div>
          </div>
        </div>
        <div class="legenda-tendencia" id="legendaTendencia"></div>
        <div class="grafico-tendencia">
          <canvas id="canvasTendencia" aria-label="Gráfico de tendência dos 4 sensores da sílica"></canvas>
          <div class="tooltip-grafico" id="tooltipTendencia" hidden></div>
        </div>
      </div>

      <div class="painel">
        <div class="painel-titulo">Sensores</div>
        <div class="sensores-grade" id="grade-sensores"></div>
      </div>
    </div>
  </div>

  <!-- ==================== faixa inferior: alarmes e eventos ==================== -->
  <div class="painel">
    <div class="painel-titulo">Alarmes e eventos</div>
    <div class="inferior">
      <div>
        <div class="subtitulo-secao"><h3>Alarmes</h3></div>
        <div class="alarmes-lista">
          <div class="alarme-item ok" id="alarmeFalha">
            <div class="faixa"></div>
            <div class="txt"><div class="t1">Falha de funcionamento</div><div class="t2" id="alarmeFalhaTxt">nenhuma falha registrada</div></div>
            <span class="alarme-acao" id="alarmeFalhaAcao"></span>
          </div>
          <div class="alarme-item ok" id="alarmeSaturacao">
            <div class="faixa"></div>
            <div class="txt"><div class="t1">Saturação / fim de vida da sílica</div><div class="t2" id="alarmeSaturacaoTxt">dentro do limite de ciclos</div></div>
            <span class="alarme-acao" id="alarmeSaturacaoAcao"></span>
          </div>
        </div>
      </div>
      <div>
        <div class="subtitulo-secao">
          <h3>Eventos recentes</h3>
          <div class="seletor compacto" id="seletorEventos">
            <button type="button" data-filtro="todos" class="ativo">Todos</button>
            <button type="button" data-filtro="alertas">Alarmes e avisos</button>
          </div>
        </div>
        <div class="eventos-lista" id="listaEventos"><div class="evento-vazio">Nenhum evento desde que a página abriu</div></div>
      </div>
    </div>
  </div>

  <footer>
    <span id="rodapeStatus">aguardando primeira leitura...</span>
    <a class="link-rodape" href="/historico.csv">Exportar leituras (CSV, até 24 h)</a>
    <a class="link-rodape" href="/update">Atualizar firmware (OTA)</a>
  </footer>
</div>

<!-- ==================== ajustes (fora da tela de operacao) ==================== -->
<div class="modal" id="modalAjustes" hidden>
  <div class="modal-caixa caixa-ajustes" role="dialog" aria-modal="true" aria-labelledby="ajustesTitulo">
    <div class="modal-topo">
      <h2 id="ajustesTitulo">Ajustes</h2>
      <button class="ferramenta-botao" id="ajustesFechar" type="button">Fechar</button>
    </div>
    <div class="ajustes-secao">
      <h3>Temperatura de regeneração</h3>
      <p class="ajustes-texto">O ESP dosa cada metade de resistências para segurar o sensor dela nessa temperatura (meio inferior na metade de baixo, topo na metade de cima). Pode mudar em qualquer modo, inclusive no meio de um ciclo. O corte de emergência é fixo no firmware (<span id="textoEmergencia">105</span> °C).</p>
      <div class="limites-form">
        <div class="limite-campo">
          <label for="campoTempAlvo">Temperatura alvo (°C)</label>
          <input type="number" id="campoTempAlvo" min="30" max="100" step="0.5">
        </div>
      </div>
      <div class="limites-rodape">
        <button class="botao-salvar" id="botaoSalvarAlvo" type="button">Salvar alvo</button>
        <span class="limites-status" id="alvoStatus"></span>
      </div>
    </div>
    <div class="ajustes-secao">
      <h3>Limites do controle automático</h3>
      <p class="ajustes-texto">Gravados no ESP32. No firmware WiFi só dá pra mudar no modo manual; o ESP recusa valores inválidos e mantém os anteriores.</p>
      <div class="limites-form">
        <div class="limite-campo">
          <label for="campoLimiteLigar">Ligar: qualquer sensor acima de (%)</label>
          <input type="number" id="campoLimiteLigar" min="0" max="100" step="0.1">
        </div>
        <div class="limite-campo">
          <label for="campoLimiteDesligar">Desligar: base abaixo de (%)</label>
          <input type="number" id="campoLimiteDesligar" min="0" max="100" step="0.1">
        </div>
        <div class="limite-campo">
          <label for="campoTempMaxima">Temp. máxima do manual (°C)</label>
          <input type="number" id="campoTempMaxima" min="0" max="125" step="0.1">
        </div>
      </div>
      <div class="limites-rodape">
        <button class="botao-salvar" id="botaoSalvarLimites" type="button">Salvar limites</button>
        <span class="limites-status" id="limitesStatus"></span>
      </div>
    </div>
    <div class="ajustes-secao">
      <h3>Acesso</h3>
      <p class="ajustes-texto" id="ajustesPinTexto">--</p>
    </div>
  </div>
</div>

<!-- ==================== PIN (teclado na tela, pra IHM sem teclado fisico) ==================== -->
<div class="modal" id="modalPin" hidden>
  <div class="modal-caixa caixa-pin" role="dialog" aria-modal="true" aria-labelledby="pinTitulo">
    <h2 id="pinTitulo">Digite o PIN</h2>
    <div class="pin-pontos" id="pinPontos" aria-live="polite"></div>
    <div class="pin-erro" id="pinErro"></div>
    <div class="teclado-pin" id="tecladoPin">
      <button type="button" data-tecla="1">1</button><button type="button" data-tecla="2">2</button><button type="button" data-tecla="3">3</button>
      <button type="button" data-tecla="4">4</button><button type="button" data-tecla="5">5</button><button type="button" data-tecla="6">6</button>
      <button type="button" data-tecla="7">7</button><button type="button" data-tecla="8">8</button><button type="button" data-tecla="9">9</button>
      <button type="button" data-tecla="apagar" class="tecla-acao">Apagar</button><button type="button" data-tecla="0">0</button><button type="button" data-tecla="ok" class="tecla-ok">OK</button>
    </div>
    <button class="ferramenta-botao" id="pinCancelar" type="button">Cancelar</button>
  </div>
</div>

<script>
(function () {
  // Referencias do firmware: tempReliga = temperatura alvo do controle de potencia, tempCorte = corte de
  // emergencia, e o limite de ciclos da silica. Vem do
  // config.json via /api/dados ("referencias"); estes valores so valem ate a primeira leitura.
  // A escala do termometro vai de 20 C ate um pouco acima do corte.
  var TEMP_RELIGAR = 70, TEMP_DESLIGAR = 85, CICLOS_MAXIMOS = 5000, TEMP_ESCALA_MIN = 20, TEMP_ESCALA_MAX = 100;

  function aplicarReferencias(ref) {
    if (!ref) return;
    TEMP_RELIGAR = ref.tempReliga;
    TEMP_DESLIGAR = ref.tempCorte;
    CICLOS_MAXIMOS = ref.ciclosMaximos;
    TEMP_ESCALA_MAX = Math.max(100, Math.ceil((TEMP_DESLIGAR + 15) / 10) * 10);
    document.getElementById('anelMaximo').textContent = '/ ' + CICLOS_MAXIMOS;
  }

  function posicaoTemp(t) {
    var pct = (t - TEMP_ESCALA_MIN) / (TEMP_ESCALA_MAX - TEMP_ESCALA_MIN) * 100;
    return Math.max(0, Math.min(100, pct));
  }

  function termometroHTML(temperatura) {
    var ponteiro = temperatura == null ? '' :
      '<i class="termo-ponteiro" style="left:' + posicaoTemp(temperatura).toFixed(1) + '%"></i>';
    // faixas de cor nas posicoes reais do alvo e da emergencia (verde / laranja / vermelho)
    var a = posicaoTemp(TEMP_RELIGAR).toFixed(1), b = posicaoTemp(TEMP_DESLIGAR).toFixed(1);
    var faixas = 'background:linear-gradient(90deg,var(--accent-2) 0%,var(--accent-2) ' + a + '%,var(--accent) ' + a +
      '%,var(--accent) ' + b + '%,var(--danger) ' + b + '%,var(--danger) 100%)';
    return '<div class="termo" title="Alvo do controle: ' + TEMP_RELIGAR + '&deg;C (o ESP dosa a metade de resistências pra segurar este sensor aí); acima de ' +
      TEMP_DESLIGAR + '&deg;C corte de emergência"><div class="termo-trilho" style="' + faixas + '">' + ponteiro + '</div>' +
      '<div class="termo-marcas">' +
      // alvo a esquerda da marca e corte a direita: com os dois perto nao se encostam
      '<span style="left:' + posicaoTemp(TEMP_RELIGAR).toFixed(1) + '%;transform:translateX(-100%);padding-right:3px">' + TEMP_RELIGAR + '&deg;</span>' +
      '<span style="left:' + posicaoTemp(TEMP_DESLIGAR).toFixed(1) + '%;transform:none;padding-left:3px">' + TEMP_DESLIGAR + '&deg;</span>' +
      '</div></div>';
  }

  // Mostrado enquanto o backend ainda nao leu nenhum sensor (primeiros segundos apos abrir o painel).
  var SKELETON_SENSORES_HTML = Array.from({ length: 6 }).map(function () {
    return '<div class="sensor-tile"><div class="skel skel-nome"></div>' +
      '<div class="skel skel-valor"></div><div class="skel skel-linha"></div></div>';
  }).join('');

  // Nao ha timeout padrao em fetch(): sem isso, uma unica leitura Modbus lenta (porta serial
  // ocupada, timeout do escravo) trava o ciclo de atualizacao pra sempre.
  async function fetchComTimeout(url, opts, ms) {
    var controle = new AbortController();
    var id = setTimeout(function () { controle.abort(); }, ms);
    try {
      opts = opts || {};
      opts.signal = controle.signal;
      return await fetch(url, opts);
    } finally {
      clearTimeout(id);
    }
  }

  // ---------- adaptador WiFi ----------
  // O ESP responde /dados e /historico; estas funcoes convertem pro formato que o resto da pagina
  // usa. O firmware nao guarda eventos, faixas de aquecimento nem alarme reconhecido: isso e montado
  // aqui no navegador, a partir do que a pagina viu desde que abriu.
  var historicoWifi = null;          // { dados: resposta de /historico, recebidoEm: segundos }
  var eventosLocais = [];            // o mais novo primeiro
  var faixasAquecimento = [[], []];  // [inicio, fim] (segundos) em que cada metade aqueceu
  var faixaAberta = [false, false];
  var reconhecidosLocais = {};       // alarme -> reconhecido (vale enquanto o alarme estiver ativo)
  var anteriorEventos = null;

  function agoraSeg() { return Date.now() / 1000; }

  // Caminho do ar no desenho (linhas e textos): mostrar/ocultar, lembrado neste navegador
  var mostrarFluxo = true;
  try { mostrarFluxo = localStorage.getItem('painelMostrarFluxo') !== '0'; } catch (e) {}
  function aplicarMostrarFluxo() {
    document.getElementById('desenhoProcesso').classList.toggle('sem-fluxo', !mostrarFluxo);
    var botao = document.getElementById('botaoFluxo');
    botao.textContent = mostrarFluxo ? 'Ocultar caminho do ar' : 'Mostrar caminho do ar';
    botao.setAttribute('aria-pressed', mostrarFluxo ? 'true' : 'false');
  }
  document.getElementById('botaoFluxo').addEventListener('click', function () {
    mostrarFluxo = !mostrarFluxo;
    try { localStorage.setItem('painelMostrarFluxo', mostrarFluxo ? '1' : '0'); } catch (e) {}
    aplicarMostrarFluxo();
  });
  aplicarMostrarFluxo();

  // Ordem fixa dos sensores em /dados e /historico: os 4 SHT40 da silica de baixo pra cima, depois
  // BMP180 (no tubo do transformador) e LM35 (placa). Cada metade de resistencias e dosada pelo
  // sensor mais alto dela. O ciclo liga pelos 2 sensores do meio (o topo recebe o ar de fora direto
  // e marca mais umidade que a silica) e termina pela base.
  var S_BASE = 0, SENSORES_SILICA = 4;
  var SENSORES_LIGAR = [1, 2];
  var SENSOR_CONTROLE = [1, 3];  // metade de baixo: meio inferior; metade de cima: topo
  var NOMES_CURTOS = ['base', 'meio inferior', 'meio superior', 'topo'];

  // O sensor da silica com a umidade mais alta (nivel do desenho): { idx, valor }
  function maisUmido(sensores) {
    var maior = null;
    for (var k = 0; k < SENSORES_SILICA; k++) {
      var s = sensores[k];
      if (s && s.ok && (!maior || s.valor2 > maior.valor)) maior = { idx: k, valor: s.valor2 };
    }
    return maior;
  }

  // O sensor do meio mais umido (o que liga o ciclo): { idx, valor }
  function maisUmidoMeio(sensores) {
    var maior = null;
    SENSORES_LIGAR.forEach(function (k) {
      var s = sensores[k];
      if (s && s.ok && (!maior || s.valor2 > maior.valor)) maior = { idx: k, valor: s.valor2 };
    });
    return maior;
  }

  function nomeExibicao(nome) {
    return nome.replace('Eletronica', 'Eletrônica');
  }

  // BMP180: a pressao fica em Pa, com todos os digitos (pra acompanhar variacoes pequenas)
  function converterSensor(s) {
    return { nome: nomeExibicao(s.nome), tipo: s.tipo, ok: !!s.ok, valor1: s.valor1, valor2: s.valor2 };
  }

  // Pontos { ts, v1, v2 } de um sensor. O /historico so traz os valores (um a cada intervaloSeg,
  // do mais antigo pro mais novo); o horario e reconstruido contando pra tras a partir de agora.
  function serieHistorico(idx) {
    if (!historicoWifi) return [];
    var s = historicoWifi.dados.series[idx];
    if (!s) return [];
    var n = s.valor1.length, passo = historicoWifi.dados.intervaloSeg, fim = historicoWifi.recebidoEm;
    var pontos = [];
    for (var i = 0; i < n; i++) {
      // v3 = umidade absoluta (so faz sentido nos SHT40)
      pontos.push({ ts: fim - (n - 1 - i) * passo, v1: s.valor1[i], v2: s.valor2[i],
        v3: s.tipo === 'SHT40' ? umidadeAbsoluta(s.valor1[i], s.valor2[i]) : null });
    }
    return pontos;
  }

  // Umidade absoluta (g de agua por m3 de ar) a partir da temperatura (C) e da umidade relativa (%)
  // do SHT40. A relativa cai so de esquentar o ar; a absoluta nao: mostra a quantidade real de agua.
  // Pressao de saturacao pela formula de Magnus (hPa); 216,7 converte hPa/K em g/m3.
  function umidadeAbsoluta(temperatura, umidadeRelativa) {
    var saturacao = 6.112 * Math.exp(17.62 * temperatura / (243.12 + temperatura));
    return 216.7 * (umidadeRelativa / 100) * saturacao / (273.15 + temperatura);
  }

  function recortarPeriodo(pontos, horas) {
    var inicio = agoraSeg() - horas * 3600;
    return pontos.filter(function (p) { return p.ts >= inicio; });
  }

  async function carregarHistoricoWifi() {
    try {
      var r = await fetchComTimeout('/historico', {}, 8000);
      if (!r.ok) throw new Error('HTTP ' + r.status);
      historicoWifi = { dados: await r.json(), recebidoEm: agoraSeg() };
    } catch (e) {
      // mantem o ultimo historico; tenta de novo no proximo ciclo
    }
  }

  function registrarEvento(tipo, msg) {
    eventosLocais.unshift({ ts: agoraSeg(), tipo: tipo, msg: msg });
    if (eventosLocais.length > 50) eventosLocais.pop();
  }

  function descreverLeito(d) {
    var base = d.sensores[S_BASE], maior = maisUmido(d.sensores), partes = [];
    if (base && base.ok) partes.push('base ' + base.valor2.toFixed(0) + '%');
    if (maior) partes.push('mais úmido: ' + NOMES_CURTOS[maior.idx] + ' ' + maior.valor.toFixed(0) + '%');
    return partes.length ? ' (' + partes.join(', ') + ')' : '';
  }

  // Motivo do ultimo reinicio do ESP (/dados "reinicio")
  var TEXTOS_REINICIO = {
    energia: 'energia ligada, botão reset ou gravação USB', brownout: 'queda de tensão (brownout)',
    watchdog: 'watchdog (programa travou)', panic: 'erro no programa', software: 'reinício pelo software (OTA)',
  };
  function textoReinicio(codigo) { return TEXTOS_REINICIO[codigo] || 'desconhecido'; }

  function horasMaximoCiclo(d) {
    var seg = d.referencias && d.referencias.tempoMaximoCicloSeg;
    return seg ? Math.round(seg / 3600) : 4;
  }

  function textoCicloEsgotado(d) {
    return 'Ciclo encerrado pelo tempo máximo (' + horasMaximoCiclo(d) + ' h) sem a base secar' + descreverLeito(d);
  }

  // Compara com a leitura anterior e registra o que mudou.
  function detectarEventos(d) {
    var a = anteriorEventos;
    anteriorEventos = {
      conectado: true, ventoinha: d.ventoinha, ventoinha2: d.ventoinha2,
      metades: d.metades.map(function (m) { return m.ligada; }),
      emergencia: d.metades.some(function (m) { return m.emergencia; }),
      aquecendo: d.ciclo.aquecendo, pendente: d.ciclo.pendente, esgotado: d.ciclo.esgotado,
      ventilando: d.ciclo.posVentilacaoSeg > 0,
      modo: d.modoManual, limites: d.limites, falha: d.alarmeFalha, sat: d.alarmeSaturacao,
      ciclos: d.ciclosSilica, uptime: d.uptime, ok: d.sensores.map(function (s) { return s.ok; }),
      travaria: !!(d.tubo && d.tubo.travaria), refPronta: !!(d.tubo && d.tubo.referenciaPronta),
      liberacoesTubo: d.tubo ? d.tubo.liberacoesPorTempo || 0 : 0,
      estadoTubo: d.tubo ? d.tubo.estado : null,
      comAviso: d.tubo ? d.tubo.travasComAviso || 0 : 0, semAviso: d.tubo ? d.tubo.travasSemAviso || 0 : 0,
      pausasTend: d.tubo ? d.tubo.pausasPorTendencia || 0 : 0, partidasPrazo: d.tubo ? d.tubo.partidasPorPrazo || 0 : 0,
    };
    var agora = anteriorEventos;
    var desvioTexto = d.tubo && d.tubo.desvioPa != null ? ' (desvio ' + comSinal(d.tubo.desvioPa) + ' Pa)' : '';
    if (!a) {
      registrarEvento('info', 'Página aberta: eventos registrados a partir de agora');
      if (d.ciclo.esgotado) registrarEvento('aviso', textoCicloEsgotado(d));
      if (agora.travaria) registrarEvento('aviso', 'Pressão do tubo: transformador puxando ar' + desvioTexto + (d.modoManual ? ' (manual: sem trava)' : ' — regeneração travada'));
      return;
    }
    if (agora.travaria !== a.travaria) {
      registrarEvento(agora.travaria ? 'aviso' : 'info', agora.travaria
        ? 'Pressão do tubo: transformador puxando ar' + desvioTexto + (d.modoManual ? ' (manual: sem trava)' : ' — regeneração TRAVADA')
        : 'Pressão do tubo: normalizada' + desvioTexto + ' — trava liberada');
    }
    if (agora.liberacoesTubo > a.liberacoesTubo) {
      registrarEvento('aviso', 'Pressão do tubo: travaria há mais de ' + Math.round((d.tubo.travaMaximaSeg || 43200) / 3600) +
        ' h e foi liberada pela segurança; referência descartada, formando outra (regeneração bloqueada nessa 1 h)');
    }
    // tendencia (fase 1, so medicao): entrada em aquecendo / expelindo / esfriando e o aviso antes da trava
    if (agora.estadoTubo !== a.estadoTubo && TEXTO_ESTADO_TUBO_EVENTO[agora.estadoTubo]) {
      registrarEvento('info', 'Pressão do tubo: ' + TEXTO_ESTADO_TUBO_EVENTO[agora.estadoTubo] +
        (d.tubo.inclinacaoPaH != null ? ' (tendência ' + comSinal(d.tubo.inclinacaoPaH) + ' Pa/h)' : ''));
    }
    if (agora.comAviso > a.comAviso) {
      registrarEvento('info', 'Pressão do tubo: a tendência avisou ' + d.tubo.antecipacaoMin + ' min antes da trava');
    }
    if (agora.semAviso > a.semAviso) registrarEvento('info', 'Pressão do tubo: trava sem aviso da tendência');
    if (agora.pausasTend > a.pausasTend) {
      registrarEvento('aviso', 'Regeneração pausada: transformador esfriando' +
        (d.tubo.inclinacaoPaH != null ? ' (tendência ' + comSinal(d.tubo.inclinacaoPaH) + ' Pa/h)' : '') + ' — ciclo pendente');
    }
    if (agora.partidasPrazo > a.partidasPrazo) {
      registrarEvento('aviso', 'Regeneração iniciada pelo prazo de espera (' + Math.round(d.tubo.prazoEsperaSeg / 3600) +
        ' h) com o transformador esfriando; a trava de -' + d.tubo.limitePa + ' Pa continua valendo');
    }
    if (agora.refPronta && !a.refPronta && d.tubo.referenciaPa != null) {
      registrarEvento('info', 'Pressão do tubo: referência pronta (' + d.tubo.referenciaPa.toFixed(0) + ' Pa)');
    }
    if (!a.conectado) registrarEvento('info', 'Conexão com o ESP32 restabelecida');
    if (d.uptime < a.uptime) {
      registrarEvento('aviso', 'O ESP32 reiniciou (motivo: ' + textoReinicio(d.reinicio) + '; tudo volta desligado, em automático)');
    }
    if (agora.pendente && !a.pendente && !d.modoManual) registrarEvento('info', 'Ciclo de regeneração iniciado' + descreverLeito(d));
    if (agora.esgotado && !a.esgotado) {
      registrarEvento('alarme', textoCicloEsgotado(d));
      mostrarToast('Tempo máximo de ciclo', textoCicloEsgotado(d));
    }
    if (d.modoManual !== a.modo) registrarEvento('info', d.modoManual ? 'Modo MANUAL ativado' : 'Modo AUTOMÁTICO ativado');
    if (a.limites && d.limites && ['ligar', 'desligar', 'temp'].some(function (k) { return Math.abs(d.limites[k] - a.limites[k]) > 0.05; })) {
      registrarEvento('info', 'Limites atualizados: ligar ' + d.limites.ligar.toFixed(1) + '%, desligar ' +
        d.limites.desligar.toFixed(1) + '%, temp. máxima ' + d.limites.temp.toFixed(1) + ' °C');
    }
    if (a.limites && d.limites && d.limites.alvo != null && Math.abs(d.limites.alvo - a.limites.alvo) > 0.05) {
      registrarEvento('info', 'Temperatura alvo alterada para ' + d.limites.alvo.toFixed(1) + ' °C');
    }
    if (agora.emergencia !== a.emergencia) {
      if (agora.emergencia) {
        registrarEvento('alarme', 'Corte de emergência: um sensor passou de ' + TEMP_DESLIGAR + ' °C e as resistências foram desligadas');
        mostrarToast('Corte de emergência', 'Um sensor passou de ' + TEMP_DESLIGAR + ' °C: resistências desligadas até a temperatura cair abaixo do alvo.');
      } else {
        registrarEvento('info', 'Temperatura normalizada, controle de potência retomado');
      }
    }
    if (d.ventoinha !== a.ventoinha) registrarEvento('info', d.ventoinha ? 'Ventoinha 1 ligada' : 'Ventoinha 1 desligada');
    if (d.ventoinha2 !== a.ventoinha2) registrarEvento('info', d.ventoinha2 ? 'Ventoinha 2 ligada' : 'Ventoinha 2 desligada');
    // no manual cada metade tem o seu botao; no automatico as duas andam juntas (um evento so)
    if (d.modoManual) {
      d.metades.forEach(function (m, i) {
        if (m.ligada !== a.metades[i]) registrarEvento('info', m.nome + ': resistências ' + (m.ligada ? 'ligadas' : 'desligadas') + descreverLeito(d));
      });
    } else if (agora.aquecendo !== a.aquecendo) {
      registrarEvento('info', 'Resistências ' + (agora.aquecendo ? 'ligadas' : 'desligadas') + descreverLeito(d));
    }
    if (agora.ventilando && !a.ventilando) registrarEvento('info', 'Ventilando depois do ciclo, para tirar o vapor que sobrou');
    if (d.alarmeFalha !== a.falha) {
      registrarEvento(d.alarmeFalha ? 'alarme' : 'info', d.alarmeFalha ? 'ALARME: falha de funcionamento' : 'Alarme de falha de funcionamento normalizado');
    }
    if (d.alarmeSaturacao !== a.sat) {
      registrarEvento(d.alarmeSaturacao ? 'alarme' : 'info', d.alarmeSaturacao ? 'ALARME: sílica-gel saturada / fim de vida' : 'Alarme de saturação da sílica normalizado');
    }
    if (d.ciclosSilica != null && a.ciclos != null && d.ciclosSilica > a.ciclos) {
      registrarEvento('info', 'Ciclo de regeneração concluído (total: ' + d.ciclosSilica +
        (d.ciclo.ultimoDuracaoSeg ? ', durou ' + formatarDuracao(d.ciclo.ultimoDuracaoSeg) : '') + ')');
    }
    d.sensores.forEach(function (s, i) {
      if (a.ok[i] === undefined || s.ok === a.ok[i]) return;
      registrarEvento(s.ok ? 'info' : 'aviso', 'Sensor ' + s.nome + (s.ok ? ' voltou a responder' : ' sem leitura'));
    });
  }

  function registrarSemConexao() {
    if (anteriorEventos && anteriorEventos.conectado) {
      registrarEvento('aviso', 'Conexão com o ESP32 perdida (sem resposta pelo WiFi)');
      anteriorEventos.conectado = false;
    }
  }

  // Faixas de aquecimento da tendencia, uma linha por metade. Quando a pagina ve uma metade aquecendo
  // pela primeira vez, a faixa comeca no "desdeSeg" do ciclo que o ESP informa (ligou antes da pagina abrir).
  function acompanharAquecimento(d) {
    var agora = d.ultimaAtualizacao;
    d.metades.forEach(function (m, i) {
      var faixas = faixasAquecimento[i];
      if (!m.ligada) { faixaAberta[i] = false; return; }
      if (faixaAberta[i]) { faixas[faixas.length - 1][1] = agora; return; }
      faixas.push([agora - (d.ciclo.desdeSeg || 0), agora]);
      faixaAberta[i] = true;
    });
  }

  // /dados do firmware WiFi -> formato do painel
  function converterDados(w) {
    var sensores = (w.sensores || []).map(converterSensor);
    var ventoinhas = w.ventoinhas || [], c = w.ciclo || {};
    var ciclos = w.ciclos != null ? w.ciclos : null;
    var d = {
      conectado: true, simulacao: false, sensores: sensores,
      ventoinha: !!(ventoinhas[0] && ventoinhas[0].ligada), ventoinha2: !!(ventoinhas[1] && ventoinhas[1].ligada),
      modoManual: !!w.modoManual, limites: w.limites,
      // um ciclo so, das 2 metades juntas (ver handleDados no firmware)
      ciclo: {
        aquecendo: !!c.aquecendo, desdeSeg: c.desdeSeg != null ? c.desdeSeg : null, pendente: !!c.pendente,
        tempoSeg: c.tempoSeg || 0, esgotado: !!c.esgotado, posVentilacaoSeg: c.posVentilacaoSeg || 0,
        ultimoDuracaoSeg: c.ultimoDuracaoSeg || 0, ultimoHaMin: c.ultimoHaMin != null ? c.ultimoHaMin : -1,
      },
      metades: (w.metades || []).map(function (m) {
        return { nome: m.nome, ligada: !!m.ligada, potencia: m.potencia != null ? m.potencia : null, emergencia: !!m.emergencia };
      }),
      // falha geral = nenhum sensor I2C respondendo (o LM35 e analogico e sempre "le" alguma coisa,
      // entao fica fora)
      alarmeFalha: !sensores.slice(0, 5).some(function (s) { return s.ok; }),
      alarmeSaturacao: ciclos != null && ciclos >= ((w.referencias && w.referencias.ciclosMaximos) || CICLOS_MAXIMOS),
      ciclosSilica: ciclos, ultimaAtualizacao: agoraSeg(),
      ip: w.ip, rssi: w.rssi, rede: w.rede, clientes: w.clientes,  // rede/clientes: so na rede propria
      uptime: w.uptime, compilado: w.compilado, reinicio: w.reinicio, etapaReinicio: w.etapaReinicio,
      referencias: w.referencias,  // emergencia (tempCorte), alvo (tempReliga) e ciclos maximos
      tubo: w.tubo || null,        // pressao do tubo do transformador (ver aplicarTubo)
    };
    // mini-grafico de cada cartao: ultima 1 h do historico (LM35 so tem temperatura)
    d.historico = sensores.map(function (s, i) {
      var pontos = serieHistorico(i).slice(-30);
      return {
        valor1: pontos.map(function (p) { return p.v1; }),
        valor2: pontos.map(function (p) { return s.tipo === 'LM35' ? p.v1 : p.v2; }),
      };
    });
    acompanharAquecimento(d);
    detectarEventos(d);
    if (!d.alarmeFalha) delete reconhecidosLocais.falha;
    if (!d.alarmeSaturacao) delete reconhecidosLocais.saturacao;
    d.alarmesReconhecidos = reconhecidosLocais;
    d.eventos = eventosLocais.slice(0, 30);
    return d;
  }

  function formatarTempoLigado(seg) {
    var dias = Math.floor(seg / 86400), h = Math.floor(seg % 86400 / 3600), min = Math.floor(seg % 3600 / 60);
    if (dias) return dias + 'd ' + h + 'h';
    if (h) return h + 'h' + String(min).padStart(2, '0');
    return min + 'min';
  }

  function corSaturacao(pct) {
    var dry = [79, 168, 232], wet = [232, 112, 159];
    var t = Math.max(0, Math.min(1, pct / 100));
    var r = Math.round(dry[0] + (wet[0] - dry[0]) * t);
    var g = Math.round(dry[1] + (wet[1] - dry[1]) * t);
    var b = Math.round(dry[2] + (wet[2] - dry[2]) * t);
    return 'rgb(' + r + ',' + g + ',' + b + ')';
  }

  function desenharSparkline(canvas, dados, cor) {
    var w = canvas.width = canvas.clientWidth;
    var h = canvas.height = 32;
    var ctx = canvas.getContext('2d');
    ctx.clearRect(0, 0, w, h);
    if (!dados || dados.length < 2) return;
    var min = Math.min.apply(null, dados), max = Math.max.apply(null, dados);
    var margem = (max - min) * 0.15 || 1;
    var minY = min - margem, maxY = max + margem;
    var passoX = w / (dados.length - 1);
    ctx.beginPath();
    dados.forEach(function (v, i) {
      var x = i * passoX;
      var y = h - ((v - minY) / (maxY - minY)) * h;
      if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.strokeStyle = cor; ctx.lineWidth = 2; ctx.lineJoin = 'round'; ctx.stroke();
    ctx.lineTo(w, h); ctx.lineTo(0, h); ctx.closePath();
    var grad = ctx.createLinearGradient(0, 0, 0, h);
    grad.addColorStop(0, cor + '99'); grad.addColorStop(1, cor + '05');
    ctx.fillStyle = grad; ctx.fill();
  }

  function formatarDuracao(seg) {
    if (seg < 60) return seg + 's';
    if (seg < 3600) return Math.floor(seg / 60) + 'min';
    return Math.floor(seg / 3600) + 'h' + String(Math.floor(seg % 3600 / 60)).padStart(2, '0');
  }

  function formatarLimite(v) { return String(Math.round(v * 10) / 10); }

  // -12 / +8 (Pa)
  function comSinal(v) { return (v > 0 ? '+' : '') + Math.round(v); }

  // Estado do transformador calculado pela tendencia da pressao do tubo (fase 1: so medicao)
  var TEXTO_ESTADO_TUBO = { calculando: 'calculando', estavel: 'estável', aquecendo: 'aquecendo',
    expelindo: 'expelindo (parado em cima)', esfriando: 'esfriando', puxando: 'puxando' };
  var TEXTO_ESTADO_TUBO_EVENTO = { aquecendo: 'transformador aquecendo', expelindo: 'transformador parou em cima (expelindo)',
    esfriando: 'transformador esfriando' };

  // Cartao "Pressao do tubo": desvio (pressao agora - media da ultima hora), referencia, trava (no
  // automatico, transformador puxando = regeneracao travada; no manual so aviso) e o desvio do
  // historico (ate 24 h).
  function aplicarTubo(d) {
    var t = d.tubo;
    var valor = document.getElementById('valorDesvioTubo'), nota = document.getElementById('notaTubo');
    var canvas = document.getElementById('graficoTubo'), nota24 = document.getElementById('notaTubo24h');
    if (!t || t.pressaoPa == null) {
      valor.innerHTML = '--<span class="unid">Pa</span>';
      valor.style.color = '';
      nota.textContent = t ? 'BMP180 sem leitura' : 'BMP180';
    } else {
      valor.innerHTML = (t.desvioPa == null ? '--' : comSinal(t.desvioPa)) + '<span class="unid">Pa</span>';
      valor.style.color = t.travaria ? 'var(--danger)' : '';
      if (!t.referenciaPronta) {
        nota.textContent = 'formando referência ' + t.minutosReferencia + '/' + t.minutosNecessarios + ' min · ' +
          t.pressaoPa.toFixed(0) + ' Pa' + (d.modoManual ? '' : ' · regeneração bloqueada até ficar pronta');
      } else if (t.travaria) {
        nota.textContent = (d.modoManual ? 'Transformador puxando ar (manual: sem trava)' : 'TRAVADO: transformador puxando ar') +
          ' · há ' + formatarDuracao(t.travaDesdeSeg || 0) + ' · libera sozinho em ' + Math.round((t.travaMaximaSeg || 43200) / 3600) + ' h';
      } else {
        nota.textContent = 'referência ' + t.referenciaPa.toFixed(0) + ' Pa · trava abaixo de -' + t.limitePa.toFixed(0) + ' Pa';
      }
    }
    // tendencia (1a derivada): Pa/h e o estado calculado; so medicao, nao mexe no controle
    var notaTend = document.getElementById('notaTendenciaTubo');
    if (!t || t.pressaoPa == null || !t.estado) notaTend.textContent = '';
    else if (t.inclinacaoPaH == null) notaTend.textContent = 'tendência: calculando (' + t.minutosTendencia + '/' + t.janelaTendenciaMin + ' min)';
    else notaTend.textContent = 'tendência ' + comSinal(t.inclinacaoPaH) + ' Pa/h · ' + (TEXTO_ESTADO_TUBO[t.estado] || t.estado) +
      ' · limite ±' + t.limiteInclinacaoPaH + ' Pa/h' + (t.usaTendencia ? (d.modoManual ? ' · manual: não atua' : ' · decide a hora de regenerar') : ' · só medição');
    notaTend.style.color = t && (t.estado === 'esfriando' || t.estado === 'puxando') ? 'var(--danger)' : '';

    var dados = historicoWifi ? historicoWifi.dados : {};
    var serie = (dados.desvioTubo || []).filter(function (v) { return v != null; });
    var serieTend = (dados.inclinacaoTubo || []).filter(function (v) { return v != null; });
    var canvasTend = document.getElementById('graficoTendenciaTubo');
    if (serie.length >= 2) desenharSparkline(canvas, serie, '#a78bfa');
    else canvas.getContext('2d').clearRect(0, 0, canvas.width, canvas.height);
    if (serieTend.length >= 2) desenharSparkline(canvasTend, serieTend, '#38bdf8');
    else canvasTend.getContext('2d').clearRect(0, 0, canvasTend.width, canvasTend.height);
    var partes = [];
    if (serie.length >= 2) {
      partes.push('desvio (roxo): ' + comSinal(Math.min.apply(null, serie)) + ' a ' + comSinal(Math.max.apply(null, serie)) + ' Pa');
    }
    if (serieTend.length >= 2) {
      partes.push('tendência (azul): ' + comSinal(Math.min.apply(null, serieTend)) + ' a ' + comSinal(Math.max.apply(null, serieTend)) + ' Pa/h');
    }
    if (t && t.vezesTravaria) partes.push('travou ' + t.vezesTravaria + 'x');
    if (t && (t.travasComAviso || t.travasSemAviso)) {
      partes.push('avisou antes em ' + t.travasComAviso + ' de ' + (t.travasComAviso + t.travasSemAviso) +
        (t.antecipacaoMin != null ? ' (último: ' + t.antecipacaoMin + ' min antes)' : ''));
    }
    nota24.textContent = partes.join(' · ');
  }

  // Barra de umidade do cartao (sufixo 'Maior' ou 'Base') com o marcador do limite do automatico
  // que vale pra ela. Devolve a umidade em % (ou null sem leitura).
  function aplicarMedida(sufixo, sensor, limite, textoLimite, classeNota) {
    var barra = document.getElementById('barra' + sufixo);
    var marca = document.getElementById('marca' + sufixo);
    var nota = document.getElementById('nota' + sufixo);
    var ok = !!(sensor && sensor.ok);
    var pct = ok ? Math.max(0, Math.min(100, sensor.valor2)) : 0;

    barra.style.width = pct.toFixed(0) + '%';
    barra.style.background = corSaturacao(pct);
    if (ok) animarValor('valorSat' + sufixo, pct, function (v) { return v.toFixed(0) + '%'; });
    else document.getElementById('valorSat' + sufixo).textContent = '--%';

    marca.hidden = limite == null;
    if (limite != null) marca.style.left = Math.max(0, Math.min(100, limite)) + '%';
    nota.textContent = limite == null ? '' : textoLimite + ' ' + formatarLimite(limite) + '%';
    nota.className = 'medida-nota' + (ok && limite != null ? ' ' + classeNota(pct, limite) : '');
    return ok ? pct : null;
  }

  // Leitura ao vivo dentro do desenho do processo; a temperatura dos sensores de controle usa as
  // mesmas faixas do termometro dos cartoes (laranja a partir do alvo, vermelho a partir do corte).
  function aplicarEtiquetaSvg(id, sensor, ehControle) {
    var temp = document.getElementById(id + 'T');
    var umid = document.getElementById(id + 'U');
    if (!sensor || !sensor.ok) {
      temp.textContent = 'sem leitura';
      temp.setAttribute('class', 'etq-off');
      umid.textContent = '';
      return;
    }
    var classe = '';
    if (ehControle && sensor.valor1 >= TEMP_DESLIGAR) classe = 'etq-corte';
    else if (ehControle && sensor.valor1 >= TEMP_RELIGAR) classe = 'etq-quente';
    temp.textContent = sensor.valor1.toFixed(1) + '°C';
    temp.setAttribute('class', classe);
    umid.textContent = '· ' + sensor.valor2.toFixed(0) + '%';
  }

  // Cartao "Regeneracao" e desenho da coluna: umidade mais alta (contra o limite de ligar), base
  // (contra o limite de desligar), estado do ciclo, cada metade e o nivel da silica (altura e cor
  // pela umidade mais alta).
  function aplicarLeito(d) {
    var sensores = d.sensores || [], lim = limitesAtuais;
    var ciclo = d.ciclo || {}, metades = d.metades || [];

    var maior = maisUmido(sensores), meio = maisUmidoMeio(sensores);
    document.getElementById('rotuloMaior').textContent = 'Umidade do meio' + (meio ? ' (' + NOMES_CURTOS[meio.idx] + ')' : '');
    aplicarMedida('Maior', meio ? sensores[meio.idx] : null, lim && lim.ligar, 'liga acima de',
      function (pct, limite) { return pct > limite ? 'alerta' : ''; });
    aplicarMedida('Base', sensores[S_BASE], lim && lim.desligar, 'desliga abaixo de',
      function (pct, limite) { return pct < limite ? 'ok' : ''; });

    for (var k = 0; k < SENSORES_SILICA; k++) {
      aplicarEtiquetaSvg('svgS' + k, sensores[k], SENSOR_CONTROLE.indexOf(k) !== -1);
    }
    // nivel da coluna (390 de altura, fundo em 406): a umidade mais alta, na cor dela
    var fill = document.getElementById('fillColuna');
    var nivel = maior ? Math.max(0, Math.min(100, maior.valor)) : 0;
    var alturaFill = nivel / 100 * 390;
    fill.setAttribute('y', 406 - alturaFill);
    fill.setAttribute('height', alturaFill);
    fill.setAttribute('fill', corSaturacao(nivel));

    var chip = document.getElementById('chipCiclo');
    var tempo = ciclo.desdeSeg != null ? formatarDuracao(ciclo.desdeSeg) : '';
    var emergenciaAtiva = metades.some(function (m) { return m.emergencia; });
    if (ciclo.aquecendo && emergenciaAtiva) {
      chip.textContent = 'corte de emergência';
      chip.title = 'Um sensor passou de ' + TEMP_DESLIGAR + ' °C: resistências desligadas até cair abaixo do alvo';
      chip.className = 'estado-chip erro';
    } else if (ciclo.aquecendo) {
      chip.textContent = 'aquecendo' + (tempo ? ' · ' + tempo : '');
      chip.title = 'Tempo desde que as resistências ligaram';
      chip.className = 'estado-chip aquecendo';
    } else if (ciclo.posVentilacaoSeg > 0) {
      chip.textContent = 'ventilando · ' + formatarDuracao(ciclo.posVentilacaoSeg);
      chip.title = 'Ventoinha ligada depois do ciclo, para tirar o vapor que sobrou (tempo que falta)';
      chip.className = 'estado-chip';
    } else {
      chip.textContent = 'em espera' + (tempo ? ' há ' + tempo : '');
      chip.title = 'Tempo desde que as resistências desligaram';
      chip.className = 'estado-chip';
    }
    // ciclo marcado na memoria do ESP mas sem aquecer: so nos primeiros segundos depois de um reinicio
    document.getElementById('chipPendente').hidden = !(ciclo.pendente && !ciclo.aquecendo);

    var info;
    if (ciclo.aquecendo && !d.modoManual) {
      info = 'Ciclo atual: ' + formatarDuracao(ciclo.tempoSeg) + ' (máximo ' + horasMaximoCiclo(d) + ' h)';
    } else if (ciclo.ultimoDuracaoSeg > 0) {
      info = 'Último ciclo: durou ' + formatarDuracao(ciclo.ultimoDuracaoSeg) +
        (ciclo.ultimoHaMin >= 0 ? ', terminou há ' + formatarDuracao(ciclo.ultimoHaMin * 60) : '') +
        (ciclo.esgotado ? ' (encerrado pelo tempo máximo)' : '');
    } else {
      info = 'Nenhum ciclo registrado nesta placa ainda';
    }
    document.getElementById('cicloInfo').textContent = info;

    ['Baixo', 'Cima'].forEach(function (nome, i) {
      var m = metades[i] || {};
      document.getElementById('potencia' + nome).textContent = m.emergencia ? 'emergência'
        : (m.ligada ? (m.potencia != null ? m.potencia + '%' : 'ligada') : 'desligada');
      var brasa = document.getElementById('brasa' + nome);
      brasa.classList.toggle('ligada', !!m.ligada);
      brasa.setAttribute('fill', m.ligada ? 'var(--accent)' : 'var(--line)');
    });
  }

  var ultimosValores = {};
  function animarValor(elId, valorNovo, render) {
    var el = document.getElementById(elId);
    if (!el) return;
    var anterior = (elId in ultimosValores) ? ultimosValores[elId] : valorNovo;
    ultimosValores[elId] = valorNovo;
    if (anterior === valorNovo) { el.innerHTML = render(valorNovo); return; }
    var inicio = performance.now(), duracao = 500;
    function passo(agora) {
      var t = Math.min(1, (agora - inicio) / duracao);
      el.innerHTML = render(anterior + (valorNovo - anterior) * t);
      if (t < 1) requestAnimationFrame(passo);
    }
    requestAnimationFrame(passo);
  }

  function acharSensor(sensores, pedaco) {
    for (var i = 0; i < sensores.length; i++) {
      if (sensores[i].nome.indexOf(pedaco) !== -1) return sensores[i];
    }
    return null;
  }

  // tipo: omitido = alerta (vermelho); 'bloqueio' = explica por que um botao esta travado
  function mostrarToast(titulo, corpo, tipo) {
    var lista = document.getElementById('toastLista');
    // tocar varias vezes no mesmo botao nao empilha avisos iguais
    Array.prototype.forEach.call(lista.children, function (t) {
      if (t.dataset.titulo === titulo) t.remove();
    });
    var toast = document.createElement('div');
    toast.className = 'toast' + (tipo ? ' ' + tipo : '');
    toast.dataset.titulo = titulo;
    toast.innerHTML = '<span class="toast-icone">' + (tipo === 'bloqueio' ? '&#128274;' : '&#9888;&#65039;') + '</span>' +
      '<div><div class="toast-titulo">' + escapar(titulo) + '</div><div class="toast-corpo">' + escapar(corpo) + '</div></div>';
    lista.appendChild(toast);
    setTimeout(function () { toast.remove(); }, 5000);
  }

  var ultimosDados = null;
  var limitesAtuais = null;  // so preenchido depois que o ESP mandou limites validos
  var ultimoConectado = null;
  var ultimoAlarmeFalha = null;
  var ultimoAlarmeSaturacao = null;

  function renderizar(d) {
    ultimosDados = d;
    aplicarReferencias(d.referencias);
    var pillConexao = document.getElementById('pillConexao');
    pillConexao.className = 'pill ' + (d.conectado ? 'ok' : 'erro');
    document.getElementById('pillConexaoTxt').textContent = d.conectado
      ? 'Conectado (WiFi)'
      : 'Sem resposta do ESP32 (WiFi)';
    document.getElementById('pillAtualizadoTxt').textContent =
      d.ultimaAtualizacao ? new Date(d.ultimaAtualizacao * 1000).toLocaleTimeString() : '--';
    if (d.rede) {
      // firmware com rede propria (ESP e o ponto de acesso): nao ha sinal de roteador pra mostrar
      document.getElementById('subtitulo').textContent = 'Rede ' + d.rede + ' · ' + d.ip + ' · ' +
        d.clientes + (d.clientes === 1 ? ' aparelho conectado' : ' aparelhos conectados');
    } else if (d.ip) {
      document.getElementById('subtitulo').textContent = 'WiFi · ' + d.ip + ' · sinal ' + d.rssi + ' dBm';
    }

    document.getElementById('bannerConexao').hidden = !!d.conectado;

    if (ultimoConectado !== null && ultimoConectado !== d.conectado) {
      pillConexao.classList.remove('mudou');
      void pillConexao.offsetWidth; // reinicia a animacao mesmo se ja estiver rodando
      pillConexao.classList.add('mudou');
      setTimeout(function () { pillConexao.classList.remove('mudou'); }, 900);
    }
    ultimoConectado = d.conectado;

    var sensores = d.sensores || [];

    // antes da primeira leitura do ESP os limites chegam zerados: sem marcadores ate la
    limitesAtuais = d.limites && d.limites.ligar > d.limites.desligar ? d.limites : null;

    aplicarLeito(d);

    var vent = document.getElementById('grupoVentoinha');
    vent.style.animation = d.ventoinha ? 'girar 1.1s linear infinite' : 'none';

    // caminho do ar: entrada, vao entre os tubos, descida pela silica e saida do vapor por baixo
    ['fluxoEntrada', 'fluxoSobeEsq', 'fluxoSobeDir', 'fluxoEsquerda', 'fluxoDireita', 'vaporEsquerda', 'vaporDireita'].forEach(function (id) {
      var el = document.getElementById(id);
      el.style.opacity = d.ventoinha ? '0.7' : '0';
      el.style.animation = d.ventoinha ? 'fluirAr 0.8s linear infinite' : 'none';
    });
    var vaporQuente = !!(d.ciclo && d.ciclo.aquecendo);
    ['vaporEsquerda', 'vaporDireita'].forEach(function (id) {
      document.getElementById(id).setAttribute('stroke', vaporQuente ? 'var(--accent)' : 'var(--ink-dim)');
    });

    // ---------- modo, ventoinhas, resistencias, limites ----------
    renderizarBotoes(d);
    document.getElementById('avisoModo').textContent = d.modoManual
      ? 'Manual: os botões de cada metade de resistências e das ventoinhas comandam as saídas direto.'
      : 'No automático o ESP decide sozinho; resistências e Ventoinha 1 ficam bloqueadas. A Ventoinha 2 (teste) funciona nos dois modos.';

    aplicarTubo(d);

    // CICLOS_MAXIMOS (config.json, igual ao CICLOS_MAXIMOS_SILICA do firmware) ainda e provisorio,
    // ate ter o numero real do fabricante da silica-gel.
    var ciclos = d.ciclosSilica != null ? d.ciclosSilica : 0;
    document.getElementById('valorCiclos').textContent = d.ciclosSilica != null ? ciclos : '--';
    var pctCiclos = Math.max(0, Math.min(1, ciclos / CICLOS_MAXIMOS));
    var anel = document.getElementById('anelCiclos');
    anel.style.strokeDashoffset = (263.9 * (1 - pctCiclos)).toFixed(1);
    anel.style.stroke = pctCiclos < 0.7 ? 'var(--accent-2)' : (pctCiclos < 0.9 ? 'var(--accent)' : 'var(--danger)');
    document.getElementById('notaCiclos').textContent = d.ciclosSilica != null
      ? Math.max(0, CICLOS_MAXIMOS - ciclos) + ' restantes até o limite'
      : 'regenerações desde a instalação';

    var reconhecidos = d.alarmesReconhecidos || {};
    renderizarAlarme('Falha', 'falha', !!d.alarmeFalha, !!reconhecidos.falha,
      'algum sensor não respondeu na última leitura', 'nenhuma falha registrada');
    renderizarAlarme('Saturacao', 'saturacao', !!d.alarmeSaturacao, !!reconhecidos.saturacao,
      'sílica-gel próxima do fim da vida útil', 'dentro do limite de ciclos');
    if (ultimoAlarmeFalha === false && d.alarmeFalha === true) {
      mostrarToast('Falha de funcionamento', 'Algum sensor não respondeu na última leitura.');
    }
    ultimoAlarmeFalha = !!d.alarmeFalha;
    if (ultimoAlarmeSaturacao === false && d.alarmeSaturacao === true) {
      mostrarToast('Sílica-gel saturada', 'Número de ciclos atingiu o limite recomendado.');
    }
    ultimoAlarmeSaturacao = !!d.alarmeSaturacao;

    renderizarStatus(d);
    atualizarLegendaTendencia(d);
    renderizarEventos(d.eventos || []);

    var grade = document.getElementById('grade-sensores');
    if (sensores.length === 0) {
      grade.innerHTML = SKELETON_SENSORES_HTML;
    } else {
      grade.innerHTML = sensores.map(function (s, idx) {
        var rotulo2 = s.tipo === 'BMP180' ? 'Pressão' : 'Umidade';
        var v1 = s.ok ? s.valor1.toFixed(1) + '&deg;C' : '--';
        var v2 = s.ok ? (s.tipo === 'BMP180' ? s.valor2.toFixed(0) + ' Pa' : s.valor2.toFixed(0) + '%') : '--';
        var tipoClasse = s.tipo === 'BMP180' ? 'tipo-bmp' : 'tipo-sht';
        // o LM35 da placa so mede temperatura: sem a segunda linha. Os SHT40 ganham a umidade
        // absoluta ("agua no ar", em g/m3), que nao cai so porque o ar esquentou.
        var linha2 = s.tipo === 'LM35' ? '' :
          '<div class="linha"><span class="r">' + rotulo2 + '</span><span class="v' + (s.ok ? '' : ' off') + '" id="sensorV2_' + idx + '">' + v2 + '</span></div>';
        if (s.tipo === 'SHT40') {
          var v3 = s.ok ? umidadeAbsoluta(s.valor1, s.valor2).toFixed(1) + ' g/m³' : '--';
          linha2 += '<div class="linha" title="Quantidade real de água no ar (não muda só porque o ar esquentou)">' +
            '<span class="r">Água no ar</span><span class="v' + (s.ok ? '' : ' off') + '" id="sensorV3_' + idx + '">' + v3 + '</span></div>';
        }
        return '<div class="sensor-tile ' + tipoClasse + (s.ok ? '' : ' erro') + '" data-idx="' + idx +
          '" title="Clique para ver o histórico">' +
          '<div class="nome">' + s.nome + '</div>' +
          '<div class="valor-principal' + (s.ok ? '' : ' off') + '" id="sensorV1_' + idx + '">' + v1 + '</div>' +
          (SENSOR_CONTROLE.indexOf(idx) !== -1 ? termometroHTML(s.ok ? s.valor1 : null) : '') +
          linha2 +
          '<canvas class="mini-graf" id="graf_' + idx + '"></canvas>' +
        '</div>';
      }).join('');
    }

    var historico = d.historico || [];
    sensores.forEach(function (s, idx) {
      var hist = historico[idx] || { valor1: [], valor2: [] };
      var canvas = document.getElementById('graf_' + idx);
      if (canvas) desenharSparkline(canvas, hist.valor2, s.tipo === 'BMP180' ? '#a78bfa' : '#4fa8e8');
      if (!s.ok) return;
      animarValor('sensorV1_' + idx, s.valor1, function (v) { return v.toFixed(1) + '&deg;C'; });
      animarValor('sensorV2_' + idx, s.valor2, function (v) {
        return s.tipo === 'BMP180' ? v.toFixed(0) + ' Pa' : v.toFixed(0) + '%';
      });
      if (s.tipo === 'SHT40') {
        animarValor('sensorV3_' + idx, umidadeAbsoluta(s.valor1, s.valor2), function (v) { return v.toFixed(1) + ' g/m³'; });
      }
    });

    document.getElementById('rodapeStatus').textContent = d.conectado
      ? 'lendo o ESP32 pelo WiFi a cada 2 s' + (d.uptime != null ? ' · ESP ligado há ' + formatarTempoLigado(d.uptime) : '') +
        (d.reinicio ? ' · último reinício: ' + textoReinicio(d.reinicio) : '') +
        (d.compilado ? ' · firmware compilado em ' + d.compilado : '')
      : 'confira se o ESP32 está ligado e na mesma rede WiFi';
  }

  // Uma leitura perdida no WiFi nao e queda: so marca "sem conexao" depois de FALHAS_PARA_DESCONECTAR
  // leituras seguidas sem resposta (~6 s). Ate la a tela fica com a ultima leitura, sem evento.
  var FALHAS_PARA_DESCONECTAR = 3, falhasSeguidas = 0;

  // Uma leitura pode demorar mais que o intervalo de 2 s e chegar depois da seguinte. Sem esta
  // numeracao, a resposta atrasada (uptime menor) era tomada como reinicio do ESP32.
  var pedidoAtual = 0, pedidoMostrado = 0;

  async function atualizar() {
    var pedido = ++pedidoAtual;
    var d;
    try {
      var r = await fetchComTimeout('/dados', {}, 4000);
      if (!r.ok) throw new Error('HTTP ' + r.status);
      var w = await r.json();
      // atrasada: uma leitura mais nova ja esta na tela. Descarta ANTES de converterDados, que ja
      // compara com a leitura anterior (detectarEventos): o uptime menor da resposta velha virava
      // "O ESP32 reiniciou" sem reinicio nenhum.
      if (pedido < pedidoMostrado) return;
      d = converterDados(w);
      falhasSeguidas = 0;
    } catch (e) {
      if (pedido < pedidoMostrado) return;
      falhasSeguidas++;
      if (ultimosDados && falhasSeguidas < FALHAS_PARA_DESCONECTAR) return;
      // sem resposta: mantem a ultima leitura na tela, marcada como desconectada
      registrarSemConexao();
      d = Object.assign({ sensores: [], historico: [] }, ultimosDados, {
        conectado: false, alarmesReconhecidos: reconhecidosLocais, eventos: eventosLocais.slice(0, 30),
      });
    }
    pedidoMostrado = pedido;
    renderizar(d);
  }

  // ---------- barra de status ----------
  var NOMES_ALARME = { falha: 'Falha de funcionamento', saturacao: 'Sílica no fim da vida útil' };

  // "baixo 58%" / "cima desl." pra barra de status
  function textoMetade(m) {
    return m.nome.replace('Metade de ', '') + ' ' + (m.emergencia ? 'emergência' : (m.ligada ? (m.potencia != null ? m.potencia + '%' : 'lig.') : 'desl.'));
  }

  function renderizarStatus(d) {
    var reconhecidos = d.alarmesReconhecidos || {};
    var ativos = [], naoReconhecido = false;
    [['falha', d.alarmeFalha], ['saturacao', d.alarmeSaturacao]].forEach(function (par) {
      if (!par[1]) return;
      ativos.push(NOMES_ALARME[par[0]]);
      if (!reconhecidos[par[0]]) naoReconhecido = true;
    });

    // o estado sempre vai com icone + texto, nunca so a cor
    var estado, icone, detalhe, classe;
    if (!d.conectado) {
      estado = 'SEM COMUNICAÇÃO'; icone = '✕'; classe = 'atencao';
      detalhe = 'o ESP32 não responde pelo WiFi';
    } else if (ativos.length) {
      estado = 'ALARME'; icone = '⚠'; classe = 'atencao' + (naoReconhecido ? ' piscando' : '');
      // curto pra caber numa linha: com dois alarmes os nomes ficam na lista de alarmes
      detalhe = (ativos.length > 1 ? ativos.length + ' alarmes ativos' : ativos[0]) +
        (naoReconhecido ? ' - não reconhecido' : ' - reconhecido');
    } else {
      estado = 'NORMAL'; icone = '✓'; classe = 'normal';
      detalhe = 'sem alarmes ativos';
    }
    document.getElementById('statusGeral').className = 'status-bloco status-geral ' + classe;
    document.getElementById('statusGeralIcone').textContent = icone;
    document.getElementById('statusGeralTxt').textContent = estado;
    document.getElementById('statusGeralDetalhe').textContent = detalhe;

    document.getElementById('statusModo').className = 'status-bloco status-modo' + (d.modoManual ? ' manual' : '');
    document.getElementById('statusModoTxt').textContent = d.modoManual ? 'MANUAL' : 'AUTOMÁTICO';

    var ciclo = d.ciclo || {}, metades = d.metades || [];
    var atividade;
    var tubo = d.tubo;
    if (!d.conectado) atividade = 'Sem dados do ESP32';
    else if (tubo && tubo.bloqueiaRegeneracao && (tubo.travaria || ciclo.pendente)) {
      // trava por pressao (so no automatico) segurando a regeneracao
      if (tubo.pressaoPa == null) atividade = 'Travado: sensor de pressão do tubo sem leitura';
      else if (tubo.travaria) atividade = 'Travado: transformador puxando ar pelo tubo';
      else atividade = 'Aguardando a referência de pressão do tubo (' + tubo.minutosReferencia + '/' + tubo.minutosNecessarios + ' min)';
      if (ciclo.pendente) atividade += ' · ciclo pendente, retoma quando liberar';
    } else if (ciclo.aquecendo) {
      atividade = (d.modoManual ? 'Aquecendo no manual' : 'Regenerando') + ' · ' + metades.map(textoMetade).join(' / ') +
        (ciclo.desdeSeg != null ? ' · há ' + formatarDuracao(ciclo.desdeSeg) : '') +
        (!d.modoManual && ciclo.tempoSeg ? ' · ciclo ' + formatarDuracao(ciclo.tempoSeg) + ' de ' + horasMaximoCiclo(d) + ' h' : '');
    } else if (ciclo.posVentilacaoSeg > 0) {
      atividade = tubo && tubo.pausadoPorTendencia
        ? 'Pausado: transformador esfriando · ventilando para tirar o vapor, faltam ' + formatarDuracao(ciclo.posVentilacaoSeg)
        : 'Ventilando depois do ciclo · faltam ' + formatarDuracao(ciclo.posVentilacaoSeg);
    } else if (tubo && tubo.aguardandoTendencia) {
      // fase 2: o automatico quer regenerar e a tendencia da pressao esta segurando
      var espera = ' · esperando há ' + formatarDuracao(tubo.esperaSeg) + ' (regenera de qualquer jeito com ' +
        Math.round(tubo.prazoEsperaSeg / 3600) + ' h)';
      if (tubo.motivoEspera === 'esfriando') {
        atividade = 'Aguardando: transformador esfriando (tendência ' + comSinal(tubo.inclinacaoPaH) + ' Pa/h)' + espera;
      } else if (tubo.motivoEspera === 'tendencia') {
        atividade = 'Aguardando a tendência da pressão (' + tubo.minutosTendencia + '/' + tubo.janelaTendenciaMin + ' min)' + espera;
      } else if (tubo.motivoEspera === 'pausa') {
        var faltam = Math.max(0, (tubo.retomarAposPausaSeg || 0) - (tubo.seguroHaSeg || 0));
        atividade = 'Aguardando a pressão ficar estável depois da pausa · retoma em ' + formatarDuracao(faltam);
      } else {
        atividade = 'Aguardando a tendência da pressão' + espera;
      }
      if (ciclo.pendente) atividade += ' · ciclo pendente';
    } else if (ciclo.pendente) {
      atividade = 'Ciclo pendente: retoma assim que os sensores forem lidos';
    } else if (ciclo.esgotado) {
      atividade = 'Em espera · último ciclo encerrado pelo tempo máximo (' + horasMaximoCiclo(d) + ' h)';
    } else {
      var maior = maisUmidoMeio(d.sensores || []);
      atividade = 'Em espera' + (maior && limitesAtuais ? ' · umidade do meio ' + maior.valor.toFixed(0) +
        '% (liga acima de ' + formatarLimite(limitesAtuais.ligar) + '%)' : '');
    }
    var elAtividade = document.getElementById('statusAtividade');
    elAtividade.textContent = atividade;
    elAtividade.title = atividade;
  }

  function atualizarRelogio() {
    var agora = new Date();
    document.getElementById('statusHora').textContent = agora.toLocaleTimeString('pt-BR');
    document.getElementById('statusData').textContent =
      agora.toLocaleDateString('pt-BR', { weekday: 'short', day: '2-digit', month: '2-digit', year: 'numeric' });
  }

  // ---------- alarmes (com reconhecimento) ----------
  function renderizarAlarme(sufixo, chave, ativo, reconhecido, textoAtivo, textoOk) {
    document.getElementById('alarme' + sufixo).className = 'alarme-item ' + (ativo ? 'critico' : 'ok') +
      (ativo && reconhecido ? ' reconhecido' : '');
    document.getElementById('alarme' + sufixo + 'Txt').textContent = ativo ? textoAtivo : textoOk;
    var acao = document.getElementById('alarme' + sufixo + 'Acao');
    var desejado = !ativo ? '' : (reconhecido ? 'selo' : 'botao');
    if (acao.dataset.estado === desejado) return;  // nao recria o botao a cada leitura (perderia o toque)
    acao.dataset.estado = desejado;
    acao.innerHTML = desejado === 'botao'
      ? '<button class="botao-reconhecer" type="button" data-alarme="' + chave + '">Reconhecer</button>'
      : (desejado === 'selo' ? '<span class="selo-reconhecido">reconhecido</span>' : '');
  }

  // No WiFi o reconhecimento fica so neste navegador (o firmware nao guarda); vale enquanto o
  // alarme continuar ativo.
  document.querySelector('.alarmes-lista').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-alarme]');
    if (!botao) return;
    var chave = botao.getAttribute('data-alarme');
    reconhecidosLocais[chave] = true;
    registrarEvento('info', 'Alarme reconhecido: ' + NOMES_ALARME[chave]);
    if (ultimosDados) {
      ultimosDados.alarmesReconhecidos = reconhecidosLocais;
      ultimosDados.eventos = eventosLocais.slice(0, 30);
      renderizar(ultimosDados);
    }
  });

  // ---------- PIN (opcional: config.json "pin_ajustes") ----------
  var PIN_VALIDADE_MS = 5 * 60 * 1000;  // depois de acertar, nao pede de novo por 5 min de uso
  var modalPin = document.getElementById('modalPin');
  var pinSessao = null;  // { valor, ate }
  var pinDigitado = '';
  var resolverPin = null;

  function pinAtivo() { return !!(ultimosDados && ultimosDados.pinAtivo); }

  function cabecalhosComPin() {
    var cabecalhos = { 'Content-Type': 'application/json' };
    if (pinSessao) cabecalhos['X-Pin'] = pinSessao.valor;
    return cabecalhos;
  }

  // Resolve true quando pode seguir: sem PIN configurado, PIN ainda valido ou digitado agora.
  function liberarComPin(titulo) {
    if (!pinAtivo()) return Promise.resolve(true);
    if (pinSessao && Date.now() < pinSessao.ate) {
      pinSessao.ate = Date.now() + PIN_VALIDADE_MS;
      return Promise.resolve(true);
    }
    pinSessao = null;
    pinDigitado = '';
    desenharPin();
    document.getElementById('pinErro').textContent = '';
    document.getElementById('pinTitulo').textContent = titulo;
    modalPin.hidden = false;
    return new Promise(function (resolver) { resolverPin = resolver; });
  }

  function fecharPin(liberado) {
    if (!resolverPin) return;
    modalPin.hidden = true;
    resolverPin(liberado);
    resolverPin = null;
  }

  function desenharPin() {
    document.getElementById('pinPontos').innerHTML = new Array(pinDigitado.length + 1).join('<i class="cheio"></i>');
  }

  async function conferirPin() {
    if (!pinDigitado) return;
    var erro = document.getElementById('pinErro');
    erro.textContent = 'Conferindo...';
    try {
      var r = await fetchComTimeout('/api/pin', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ pin: pinDigitado }),
      }, 5000);
      if (r.ok) {
        pinSessao = { valor: pinDigitado, ate: Date.now() + PIN_VALIDADE_MS };
        erro.textContent = '';
        fecharPin(true);
        return;
      }
      erro.textContent = 'PIN incorreto';
    } catch (e) {
      erro.textContent = 'Sem conexão com o servidor do painel';
    }
    pinDigitado = '';
    desenharPin();
  }

  function teclaPin(tecla) {
    if (tecla === 'ok') { conferirPin(); return; }
    if (tecla === 'apagar') pinDigitado = pinDigitado.slice(0, -1);
    else if (pinDigitado.length < 8) pinDigitado += tecla;
    document.getElementById('pinErro').textContent = '';
    desenharPin();
  }

  document.getElementById('tecladoPin').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-tecla]');
    if (botao) teclaPin(botao.getAttribute('data-tecla'));
  });
  document.getElementById('pinCancelar').addEventListener('click', function () { fecharPin(false); });
  modalPin.addEventListener('click', function (e) { if (e.target === modalPin) fecharPin(false); });
  // registrado antes dos outros atalhos: com o PIN aberto, o teclado so fala com ele
  document.addEventListener('keydown', function (e) {
    if (modalPin.hidden) return;
    if (/^[0-9]$/.test(e.key)) teclaPin(e.key);
    else if (e.key === 'Backspace') teclaPin('apagar');
    else if (e.key === 'Enter') teclaPin('ok');
    else if (e.key === 'Escape') fecharPin(false);
    else return;
    e.preventDefault();
    e.stopImmediatePropagation();
  });

  // ---------- ajustes ----------
  var modalAjustes = document.getElementById('modalAjustes');

  function preencherLimites() {
    var lim = ultimosDados && ultimosDados.limites;
    if (!lim) return;
    document.getElementById('campoLimiteLigar').value = lim.ligar;
    document.getElementById('campoLimiteDesligar').value = lim.desligar;
    document.getElementById('campoTempMaxima').value = lim.temp;
    if (lim.alvo != null) document.getElementById('campoTempAlvo').value = lim.alvo;
    document.getElementById('textoEmergencia').textContent = TEMP_DESLIGAR;
  }

  // Temperatura alvo do controle de potencia: rota propria (/alvo), aceita em qualquer modo
  document.getElementById('botaoSalvarAlvo').addEventListener('click', async function () {
    var botao = this;
    var status = document.getElementById('alvoStatus');
    var alvo = parseFloat(document.getElementById('campoTempAlvo').value);
    if (isNaN(alvo)) {
      status.textContent = 'Preencha a temperatura alvo.';
      status.className = 'limites-status erro';
      return;
    }
    botao.disabled = true;
    status.textContent = 'Salvando...';
    status.className = 'limites-status';
    try {
      var r = await fetchComTimeout('/alvo?temp=' + alvo, {}, 4000);
      if (!r.ok) throw new Error((await r.text().catch(function () { return ''; })) || 'erro ao salvar');
      status.textContent = 'Salvo.';
      status.className = 'limites-status ok';
      atualizar();
    } catch (e) {
      status.textContent = e.name === 'AbortError' ? 'O ESP32 não respondeu a tempo.' : (e.message || 'Não foi possível salvar.');
      status.className = 'limites-status erro';
    } finally {
      botao.disabled = false;
      setTimeout(function () { status.textContent = ''; status.className = 'limites-status'; }, 4000);
    }
  });

  async function abrirAjustes() {
    if (!(await liberarComPin('PIN para abrir os ajustes'))) return;
    // os campos so sao preenchidos ao abrir: a leitura a cada 2 s nao apaga o que esta sendo digitado
    preencherLimites();
    document.getElementById('ajustesPinTexto').textContent =
      'Página de testes sem PIN: qualquer pessoa conectada à mesma rede pode trocar o modo e os limites.';
    modalAjustes.hidden = false;
  }

  document.getElementById('botaoAjustes').addEventListener('click', abrirAjustes);
  document.getElementById('ajustesFechar').addEventListener('click', function () { modalAjustes.hidden = true; });
  modalAjustes.addEventListener('click', function (e) { if (e.target === modalAjustes) modalAjustes.hidden = true; });
  document.addEventListener('keydown', function (e) {
    if (e.key === 'Escape' && !modalAjustes.hidden) modalAjustes.hidden = true;
  });

  // ---------- tendencia do processo (grafico fixo na tela) ----------
  // Mesma ordem dos sensores 0-3 no firmware (de baixo pra cima); a cor segue a serie, nunca a
  // posicao na tela.
  var SERIES_TENDENCIA = [
    { rotulo: 'Base', cor: '--serie-1' },
    { rotulo: 'Meio inf.', cor: '--serie-2' },
    { rotulo: 'Meio sup.', cor: '--serie-3' },
    { rotulo: 'Topo', cor: '--serie-4' },
  ];
  var tendencia = { metrica: 'v2', horas: 1, dados: null, ocultas: {}, mouseX: null, temporizadorToque: null };
  var canvasTend = document.getElementById('canvasTendencia');
  var tooltipTend = document.getElementById('tooltipTendencia');
  var legendaTend = document.getElementById('legendaTendencia');

  legendaTend.innerHTML = SERIES_TENDENCIA.map(function (s, i) {
    return '<button class="legenda-item" type="button" data-serie="' + i + '" title="Mostrar/ocultar">' +
      '<i style="background:var(' + s.cor + ')"></i>' + s.rotulo + ' <b id="legendaValor' + i + '">--</b></button>';
  }).join('') +
    '<span class="legenda-item" style="cursor:default"><i style="background:var(--accent);height:8px"></i>resistência ligada</span>' +
    '<span class="legenda-ajuda">toque na legenda para ocultar uma curva</span>';

  function formatarMetrica(v, metrica) {
    if (metrica === 'v1') return v.toFixed(1) + '°C';
    if (metrica === 'v3') return v.toFixed(1) + ' g/m³';
    return v.toFixed(0) + '%';
  }

  function atualizarLegendaTendencia(d) {
    var sensores = d.sensores || [];
    SERIES_TENDENCIA.forEach(function (_, i) {
      var s = sensores[i];
      var valor = !s ? null : (tendencia.metrica === 'v1' ? s.valor1
        : (tendencia.metrica === 'v3' ? umidadeAbsoluta(s.valor1, s.valor2) : s.valor2));
      document.getElementById('legendaValor' + i).textContent = s && s.ok ? formatarMetrica(valor, tendencia.metrica) : '--';
    });
  }

  function referenciasTendencia(metrica) {
    if (metrica === 'v3') return [];  // os limites do controle sao em umidade relativa (%)
    if (metrica === 'v1') {
      return [
        { v: TEMP_DESLIGAR, rotulo: 'emergência ' + TEMP_DESLIGAR + '°C' },
        { v: TEMP_RELIGAR, rotulo: 'alvo ' + TEMP_RELIGAR + '°C' },
      ];
    }
    if (!limitesAtuais) return [];
    return [
      { v: limitesAtuais.ligar, rotulo: 'liga ' + formatarLimite(limitesAtuais.ligar) + '% (meio)' },
      { v: limitesAtuais.desligar, rotulo: 'desliga ' + formatarLimite(limitesAtuais.desligar) + '% (base)' },
    ];
  }

  function desenharTendencia() {
    var dpr = window.devicePixelRatio || 1;
    var w = canvasTend.clientWidth, h = canvasTend.clientHeight;
    if (!w || !h) return;
    canvasTend.width = Math.round(w * dpr);
    canvasTend.height = Math.round(h * dpr);
    var ctx = canvasTend.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);

    var estilo = getComputedStyle(document.documentElement);
    function cor(nome) { return estilo.getPropertyValue(nome).trim(); }
    ctx.font = '12.5px "IBM Plex Mono", Consolas, monospace';
    ctx.textBaseline = 'alphabetic';

    var dados = tendencia.dados;
    if (!dados) {
      ctx.fillStyle = cor('--ink-dim'); ctx.textAlign = 'center';
      ctx.fillText('Carregando histórico...', w / 2, h / 2);
      return;
    }

    var metrica = tendencia.metrica;
    var visiveis = [];
    dados.series.forEach(function (s, i) { if (!tendencia.ocultas[i] && SERIES_TENDENCIA[i]) visiveis.push({ i: i, pontos: s.pontos }); });
    var valores = [];
    visiveis.forEach(function (s) { s.pontos.forEach(function (p) { valores.push(p[metrica]); }); });
    var refs = referenciasTendencia(metrica);

    // faixa do grafico, depois as duas linhas das resistencias, depois os horarios
    var margem = { e: 50, d: 78, t: 10, b: 64 };
    var largura = w - margem.e - margem.d, altura = h - margem.t - margem.b;
    var fim = dados.agora, inicio = fim - dados.horas * 3600;
    function px(ts) { return margem.e + (ts - inicio) / (fim - inicio) * largura; }

    if (!valores.length) {
      ctx.fillStyle = cor('--ink-dim'); ctx.textAlign = 'center';
      ctx.fillText(visiveis.length ? 'Sem leituras nesse período ainda' : 'Todas as curvas ocultas',
        margem.e + largura / 2, margem.t + altura / 2);
    }

    var todos = valores.concat(refs.map(function (r) { return r.v; }));
    var min = todos.length ? Math.min.apply(null, todos) : 0;
    var max = todos.length ? Math.max.apply(null, todos) : 100;
    if (max - min < 1) { min -= 0.5; max += 0.5; }
    var folga = (max - min) * 0.08;
    min -= folga; max += folga;
    if (metrica === 'v2') { min = Math.max(0, min); max = Math.min(100, max); }
    if (metrica === 'v3') min = Math.max(0, min);
    function py(v) { return margem.t + (1 - (v - min) / (max - min)) * altura; }

    // grade (linhas solidas e discretas) e eixo y
    ctx.strokeStyle = cor('--line'); ctx.lineWidth = 1; ctx.fillStyle = cor('--ink-dim'); ctx.textAlign = 'right';
    for (var k = 0; k <= 4; k++) {
      var yy = Math.round(margem.t + altura * k / 4) + 0.5;
      ctx.beginPath(); ctx.moveTo(margem.e, yy); ctx.lineTo(margem.e + largura, yy); ctx.stroke();
      var valorEixo = max - (max - min) * k / 4;
      ctx.fillText(valorEixo.toFixed(metrica !== 'v2' && max - min < 10 ? 1 : 0) + (metrica === 'v1' ? '°' : (metrica === 'v3' ? 'g' : '%')), margem.e - 8, yy + 4);
    }

    // limites do controle (tracejado = limiar, nao grade)
    ctx.strokeStyle = cor('--ink-dim'); ctx.lineWidth = 1; ctx.setLineDash([5, 5]);
    refs.forEach(function (ref) {
      if (ref.v < min || ref.v > max) return;
      var yRef = Math.round(py(ref.v)) + 0.5;
      ctx.beginPath(); ctx.moveTo(margem.e, yRef); ctx.lineTo(margem.e + largura, yRef); ctx.stroke();
    });
    ctx.setLineDash([]);

    // curvas (quebram onde ficou um buraco sem leituras)
    var limiteBuraco = Math.max(dados.horas * 3600 / 240, dados.intervalo_gravacao_seg) * 3;
    var finais = [];
    visiveis.forEach(function (s) {
      if (!s.pontos.length) return;
      ctx.strokeStyle = cor(SERIES_TENDENCIA[s.i].cor); ctx.lineWidth = 2; ctx.lineJoin = 'round'; ctx.lineCap = 'round';
      ctx.beginPath();
      s.pontos.forEach(function (p, k) {
        var x = px(p.ts), y = py(p[metrica]);
        if (k === 0 || p.ts - s.pontos[k - 1].ts > limiteBuraco) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      });
      ctx.stroke();
      var ultimo = s.pontos[s.pontos.length - 1];
      finais.push({ i: s.i, y: py(ultimo[metrica]) });
    });

    // rotulos dos limites, por cima das curvas, com fundo
    ctx.textAlign = 'left';
    refs.forEach(function (ref) {
      if (ref.v < min || ref.v > max) return;
      var yRef = py(ref.v);
      var yTexto = yRef - 5 < margem.t + 10 ? yRef + 14 : yRef - 5;
      var larg = ctx.measureText(ref.rotulo).width;
      ctx.fillStyle = cor('--panel'); ctx.fillRect(margem.e + 4, yTexto - 11, larg + 8, 15);
      ctx.fillStyle = cor('--ink-dim'); ctx.fillText(ref.rotulo, margem.e + 8, yTexto);
    });

    // rotulo direto no fim de cada curva (afastados pra nao encavalar)
    finais.sort(function (a, b) { return a.y - b.y; });
    for (var f = 1; f < finais.length; f++) finais[f].y = Math.max(finais[f].y, finais[f - 1].y + 14);
    var excesso = finais.length ? finais[finais.length - 1].y - (margem.t + altura) : 0;
    if (excesso > 0) finais.forEach(function (fi) { fi.y -= excesso; });
    finais.forEach(function (fi) {
      var x0 = margem.e + largura + 6;
      ctx.strokeStyle = cor(SERIES_TENDENCIA[fi.i].cor); ctx.lineWidth = 2;
      ctx.beginPath(); ctx.moveTo(x0, fi.y); ctx.lineTo(x0 + 8, fi.y); ctx.stroke();
      ctx.fillStyle = cor('--ink'); ctx.fillText(SERIES_TENDENCIA[fi.i].rotulo, x0 + 12, fi.y + 4);
    });

    // linhas das resistencias (faixas em que cada metade aqueceu)
    var yFaixa0 = margem.t + altura + 15;
    var aquecimento = dados.aquecimento || [[], []];
    [0, 1].forEach(function (e) {
      var y = yFaixa0 + e * 13;
      ctx.fillStyle = cor('--panel-2'); ctx.fillRect(margem.e, y, largura, 9);
      ctx.fillStyle = cor('--accent');
      (aquecimento[e] || []).forEach(function (faixa) {
        var x1 = px(Math.max(faixa[0], inicio)), x2 = px(Math.min(faixa[1], fim));
        if (x2 < margem.e) return;
        ctx.fillRect(x1, y, Math.max(2, x2 - x1), 9);
      });
      ctx.fillStyle = cor('--ink-dim'); ctx.textAlign = 'right';
      ctx.fillText(e === 0 ? 'Baixo' : 'Cima', margem.e - 8, y + 8);
    });

    // horarios
    ctx.fillStyle = cor('--ink-dim');
    for (var j = 0; j <= 4; j++) {
      var ts = inicio + (fim - inicio) * j / 4;
      ctx.textAlign = j === 0 ? 'left' : (j === 4 ? 'right' : 'center');
      ctx.fillText(rotuloTempo(ts, dados.horas), px(ts), h - 6);
    }

    desenharCursorTendencia(ctx, { px: px, py: py, margem: margem, largura: largura, altura: altura,
      inicio: inicio, fim: fim, visiveis: visiveis, aquecimento: aquecimento, cor: cor, w: w });
  }

  // cruz + pontos + dica com o valor de cada curva no instante sob o mouse/dedo
  function desenharCursorTendencia(ctx, g) {
    var mx = tendencia.mouseX;
    if (mx == null || mx < g.margem.e || mx > g.margem.e + g.largura || !g.visiveis.length) {
      tooltipTend.hidden = true;
      return;
    }
    var ts = g.inicio + (mx - g.margem.e) / g.largura * (g.fim - g.inicio);
    var metrica = tendencia.metrica;
    var linhas = [], xCursor = null;
    g.visiveis.forEach(function (s) {
      var mais = null, menor = Infinity;
      s.pontos.forEach(function (p) {
        var dist = Math.abs(p.ts - ts);
        if (dist < menor) { menor = dist; mais = p; }
      });
      if (!mais || menor > (g.fim - g.inicio) / 40) return;  // longe demais: buraco nos dados
      if (xCursor == null) xCursor = g.px(mais.ts);
      linhas.push({ i: s.i, p: mais });
    });
    if (!linhas.length) { tooltipTend.hidden = true; return; }

    ctx.strokeStyle = g.cor('--ink-dim'); ctx.lineWidth = 1;
    ctx.beginPath(); ctx.moveTo(Math.round(xCursor) + 0.5, g.margem.t); ctx.lineTo(Math.round(xCursor) + 0.5, g.margem.t + g.altura); ctx.stroke();
    linhas.forEach(function (l) {
      ctx.fillStyle = g.cor(SERIES_TENDENCIA[l.i].cor); ctx.strokeStyle = g.cor('--panel'); ctx.lineWidth = 2;
      ctx.beginPath(); ctx.arc(g.px(l.p.ts), g.py(l.p[metrica]), 4.5, 0, Math.PI * 2); ctx.fill(); ctx.stroke();
    });

    var aquecendo = [0, 1].filter(function (e) {
      return (g.aquecimento[e] || []).some(function (f) { return ts >= f[0] && ts <= f[1]; });
    }).map(function (e) { return e === 0 ? 'baixo' : 'cima'; });
    tooltipTend.innerHTML = '<div style="color:var(--ink-dim);margin-bottom:3px">' + formatarDataHora(linhas[0].p.ts, true) + '</div>' +
      linhas.map(function (l) {
        return '<div><i style="display:inline-block;width:10px;height:3px;border-radius:2px;vertical-align:middle;margin-right:6px;background:var(' +
          SERIES_TENDENCIA[l.i].cor + ')"></i>' + SERIES_TENDENCIA[l.i].rotulo + ' <b>' + formatarMetrica(l.p[metrica], metrica) + '</b></div>';
      }).join('') +
      '<div style="color:var(--ink-dim);margin-top:3px">' + (aquecendo.length ? 'aquecendo: ' + aquecendo.join(', ') : 'nenhuma resistência ligada') + '</div>';
    tooltipTend.hidden = false;
    var esquerda = xCursor + 14;
    if (esquerda + tooltipTend.offsetWidth > g.w) esquerda = xCursor - 14 - tooltipTend.offsetWidth;
    tooltipTend.style.left = Math.max(4, esquerda) + 'px';
    tooltipTend.style.top = (g.margem.t + 6) + 'px';
  }

  // Monta a tendencia a partir do historico do ESP (os 4 sensores da silica). As faixas das
  // resistencias sao as que esta pagina viu desde que abriu.
  async function carregarTendencia() {
    if (!historicoWifi) await carregarHistoricoWifi();
    if (historicoWifi) {
      tendencia.dados = {
        agora: agoraSeg(), horas: tendencia.horas, intervalo_gravacao_seg: historicoWifi.dados.intervaloSeg,
        series: [0, 1, 2, 3].map(function (i) { return { pontos: recortarPeriodo(serieHistorico(i), tendencia.horas) }; }),
        aquecimento: faixasAquecimento,
      };
    }
    desenharTendencia();
  }

  document.getElementById('seletorTendMetrica').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-metrica]');
    if (!botao) return;
    tendencia.metrica = botao.getAttribute('data-metrica');
    marcarAtivo(this, botao);
    if (ultimosDados) atualizarLegendaTendencia(ultimosDados);
    desenharTendencia();
  });
  document.getElementById('seletorTendPeriodo').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-horas]');
    if (!botao) return;
    tendencia.horas = parseFloat(botao.getAttribute('data-horas'));
    marcarAtivo(this, botao);
    carregarTendencia();
  });
  legendaTend.addEventListener('click', function (e) {
    var item = e.target.closest('button[data-serie]');
    if (!item) return;
    var i = item.getAttribute('data-serie');
    tendencia.ocultas[i] = !tendencia.ocultas[i];
    item.classList.toggle('oculta', tendencia.ocultas[i]);
    desenharTendencia();
  });

  function posicaoTendencia(evento) {
    var ponto = evento.touches ? evento.touches[0] : evento;
    return ponto.clientX - canvasTend.getBoundingClientRect().left;
  }
  canvasTend.addEventListener('mousemove', function (e) { tendencia.mouseX = posicaoTendencia(e); desenharTendencia(); });
  canvasTend.addEventListener('mouseleave', function () { tendencia.mouseX = null; desenharTendencia(); });
  ['touchstart', 'touchmove'].forEach(function (tipo) {
    canvasTend.addEventListener(tipo, function (e) {
      clearTimeout(tendencia.temporizadorToque);
      tendencia.mouseX = posicaoTendencia(e);
      desenharTendencia();
    }, { passive: true });
  });
  canvasTend.addEventListener('touchend', function () {
    // no toque a dica fica um pouco na tela depois de soltar o dedo
    tendencia.temporizadorToque = setTimeout(function () { tendencia.mouseX = null; desenharTendencia(); }, 2500);
  });
  if (window.ResizeObserver) new ResizeObserver(function () { desenharTendencia(); }).observe(canvasTend);

  // ---------- comandos: botao "enviando" ate a leitura do ESP confirmar, bloqueio com motivo ----------
  // Rotas do firmware: /saida-manual?id=0..3 (0 = metade de baixo, 1 = metade de cima, 2 = Ventoinha 1,
  // 3 = Ventoinha 2) e /modo?manual=0|1.
  function urlSaida(id) {
    return function (ligar) { return '/saida-manual?id=' + id + '&estado=' + (ligar ? 1 : 0); };
  }
  var COMANDOS = {
    botaoVentoinha: { rotulo: 'Ventoinha 1', url: urlSaida(2), textos: ['Ligada', 'Desligada'] },
    botaoVentoinha2: { rotulo: 'Ventoinha 2', url: urlSaida(3), textos: ['Ligada', 'Desligada'] },
    botaoResistBaixo: { rotulo: 'Metade de baixo', url: urlSaida(0), metade: 'de baixo', textos: ['Ligada', 'Desligada'] },
    botaoResistCima: { rotulo: 'Metade de cima', url: urlSaida(1), metade: 'de cima', textos: ['Ligada', 'Desligada'] },
    botaoModo: { rotulo: 'Modo de operação', textos: ['Manual', 'Automático'], enviando: 'Mudando...',
      protegido: true, url: function (manual) { return '/modo?manual=' + (manual ? 1 : 0); } },
  };
  var ESPERA_CONFIRMACAO_MS = 8000;  // leitura a cada 2 s: sobra folga pra porta serial lenta
  var estadoSaidas = {};  // id do botao -> ligado na ultima leitura
  var pendentes = {};     // id do botao -> { esperado, ate } enquanto o ESP nao confirma

  function atualizarBotao(id, ligado, motivoBloqueio) {
    var cmd = COMANDOS[id];
    var botao = document.getElementById(id);
    var p = pendentes[id];
    if (p && (ligado === p.esperado || Date.now() > p.ate)) {
      if (ligado !== p.esperado) {
        mostrarToast(cmd.rotulo + ': sem confirmação',
          'O pedido chegou, mas a saída não mudou na leitura do ESP32. Confira o modo e a conexão.');
      }
      delete pendentes[id];
      p = null;
    }
    estadoSaidas[id] = ligado;
    var bloqueio = p ? '' : (motivoBloqueio || '');
    botao.classList.toggle('ligado', ligado);
    botao.classList.toggle('enviando', !!p);
    botao.classList.toggle('bloqueado', !!bloqueio);
    botao.setAttribute('aria-disabled', p || bloqueio ? 'true' : 'false');
    botao.dataset.motivo = bloqueio;
    botao.title = bloqueio;
    botao.querySelector('.rotulo-botao').textContent = p
      ? (cmd.enviando || (p.esperado ? 'Ligando...' : 'Desligando...'))
      : cmd.textos[ligado ? 0 : 1];
  }

  function renderizarBotoes(d) {
    var semConexao = d.conectado ? '' : 'Sem resposta do ESP32: o comando não chegaria. Confira o WiFi.';
    var noAutomatico = semConexao || (d.modoManual ? '' :
      'No modo automático o ESP decide sozinho. Troque para Manual no painel "Controle" para comandar as saídas.');
    atualizarBotao('botaoVentoinha', !!d.ventoinha, noAutomatico);
    // no firmware WiFi a Ventoinha 2 (teste) responde nos dois modos
    atualizarBotao('botaoVentoinha2', !!d.ventoinha2, semConexao);
    var metades = d.metades || [];
    atualizarBotao('botaoResistBaixo', !!(metades[0] && metades[0].ligada), noAutomatico);
    atualizarBotao('botaoResistCima', !!(metades[1] && metades[1].ligada), noAutomatico);
    atualizarBotao('botaoModo', !!d.modoManual, semConexao);
    document.getElementById('botaoModo').classList.toggle('manual', !!d.modoManual);
  }

  async function enviarComando(id, ligar) {
    var cmd = COMANDOS[id];
    pendentes[id] = { esperado: ligar, ate: Date.now() + ESPERA_CONFIRMACAO_MS };
    if (ultimosDados) renderizarBotoes(ultimosDados);
    try {
      var r = await fetchComTimeout(cmd.url(ligar), {}, 5000);
      if (!r.ok) {
        // o firmware responde o motivo em texto (ex.: "sistema em modo automatico")
        var texto = await r.text().catch(function () { return ''; });
        throw new Error(texto || 'o ESP32 respondeu com erro ' + r.status);
      }
    } catch (e) {
      delete pendentes[id];
      var motivo = e.name === 'AbortError' ? 'O ESP32 não respondeu a tempo.'
        : (e instanceof TypeError ? 'Sem conexão com o ESP32.' : e.message);
      mostrarToast(cmd.rotulo + ': comando não enviado', motivo);
    }
    atualizar();
  }

  Object.keys(COMANDOS).forEach(function (id) {
    document.getElementById(id).addEventListener('click', async function () {
      if (pendentes[id]) return;
      if (this.dataset.motivo) {
        mostrarToast('Comando bloqueado', this.dataset.motivo, 'bloqueio');
        return;
      }
      var cmd = COMANDOS[id];
      var ligar = !estadoSaidas[id];
      if (cmd.metade && ligar) {
        var texto = 'No modo manual elas ficam ligadas até você desligar' +
          (limitesAtuais ? ' ou até atingir a temperatura máxima do manual (' + formatarLimite(limitesAtuais.temp) + ' °C)' : '') + '.' +
          (estadoSaidas.botaoVentoinha ? '' : ' Atenção: a Ventoinha 1 está desligada.');
        var confirmado = await confirmar('Ligar as resistências da metade ' + cmd.metade + '?', texto, 'Ligar resistências');
        if (!confirmado) return;
      }
      if (cmd.protegido && !(await liberarComPin('PIN para trocar o modo'))) return;
      enviarComando(id, ligar);
    });
  });

  // ---------- confirmacao ----------
  var modalConfirmar = document.getElementById('modalConfirmar');
  var resolverConfirmacao = null;

  function confirmar(titulo, texto, rotuloOk) {
    document.getElementById('confirmarTitulo').textContent = titulo;
    document.getElementById('confirmarTexto').textContent = texto;
    document.getElementById('confirmarOk').textContent = rotuloOk;
    modalConfirmar.hidden = false;
    document.getElementById('confirmarCancelar').focus();  // o padrao e o caminho seguro
    return new Promise(function (resolver) { resolverConfirmacao = resolver; });
  }

  function fecharConfirmacao(resposta) {
    if (!resolverConfirmacao) return;
    modalConfirmar.hidden = true;
    resolverConfirmacao(resposta);
    resolverConfirmacao = null;
  }

  document.getElementById('confirmarOk').addEventListener('click', function () { fecharConfirmacao(true); });
  document.getElementById('confirmarCancelar').addEventListener('click', function () { fecharConfirmacao(false); });
  modalConfirmar.addEventListener('click', function (e) { if (e.target === modalConfirmar) fecharConfirmacao(false); });
  document.addEventListener('keydown', function (e) { if (e.key === 'Escape') fecharConfirmacao(false); });

  document.getElementById('botaoSalvarLimites').addEventListener('click', async function () {
    var botao = this;
    var status = document.getElementById('limitesStatus');
    var ligar = parseFloat(document.getElementById('campoLimiteLigar').value);
    var desligar = parseFloat(document.getElementById('campoLimiteDesligar').value);
    var temp = parseFloat(document.getElementById('campoTempMaxima').value);
    if (isNaN(ligar) || isNaN(desligar) || isNaN(temp)) {
      status.textContent = 'Preencha os 3 campos.';
      status.className = 'limites-status erro';
      return;
    }
    if (!(ultimosDados && ultimosDados.modoManual)) {
      status.textContent = 'O firmware WiFi só aceita mudar os limites no modo manual.';
      status.className = 'limites-status erro';
      return;
    }
    botao.disabled = true;
    status.textContent = 'Salvando...';
    status.className = 'limites-status';
    try {
      var r = await fetchComTimeout('/limites?ligar=' + ligar + '&desligar=' + desligar + '&temp=' + temp, {}, 4000);
      if (!r.ok) throw new Error((await r.text().catch(function () { return ''; })) || 'erro ao salvar');
      status.textContent = 'Salvo.';
      status.className = 'limites-status ok';
      atualizar();
    } catch (e) {
      status.textContent = e.message || 'Não foi possível salvar.';
      status.className = 'limites-status erro';
    } finally {
      botao.disabled = false;
      setTimeout(function () { status.textContent = ''; status.className = 'limites-status'; }, 4000);
    }
  });

  // ---------- eventos recentes ----------
  function escapar(texto) {
    var el = document.createElement('div');
    el.textContent = texto;
    return el.innerHTML;
  }

  function formatarDataHora(ts, comData) {
    var data = new Date(ts * 1000);
    var hora = data.toLocaleTimeString('pt-BR', { hour: '2-digit', minute: '2-digit', second: '2-digit' });
    if (!comData) return hora;
    return data.toLocaleDateString('pt-BR', { day: '2-digit', month: '2-digit' }) + ' ' + hora;
  }

  var assinaturaEventos = null;
  var filtroEventos = 'todos';  // 'todos' ou 'alertas' (so alarmes e avisos)
  function renderizarEventos(eventos) {
    // so redesenha quando chegou evento novo ou mudou o filtro (evita resetar a rolagem a cada leitura)
    var assinatura = filtroEventos + ':' + eventos.length + ':' + (eventos.length ? eventos[0].ts : 0);
    if (assinatura === assinaturaEventos) return;
    assinaturaEventos = assinatura;

    if (filtroEventos === 'alertas') {
      eventos = eventos.filter(function (e) { return e.tipo === 'alarme' || e.tipo === 'aviso'; });
    }
    var lista = document.getElementById('listaEventos');
    if (!eventos.length) {
      lista.innerHTML = '<div class="evento-vazio">' +
        (filtroEventos === 'alertas' ? 'Nenhum alarme ou aviso recente' : 'Nenhum evento ainda') + '</div>';
      return;
    }
    var hoje = new Date().toDateString();
    lista.innerHTML = eventos.map(function (e) {
      var mesmoDia = new Date(e.ts * 1000).toDateString() === hoje;
      return '<div class="evento ' + escapar(e.tipo) + '"><span class="ponto"></span>' +
        '<span class="hora">' + formatarDataHora(e.ts, !mesmoDia) + '</span>' +
        '<span class="msg">' + escapar(e.msg) + '</span></div>';
    }).join('');
  }

  // ---------- grafico grande de um sensor ----------
  var modal = document.getElementById('modalGrafico');
  var canvasGrafico = document.getElementById('canvasGrafico');
  var tooltipGrafico = document.getElementById('tooltipGrafico');
  var grafico = { sensor: null, metrica: 'v1', horas: 1, dados: null, pontosTela: [], temporizador: null };

  function descreverMetrica(dados, metrica) {
    if (metrica === 'v1') return { rotulo: 'Temperatura', unidade: '°C', cor: '#ff8a3d' };
    if (metrica === 'v3') return { rotulo: 'Água no ar', unidade: ' g/m³', cor: '#2dd4bf' };
    if (dados.tipo === 'BMP180') return { rotulo: 'Pressão', unidade: ' Pa', cor: '#a78bfa' };
    return { rotulo: 'Umidade', unidade: '%', cor: '#4fa8e8' };
  }

  // Linhas de referencia do grafico: o que o controle do ESP compara com esse sensor.
  // cor = nome da variavel CSS.
  function referenciasGrafico(dados, metrica) {
    var idx = dados.idx, refs = [];
    var controle = SENSOR_CONTROLE.indexOf(idx) !== -1, silica = idx != null && idx < SENSORES_SILICA;
    if (metrica === 'v1' && controle) {
      refs.push({ v: TEMP_DESLIGAR, rotulo: 'emergência ' + TEMP_DESLIGAR + '°C', cor: '--danger' });
      refs.push({ v: TEMP_RELIGAR, rotulo: 'alvo ' + TEMP_RELIGAR + '°C', cor: '--accent' });
    } else if (metrica === 'v2' && limitesAtuais && silica) {
      if (SENSORES_LIGAR.indexOf(idx) !== -1) {
        refs.push({ v: limitesAtuais.ligar, rotulo: 'liga acima de ' + formatarLimite(limitesAtuais.ligar) + '%', cor: '--accent' });
      }
      if (idx === S_BASE) refs.push({ v: limitesAtuais.desligar, rotulo: 'desliga abaixo de ' + formatarLimite(limitesAtuais.desligar) + '%', cor: '--accent-2' });
    }
    return refs;
  }

  function rotuloTempo(ts, horas) {
    var d = new Date(ts * 1000);
    var hm = d.toLocaleTimeString('pt-BR', { hour: '2-digit', minute: '2-digit' });
    if (horas <= 24) return hm;
    return d.toLocaleDateString('pt-BR', { day: '2-digit', month: '2-digit' }) + ' ' + hm;
  }

  function desenharGrafico(mouseX) {
    var dados = grafico.dados;
    if (!dados) return;
    var dpr = window.devicePixelRatio || 1;
    var w = canvasGrafico.clientWidth, h = canvasGrafico.clientHeight;
    canvasGrafico.width = Math.round(w * dpr);
    canvasGrafico.height = Math.round(h * dpr);
    var ctx = canvasGrafico.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);

    var estilo = getComputedStyle(document.documentElement);
    var corTexto = estilo.getPropertyValue('--ink-dim').trim();
    var corGrade = estilo.getPropertyValue('--line').trim();
    var corTinta = estilo.getPropertyValue('--ink').trim();
    var m = descreverMetrica(dados, grafico.metrica);
    var pontos = dados.pontos;
    grafico.pontosTela = [];
    ctx.font = '12.5px "IBM Plex Mono", Consolas, monospace';

    if (!pontos.length) {
      ctx.fillStyle = corTexto;
      ctx.textAlign = 'center';
      ctx.fillText('Sem dados nesse período ainda', w / 2, h / 2);
      return;
    }

    var margem = { e: 56, d: 16, t: 16, b: 30 };
    var largura = w - margem.e - margem.d, altura = h - margem.t - margem.b;
    var valores = pontos.map(function (p) { return p[grafico.metrica]; });
    var refs = referenciasGrafico(dados, grafico.metrica);
    // a escala inclui os limites: a ideia e ver o quanto a curva esta longe deles
    var min = Math.min.apply(null, valores.concat(refs.map(function (r) { return r.v; })));
    var max = Math.max.apply(null, valores.concat(refs.map(function (r) { return r.v; })));
    if (max - min < 0.5) { min -= 0.5; max += 0.5; }  // evita escala achatada quando quase nao varia
    var folga = (max - min) * 0.08;
    min -= folga; max += folga;

    var fim = dados.agora, inicio = fim - dados.horas * 3600;
    function px(ts) { return margem.e + (ts - inicio) / (fim - inicio) * largura; }
    function py(v) { return margem.t + (1 - (v - min) / (max - min)) * altura; }

    // grade e rotulos
    ctx.strokeStyle = corGrade; ctx.fillStyle = corTexto; ctx.lineWidth = 1;
    ctx.textAlign = 'right';
    for (var i = 0; i <= 4; i++) {
      var yy = margem.t + altura * i / 4;
      ctx.beginPath(); ctx.moveTo(margem.e, yy); ctx.lineTo(w - margem.d, yy); ctx.stroke();
      ctx.fillText((max - (max - min) * i / 4).toFixed(1), margem.e - 8, yy + 4);
    }
    ctx.textAlign = 'center';
    for (var j = 0; j <= 4; j++) {
      var ts = inicio + (fim - inicio) * j / 4;
      var xx = px(ts);
      ctx.textAlign = j === 0 ? 'left' : (j === 4 ? 'right' : 'center');
      ctx.fillText(rotuloTempo(ts, dados.horas), xx, h - 9);
    }

    refs.forEach(function (ref) {
      var yRef = py(ref.v);
      ctx.strokeStyle = estilo.getPropertyValue(ref.cor).trim(); ctx.lineWidth = 1.5; ctx.setLineDash([6, 5]);
      ctx.beginPath(); ctx.moveTo(margem.e, yRef); ctx.lineTo(w - margem.d, yRef); ctx.stroke();
      ctx.setLineDash([]);
    });

    // linhas (quebra onde ficou um buraco sem leituras) + area sob a curva
    var limiteBuraco = Math.max(dados.horas * 3600 / 240, dados.intervalo_gravacao_seg) * 3;
    var segmentos = [], atual = [];
    pontos.forEach(function (p, k) {
      if (k > 0 && p.ts - pontos[k - 1].ts > limiteBuraco) { segmentos.push(atual); atual = []; }
      atual.push(p);
    });
    segmentos.push(atual);

    segmentos.forEach(function (seg) {
      var gradiente = ctx.createLinearGradient(0, margem.t, 0, margem.t + altura);
      gradiente.addColorStop(0, m.cor + '55'); gradiente.addColorStop(1, m.cor + '05');
      ctx.beginPath();
      seg.forEach(function (p, k) {
        var x = px(p.ts), y = py(p[grafico.metrica]);
        if (k === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      });
      ctx.strokeStyle = m.cor; ctx.lineWidth = 2; ctx.lineJoin = 'round'; ctx.stroke();
      if (seg.length > 1) {
        ctx.lineTo(px(seg[seg.length - 1].ts), margem.t + altura);
        ctx.lineTo(px(seg[0].ts), margem.t + altura);
        ctx.closePath(); ctx.fillStyle = gradiente; ctx.fill();
      }
    });

    // rotulos dos limites por cima da curva: acima da linha (abaixo se colado no topo), com fundo
    refs.forEach(function (ref) {
      var yRef = py(ref.v);
      var yTexto = yRef - 6 < margem.t + 10 ? yRef + 15 : yRef - 6;
      var larguraTexto = ctx.measureText(ref.rotulo).width;
      ctx.fillStyle = estilo.getPropertyValue('--panel-2').trim();
      ctx.fillRect(w - margem.d - 8 - larguraTexto, yTexto - 11, larguraTexto + 8, 15);
      ctx.fillStyle = estilo.getPropertyValue(ref.cor).trim(); ctx.textAlign = 'right';
      ctx.fillText(ref.rotulo, w - margem.d - 4, yTexto);
    });

    pontos.forEach(function (p) {
      grafico.pontosTela.push({ x: px(p.ts), y: py(p[grafico.metrica]), ts: p.ts, v: p[grafico.metrica] });
    });

    // ponto sob o mouse
    if (mouseX != null) {
      var mais = null, menor = Infinity;
      grafico.pontosTela.forEach(function (pt) {
        var dist = Math.abs(pt.x - mouseX);
        if (dist < menor) { menor = dist; mais = pt; }
      });
      if (mais) {
        ctx.strokeStyle = corTexto; ctx.lineWidth = 1; ctx.setLineDash([4, 4]);
        ctx.beginPath(); ctx.moveTo(mais.x, margem.t); ctx.lineTo(mais.x, margem.t + altura); ctx.stroke();
        ctx.setLineDash([]);
        ctx.fillStyle = m.cor; ctx.strokeStyle = corTinta; ctx.lineWidth = 2;
        ctx.beginPath(); ctx.arc(mais.x, mais.y, 5, 0, Math.PI * 2); ctx.fill(); ctx.stroke();

        tooltipGrafico.hidden = false;
        tooltipGrafico.innerHTML = formatarDataHora(mais.ts, true) + '<br><b>' + mais.v.toFixed(1) + m.unidade + '</b>';
        var esquerda = mais.x + 12;
        if (esquerda + 130 > w) esquerda = mais.x - 142;
        tooltipGrafico.style.left = Math.max(4, esquerda) + 'px';
        tooltipGrafico.style.top = Math.max(4, mais.y - 44) + 'px';
      }
    } else {
      tooltipGrafico.hidden = true;
    }
  }

  function atualizarResumoGrafico() {
    var dados = grafico.dados;
    var resumo = document.getElementById('modalResumo');
    if (!dados || !dados.pontos.length) { resumo.innerHTML = ''; return; }
    var m = descreverMetrica(dados, grafico.metrica);
    var v = dados.pontos.map(function (p) { return p[grafico.metrica]; });
    var soma = v.reduce(function (a, b) { return a + b; }, 0);
    resumo.innerHTML =
      '<span>' + m.rotulo + ' mínima <b>' + Math.min.apply(null, v).toFixed(1) + m.unidade + '</b></span>' +
      '<span>média <b>' + (soma / v.length).toFixed(1) + m.unidade + '</b></span>' +
      '<span>máxima <b>' + Math.max.apply(null, v).toFixed(1) + m.unidade + '</b></span>' +
      '<span>(um ponto a cada ' + Math.round(dados.intervalo_gravacao_seg / 60) + ' min, ' + v.length + ' pontos)</span>';
  }

  // Grafico grande: sai do mesmo /historico do ESP (ate 24 h em memoria, some num reboot)
  async function carregarGrafico() {
    if (grafico.sensor === null) return;
    if (!historicoWifi) await carregarHistoricoWifi();
    var sensor = ultimosDados && ultimosDados.sensores ? ultimosDados.sensores[grafico.sensor] : null;
    if (!historicoWifi || !sensor) {
      document.getElementById('modalResumo').textContent = 'Não foi possível carregar o histórico agora.';
      return;
    }
    var dados = {
      idx: grafico.sensor, nome: sensor.nome, tipo: sensor.tipo, agora: agoraSeg(), horas: grafico.horas,
      intervalo_gravacao_seg: historicoWifi.dados.intervaloSeg,
      pontos: recortarPeriodo(serieHistorico(grafico.sensor), grafico.horas),
    };
    grafico.dados = dados;
    document.getElementById('modalTitulo').textContent = dados.nome;
    var botaoMetrica2 = document.getElementById('botaoMetrica2');
    botaoMetrica2.textContent = descreverMetrica(dados, 'v2').rotulo;
    // LM35 so tem temperatura; agua no ar (umidade absoluta) so nos SHT40
    botaoMetrica2.hidden = dados.tipo === 'LM35';
    document.getElementById('botaoMetrica3').hidden = dados.tipo !== 'SHT40';
    if ((dados.tipo === 'LM35' && grafico.metrica === 'v2') || (dados.tipo !== 'SHT40' && grafico.metrica === 'v3')) {
      grafico.metrica = 'v1';
      marcarAtivo(document.getElementById('seletorMetrica'), document.querySelector('#seletorMetrica [data-metrica="v1"]'));
    }
    atualizarResumoGrafico();
    desenharGrafico(null);
  }

  function abrirGrafico(idx) {
    grafico.sensor = idx;
    grafico.dados = null;
    modal.hidden = false;
    carregarGrafico();
    grafico.temporizador = setInterval(carregarGrafico, 10000);
  }

  function fecharGrafico() {
    modal.hidden = true;
    grafico.sensor = null;
    clearInterval(grafico.temporizador);
    grafico.temporizador = null;
  }

  function marcarAtivo(seletor, botaoAtivo) {
    Array.prototype.forEach.call(seletor.querySelectorAll('button'), function (b) {
      b.classList.toggle('ativo', b === botaoAtivo);
    });
  }

  document.getElementById('grade-sensores').addEventListener('click', function (e) {
    var cartao = e.target.closest('.sensor-tile[data-idx]');
    if (cartao) abrirGrafico(parseInt(cartao.getAttribute('data-idx'), 10));
  });
  document.getElementById('modalFechar').addEventListener('click', fecharGrafico);
  modal.addEventListener('click', function (e) { if (e.target === modal) fecharGrafico(); });
  document.addEventListener('keydown', function (e) { if (e.key === 'Escape' && !modal.hidden) fecharGrafico(); });
  window.addEventListener('resize', function () { if (!modal.hidden) desenharGrafico(null); });

  document.getElementById('seletorMetrica').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-metrica]');
    if (!botao) return;
    grafico.metrica = botao.getAttribute('data-metrica');
    marcarAtivo(this, botao);
    atualizarResumoGrafico();
    desenharGrafico(null);
  });
  document.getElementById('seletorPeriodo').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-horas]');
    if (!botao) return;
    grafico.horas = parseFloat(botao.getAttribute('data-horas'));
    marcarAtivo(this, botao);
    carregarGrafico();
  });

  function posicaoMouse(evento) {
    var caixa = canvasGrafico.getBoundingClientRect();
    var ponto = evento.touches ? evento.touches[0] : evento;
    return ponto.clientX - caixa.left;
  }
  canvasGrafico.addEventListener('mousemove', function (e) { desenharGrafico(posicaoMouse(e)); });
  canvasGrafico.addEventListener('mouseleave', function () { desenharGrafico(null); });
  canvasGrafico.addEventListener('touchstart', function (e) { desenharGrafico(posicaoMouse(e)); }, { passive: true });
  canvasGrafico.addEventListener('touchmove', function (e) { desenharGrafico(posicaoMouse(e)); }, { passive: true });

  // ---------- modo toque e tela cheia ----------
  var botaoToque = document.getElementById('botaoToque');
  var botaoTelaCheia = document.getElementById('botaoTelaCheia');

  function aplicarModoToque(ligado) {
    document.body.classList.toggle('toque', ligado);
    botaoToque.classList.toggle('ativo', ligado);
    botaoToque.textContent = ligado ? 'Modo toque: ligado' : 'Modo toque';
    try { localStorage.setItem('painelModoToque', ligado ? '1' : '0'); } catch (e) {}
    // os mini-graficos dependem da largura do cartao - redesenha depois do reflow
    setTimeout(atualizar, 50);
  }

  botaoToque.addEventListener('click', function () {
    aplicarModoToque(!document.body.classList.contains('toque'));
  });

  botaoTelaCheia.addEventListener('click', function () {
    try {
      if (document.fullscreenElement) {
        document.exitFullscreen();
      } else {
        var pedido = document.documentElement.requestFullscreen();
        if (pedido && pedido.catch) pedido.catch(function () {});
      }
    } catch (e) {}
  });

  document.addEventListener('fullscreenchange', function () {
    var cheia = !!document.fullscreenElement;
    botaoTelaCheia.classList.toggle('ativo', cheia);
    botaoTelaCheia.textContent = cheia ? 'Sair da tela cheia' : 'Tela cheia';
  });

  var toqueSalvo = false;
  try { toqueSalvo = localStorage.getItem('painelModoToque') === '1'; } catch (e) {}
  // tambem liga por URL (ex: http://localhost:5000/?quiosque=1), util pra abrir direto no HMI
  if (/[?&]quiosque=1/.test(location.search)) toqueSalvo = true;
  if (toqueSalvo) aplicarModoToque(true);

  document.getElementById('seletorEventos').addEventListener('click', function (e) {
    var botao = e.target.closest('button[data-filtro]');
    if (!botao) return;
    filtroEventos = botao.getAttribute('data-filtro');
    marcarAtivo(this, botao);
    renderizarEventos(ultimosDados ? ultimosDados.eventos || [] : []);
  });

  atualizarRelogio();
  setInterval(atualizarRelogio, 1000);
  atualizar();
  setInterval(atualizar, 2000);
  // historico (~9 KB) a cada 30 s; a tendencia e redesenhada a cada 10 s com o que ja chegou
  carregarHistoricoWifi().then(carregarTendencia);
  setInterval(carregarHistoricoWifi, 30000);
  setInterval(carregarTendencia, 10000);
})();
</script>
</body>
</html>
)PAGINA";
