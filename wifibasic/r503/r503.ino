#include <Adafruit_Fingerprint.h>

#define WAKE_PIN 4

HardwareSerial FingerSerial(2);
Adafruit_Fingerprint finger(&FingerSerial);

volatile bool wakeEvent = false;
bool sensorEncontrado = false;

void IRAM_ATTR wakeISR() {
  wakeEvent = true;
}

void setup() {

  Serial.begin(115200);

  FingerSerial.begin(57600, SERIAL_8N1, 16, 17);

  pinMode(WAKE_PIN, INPUT);

  attachInterrupt(
      digitalPinToInterrupt(WAKE_PIN),
      wakeISR,
      FALLING
  );

  Serial.println("Iniciando...");
}

void loop() {

  // Procura o sensor até encontrar
  if (!sensorEncontrado) {

    if (finger.verifyPassword()) {

      sensorEncontrado = true;

      Serial.println("Sensor encontrado!");
      Serial.println("Aguardando dedo...");
    }
    else {

      Serial.println("Procurando sensor...");
      delay(1000);
    }

    return;
  }

  // WAKEUP disparou
  if (wakeEvent) {

    wakeEvent = false;

    Serial.println("Toque detectado!");

    // Dá tempo para o dedo assentar no sensor
    delay(150);

    uint8_t p = finger.getImage();

    if (p == FINGERPRINT_OK) {

      Serial.println("Dedo encontrado!");

      p = finger.image2Tz();

      if (p == FINGERPRINT_OK) {

        p = finger.fingerFastSearch();

        if (p == FINGERPRINT_OK) {

          Serial.print("ID: ");
          Serial.println(finger.fingerID);

          Serial.print("Confianca: ");
          Serial.println(finger.confidence);

        } else {

          Serial.println("Digital nao cadastrada.");
        }
      }
    } else {

      Serial.println("Nao foi possivel capturar a imagem.");
    }

    Serial.println("Aguardando dedo...");
  }
}