#define RXD2 16
#define TXD2 17
#define AUX_PIN 4

HardwareSerial loraSerial(2);

unsigned long tempoRecebido = 0;
String mensagem = "";
String comandoUsb = "";

bool aguardarConexaoLoRa();
bool processarPingUsb();
void esperarComProcessamentoPing(unsigned long tempoMs);
void logInfo(const String& texto);
bool aguardarPongLoRa(unsigned long timeoutMs);

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(20);
  loraSerial.begin(9600, SERIAL_8N1, RXD2, TXD2);

  pinMode(AUX_PIN, INPUT);

  logInfo("Iniciando sistema LoRa...");
  aguardarConexaoLoRa();
}

void loop() {
  if (processarPingUsb()) {
    return;
  }

  verificarModulo();

  if (loraSerial.available()) {
    mensagem = loraSerial.readString();
    tempoRecebido = millis();

    logInfo("Mensagem recebida: " + mensagem);
    logInfo("Tempo (ms): " + String(tempoRecebido));
    logInfo("-------------------");
  }
}

bool processarPingUsb() {
  while (Serial.available()) {
    char c = (char)Serial.read();

    if (c == '\r') {
      continue;
    }

    if (c == '\n') {
      comandoUsb.trim();
      String comandoUpper = comandoUsb;
      comandoUpper.toUpperCase();

      if (comandoUpper.startsWith("CMD:PING:")) {
        String requestId = comandoUsb.substring(9);
        requestId.trim();
        if (requestId.length() == 0) {
          requestId = "0";
        }
        Serial.println("RSP:PING:" + requestId + ":PONG");
        comandoUsb = "";
        return true;
      }

      if (comandoUpper.startsWith("CMD:LORA:")) {
        String requestId = comandoUsb.substring(9);
        requestId.trim();
        if (requestId.length() == 0) {
          requestId = "0";
        }

        // O teste de LoRa so e considerado OK se o dispenser responder "pong".
        bool moduloEncontrado = aguardarPongLoRa(3200);
        String status = moduloEncontrado ? "FOUND" : "NOT_FOUND";
        Serial.println("RSP:LORA:" + requestId + ":" + status);
        comandoUsb = "";
        return true;
      }

      // Compatibilidade com clientes antigos.
      if (comandoUpper == "PING") {
        Serial.println("RSP:PING:0:PONG");
        comandoUsb = "";
        return true;
      }

      comandoUsb = "";
      return false;
    }

    comandoUsb += c;
  }

  return false;
}

void esperarComProcessamentoPing(unsigned long tempoMs) {
  unsigned long inicio = millis();
  while (millis() - inicio < tempoMs) {
    processarPingUsb();
    delay(5);
  }
}

void logInfo(const String& texto) {
  Serial.println("LOG:" + texto);
}

// Verifica se o módulo está vivo
void verificarModulo() {
  static unsigned long ultimoCheck = 0;

  if (millis() - ultimoCheck > 2000) {
    ultimoCheck = millis();

    logInfo("Status AUX: " + String(digitalRead(AUX_PIN)));

    // Heartbeat para o dispenser responder "pong".
    loraSerial.println("ping");
  }
}

bool aguardarConexaoLoRa() {
  while (true) {
    // Mantem resposta de ping ativa mesmo durante a espera do LoRa.
    processarPingUsb();

    if (aguardarPongLoRa(1500)) {
      logInfo("Modulo LoRa conectado com resposta pong.");
      return true;
    }

    logInfo("Sem resposta pong do dispenser. Tentando novamente...");
    esperarComProcessamentoPing(2000);
  }
}

bool aguardarPongLoRa(unsigned long timeoutMs) {
  // Limpa lixo antigo do buffer antes do novo ping.
  while (loraSerial.available()) {
    loraSerial.read();
  }

  unsigned long inicio = millis();
  unsigned long ultimoPing = 0;
  String acumulado = "";
  while (millis() - inicio < timeoutMs) {
    processarPingUsb();

    // Reenvia ping durante a janela de espera para reduzir perda de pacote.
    if (millis() - ultimoPing >= 400) {
      loraSerial.println("ping");
      ultimoPing = millis();
    }

    while (loraSerial.available()) {
      char c = (char)loraSerial.read();
      if (c == '\r') {
        continue;
      }

      if (c == '\n') {
        if (acumulado.length() > 0) {
          logInfo("Resposta LoRa: " + acumulado);
        }

        String linha = acumulado;
        linha.toLowerCase();
        if (linha.indexOf("pong") >= 0) {
          return true;
        }
        acumulado = "";
        continue;
      }

      acumulado += c;

      // Seguranca: evita crescimento infinito em caso de ruido.
      if (acumulado.length() > 80) {
        acumulado.remove(0, acumulado.length() - 80);
      }

      // Aceita "pong" mesmo sem quebra de linha.
      String parcial = acumulado;
      parcial.toLowerCase();
      if (parcial.indexOf("pong") >= 0) {
        logInfo("Resposta LoRa: " + acumulado);
        return true;
      }
    }

    esperarComProcessamentoPing(20);
  }

  return false;
}