/*
 * Sketch test doc lap module X9C103S (khong can Python, khong noi bo FA01).
 *
 * Cach dau day test dien ap (an toan, de nhin nhat):
 *   Arduino 5V  -> X9C103S VCC va VH
 *   Arduino GND -> X9C103S GND va VL
 *   Arduino D8  -> X9C103S CS
 *   Arduino D9  -> X9C103S INC (chan hay ghi la NC)
 *   Arduino D10 -> X9C103S U/D
 *   VOM thang DC 20V: Que Do -> VW, Que Den -> GND
 *
 * Moi 4 giay se tu chuyen qua 5 muc: 0 -> 25 -> 50 -> 75 -> 99
 * (Dien ap ky vong tren VW: 0.0V -> 1.25V -> 2.50V -> 3.75V -> 5.00V)
 */

#include <Arduino.h>

const int PIN_CS  = 8;
const int PIN_INC = 9;
const int PIN_UD  = 10;

int currentTap = 0;

void moveSteps(int steps, bool goUp) {
  if (steps <= 0) return;
  digitalWrite(PIN_INC, HIGH);
  digitalWrite(PIN_UD, goUp ? HIGH : LOW);
  delayMicroseconds(100);
  digitalWrite(PIN_CS, LOW);
  delayMicroseconds(100);

  for (int i = 0; i < steps; i++) {
    digitalWrite(PIN_INC, LOW); // Suon xuong dich 1 tap
    delayMicroseconds(500);
    if (i < steps - 1) {
      digitalWrite(PIN_INC, HIGH);
      delayMicroseconds(500);
    }
  }

  digitalWrite(PIN_CS, HIGH); // Giu INC=LOW khi CS len HIGH de khong ghi EEPROM
  delayMicroseconds(100);
  digitalWrite(PIN_INC, HIGH);
  delayMicroseconds(100);
}

void setTap(int target) {
  target = constrain(target, 0, 99);
  int diff = target - currentTap;
  if (diff != 0) {
    moveSteps(abs(diff), diff > 0);
    currentTap = target;
  }
}

void setup() {
  pinMode(PIN_CS, OUTPUT);
  pinMode(PIN_INC, OUTPUT);
  pinMode(PIN_UD, OUTPUT);
  digitalWrite(PIN_INC, HIGH);
  digitalWrite(PIN_CS, HIGH);
  digitalWrite(PIN_UD, LOW);

  pinMode(LED_BUILTIN, OUTPUT);
  Serial.begin(115200);
  Serial.println(F("Homing X9C103S ve 0..."));
  moveSteps(105, false);
  currentTap = 0;
}

const int TEST_TAPS[5] = {0, 25, 50, 75, 99};

void loop() {
  for (int i = 0; i < 5; i++) {
    int t = TEST_TAPS[i];
    setTap(t);
    digitalWrite(LED_BUILTIN, HIGH);
    Serial.print(F("Tap = "));
    Serial.print(t);
    Serial.print(F(" | V(VW) ky vong = "));
    Serial.print((t / 99.0f) * 5.0f, 2);
    Serial.println(F(" V (giu 10 giay)"));
    delay(200);
    digitalWrite(LED_BUILTIN, LOW);
    delay(9800);
  }
}
