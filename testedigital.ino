/**
 * ESP32 — teste em loop para módulo "digital" (OLED I2C tipo SSD1306)
 *
 * Instala no Gestor de Bibliotecas:
 *   - Adafruit SSD1306
 *   - Adafruit GFX Library
 *   - Adafruit BusIO
 *
 * Ligação típica I2C no ESP32:
 *   OLED SDA → GPIO21 (SDA por defeito)
 *   OLED SCL → GPIO22 (SCL por defeito)
 *   VCC → 3.3V (ou 5V se o módulo permitir), GND → GND
 *
 * Se o teu módulo for SPI, SH1106 puro, MAX7219, TM1637, etc.,
 * este sketch não serve diretamente — diz qual tens no Serial após o scan.
 */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

static const uint32_t SERIAL_BAUD = 115200;
static const int      I2C_SDA     = 21;
static const int      I2C_SCL     = 22;

static const uint8_t OLED_RESET = -1;

// Endereços e tamanhos mais comuns em módulos chineses / Adafruit
static const uint8_t  CANDIDATE_ADDR[]  = {0x3C, 0x3D};
static const uint8_t  NUM_ADDR          = sizeof(CANDIDATE_ADDR) / sizeof(CANDIDATE_ADDR[0]);
static const uint16_t CANDIDATE_W[]     = {128, 128};
static const uint16_t CANDIDATE_H[]     = {64, 32};
static const uint8_t  NUM_SIZES         = 2;

static Adafruit_SSD1306 *display = nullptr;
static bool              displayOk = false;
static uint8_t             foundAddr = 0;
static uint16_t            foundW = 0, foundH = 0;

bool i2cAddressResponds(uint8_t addr) {
  Wire.beginTransmission(addr);
  return (Wire.endTransmission() == 0);
}

int i2cScan() {
  Serial.println(F("\n--- Scan I2C ---"));
  int n = 0;
  for (uint8_t a = 1; a < 127; a++) {
    if (i2cAddressResponds(a)) {
      Serial.print(F("  Dispositivo em 0x"));
      if (a < 16) Serial.print('0');
      Serial.println(a, HEX);
      n++;
    }
  }
  if (n == 0)
    Serial.println(F("  (nenhum ACK — verifica fios, alimentação e pull-ups)"));
  Serial.println(F("--- fim scan ---\n"));
  return n;
}

bool trySsd1306(uint8_t addr, uint16_t w, uint16_t h) {
  if (!i2cAddressResponds(addr)) {
    return false;
  }

  if (display) {
    delete display;
    display = nullptr;
  }
  display = new Adafruit_SSD1306(w, h, &Wire, OLED_RESET);
  if (!display->begin(SSD1306_SWITCHCAPVCC, addr)) {
    delete display;
    display = nullptr;
    return false;
  }
  display->clearDisplay();
  display->setTextSize(1);
  display->setTextColor(SSD1306_WHITE);
  display->setCursor(0, 0);
  display->println(F("ESP32 OK"));
  display->print(F("0x"));
  display->println(addr, HEX);
  display->printf("%ux%u\n", w, h);
  display->println(F("SSD1306"));
  display->display();
  return true;
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(500);
  Serial.println(F("\n\nESP32 teste modulo digital (I2C + SSD1306)\n"));

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000); // 100 kHz — mais tolerante a mau cablagem
}

void loop() {
  int foundDevices = i2cScan();

  displayOk = false;
  if (foundDevices == 0) {
    Serial.println(F("Sem ACK no barramento: nao vou tentar iniciar SSD1306 (evita falso positivo)."));
    Serial.println(F("Nova tentativa em 5 s...\n"));
    delay(5000);
    return;
  }

  Serial.println(F("A tentar SSD1306 (vários addr/tamanhos)..."));

  for (uint8_t si = 0; si < NUM_SIZES && !displayOk; si++) {
    uint16_t w = CANDIDATE_W[si];
    uint16_t h = CANDIDATE_H[si];
    for (uint8_t ai = 0; ai < NUM_ADDR && !displayOk; ai++) {
      uint8_t addr = CANDIDATE_ADDR[ai];
      Serial.print(F("  "));
      Serial.print(w);
      Serial.print('x');
      Serial.print(h);
      Serial.print(F(" @ 0x"));
      Serial.println(addr, HEX);

      if (!i2cAddressResponds(addr)) {
        Serial.println(F("    sem ACK neste endereco, a ignorar"));
        continue;
      }

      if (trySsd1306(addr, w, h)) {
        displayOk = true;
        foundAddr = addr;
        foundW = w;
        foundH = h;
        Serial.println(F(">>> SSD1306 iniciado com sucesso!"));
        Serial.print(F("    Usa: "));
        Serial.print(foundW);
        Serial.print('x');
        Serial.print(foundH);
        Serial.print(F(" endereco 0x"));
        Serial.println(foundAddr, HEX);
      }
    }
  }

  if (!displayOk) {
    Serial.println(F("SSD1306 nao respondeu — pode ser SH1106, SPI, outro chip ou endereco diferente."));
    Serial.println(F("Copia a lista de enderecos do scan acima se precisares de ajuda.\n"));
  }

  Serial.println(F("Nova tentativa em 5 s...\n"));
  delay(5000);
}
