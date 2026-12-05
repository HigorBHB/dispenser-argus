// ESP32 - Relé no pino D23
// Liga e desliga a cada 3 segundos

const int rele = 23;

void setup() {
  pinMode(rele, OUTPUT);
}

void loop() {
  digitalWrite(rele, HIGH); // liga o relé
  delay(3000);              // espera 3 segundos

  digitalWrite(rele, LOW);  // desliga o relé
  delay(3000);              // espera 3 segundos
}