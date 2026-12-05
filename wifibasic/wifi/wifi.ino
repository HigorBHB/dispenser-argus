#include <WiFi.h>
#include <driver/gpio.h>
#include <WebServer.h>
#include <Adafruit_Fingerprint.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>

// Ajuste para a sua rede (2,4 GHz no ESP32).
const char* ssid = "Familia Silva_2.4";
const char* password = "Ze362x42";

// Fallback (Centro de Inovacao) se a principal nao conectar no tempo.
const char* ssidAlt = "Centro de Inovacao";
const char* passwordAlt = "Novale#Hub";

// IP fixo por rede (cada uma com sua faixa/sub-rede).
static const bool USE_STATIC_IP = true;
IPAddress local_IP(192, 168, 1, 90);
IPAddress gateway(192, 168, 1, 1);
IPAddress subnet(255, 255, 255, 0);
IPAddress primaryDNS(8, 8, 8, 8);
IPAddress secondaryDNS(1, 1, 1, 1);

IPAddress local_IP_Alt(192, 168, 166, 90);
IPAddress gateway_Alt(192, 168, 166, 254);
IPAddress subnet_Alt(255, 255, 255, 0);
IPAddress primaryDNS_Alt(192, 168, 166, 254);
IPAddress secondaryDNS_Alt(8, 8, 8, 8);

static const unsigned long WIFI_CONNECT_TIMEOUT_MS = 30000;
static const unsigned long WIFI_RECONNECT_CHECK_MS = 15000;
unsigned long lastWifiCheckMs = 0;

// Controle remoto via Firebase Realtime Database (internet).
static const bool FIREBASE_REMOTE_ENABLED = true;
const char* firebaseDbHost = "dispenser-e4391-default-rtdb.firebaseio.com";
const char* firebaseDeviceId = "esp32-01";
// Mesmo valor nas Rules do RTDB (campo token no comando).
const char* firebaseToken = "fbdc6dc9498aedcec02e867c85f21815f62f92d0de514e3c0b6805c007d0f251";
const char* firebaseApiKey = "AIzaSyAOE4-rXDCwuPBS8wkdYuroBEBky4oWtc8";
const char* firebaseProjectId = "dispenser-e4391";
const char* webControlToken = "fbdc6dc9498aedcec02e867c85f21815f62f92d0de514e3c0b6805c007d0f251";
// Mais frequente = comando R307/Finger visto antes (menos atraso percebido no livestatus/cadastro).
static const unsigned long FIREBASE_POLL_MS = 650;
unsigned long lastFirebasePollMs = 0;
String lastProcessedCommandId = "";

// DevKit classico: GPIO 2. Se seu board usar outro, altere aqui.
static const int LED_PIN = 2;
// R503 (mesma ligacao do sketch r503.ino): RX=16, TX=17, 57600 baud. WAKE=GPIO4 (FALLING).
static const int FP_RX_PIN = 16;
static const int FP_TX_PIN = 17;
static const int FP_WAKE_PIN = 4;
static const uint32_t FP_BAUD = 57600;
static const unsigned long FP_WAKE_SETTLE_MS = 150;

// R503_FINGER via Firebase: mais tempo — o utilizador precisa de colocar o dedo apos o comando remoto.
static const unsigned long FP_FINGER_CMD_WAIT_MS = 8000;

// Rele (ativar/desativar): GPIO25 — comandos remotos e digital reconhecida.
static const int RELAY_PIN = 25;
static const int RELAY_FP_PIN = 25;
// Repouso = LOW, acionado = HIGH (modulo ativo em HIGH nesta instalacao).
static const int RELAY_IDLE_LEVEL = LOW;
static const int RELAY_ACTIVE_LEVEL = HIGH;
// false = desliga com OUTPUT + RELAY_IDLE_LEVEL (HIGH em modulos ativo em LOW) — mais estavel com fio no IN.
// true = INPUT + sem pull (se ainda puxar LOW, use false).
static const bool RELAY_OFF_USE_INPUT = false;
static const unsigned long RELAY_PULSE_MS = 3000;
// 0 = rele em repouso; senao = millis() em que o pulso comecou.
static unsigned long relayPulseStartMs = 0;
static unsigned long relayFpPulseStartMs = 0;

void releSetPinLevel(int pin, bool on) {
  if (on) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, RELAY_ACTIVE_LEVEL);
  } else {
    if (RELAY_OFF_USE_INPUT) {
      pinMode(pin, INPUT);
      gpio_set_pull_mode((gpio_num_t)pin, GPIO_FLOATING);
    } else {
      pinMode(pin, OUTPUT);
      digitalWrite(pin, RELAY_IDLE_LEVEL);
    }
  }
}

void releSetEnergizado(bool on) {
  releSetPinLevel(RELAY_PIN, on);
}

void releFpSetEnergizado(bool on) {
  releSetPinLevel(RELAY_FP_PIN, on);
}

void releForcarDesligar() {
  releSetEnergizado(false);
  relayPulseStartMs = 0;
}

void releFpForcarDesligar() {
  releFpSetEnergizado(false);
  relayFpPulseStartMs = 0;
}

void relePulsar3Segundos() {
  releSetEnergizado(true);
  relayPulseStartMs = millis();
  logInfo("Rele GPIO25 pulso 3s iniciado");
}

void releFpPulsar3Segundos() {
  releFpSetEnergizado(true);
  relayFpPulseStartMs = millis();
  logInfo("Rele GPIO25 (digital OK) pulso 3s iniciado");
}

void releAtualizar() {
  if (relayPulseStartMs != 0 && millis() - relayPulseStartMs >= RELAY_PULSE_MS) {
    releForcarDesligar();
    logInfo("Rele GPIO25 pulso encerrado (repouso)");
  }
  if (relayFpPulseStartMs != 0 && millis() - relayFpPulseStartMs >= RELAY_PULSE_MS) {
    releFpForcarDesligar();
    logInfo("Rele GPIO25 pulso encerrado (repouso)");
  }
}

WebServer server(80);
HardwareSerial fingerSerial(2);
Adafruit_Fingerprint finger = Adafruit_Fingerprint(&fingerSerial);

bool sensorEncontrado = false;
unsigned long lastSensorProbeMs = 0;
static const unsigned long SENSOR_PROBE_MS = 1000;

// Leitura ativa continua (poll getImage). Pausa: rele ligado, enroll, sem WiFi, leitura remota.
static bool fpEnrollActive = false;
static bool fpRemoteFingerBusy = false;
static unsigned long fpBgLastMatchMs = 0;
static int fpBgLastMatchId = -1;
static unsigned long fpPassiveCooldownUntilMs = 0;
static const unsigned long FP_PASSIVE_COOLDOWN_MS = 3000;
static unsigned long fpActivePollLastMs = 0;
static const unsigned long FP_ACTIVE_POLL_INTERVAL_MS = 75;

static uint16_t fpCachedTemplates = 0;
static unsigned long fpCachedTemplatesMs = 0;

enum FpFbPendingStep { FP_FB_NONE = 0, FP_FB_LAST_FINGER, FP_FB_LOOKUP, FP_FB_ASEPSIA };
static FpFbPendingStep fpFbStep = FP_FB_NONE;
static String fpFbFid;
static int fpFbId = -1;
static uint16_t fpFbConf = 0;
static String fpFbEmployeeJson;

void fpSetupWakePin() {
  pinMode(FP_WAKE_PIN, INPUT);
  logInfo("R503 WAKE pin=" + String(FP_WAKE_PIN) + " (leitura ativa por UART)");
}

static void fpSoftUartRecover();

bool releEstaEnergizado() {
  if (relayPulseStartMs != 0 || relayFpPulseStartMs != 0) return true;
  return digitalRead(RELAY_PIN) == RELAY_ACTIVE_LEVEL;
}

bool fpLeituraAtivaPermitida() {
  if (fpEnrollActive || fpRemoteFingerBusy) return false;
  if (WiFi.status() != WL_CONNECTED) return false;
  if (releEstaEnergizado()) return false;
  if (millis() < fpPassiveCooldownUntilMs) return false;
  return true;
}

static const uint8_t R503_LED_GREEN = 0x04;
static const uint8_t R503_LED_BREATH_SPEED = 0xA0;
static bool fpLedMatchHold = false;

String fingerCodeToText(int code);

void r503LedApply(uint8_t control, uint8_t speed, uint8_t color, uint8_t count) {
  if (!sensorEncontrado) return;
  uint8_t p = finger.LEDcontrol(control, speed, color, count);
  if (p != FINGERPRINT_OK) {
    logInfo("R503 LED falhou: " + fingerCodeToText(p));
  }
}

void r503LedPassiveMode() {
  fpLedMatchHold = false;
  r503LedApply(FINGERPRINT_LED_BREATHING, R503_LED_BREATH_SPEED, FINGERPRINT_LED_BLUE, 0);
}

void r503LedMatchSuccess() {
  fpLedMatchHold = true;
  r503LedApply(FINGERPRINT_LED_ON, 0, R503_LED_GREEN, 0);
}

void r503LedPassiveTick() {
  if (!fpLedMatchHold) return;
  if (fpEnrollActive || fpRemoteFingerBusy) return;
  if (millis() < fpPassiveCooldownUntilMs) return;
  r503LedPassiveMode();
}

struct FpEnrollGuard {
  FpEnrollGuard() { fpEnrollActive = true; }
  ~FpEnrollGuard() {
    fpEnrollActive = false;
    r503LedPassiveMode();
  }
};

struct FpRemoteFingerGuard {
  FpRemoteFingerGuard() {
    fpRemoteFingerBusy = true;
    r503LedPassiveMode();
  }
  ~FpRemoteFingerGuard() {
    fpRemoteFingerBusy = false;
    if (!fpLedMatchHold) {
      r503LedPassiveMode();
    }
  }
};

bool fpSensorDisponivel();
static bool fpSensorDisponivelComRetry(int tentativas, unsigned long esperaMs);
void fpProbeSensorBackground();
static bool isFingerSearchNoMatch(uint8_t p);
static uint8_t fpFingerSearchR503();
// outId/conf validos se retorno true. Se false, err e NO_FINGER | NO_MATCH | IMAGE2TZ | SEARCH | SENSOR
bool fpFingerWaitCaptureIdentify(unsigned long waitMs, int* outId, uint16_t* outConf, String* err);
void fpBackgroundIdentifyTick();
void fpProcessPassiveMatch(int id, uint16_t conf);
void fpFirebasePendingTick();
bool firebaseRegisterAssepsiaFromFinger(const String& fingerprintId, uint16_t confidence);
void setupNtpClock();

void logInfo(const String& texto) {
  Serial.println("LOG:" + texto);
}

void sendJson(int statusCode, const String& body) {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET,POST,OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  server.send(statusCode, "application/json", body);
}

void piscarLedEmbarcado(int ciclos, int tempoMs) {
  for (int i = 0; i < ciclos; i++) {
    digitalWrite(LED_PIN, HIGH);
    delay(tempoMs);
    digitalWrite(LED_PIN, LOW);
    delay(tempoMs);
  }
}

void onOptions() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET,POST,OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  server.send(204);
}

String getRequestBody() {
  if (server.hasArg("plain")) {
    return server.arg("plain");
  }
  return "";
}

bool hasValidWebToken() {
  if (!server.hasArg("token")) return false;
  return server.arg("token") == String(webControlToken);
}

String jsonGetString(const String& body, const String& key) {
  String token = "\"" + key + "\"";
  int keyPos = body.indexOf(token);
  if (keyPos < 0) return "";

  int colonPos = body.indexOf(':', keyPos + token.length());
  if (colonPos < 0) return "";

  int valueStart = colonPos + 1;
  while (valueStart < body.length() && (body[valueStart] == ' ' || body[valueStart] == '\t' || body[valueStart] == '\n' || body[valueStart] == '\r')) {
    valueStart++;
  }

  if (valueStart >= body.length()) return "";

  if (body[valueStart] == '"') {
    valueStart++;
    int valueEnd = body.indexOf('"', valueStart);
    if (valueEnd < 0) return "";
    return body.substring(valueStart, valueEnd);
  }

  int valueEnd = valueStart;
  while (valueEnd < body.length() && body[valueEnd] != ',' && body[valueEnd] != '}' && body[valueEnd] != '\n' && body[valueEnd] != '\r') {
    valueEnd++;
  }
  String raw = body.substring(valueStart, valueEnd);
  raw.trim();
  return raw;
}

String jsonEscape(const String& input) {
  String out = "";
  out.reserve(input.length() + 8);
  for (size_t i = 0; i < input.length(); i++) {
    char c = input[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

void setupNtpClock() {
  if (WiFi.status() != WL_CONNECTED) return;
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  struct tm timeinfo;
  for (int i = 0; i < 24; i++) {
    if (getLocalTime(&timeinfo, 1000)) {
      logInfo("NTP sincronizado (UTC)");
      return;
    }
    delay(250);
    yield();
  }
  logInfo("NTP nao sincronizou — recordedAt pode ficar impreciso");
}

String currentIso8601Utc() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 1000)) {
    return "1970-01-01T00:00:00.000Z";
  }
  char buf[32];
  strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &timeinfo);
  return String(buf) + ".000Z";
}

String firebaseEmployeeByFingerUrl(const String& fingerprintId) {
  return "https://" + String(firebaseDbHost) + "/argus/employeesByFinger/" + fingerprintId + ".json";
}

String firebaseFirestoreAsepsiaUrl() {
  return "https://firestore.googleapis.com/v1/projects/" + String(firebaseProjectId) +
         "/databases/(default)/documents/asepsiaEvents?key=" + String(firebaseApiKey);
}

bool firebaseFetchEmployeeByFinger(const String& fingerprintId, String* employeeJsonOut) {
  if (employeeJsonOut) *employeeJsonOut = "";
  if (WiFi.status() != WL_CONNECTED) return false;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, firebaseEmployeeByFingerUrl(fingerprintId))) {
    logInfo("RTDB employee lookup: falha ao abrir conexao.");
    return false;
  }

  int code = http.GET();
  String body = http.getString();
  http.end();

  if (code < 200 || code >= 300 || body.length() == 0 || body == "null") {
    logInfo("RTDB employee lookup: nao encontrado para " + fingerprintId + " HTTP " + String(code));
    return false;
  }

  String employeeId = jsonGetString(body, "employeeId");
  String fullName = jsonGetString(body, "fullName");
  if (employeeId.length() == 0 && fullName.length() == 0) {
    logInfo("RTDB employee lookup: JSON vazio para " + fingerprintId);
    return false;
  }

  if (employeeJsonOut) *employeeJsonOut = body;
  return true;
}

bool firebaseWriteAsepsiaEvent(const String& fingerprintId, const String& employeeId, const String& fullName,
                               const String& department, uint16_t confidence) {
  if (WiFi.status() != WL_CONNECTED) return false;

  String eventId = "ASP-" + String((unsigned long)millis(), HEX);
  String recordedAt = currentIso8601Utc();
  String payload =
      "{\"fields\":{"
      "\"id\":{\"stringValue\":\"" +
      jsonEscape(eventId) + "\"},"
                          "\"type\":{\"stringValue\":\"assepsia\"},"
                          "\"employeeId\":{\"stringValue\":\"" +
      jsonEscape(employeeId) + "\"},"
                             "\"fullName\":{\"stringValue\":\"" +
      jsonEscape(fullName) + "\"},"
                           "\"fingerprintId\":{\"stringValue\":\"" +
      jsonEscape(fingerprintId) + "\"},"
                                "\"department\":{\"stringValue\":\"" +
      jsonEscape(department) + "\"},"
                             "\"recordedAt\":{\"stringValue\":\"" +
      jsonEscape(recordedAt) + "\"},"
                             "\"source\":{\"stringValue\":\"esp-monitor\"},"
                             "\"confidence\":{\"integerValue\":\"" +
      String(confidence) + "\"}"
                         "}}";

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, firebaseFirestoreAsepsiaUrl())) {
    logInfo("Firestore assepsia: falha ao abrir conexao.");
    return false;
  }

  http.addHeader("Content-Type", "application/json");
  int code = http.POST(payload);
  if (code < 200 || code >= 300) {
    logInfo("Firestore assepsia falhou HTTP " + String(code) + " fp=" + fingerprintId);
    http.end();
    return false;
  }
  http.end();
  logInfo("Assepsia registrada no Firestore: " + fullName + " (" + fingerprintId + ")");
  return true;
}

bool firebaseRegisterAssepsiaFromFinger(const String& fingerprintId, uint16_t confidence) {
  String employeeJson;
  if (!firebaseFetchEmployeeByFinger(fingerprintId, &employeeJson)) {
    logInfo("Assepsia nao registrada — funcionario ausente no RTDB para " + fingerprintId +
            " (abra o site apos cadastro para sincronizar)");
    return false;
  }

  String employeeId = jsonGetString(employeeJson, "employeeId");
  String fullName = jsonGetString(employeeJson, "fullName");
  String department = jsonGetString(employeeJson, "department");
  return firebaseWriteAsepsiaEvent(fingerprintId, employeeId, fullName, department, confidence);
}

int parseFingerprintId(const String& raw) {
  String value = raw;
  value.trim();
  value.toLowerCase();

  if (value.startsWith("fingerid")) {
    value = value.substring(8);
  }

  if (value.length() == 0) return -1;

  for (unsigned int i = 0; i < value.length(); i++) {
    if (!isDigit(value[i])) {
      return -1;
    }
  }

  int id = value.toInt();
  if (id <= 0 || id > 200) {
    return -1;
  }
  return id;
}

bool waitForFingerImage(unsigned long timeoutMs, int* lastCode) {
  unsigned long inicio = millis();
  while (millis() - inicio < timeoutMs) {
    int p = finger.getImage();
    if (p == FINGERPRINT_OK) {
      if (lastCode) *lastCode = p;
      return true;
    }
    if (p != FINGERPRINT_NOFINGER) {
      if (lastCode) *lastCode = p;
      return false;
    }
    delay(70);
    yield();
  }
  if (lastCode) *lastCode = (int)FINGERPRINT_TIMEOUT;
  return false;
}

// Espera dedo para identificar (R307_FINGER): tolerante a glitches UART — nao desiste do timeout
// ante um unico PACKET_ERROR; so termina com TIMEOUT. Se nunca viu NO_FINGER, assume sensor/cabo.
bool waitForFingerImageTolerantIdentify(unsigned long timeoutMs, int* lastCode, bool* sawNoFingerOut) {
  bool sawNoFinger = false;
  unsigned long inicio = millis();
  while (millis() - inicio < timeoutMs) {
    int p = finger.getImage();
    if (p == FINGERPRINT_OK) {
      if (lastCode) *lastCode = p;
      if (sawNoFingerOut) *sawNoFingerOut = sawNoFinger;
      return true;
    }
    if (p == FINGERPRINT_NOFINGER) {
      sawNoFinger = true;
      delay(70);
      yield();
      continue;
    }
    if (lastCode) *lastCode = p;
    logInfo("R503 getImage (espera identificar): " + fingerCodeToText(p) + " — recuperando UART");
    fpSoftUartRecover();
    delay(90);
    yield();
  }
  if (lastCode) *lastCode = (int)FINGERPRINT_TIMEOUT;
  if (sawNoFingerOut) *sawNoFingerOut = sawNoFinger;
  return false;
}

bool waitFingerRemoved(unsigned long timeoutMs) {
  unsigned long inicio = millis();
  while (millis() - inicio < timeoutMs) {
    int p = finger.getImage();
    if (p == FINGERPRINT_NOFINGER) {
      return true;
    }
    delay(70);
    yield();
  }
  return false;
}

bool fpFingerWaitCaptureIdentify(unsigned long waitMs, int* outId, uint16_t* outConf, String* err) {
  *outId = -1;
  *outConf = 0;
  *err = "";
  if (!sensorEncontrado && !fpSensorDisponivel()) {
    *err = "SENSOR";
    logInfo("R503: sensor indisponivel antes da captura");
    return false;
  }
  logInfo("R503: aguardando dedo ate " + String(waitMs) + " ms (modo tolerante)");
  int imgCode = -999;
  bool sawNoFinger = false;
  if (!waitForFingerImageTolerantIdentify(waitMs, &imgCode, &sawNoFinger)) {
    if (imgCode != (int)FINGERPRINT_TIMEOUT) {
      *err = "SEARCH_" + fingerCodeToText(imgCode);
      logInfo("R503: fim espera com codigo inesperado " + fingerCodeToText(imgCode));
      return false;
    }
    if (sawNoFinger) {
      *err = "NO_FINGER";
      logInfo("R503: dedo nao conectado (timeout; sensor respondeu NO_FINGER)");
    } else {
      *err = "SENSOR";
      logInfo("R503: SENSOR_NOT_FOUND — timeout sem nenhuma leitura NO_FINGER (UART/cabo/power)");
    }
    return false;
  }
  uint8_t p = finger.image2Tz(1);
  if (p != FINGERPRINT_OK) {
    *err = "IMAGE2TZ";
    logInfo("R503: image2Tz falhou " + fingerCodeToText(p) + " (0x" + String(p, HEX) + ")");
    return false;
  }

  uint16_t templates = 0;
  if (finger.getTemplateCount() == FINGERPRINT_OK) {
    templates = finger.templateCount;
  }
  if (templates == 0) {
    *err = "NO_MATCH";
    logInfo("R503: dedo capturado mas banco do modulo vazio (0 templates)");
    return false;
  }

  delay(60);
  p = fpFingerSearchR503();
  if (p == FINGERPRINT_OK) {
    *outId = (int)finger.fingerID;
    *outConf = finger.confidence;
    logInfo("R503: digital reconhecida fingerid" + String(*outId) + " conf=" + String(*outConf));
    return true;
  }
  if (isFingerSearchNoMatch(p)) {
    *err = "NO_MATCH";
    logInfo("R503: dedo no sensor mas nao cadastrado (" + fingerCodeToText(p) + ")");
    return false;
  }
  *err = "SEARCH_" + fingerCodeToText(p);
  logInfo("R503: busca falhou " + fingerCodeToText(p) + " (0x" + String(p, HEX) + ")");
  return false;
}

String firebasePathPrefix() {
  return "/devices/" + String(firebaseDeviceId);
}

String firebaseCommandUrl() {
  return "https://" + String(firebaseDbHost) + firebasePathPrefix() + "/commands/latest.json";
}

String firebaseAckUrl() {
  return "https://" + String(firebaseDbHost) + firebasePathPrefix() + "/status/lastAck.json";
}

String firebaseLastFingerUrl() {
  return "https://" + String(firebaseDbHost) + firebasePathPrefix() + "/status/lastFinger.json";
}

String firebaseEnrollProgressUrl() {
  return "https://" + String(firebaseDbHost) + firebasePathPrefix() + "/status/enrollProgress.json";
}

static const unsigned long ENROLL_WAIT_FINGER_MS = 25000;
static const unsigned long ENROLL_WAIT_LIFT_MS = 15000;
static const int ENROLL_MAX_CAPTURE_TRIES = 12;

void firebaseWriteEnrollProgress(const String& step, const String& message, int attempt, int maxAttempts, int slot) {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, firebaseEnrollProgressUrl())) return;

  http.addHeader("Content-Type", "application/json");
  String payload =
      "{\"step\":\"" + jsonEscape(step) + "\",\"message\":\"" + jsonEscape(message) +
      "\",\"attempt\":" + String(attempt) + ",\"maxAttempts\":" + String(maxAttempts) +
      ",\"slot\":" + String(slot) + ",\"ts\":" + String((unsigned long)millis()) + "}";

  int code = http.PUT(payload);
  if (code < 200 || code >= 300) {
    logInfo("Firebase enrollProgress falhou HTTP " + String(code));
  }
  http.end();
}

static bool isEnrollImageQualityError(uint8_t p) {
  return p == FINGERPRINT_IMAGEMESS || p == FINGERPRINT_FEATUREFAIL || p == FINGERPRINT_IMAGEFAIL ||
         p == FINGERPRINT_INVALIDIMAGE;
}

bool captureEnrollTemplateSlot(int slot, int* outLastError) {
  if (outLastError) *outLastError = (int)FINGERPRINT_TIMEOUT;

  String placeMsg = slot == 1 ? "Coloque o dedo no sensor — 1a leitura" : "Coloque o MESMO dedo novamente — 2a leitura";
  firebaseWriteEnrollProgress("PLACE", placeMsg, 0, ENROLL_MAX_CAPTURE_TRIES, slot);
  logInfo("Enroll: aguardando leitura " + String(slot));

  for (int attempt = 1; attempt <= ENROLL_MAX_CAPTURE_TRIES; attempt++) {
    firebaseWriteEnrollProgress("PLACE", placeMsg, attempt, ENROLL_MAX_CAPTURE_TRIES, slot);

    int imgCode = -1;
    if (!waitForFingerImage(ENROLL_WAIT_FINGER_MS, &imgCode)) {
      if (outLastError) *outLastError = imgCode >= 0 ? imgCode : (int)FINGERPRINT_TIMEOUT;
      firebaseWriteEnrollProgress(
          "RETRY",
          "Ainda sem dedo valido — encoste o dedo com firmeza no centro do sensor",
          attempt,
          ENROLL_MAX_CAPTURE_TRIES,
          slot);
      logInfo("Enroll slot " + String(slot) + " tentativa " + String(attempt) + " sem dedo");
      continue;
    }

    uint8_t p = finger.image2Tz(slot);
    if (p == FINGERPRINT_OK) {
      firebaseWriteEnrollProgress(
          "CAPTURE_OK",
          "Leitura " + String(slot) + " capturada com sucesso!",
          attempt,
          ENROLL_MAX_CAPTURE_TRIES,
          slot);
      logInfo("Enroll slot " + String(slot) + " OK na tentativa " + String(attempt));
      return true;
    }

    if (outLastError) *outLastError = (int)p;
    if (isEnrollImageQualityError(p)) {
      firebaseWriteEnrollProgress(
          "RETRY",
          "Imagem fraca ou deslocada — retire, seque o dedo e encoste de novo no centro",
          attempt,
          ENROLL_MAX_CAPTURE_TRIES,
          slot);
      logInfo("Enroll slot " + String(slot) + " qualidade ruim: " + fingerCodeToText(p));
      delay(400);
      continue;
    }

    firebaseWriteEnrollProgress("ERROR", "Erro na captura: " + fingerCodeToText(p), attempt, ENROLL_MAX_CAPTURE_TRIES, slot);
    return false;
  }

  if (outLastError) *outLastError = (int)FINGERPRINT_TIMEOUT;
  firebaseWriteEnrollProgress("ERROR", "Tempo esgotado — nao foi possivel obter leitura valida", ENROLL_MAX_CAPTURE_TRIES,
                            ENROLL_MAX_CAPTURE_TRIES, slot);
  return false;
}

bool waitFingerRemovedWithProgress(unsigned long timeoutMs) {
  (void)timeoutMs;
  const int maxLiftTries = 8;
  logInfo("Enroll: aguardando retirada do dedo");

  for (int liftTry = 1; liftTry <= maxLiftTries; liftTry++) {
    firebaseWriteEnrollProgress("LIFT", "RETIRE O DEDO completamente do sensor", liftTry, maxLiftTries, 0);

    unsigned long inicio = millis();
    while (millis() - inicio < ENROLL_WAIT_LIFT_MS) {
      int p = finger.getImage();
      if (p == FINGERPRINT_NOFINGER) {
        firebaseWriteEnrollProgress("LIFT_OK", "Dedo retirado — prepare a proxima leitura", liftTry, maxLiftTries, 0);
        delay(350);
        return true;
      }
      delay(70);
      yield();
    }
    firebaseWriteEnrollProgress("RETRY", "Ainda detectando dedo — afaste completamente e aguarde", liftTry, maxLiftTries, 0);
  }
  return false;
}

void firebaseWriteLastFinger(const String& fingerprintId, uint16_t confidence, int fingerId) {
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  if (!http.begin(client, firebaseLastFingerUrl())) {
    logInfo("Firebase lastFinger: falha ao abrir conexao.");
    return;
  }

  http.addHeader("Content-Type", "application/json");
  String payload =
      "{\"fingerprintId\":\"" + fingerprintId + "\",\"fingerId\":" + String(fingerId) +
      ",\"confidence\":" + String(confidence) + ",\"ts\":" + String((unsigned long)millis()) +
      ",\"deviceIp\":\"" + WiFi.localIP().toString() + "\",\"source\":\"monitor\"}";

  int code = http.PUT(payload);
  if (code < 200 || code >= 300) {
    logInfo("Firebase lastFinger falhou. HTTP " + String(code));
  }
  http.end();
}

void fpProcessPassiveMatch(int id, uint16_t conf) {
  unsigned long now = millis();
  fpBgLastMatchId = id;
  fpBgLastMatchMs = now;
  fpPassiveCooldownUntilMs = now + FP_PASSIVE_COOLDOWN_MS;

  r503LedMatchSuccess();
  releFpPulsar3Segundos();

  String fid = "fingerid" + String(id);
  logInfo("R503: match " + fid + " conf=" + String(conf) + " — rele GPIO25; nova leitura em 3s");
  fpScheduleFirebaseAfterMatch(fid, id, conf);
}

void fpBackgroundIdentifyTick() {
  if (!fpLeituraAtivaPermitida()) return;

  unsigned long now = millis();
  if (now - fpActivePollLastMs < FP_ACTIVE_POLL_INTERVAL_MS) return;
  fpActivePollLastMs = now;

  if (!sensorEncontrado && !fpSensorDisponivel()) return;

  int p = finger.getImage();
  if (p == FINGERPRINT_NOFINGER) return;
  if (p != FINGERPRINT_OK) {
    if (p == FINGERPRINT_PACKETRECIEVEERR || p == FINGERPRINT_PACKETRESPONSEFAIL) {
      logInfo("R503: UART " + fingerCodeToText(p) + " — recuperando");
      fpSoftUartRecover();
    }
    return;
  }

  logInfo("R503: dedo detectado");
  delay(FP_WAKE_SETTLE_MS);

  p = finger.image2Tz(1);
  if (p != FINGERPRINT_OK) {
    logInfo("R503: image2Tz falhou " + fingerCodeToText(p));
    return;
  }

  if (fpTemplatesCached() == 0) {
    logInfo("R503: banco do modulo vazio");
    return;
  }

  uint8_t searchCode = fpFingerSearchR503Fast();
  if (searchCode != FINGERPRINT_OK) {
    if (isFingerSearchNoMatch(searchCode)) {
      logInfo("R503: dedo detectado mas nao cadastrado");
    } else {
      logInfo("R503: busca falhou " + fingerCodeToText(searchCode));
    }
    return;
  }

  fpProcessPassiveMatch((int)finger.fingerID, finger.confidence);
}

void firebaseWriteAck(const String& command, const String& commandId, bool ok, const String& message, const String& extraJsonFields = "") {
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  if (!http.begin(client, firebaseAckUrl())) {
    logInfo("Firebase ACK: falha ao abrir conexao.");
    return;
  }

  http.addHeader("Content-Type", "application/json");
  String payload =
      "{\"command\":\"" + command + "\",\"commandId\":\"" + commandId + "\",\"ok\":" + (ok ? "true" : "false") +
      ",\"message\":\"" + message + "\",\"deviceIp\":\"" + WiFi.localIP().toString() + "\",\"ts\":" + String((unsigned long)millis());
  if (extraJsonFields.length() > 0) {
    payload += "," + extraJsonFields;
  }
  payload += "}";

  int code = http.PUT(payload);
  if (code < 200 || code >= 300) {
    logInfo("Firebase ACK falhou. HTTP " + String(code));
  }
  http.end();
}

void processFirebaseCommand(const String& body) {
  String command = jsonGetString(body, "command");
  if (command.length() == 0) {
    command = jsonGetString(body, "cmd");
  }

  String commandId = jsonGetString(body, "id");
  if (commandId.length() == 0) {
    commandId = jsonGetString(body, "ts");
  }
  if (commandId.length() == 0) {
    commandId = command + "-" + String((unsigned long)millis());
  }

  command.trim();
  command.toUpperCase();

  if (command.length() == 0) return;
  if (commandId == lastProcessedCommandId) return;

  String incomingToken = jsonGetString(body, "token");
  if (incomingToken != String(firebaseToken)) {
    logInfo("Firebase: token invalido (comando ignorado).");
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command.length() > 0 ? command : "UNKNOWN", commandId, false, "TOKEN_INVALID");
    return;
  }

  logInfo("Firebase comando recebido: " + command + " (" + commandId + ")");

  if (command == "LED") {
    piscarLedEmbarcado(5, 120);
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, true, "LED_EXECUTADO");
    return;
  }

  if (command == "RELAY_3S" || command == "RELE_3S") {
    relePulsar3Segundos();
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, true, "RELAY_3S_OK");
    return;
  }

  if (command == "RELAY_ON" || command == "LIGAR_RELE" || command == "RELE_ON") {
    relayPulseStartMs = 0;
    releSetEnergizado(true);
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, true, "RELAY_ON_OK");
    return;
  }

  if (command == "LED_THEN_RELAY_3S") {
    piscarLedEmbarcado(5, 120);
    relePulsar3Segundos();
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, true, "LED_THEN_RELAY_OK");
    return;
  }

  if (command == "RELAY_OFF" || command == "DESLIGAR_RELE" || command == "RELE_OFF") {
    releForcarDesligar();
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, true, "RELAY_OFF_OK");
    return;
  }

  if (command == "R503_STATUS" || command == "R503_DIAG" || command == "R307_STATUS" || command == "R307_DIAG") {
    bool handshake = fpSensorDisponivel();
    uint16_t templates = 0;
    if (handshake && finger.getTemplateCount() == FINGERPRINT_OK) {
      templates = finger.templateCount;
    }
    String extra =
        "\"sensor\":\"R503\",\"r307Handshake\":" + String(handshake ? "true" : "false") +
        ",\"r503Handshake\":" + String(handshake ? "true" : "false") +
        ",\"r503Rx\":" + String(FP_RX_PIN) + ",\"r503Tx\":" + String(FP_TX_PIN) +
        ",\"r307Rx\":" + String(FP_RX_PIN) + ",\"r307Tx\":" + String(FP_TX_PIN) +
        ",\"r503Baud\":" + String(FP_BAUD) + ",\"r307Baud\":" + String(FP_BAUD) +
        ",\"r503Templates\":" + String(templates) + ",\"r307Templates\":" + String(templates);
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, handshake, handshake ? "R503_OK" : "R503_NO_HANDSHAKE", extra);
    return;
  }

  if (command == "R503_FINGER" || command == "R307_FINGER") {
    FpRemoteFingerGuard fingerGuard;
    int matchedId = -1;
    uint16_t conf = 0;
    String err;
    if (!fpFingerWaitCaptureIdentify(FP_FINGER_CMD_WAIT_MS, &matchedId, &conf, &err)) {
      lastProcessedCommandId = commandId;
      if (err == "SENSOR") {
        String extra = "\"sensor\":\"R503\",\"r503Handshake\":false,\"r307Handshake\":false,\"r503Rx\":" + String(FP_RX_PIN) +
                       ",\"r503Tx\":" + String(FP_TX_PIN) + ",\"r307Rx\":" + String(FP_RX_PIN) +
                       ",\"r307Tx\":" + String(FP_TX_PIN) +
                       ",\"hint\":\"Sem leituras validas do sensor no tempo — verifique cabo RX/TX, GND comum e alimentacao 3V3\"";
        firebaseWriteAck(command, commandId, false, "SENSOR_NOT_FOUND", extra);
        return;
      }
      if (err == "NO_FINGER") {
        firebaseWriteAck(command, commandId, false, "DEDO_NAO_CONECTADO",
                         "\"sensor\":\"R503\",\"r503Finger\":\"NONE\",\"r307Finger\":\"NONE\",\"hint\":\"Dedo nao conectado ao sensor\"");
        return;
      }
      if (err == "NO_MATCH") {
        firebaseWriteAck(command, commandId, false, "DEDO_NAO_CADASTRADO",
                         "\"sensor\":\"R503\",\"r503Finger\":\"DETECTED\",\"r307Finger\":\"DETECTED\",\"hint\":\"Dedo detectado mas nao cadastrado no modulo\"");
        return;
      }
      if (err == "IMAGE2TZ") {
        firebaseWriteAck(command, commandId, false, "IMAGE2TZ_FAILED", "\"sensor\":\"R503\",\"r503Finger\":\"ERROR\",\"r307Finger\":\"ERROR\"");
        return;
      }
      String extra = "\"sensor\":\"R503\",\"r503Finger\":\"ERROR\",\"r307Finger\":\"ERROR\",\"detail\":\"" + err + "\"";
      firebaseWriteAck(command, commandId, false, "R503_FINGER_ERROR", extra);
      return;
    }
    String fid = "fingerid" + String(matchedId);
    String extra =
        "\"sensor\":\"R503\",\"r503Finger\":\"MATCH\",\"r307Finger\":\"MATCH\",\"fingerprintId\":\"" + fid +
        "\",\"fingerId\":" + String(matchedId) + ",\"confidence\":" + String(conf) + ",\"hint\":\"Digital reconhecida\"";
    r503LedMatchSuccess();
    fpPassiveCooldownUntilMs = millis() + FP_PASSIVE_COOLDOWN_MS;
    lastProcessedCommandId = commandId;
    firebaseWriteAck(command, commandId, true, "FINGER_MATCH", extra);
    return;
  }

  if (command == "R503_ENROLL" || command == "R307_ENROLL") {
    String requestedFp = jsonGetString(body, "fingerprintId");
    if (requestedFp.length() == 0) {
      requestedFp = jsonGetString(body, "id");
    }
    int enrollId = parseFingerprintId(requestedFp);
    if (enrollId < 1) {
      lastProcessedCommandId = commandId;
      firebaseWriteAck(command, commandId, false, "INVALID_FINGERPRINT_ID");
      return;
    }
    if (!fpSensorDisponivelComRetry(12, 100)) {
      String extra = "\"sensor\":\"R503\",\"r503Handshake\":false,\"r307Handshake\":false,\"r503Rx\":" + String(FP_RX_PIN) +
                     ",\"r503Tx\":" + String(FP_TX_PIN) + ",\"r307Rx\":" + String(FP_RX_PIN) +
                     ",\"r307Tx\":" + String(FP_TX_PIN);
      lastProcessedCommandId = commandId;
      firebaseWriteAck(command, commandId, false, "SENSOR_NOT_FOUND", extra);
      return;
    }
    uint8_t result = enrollFingerprintAtId(enrollId);
    lastProcessedCommandId = commandId;
    if (result == FINGERPRINT_OK) {
      String extra = "\"sensor\":\"R503\",\"r503Enroll\":\"OK\",\"r307Enroll\":\"OK\",\"fingerprintId\":\"fingerid" + String(enrollId) + "\"";
      firebaseWriteAck(command, commandId, true, "ENROLL_OK", extra);
      return;
    }
    String extra =
        "\"sensor\":\"R503\",\"r503Enroll\":\"ERROR\",\"r307Enroll\":\"ERROR\",\"fingerprintId\":\"fingerid" + String(enrollId) +
        "\",\"detail\":\"" + fingerCodeToText(result) + "\"";
    firebaseWriteAck(command, commandId, false, "ENROLL_FAILED", extra);
    return;
  }

  if (command == "R503_CLEAR_ALL" || command == "R307_CLEAR_ALL" || command == "FINGERPRINT_CLEAR_ALL") {
    if (!fpSensorDisponivelComRetry(8, 100)) {
      String extra = "\"sensor\":\"R503\",\"r503Handshake\":false,\"r307Handshake\":false";
      lastProcessedCommandId = commandId;
      firebaseWriteAck(command, commandId, false, "SENSOR_NOT_FOUND", extra);
      return;
    }
    uint8_t result = finger.emptyDatabase();
    lastProcessedCommandId = commandId;
    if (result == FINGERPRINT_OK) {
      String extra = "\"sensor\":\"R503\",\"r503Clear\":\"OK\",\"r307Clear\":\"OK\",\"templates\":0";
      firebaseWriteAck(command, commandId, true, "CLEAR_ALL_OK", extra);
      logInfo("R503: banco de digitais apagado via Firebase");
      return;
    }
    String extra = "\"sensor\":\"R503\",\"detail\":\"" + fingerCodeToText(result) + "\"";
    firebaseWriteAck(command, commandId, false, "CLEAR_ALL_FAILED", extra);
    return;
  }

  lastProcessedCommandId = commandId;
  firebaseWriteAck(command, commandId, false, "COMANDO_NAO_SUPORTADO");
}

void pollFirebaseCommands() {
  if (!FIREBASE_REMOTE_ENABLED) return;
  if (WiFi.status() != WL_CONNECTED) return;

  unsigned long agora = millis();
  if (agora - lastFirebasePollMs < FIREBASE_POLL_MS) return;
  lastFirebasePollMs = agora;

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  if (!http.begin(client, firebaseCommandUrl())) {
    logInfo("Firebase poll: falha ao iniciar HTTP.");
    return;
  }

  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    if (body.length() > 0 && body != "null") {
      processFirebaseCommand(body);
    }
  } else if (code != 404) {
    logInfo("Firebase poll HTTP " + String(code));
  }

  http.end();
}

String fingerCodeToText(int code) {
  switch (code) {
    case FINGERPRINT_OK: return "OK";
    case FINGERPRINT_PACKETRECIEVEERR: return "PACKET_ERROR";
    case FINGERPRINT_NOFINGER: return "NO_FINGER";
    case FINGERPRINT_IMAGEFAIL: return "IMAGE_FAIL";
    case FINGERPRINT_IMAGEMESS: return "IMAGE_MESSY";
    case FINGERPRINT_FEATUREFAIL: return "FEATURE_FAIL";
    case FINGERPRINT_NOMATCH: return "NO_MATCH";
    case FINGERPRINT_NOTFOUND: return "NO_MATCH";
    case FINGERPRINT_ENROLLMISMATCH: return "ENROLL_MISMATCH";
    case FINGERPRINT_BADLOCATION: return "BAD_LOCATION";
    case FINGERPRINT_DBRANGEFAIL: return "DB_RANGE_FAIL";
    case FINGERPRINT_UPLOADFEATUREFAIL: return "UPLOAD_FEATURE_FAIL";
    case FINGERPRINT_PACKETRESPONSEFAIL: return "PACKET_RESPONSE_FAIL";
    case FINGERPRINT_UPLOADFAIL: return "UPLOAD_FAIL";
    case FINGERPRINT_DELETEFAIL: return "DELETE_FAIL";
    case FINGERPRINT_DBCLEARFAIL: return "DB_CLEAR_FAIL";
    case FINGERPRINT_PASSFAIL: return "PASS_FAIL";
    case FINGERPRINT_INVALIDIMAGE: return "INVALID_IMAGE";
    case FINGERPRINT_FLASHERR: return "FLASH_ERROR";
    case FINGERPRINT_INVALIDREG: return "INVALID_REG";
    case FINGERPRINT_ADDRCODE: return "ADDR_ERR";
    case 0x23: return "ENROLL_FAIL";
    case 0x1f: return "LIBRARY_FULL";
    case 0x22: return "TEMPLATE_EMPTY";
    case 0x26: return "ENROLL_TIMEOUT";
    case 0x27: return "FINGERPRINT_EXISTS";
    case FINGERPRINT_TIMEOUT: return "TIMEOUT";
    default: {
      char buf[16];
      snprintf(buf, sizeof(buf), "0x%02X", (unsigned)(code & 0xFF));
      return String("CODE_") + buf;
    }
  }
}

static bool isFingerSearchNoMatch(uint8_t p) {
  return p == FINGERPRINT_NOTFOUND || p == FINGERPRINT_NOMATCH || p == FINGERPRINT_DBRANGEFAIL;
}

static bool isFingerSearchCommError(uint8_t p) {
  return p == FINGERPRINT_PACKETRECIEVEERR || p == FINGERPRINT_PACKETRESPONSEFAIL ||
         p == FINGERPRINT_TIMEOUT || p >= 0x20;
}

static uint8_t fpFingerSearchR503Fast() {
  uint8_t p = finger.fingerSearch(1);
  if (p == FINGERPRINT_OK || isFingerSearchNoMatch(p) || !isFingerSearchCommError(p)) {
    return p;
  }
  fpSoftUartRecover();
  delay(40);
  return finger.fingerSearch(1);
}

static uint16_t fpTemplatesCached() {
  unsigned long now = millis();
  if (fpCachedTemplates > 0 && (now - fpCachedTemplatesMs) < 60000) {
    return fpCachedTemplates;
  }
  if (finger.getTemplateCount() == FINGERPRINT_OK) {
    fpCachedTemplates = finger.templateCount;
    fpCachedTemplatesMs = now;
  }
  return fpCachedTemplates;
}

void fpScheduleFirebaseAfterMatch(const String& fid, int id, uint16_t conf) {
  fpFbFid = fid;
  fpFbId = id;
  fpFbConf = conf;
  fpFbEmployeeJson = "";
  fpFbStep = FP_FB_LAST_FINGER;
}

void fpFirebasePendingTick() {
  if (fpFbStep == FP_FB_NONE) return;

  switch (fpFbStep) {
    case FP_FB_LAST_FINGER:
      firebaseWriteLastFinger(fpFbFid, fpFbConf, fpFbId);
      fpFbStep = FP_FB_LOOKUP;
      break;
    case FP_FB_LOOKUP:
      if (firebaseFetchEmployeeByFinger(fpFbFid, &fpFbEmployeeJson)) {
        fpFbStep = FP_FB_ASEPSIA;
      } else {
        logInfo("Assepsia nao registrada — funcionario ausente no RTDB para " + fpFbFid);
        fpFbStep = FP_FB_NONE;
      }
      break;
    case FP_FB_ASEPSIA: {
      String employeeId = jsonGetString(fpFbEmployeeJson, "employeeId");
      String fullName = jsonGetString(fpFbEmployeeJson, "fullName");
      String department = jsonGetString(fpFbEmployeeJson, "department");
      firebaseWriteAsepsiaEvent(fpFbFid, employeeId, fullName, department, fpFbConf);
      fpFbStep = FP_FB_NONE;
      break;
    }
    default:
      fpFbStep = FP_FB_NONE;
      break;
  }
}

static uint8_t fpFingerSearchR503() {
  // R503 suporta Search (0x04); HiSpeedSearch (0x1B / fingerFastSearch) devolve lixo (ex. 0xFC).
  for (int attempt = 0; attempt < 3; attempt++) {
    if (attempt > 0) {
      fpSoftUartRecover();
      delay(100);
    }
    uint8_t p = finger.fingerSearch(1);
    if (p == FINGERPRINT_OK || isFingerSearchNoMatch(p)) {
      return p;
    }
    if (!isFingerSearchCommError(p)) {
      return p;
    }
    logInfo("R503 fingerSearch: " + fingerCodeToText(p) + " tentativa " + String(attempt + 1));
  }
  return finger.fingerSearch(1);
}

static const uint8_t R503_CMD_AUTOENROLL = 0x31;
static const int R503_ENROLL_READINGS = 6;
static const unsigned long R503_AUTOENROLL_DEADLINE_MS = 360000UL;
static const uint16_t R503_AUTOENROLL_PKT_TIMEOUT_MS = 15000;

static int r503AutoEnrollStepToReading(uint8_t step) {
  if (step >= 0x01 && step <= 0x12) {
    return (int)((step + 1) / 2);
  }
  return 0;
}

static bool r503AutoEnrollStepIsCollect(uint8_t step) {
  return step >= 0x01 && step <= 0x11 && (step & 0x01) != 0;
}

static bool r503AutoEnrollStepIsFeature(uint8_t step) {
  return step >= 0x02 && step <= 0x12 && (step & 0x01) == 0;
}

static void r503PublishAutoEnrollStep(uint8_t confirm, uint8_t step) {
  const int reading = r503AutoEnrollStepToReading(step);

  if (r503AutoEnrollStepIsCollect(step)) {
    firebaseWriteEnrollProgress(
        "PLACE",
        "Coloque o MESMO dedo no centro do sensor — leitura " + String(reading) + "/" + String(R503_ENROLL_READINGS),
        0,
        R503_ENROLL_READINGS,
        reading);
    return;
  }

  if (r503AutoEnrollStepIsFeature(step)) {
    if (confirm == FINGERPRINT_OK) {
      firebaseWriteEnrollProgress(
          "CAPTURE_OK",
          "Leitura " + String(reading) + "/" + String(R503_ENROLL_READINGS) + " capturada — retire o dedo",
          0,
          R503_ENROLL_READINGS,
          reading);
      if (reading < R503_ENROLL_READINGS) {
        firebaseWriteEnrollProgress(
            "LIFT",
            "RETIRE O DEDO completamente — prepare a leitura " + String(reading + 1) + "/" + String(R503_ENROLL_READINGS),
            0,
            R503_ENROLL_READINGS,
            0);
      }
    }
    return;
  }

  if (step == 0x0D) {
    firebaseWriteEnrollProgress("MERGE", "Verificando se a digital ja existe…", 0, 0, 0);
    return;
  }
  if (step == 0x0E) {
    firebaseWriteEnrollProgress("MERGE", "Combinando as 6 leituras em um template…", 0, 0, 0);
    return;
  }
  if (step == 0x0F) {
    firebaseWriteEnrollProgress("SAVE", "Gravando template no modulo R503…", 0, 0, 0);
  }
}

static uint8_t r503AutoEnrollAtId(int id) {
  while (fingerSerial.available()) {
    fingerSerial.read();
  }

  uint8_t payload[6] = {
      R503_CMD_AUTOENROLL,
      (uint8_t)(id & 0xFF),
      1,  // permitir sobrescrever ID
      0,  // nao permitir digital duplicada
      1,  // retornar status em cada etapa
      1   // exigir retirar o dedo entre leituras
  };
  Adafruit_Fingerprint_Packet cmdPkt(FINGERPRINT_COMMANDPACKET, sizeof(payload), payload);
  finger.writeStructuredPacket(cmdPkt);

  uint8_t emptyData[8] = {0};
  const unsigned long deadline = millis() + R503_AUTOENROLL_DEADLINE_MS;

  while (millis() < deadline) {
    releAtualizar();
    yield();

    Adafruit_Fingerprint_Packet resp(FINGERPRINT_COMMANDPACKET, 0, emptyData);
    uint8_t recv = finger.getStructuredPacket(&resp, R503_AUTOENROLL_PKT_TIMEOUT_MS);
    if (recv == FINGERPRINT_TIMEOUT) {
      continue;
    }
    if (recv != FINGERPRINT_OK) {
      return recv;
    }
    if (resp.type != FINGERPRINT_ACKPACKET || resp.length < 3) {
      continue;
    }

    const uint8_t confirm = resp.data[0];
    const uint8_t step = resp.data[1];
    logInfo("R503 AutoEnroll step=0x" + String(step, HEX) + " code=0x" + String(confirm, HEX));

    r503PublishAutoEnrollStep(confirm, step);

    if (step == 0x0F) {
      return confirm;
    }
    if (confirm != FINGERPRINT_OK) {
      return confirm;
    }
  }

  return FINGERPRINT_TIMEOUT;
}

uint8_t enrollFingerprintAtId(int id) {
  FpEnrollGuard enrollGuard;

  firebaseWriteEnrollProgress(
      "START",
      "Iniciando cadastro — o R503 fara 6 leituras do mesmo dedo para formar o template",
      0,
      R503_ENROLL_READINGS,
      0);
  logInfo("Enroll AutoEnroll (6 leituras) ID " + String(id));

  uint8_t p = r503AutoEnrollAtId(id);
  if (p == FINGERPRINT_OK) {
    fpCachedTemplates = 0;
    fpCachedTemplatesMs = 0;
    firebaseWriteEnrollProgress("DONE", "Digital cadastrada com sucesso (6 leituras)!", 0, R503_ENROLL_READINGS, 0);
  } else {
    firebaseWriteEnrollProgress("ERROR", "Falha no cadastro: " + fingerCodeToText(p), 0, 0, 0);
  }
  return p;
}

void onStatus() {
  bool sensorOk = fpSensorDisponivel();
  uint16_t templates = 0;
  if (sensorOk && finger.getTemplateCount() == FINGERPRINT_OK) {
    templates = finger.templateCount;
  }
  String body =
      "{\"ok\":true,\"device\":\"esp32\",\"ip\":\"" + WiFi.localIP().toString() + "\",\"sensor\":\"" +
      (sensorOk ? "FOUND" : "NOT_FOUND") + "\",\"sensorModel\":\"R503\",\"templates\":" + String(templates) +
      ",\"r503Uart\":{\"rxPin\":" + String(FP_RX_PIN) + ",\"txPin\":" + String(FP_TX_PIN) +
      ",\"wakePin\":" + String(FP_WAKE_PIN) + ",\"passiveMode\":\"active_poll\"" +
      ",\"baud\":" + String(FP_BAUD) + ",\"handshakeOk\":" + String(sensorOk ? "true" : "false") + "}" +
      ",\"r307Uart\":{\"rxPin\":" + String(FP_RX_PIN) + ",\"txPin\":" + String(FP_TX_PIN) +
      ",\"baud\":" + String(FP_BAUD) + ",\"handshakeOk\":" + String(sensorOk ? "true" : "false") + "}" +
      ",\"relay\":{\"pin\":" + String(RELAY_PIN) + ",\"active\":" + String(relayPulseStartMs != 0 ? "true" : "false") +
      ",\"fpPin\":" + String(RELAY_FP_PIN) + ",\"fpActive\":" + String(relayFpPulseStartMs != 0 ? "true" : "false") + "}}";
  sendJson(200, body);
}

void onPing() {
  sendJson(200, "{\"ok\":true,\"response\":\"PONG\"}");
}

void onLed() {
  const int ciclos = 5;
  const int tempoMs = 120;
  logInfo("Comando WiFi recebido: LED");
  piscarLedEmbarcado(ciclos, tempoMs);
  sendJson(200, "{\"ok\":true,\"command\":\"LED\",\"response\":\"OK\",\"blinks\":5}");
}

void onLedThenRelay3s() {
  logInfo("Comando WiFi: LED depois rele 3s");
  piscarLedEmbarcado(5, 120);
  relePulsar3Segundos();
  sendJson(200, "{\"ok\":true,\"command\":\"LED_THEN_RELAY_3S\",\"response\":\"OK\"}");
}

void onRelayOn() {
  logInfo("Comando WiFi: ligar rele");
  relayPulseStartMs = 0;
  releSetEnergizado(true);
  sendJson(200, "{\"ok\":true,\"command\":\"RELAY_ON\",\"response\":\"OK\"}");
}

void onRelayOff() {
  logInfo("Comando WiFi: desligar rele");
  releForcarDesligar();
  sendJson(200, "{\"ok\":true,\"command\":\"RELAY_OFF\",\"response\":\"OK\"}");
}

void onHome() {
  if (!hasValidWebToken()) {
    sendJson(401, "{\"ok\":false,\"error\":\"TOKEN_INVALID\"}");
    return;
  }

  String token = server.arg("token");
  String html =
      "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<title>Controle do Rele</title>"
      "<style>body{font-family:Arial,sans-serif;background:#0f172a;color:#e2e8f0;margin:0;padding:24px}"
      ".card{max-width:420px;margin:0 auto;background:#1e293b;padding:20px;border-radius:12px}"
      "button{width:100%;padding:14px;margin:8px 0;border:0;border-radius:10px;font-size:16px;cursor:pointer}"
      ".on{background:#22c55e;color:#052e16}.off{background:#ef4444;color:#fff}"
      "#status{margin-top:12px;font-size:14px;color:#cbd5e1}</style></head><body>"
      "<div class='card'><h2>Controle do Rele</h2>"
      "<button class='on' onclick=\"sendCmd('/cmd/relay-on')\">Ligar rele</button>"
      "<button class='off' onclick=\"sendCmd('/cmd/relay-off')\">Desligar rele</button>"
      "<div id='status'>Pronto.</div></div>"
      "<script>const token='" + token + "';"
      "async function sendCmd(path){"
      "const r=await fetch(path+'?token='+encodeURIComponent(token));"
      "const t=await r.text();"
      "document.getElementById('status').textContent='HTTP '+r.status+' -> '+t;"
      "}</script></body></html>";
  server.send(200, "text/html; charset=utf-8", html);
}

void onRelayOnWeb() {
  if (!hasValidWebToken()) {
    sendJson(401, "{\"ok\":false,\"error\":\"TOKEN_INVALID\"}");
    return;
  }
  onRelayOn();
}

void onRelayOffWeb() {
  if (!hasValidWebToken()) {
    sendJson(401, "{\"ok\":false,\"error\":\"TOKEN_INVALID\"}");
    return;
  }
  onRelayOff();
}

bool fpSensorDisponivel() {
  finger.begin(FP_BAUD);
  bool ok = finger.verifyPassword();
  if (ok) {
    sensorEncontrado = true;
  }
  return ok;
}

void fpProbeSensorBackground() {
  if (sensorEncontrado) return;
  unsigned long agora = millis();
  if (agora - lastSensorProbeMs < SENSOR_PROBE_MS) return;
  lastSensorProbeMs = agora;
  if (fpSensorDisponivel()) {
    logInfo("R503 sensor encontrado (probing em background).");
    r503LedPassiveMode();
  }
}

static void fpSoftUartRecover() {
  fingerSerial.flush();
  delay(50);
  finger.begin(FP_BAUD);
  delay(30);
}

static bool fpSensorDisponivelComRetry(int tentativas, unsigned long esperaMs) {
  for (int i = 0; i < tentativas; i++) {
    if (fpSensorDisponivel()) return true;
    if ((i % 4) == 3) {
      fpSoftUartRecover();
    }
    if (i < tentativas - 1) delay(esperaMs);
  }
  return false;
}

String buildFpStatusJson() {
  bool ok = fpSensorDisponivel();
  String body = "{\"ok\":";
  body += ok ? "true" : "false";
  body += ",\"sensor\":\"R503\",\"status\":\"";
  body += ok ? "FOUND" : "NOT_FOUND";
  body += "\",\"rxPin\":" + String(FP_RX_PIN) + ",\"txPin\":" + String(FP_TX_PIN) +
          ",\"wakePin\":" + String(FP_WAKE_PIN) + ",\"passiveMode\":\"active_poll\",\"baud\":" + String(FP_BAUD);
  if (ok) {
    uint16_t templates = 0;
    if (finger.getTemplateCount() == FINGERPRINT_OK) {
      templates = finger.templateCount;
    }
    body += ",\"templates\":" + String(templates);
  } else {
    body += ",\"hint\":\"Handshake falhou. Troque RX e TX, confira GND comum, baud 57600, alimentacao 3V3.\"";
  }
  body += "}";
  return body;
}

void onR503Status() {
  sendJson(200, buildFpStatusJson());
}

void onR307Status() {
  onR503Status();
}

void onR503Finger() {
  FpRemoteFingerGuard fingerGuard;
  int matchedId = -1;
  uint16_t conf = 0;
  String err;
  if (!fpFingerWaitCaptureIdentify(FP_FINGER_CMD_WAIT_MS, &matchedId, &conf, &err)) {
    if (err == "SENSOR") {
      sendJson(200, "{\"ok\":false,\"sensor\":\"R503\",\"status\":\"NOT_FOUND\",\"rxPin\":" + String(FP_RX_PIN) +
                       ",\"txPin\":" + String(FP_TX_PIN) +
                       ",\"baud\":" + String(FP_BAUD) + ",\"hint\":\"Sem leituras validas no tempo — verifique UART/cabo/alimentacao\"}");
      return;
    }
    if (err == "NO_FINGER") {
      sendJson(200, "{\"ok\":false,\"sensor\":\"R503\",\"finger\":\"NONE\",\"message\":\"Dedo nao conectado ao sensor\"}");
      return;
    }
    if (err == "NO_MATCH") {
      sendJson(200, "{\"ok\":false,\"sensor\":\"R503\",\"finger\":\"DETECTED\",\"registered\":false,\"message\":\"Dedo nao cadastrado\"}");
      return;
    }
    if (err == "IMAGE2TZ") {
      sendJson(409, "{\"ok\":false,\"sensor\":\"R503\",\"finger\":\"ERROR\",\"message\":\"Falha ao processar imagem\"}");
      return;
    }
    sendJson(409, "{\"ok\":false,\"sensor\":\"R503\",\"finger\":\"ERROR\",\"message\":\"" + err + "\"}");
    return;
  }

  String fid = "fingerid" + String(matchedId);
  sendJson(200, "{\"ok\":true,\"sensor\":\"R503\",\"finger\":\"MATCH\",\"registered\":true,\"fingerprintId\":\"" + fid +
                   "\",\"fingerId\":" + String(matchedId) + ",\"confidence\":" + String(conf) +
                   ",\"message\":\"Digital reconhecida\"}");
}

void onR307Finger() {
  onR503Finger();
}

void onFingerprintEnroll() {
  if (!fpSensorDisponivel()) {
    sendJson(503, "{\"ok\":false,\"error\":\"SENSOR_NOT_FOUND\"}");
    return;
  }

  String body = getRequestBody();
  String fingerprintId = jsonGetString(body, "fingerprintId");
  if (fingerprintId.length() == 0) {
    fingerprintId = jsonGetString(body, "id");
  }

  int id = parseFingerprintId(fingerprintId);
  if (id < 1) {
    sendJson(400, "{\"ok\":false,\"error\":\"INVALID_FINGERPRINT_ID\"}");
    return;
  }

  uint8_t result = enrollFingerprintAtId(id);
  if (result == FINGERPRINT_OK) {
    sendJson(200, "{\"ok\":true,\"message\":\"Digital cadastrada com sucesso\",\"fingerprintId\":\"fingerid" + String(id) + "\"}");
    return;
  }

  String errorBody = "{\"ok\":false,\"error\":\"ENROLL_FAILED\",\"code\":\"" + fingerCodeToText(result) + "\",\"fingerprintId\":\"fingerid" + String(id) + "\"}";
  sendJson(409, errorBody);
}

void onFingerprintClearAll() {
  if (!fpSensorDisponivel()) {
    sendJson(503, "{\"ok\":false,\"error\":\"SENSOR_NOT_FOUND\"}");
    return;
  }

  uint8_t p = finger.emptyDatabase();
  if (p == FINGERPRINT_OK) {
    sendJson(200, "{\"ok\":true,\"message\":\"Banco de digitais apagado\"}");
    return;
  }
  sendJson(409, "{\"ok\":false,\"error\":\"CLEAR_ALL_FAILED\",\"code\":\"" + fingerCodeToText(p) + "\"}");
}

void onFingerprintDelete() {
  if (!fpSensorDisponivel()) {
    sendJson(503, "{\"ok\":false,\"error\":\"SENSOR_NOT_FOUND\"}");
    return;
  }

  String body = getRequestBody();
  String fingerprintId = jsonGetString(body, "fingerprintId");
  if (fingerprintId.length() == 0) {
    fingerprintId = jsonGetString(body, "id");
  }

  int id = parseFingerprintId(fingerprintId);
  if (id < 1) {
    sendJson(400, "{\"ok\":false,\"error\":\"INVALID_FINGERPRINT_ID\"}");
    return;
  }

  uint8_t p = finger.deleteModel(id);
  if (p == FINGERPRINT_OK) {
    sendJson(200, "{\"ok\":true,\"message\":\"Digital removida\",\"fingerprintId\":\"fingerid" + String(id) + "\"}");
    return;
  }
  sendJson(409, "{\"ok\":false,\"error\":\"DELETE_FAILED\",\"code\":\"" + fingerCodeToText(p) + "\",\"fingerprintId\":\"fingerid" + String(id) + "\"}");
}

void onFingerprintCount() {
  if (!fpSensorDisponivel()) {
    sendJson(503, "{\"ok\":false,\"error\":\"SENSOR_NOT_FOUND\"}");
    return;
  }

  uint8_t p = finger.getTemplateCount();
  if (p != FINGERPRINT_OK) {
    sendJson(409, "{\"ok\":false,\"error\":\"COUNT_FAILED\",\"code\":\"" + fingerCodeToText(p) + "\"}");
    return;
  }

  sendJson(200, "{\"ok\":true,\"templates\":" + String(finger.templateCount) + "}");
}

// 1:N: captura uma imagem e procura no banco interno do R503 (mesmos IDs do enroll).
void onFingerprintIdentify() {
  if (!fpSensorDisponivel()) {
    sendJson(503, "{\"ok\":false,\"error\":\"SENSOR_NOT_FOUND\"}");
    return;
  }

  logInfo("Identify: aguardando dedo (ate 20s)");
  int imgCode = -1;
  if (!waitForFingerImage(20000, &imgCode)) {
    String err = fingerCodeToText(imgCode >= 0 ? imgCode : FINGERPRINT_TIMEOUT);
    sendJson(408, "{\"ok\":false,\"error\":\"NO_FINGER\",\"message\":\"Timeout ou imagem invalida\",\"code\":\"" + err + "\"}");
    return;
  }

  uint8_t   p = finger.image2Tz(1);
  if (p != FINGERPRINT_OK) {
    sendJson(409, "{\"ok\":false,\"error\":\"IMAGE2TZ_FAILED\",\"code\":\"" + fingerCodeToText(p) + "\"}");
    return;
  }

  delay(60);
  p = fpFingerSearchR503();
  if (p == FINGERPRINT_OK) {
    int matchedId = (int)finger.fingerID;
    uint16_t conf = finger.confidence;
    String fid = "fingerid" + String(matchedId);
    r503LedMatchSuccess();
    fpPassiveCooldownUntilMs = millis() + FP_PASSIVE_COOLDOWN_MS;
    releFpPulsar3Segundos();
    fpScheduleFirebaseAfterMatch(fid, matchedId, conf);
    String body =
        "{\"ok\":true,\"fingerprintId\":\"" + fid + "\",\"fingerId\":" + String(matchedId) +
        ",\"confidence\":" + String(conf) + ",\"message\":\"Digital reconhecida\"}";
    logInfo("Identify OK -> " + fid + " conf=" + String(conf));
    sendJson(200, body);
    return;
  }

  if (isFingerSearchNoMatch(p)) {
    sendJson(404, "{\"ok\":false,\"error\":\"NO_MATCH\",\"message\":\"Digital nao encontrada no sensor\"}");
    return;
  }

  sendJson(409, "{\"ok\":false,\"error\":\"SEARCH_FAILED\",\"code\":\"" + fingerCodeToText(p) + "\"}");
}

void onNotFound() {
  sendJson(404, "{\"ok\":false,\"error\":\"NOT_FOUND\"}");
}

bool wifiApplyStaticConfig(const IPAddress& ip, const IPAddress& gw, const IPAddress& mask,
                           const IPAddress& dns1, const IPAddress& dns2) {
  if (!USE_STATIC_IP) return true;
  if (!WiFi.config(ip, gw, mask, dns1, dns2)) {
    logInfo("Falha ao configurar IP fixo: " + ip.toString());
    return false;
  }
  logInfo("IP fixo configurado: " + ip.toString());
  return true;
}

bool wifiWaitConnected(unsigned long timeoutMs) {
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) {
    delay(500);
  }
  return WiFi.status() == WL_CONNECTED;
}

bool wifiConnectTo(const char* networkSsid, const char* networkPassword, bool useAltStaticIp) {
  WiFi.disconnect(true);
  delay(300);
  WiFi.mode(WIFI_OFF);
  delay(200);
  WiFi.mode(WIFI_STA);

  if (useAltStaticIp) {
    wifiApplyStaticConfig(local_IP_Alt, gateway_Alt, subnet_Alt, primaryDNS_Alt, secondaryDNS_Alt);
  } else {
    wifiApplyStaticConfig(local_IP, gateway, subnet, primaryDNS, secondaryDNS);
  }

  WiFi.begin(networkSsid, networkPassword);
  logInfo("Conectando ao WiFi: " + String(networkSsid));
  return wifiWaitConnected(WIFI_CONNECT_TIMEOUT_MS);
}

bool wifiConnectPrimaryThenFallback() {
  if (wifiConnectTo(ssid, password, false)) {
    return true;
  }

  logInfo("WiFi principal nao conectou. Tentando rede alternativa: " + String(ssidAlt));
  if (wifiConnectTo(ssidAlt, passwordAlt, true)) {
    return true;
  }

  return false;
}

void wifiMaintainConnection() {
  if (WiFi.status() == WL_CONNECTED) return;
  if (millis() - lastWifiCheckMs < WIFI_RECONNECT_CHECK_MS) return;
  lastWifiCheckMs = millis();

  logInfo("WiFi desconectado. Tentando reconectar...");
  if (wifiConnectPrimaryThenFallback()) {
    logInfo("WiFi reconectado");
    logInfo("SSID: " + WiFi.SSID());
    logInfo("IP: " + WiFi.localIP().toString());
    setupNtpClock();
  } else {
    logInfo("WiFi nao reconectou (principal nem alternativa).");
  }
}

void setup() {
  // Rele em repouso (GPIO25).
  releForcarDesligar();
  releFpForcarDesligar();

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  Serial.begin(115200);
  delay(200);
  fingerSerial.begin(FP_BAUD, SERIAL_8N1, FP_RX_PIN, FP_TX_PIN);
  logInfo("R503 UART rx=" + String(FP_RX_PIN) + " tx=" + String(FP_TX_PIN) + " baud=" + String(FP_BAUD));
  fpSetupWakePin();

  // Procura o sensor (mesmo padrao do sketch r503.ino) sem bloquear o WiFi por muito tempo.
  for (int i = 0; i < 15; i++) {
    if (fpSensorDisponivel()) {
      logInfo("R503 handshake: FOUND");
      break;
    }
    logInfo("Procurando sensor R503... (" + String(i + 1) + "/15)");
    delay(400);
  }
  if (!sensorEncontrado) {
    logInfo("R503 handshake: NOT_FOUND (continuara procurando em background)");
  } else {
    r503LedPassiveMode();
    logInfo("R503 LED: modo leitura ativa (azul pulsante)");
  }

  WiFi.mode(WIFI_STA);
  if (wifiConnectPrimaryThenFallback()) {
    logInfo("WiFi OK");
    logInfo("SSID: " + WiFi.SSID());
    logInfo("IP: " + WiFi.localIP().toString());
    setupNtpClock();
    if (FIREBASE_REMOTE_ENABLED) {
      logInfo("Firebase remoto ativo para deviceId: " + String(firebaseDeviceId));
    }
  } else {
    logInfo("WiFi nao conectou (principal nem alternativa). Verifique SSID/senha.");
  }

  server.on("/", HTTP_GET, onHome);
  server.on("/", HTTP_OPTIONS, onOptions);
  server.on("/status", HTTP_GET, onStatus);
  server.on("/status", HTTP_OPTIONS, onOptions);
  server.on("/cmd/ping", HTTP_GET, onPing);
  server.on("/cmd/ping", HTTP_OPTIONS, onOptions);
  server.on("/cmd/led", HTTP_GET, onLed);
  server.on("/cmd/led", HTTP_OPTIONS, onOptions);
  server.on("/cmd/led-relay-3s", HTTP_GET, onLedThenRelay3s);
  server.on("/cmd/led-relay-3s", HTTP_OPTIONS, onOptions);
  server.on("/cmd/relay-on", HTTP_GET, onRelayOnWeb);
  server.on("/cmd/relay-on", HTTP_OPTIONS, onOptions);
  server.on("/cmd/relay-off", HTTP_GET, onRelayOffWeb);
  server.on("/cmd/relay-off", HTTP_OPTIONS, onOptions);
  server.on("/r503/status", HTTP_GET, onR503Status);
  server.on("/r503/status", HTTP_OPTIONS, onOptions);
  server.on("/r503/diag", HTTP_GET, onR503Status);
  server.on("/r503/diag", HTTP_OPTIONS, onOptions);
  server.on("/r503/finger", HTTP_GET, onR503Finger);
  server.on("/r503/finger", HTTP_OPTIONS, onOptions);
  server.on("/r307/status", HTTP_GET, onR307Status);
  server.on("/r307/status", HTTP_OPTIONS, onOptions);
  server.on("/r307/diag", HTTP_GET, onR307Status);
  server.on("/r307/diag", HTTP_OPTIONS, onOptions);
  server.on("/r307/finger", HTTP_GET, onR307Finger);
  server.on("/r307/finger", HTTP_OPTIONS, onOptions);
  server.on("/api/fingerprint/enroll", HTTP_POST, onFingerprintEnroll);
  server.on("/api/fingerprint/enroll", HTTP_OPTIONS, onOptions);
  server.on("/api/fingerprint/clear-all", HTTP_POST, onFingerprintClearAll);
  server.on("/api/fingerprint/clear-all", HTTP_OPTIONS, onOptions);
  server.on("/api/fingerprint/delete", HTTP_POST, onFingerprintDelete);
  server.on("/api/fingerprint/delete", HTTP_OPTIONS, onOptions);
  server.on("/api/fingerprint/count", HTTP_GET, onFingerprintCount);
  server.on("/api/fingerprint/count", HTTP_OPTIONS, onOptions);
  server.on("/api/fingerprint/identify", HTTP_POST, onFingerprintIdentify);
  server.on("/api/fingerprint/identify", HTTP_OPTIONS, onOptions);
  server.onNotFound(onNotFound);
  server.begin();

  logInfo("HTTP pronto em http://" + WiFi.localIP().toString() + "/");
}

void loop() {
  server.handleClient();
  wifiMaintainConnection();
  pollFirebaseCommands();
  releAtualizar();
  fpProbeSensorBackground();
  r503LedPassiveTick();
  fpBackgroundIdentifyTick();
  fpFirebasePendingTick();
}
