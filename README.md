# Argus — Dispenser Biométrico

Dispenser biométrico com monitoramento em tempo real para **controle de assepsia em hospitais**.

O sistema registra cada uso do dispenser por funcionário, com autenticação por impressão digital, e mostra tudo em um painel web: quem usou, quando, em qual dispenser e se a higienização está em dia.

> Projeto da [SPARK Technology & Innovation](https://sparkoffuture.com/), startup de Jaraguá do Sul (SC) incubada no NOVALE Hub.

## O que o sistema faz

- **Painel web** — dashboard, cadastro de funcionários, eventos e status ao vivo dos dispensers
- **Autenticação biométrica** — leitor GROW R503 no ESP32, com liberação por relé
- **Monitoramento em tempo real** — Firebase Realtime Database + Firestore
- **Central** — firmware da unidade central que coordena os dispensers

## Stack

- **Frontend:** HTML, CSS, JavaScript
- **Backend / dados:** Firebase (Hosting, Firestore, Realtime Database)
- **Firmware:** ESP32, sensor biométrico GROW R503, C++ (Arduino)

## Estrutura

| Pasta / arquivo | Função |
|---|---|
| `index.html`, `dash.html`, `cadastro.html`, `eventos.html`, `livestatus.html` | Painel web |
| `app.js` | Lógica do painel |
| `dispenser/r307/` | Firmware do dispenser |
| `central/server/` | Firmware da central |
| `wifibasic/` | Testes de Wi-Fi, R503 e relé |
| `firebase.json`, `database.rules.json`, `firestore.rules` | Configuração e regras do Firebase |

## Hardware

- R503: UART RX=GPIO16, TX=GPIO17, WAKE=GPIO4, 57600 baud
- Relé: GPIO25 (repouso LOW, ativo HIGH)

## Desenvolvimento local

```bash
start-local-server.bat
```

## Deploy do site

```bash
npx firebase deploy --only hosting
```

## Atenção

O token de comando do dispositivo (`rtdCommandToken`) está como placeholder (`SEU_RTD_COMMAND_TOKEN_AQUI`) em `firebase-config.js` e `database.rules.json`. Recoloque o token original no seu ambiente local antes de usar o comando remoto.
