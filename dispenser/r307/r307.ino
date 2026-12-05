#include <SoftwareSerial.h>

// Arduino Uno:
// - pino 10 recebe (RX) o TX do modulo LoRa
// - pino 11 transmite (TX) para o RX do modulo LoRa
#define LORA_RX_PIN 10
#define LORA_TX_PIN 11
#define LORA_AUX_PIN 4

SoftwareSerial loraSerial(LORA_RX_PIN, LORA_TX_PIN);

String bufferLora = "";
String bufferUsb = "";
bool loraConectado = false;
unsigned long ultimoCheckLoraMs = 0;
unsigned long ultimoAvisoTesteLinkMs = 0;
bool uartLocalOk = false;

void processarUsb();
void processarLora();
void tratarMensagemLora(const String& msg);
bool moduloLoraPronto();
bool testarUartLocalComModulo();

void setup() {
  Serial.begin(9600);
  loraSerial.begin(9600);
  pinMode(LORA_AUX_PIN, INPUT);

  Serial.println("LOG:Dispenser Uno iniciado.");
  Serial.println("LOG:Verificando modulo LoRa...");
}

void loop() {
  // Mantem resposta do monitor serial para diagnostico local.
  processarUsb();

  // Etapa 1: valida energia/pronto do modulo via AUX.
  // Etapa 2: valida cabeamento UART local (RX/TX entre Uno e modulo).
  // So depois entra no modo de aguardar servidor.
  if (!uartLocalOk) {
    if (millis() - ultimoCheckLoraMs >= 1000) {
      ultimoCheckLoraMs = millis();
      bool prontoAux = moduloLoraPronto();

      if (!prontoAux) {
        Serial.println("LOG:Modulo LoRa nao detectado (AUX).");
      } else {
        uartLocalOk = testarUartLocalComModulo();
        if (uartLocalOk) {
          Serial.println("LOG:Autoteste UART OK. RX/TX com modulo LoRa confirmados.");
          Serial.println("LOG:Agora aguardando ping do servidor...");
        } else if (millis() - ultimoAvisoTesteLinkMs >= 3000) {
          ultimoAvisoTesteLinkMs = millis();
          Serial.println("LOG:Falha no autoteste UART. Verifique fios RX/TX entre Uno e LoRa.");
        }
      }
    }
    return;
  }

  if (!loraConectado) {
    if (millis() - ultimoAvisoTesteLinkMs >= 3000) {
      ultimoAvisoTesteLinkMs = millis();
      if (moduloLoraPronto()) {
        Serial.println("LOG:Link local OK. Aguardando ping real do servidor...");
      } else {
        Serial.println("LOG:AUX caiu. Verifique alimentacao do modulo LoRa.");
      }
    }
    processarLora();
    return;
  }

  // Operacao normal.
  processarLora();
}

void processarUsb() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') {
      continue;
    }

    if (c == '\n') {
      bufferUsb.trim();
      String cmd = bufferUsb;
      cmd.toUpperCase();

      // Ping local (via USB) para confirmar que o firmware esta vivo.
      if (cmd == "PING" || cmd.startsWith("CMD:PING:")) {
        Serial.println("PONG");
      }

      // Comando opcional para forcar novo autoteste do cabeamento UART.
      if (cmd == "TESTE_UART") {
        bool ok = moduloLoraPronto() && testarUartLocalComModulo();
        Serial.println(ok ? "UART_OK" : "UART_FALHA");
      }

      bufferUsb = "";
      return;
    }

    bufferUsb += c;
  }
}

bool testarUartLocalComModulo() {
  // Heuristica robusta para EBYTE/E32 sem mexer em M0/M1:
  // 1) RX do Uno deve ficar em idle alto quando conectado ao TX do modulo.
  // 2) Ao transmitir dados, AUX deve ir para LOW brevemente e voltar HIGH.
  // Isso valida cabeamento local sem depender de outro node LoRa.
  int amostrasAltas = 0;
  for (int i = 0; i < 12; i++) {
    if (digitalRead(LORA_RX_PIN) == HIGH) {
      amostrasAltas++;
    }
    delay(2);
  }

  if (amostrasAltas < 10) {
    return false;
  }

  bool auxAntes = digitalRead(LORA_AUX_PIN) == HIGH;
  if (!auxAntes) {
    return false;
  }

  // Envia payload curto para forcar atividade UART no modulo.
  loraSerial.print("uart_probe_");
  loraSerial.println(millis());

  bool auxFoiLow = false;
  unsigned long inicio = millis();
  while (millis() - inicio < 220) {
    if (digitalRead(LORA_AUX_PIN) == LOW) {
      auxFoiLow = true;
    }
    if (auxFoiLow && digitalRead(LORA_AUX_PIN) == HIGH) {
      return true;
    }
    delay(2);
  }

  return false;
}

void processarLora() {
  while (loraSerial.available()) {
    char c = (char)loraSerial.read();

    if (c == '\r') {
      continue;
    }

    if (c == '\n') {
      bufferLora.trim();
      if (bufferLora.length() > 0) {
        tratarMensagemLora(bufferLora);
      }
      bufferLora = "";
      continue;
    }

    bufferLora += c;

    // Alguns modulos podem entregar dados sem '\n' completo.
    // Entao tambem detectamos "ping" no buffer parcial.
    String parcial = bufferLora;
    parcial.toLowerCase();
    if (parcial.indexOf("ping") >= 0) {
      tratarMensagemLora(bufferLora);
      bufferLora = "";
      continue;
    }

    // Evita crescimento infinito com ruido na serial.
    if (bufferLora.length() > 80) {
      bufferLora.remove(0, bufferLora.length() - 80);
    }
  }
}

void tratarMensagemLora(const String& msg) {
  String normalizada = msg;
  normalizada.trim();
  normalizada.toLowerCase();

  Serial.println("LOG:RX LoRa -> " + msg);

  // Regra do sistema:
  // Quando o central enviar "ping", este node responde "pong".
  // Aceita pacote com ruido, desde que contenha "ping".
  if (normalizada.indexOf("ping") >= 0) {
    if (!loraConectado) {
      loraConectado = true;
      Serial.println("LOG:Handshake LoRa OK (ping recebido). Link RX/TX confirmado.");
      Serial.println("LOG:Entrando em modo de espera de contato do servidor.");
    }
    loraSerial.println("pong");
    Serial.println("LOG:TX LoRa -> pong");
  }
}

bool moduloLoraPronto() {
  // Para o modulo EBYTE/E32, AUX em HIGH geralmente indica modulo pronto.
  return digitalRead(LORA_AUX_PIN) == HIGH;
}