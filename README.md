# Argus

Sistema de controle de assepsia com leitor biométrico **GROW R503**, ESP32 e Firebase (Hosting, Firestore, Realtime Database).

## Componentes

- **Site** — `index.html`, `dash.html`, `cadastro.html`, `eventos.html`, `livestatus.html`, `app.js`
- **Firmware ESP32** — `wifibasic/wifi/wifi.ino` (WiFi, R503, relé, Firebase remoto)
- **Firebase** — `firebase.json`, `database.rules.json`, `firestore.rules`, `firebase-config.js`

## Desenvolvimento local

```bash
start-local-server.bat
```

## Deploy do site

```bash
npx firebase deploy --only hosting
```

## Hardware

- R503: UART RX=GPIO16, TX=GPIO17, WAKE=GPIO4, 57600 baud
- Relé: GPIO25 (repouso LOW, ativo HIGH)
