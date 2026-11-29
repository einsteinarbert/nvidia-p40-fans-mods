// Test nhap nhay 1 LED noi qua 2 chan IO tren Arduino Uno
// Canh bao: Chan IO cua Arduino Uno la 5V, nen mac noi tiep dien tro 220 - 330 Ohm
// de bao ve LED 3V va chan IO.

const int PIN_POS = 13; // Noi voi chan duong (+) cua LED (nhay cung den L tren board)
const int PIN_NEG = 12; // Noi voi chan am (-) cua LED (dong vai tro GND)

void setup() {
  pinMode(PIN_POS, OUTPUT);
  pinMode(PIN_NEG, OUTPUT);

  // Giu chan am luon o muc LOW (0V)
  digitalWrite(PIN_NEG, LOW);
}

void loop() {
  digitalWrite(PIN_POS, HIGH); // Bat LED (5V)
  delay(500);                  // Doi 0.5 giay

  digitalWrite(PIN_POS, LOW);  // Tat LED (0V)
  delay(500);                  // Doi 0.5 giay
}
