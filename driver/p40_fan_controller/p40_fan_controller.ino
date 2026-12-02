/*
 * P40 12V Blower Fan Controller - Arduino Uno + X9C103S + 5V Failsafe Relay + Tach RPM
 *
 * Dieu khien quat 12V muot ma theo nhiet do GPU tu nvidia-smi qua USB-UART.
 * - Loc EMA + Fan Curve + PID + gioi han toc do chuyen buoc (Slew-rate).
 * - Doc chan Tach tren D2 (INT0) de tinh RPM va phat hien quat ket / chay.
 * - Failsafe cung & mem: mat tin hieu > 5s, qua nhiet (>= 88C), hoac ket quat ->
 *   nha Relay ve NC (12V MAX) va keo X9C103S ve muc toc do toi da.
 *
 * Lenh giao tiep Serial (115200 baud, ket thuc bang '\n'):
 *   T:62.5     -> Cap nhat nhiet do GPU (tu dong kich hoat che do AUTO neu khong bi khoa stall)
 *   RAW:45     -> Dat vi tri bien tro tho (0..99) de do/can chinh mach
 *   PCT:50     -> Dat phan tram toc do quat (0..100) thu cong
 *   AUTO       -> Quay lai che do tu dong theo nhiet do (xoa khoa stall)
 *   FAILSAFE   -> Ep ve che do an toan 100%
 *   STATUS     -> In trang thai hien tai
 *   ID / PING  -> Bat tay xac thuc dung mach P40 Fan Controller
 */

#include <Arduino.h>

// ===================== MA XAC THUC BAT TAY (HANDSHAKE) =====================
// Sua password/ID nay giong voi DEFAULT_DEVICE_ID (hoac --device-id) ben Python daemon
const char DEVICE_ID[] = "b134e06d429a0467445417a24308ce85b77ae350c4d461fa921e84d7dad7be60";

// ===================== CAU HINH CHAN KET NOI =====================
const int PIN_TACH    = 2;   // Chan doc xung Tach cua quat (INT0, INPUT_PULLUP)
const int PIN_RELAY   = 7;   // Chan dieu khien Relay 5V (LOW = NC = 12V MAX)
const int PIN_X9C_CS  = 8;   // X9C103S CS  (tich cuc muc LOW)
const int PIN_X9C_INC = 9;   // X9C103S INC (tren module thuong ghi nham la NC)
const int PIN_X9C_UD  = 10;  // X9C103S U/D
const int PIN_LED     = LED_BUILTIN;

const bool RELAY_ACTIVE_HIGH = true; // true = kich muc HIGH, false = kich muc LOW

// ===================== CAU HINH TACHOMETER (DO RPM) =====================
// Tam tat (false) khi chua dau day Tach vao D2. Doi thanh true sau khi dau diode + D2.
const bool TACH_ENABLED        = false;
const bool TACH_STALL_FAILSAFE = true; // RPM = 0 qua lau -> nha Relay len 12V MAX
const uint8_t TACH_PULSES_PER_REV = 2; // Chuan quat PC 3-pin/4-pin: 2 xung/vong
const unsigned long TACH_SAMPLE_MS        = 1000; // Chu ky tinh RPM (ms)
const unsigned long TACH_STALL_TIMEOUT_MS = 3000; // RPM = 0 lien tuc 3s -> ket/chay quat
const unsigned long TACH_STARTUP_GRACE_MS = 4000; // Cho quat khoi dong sau boot/chuyen che do
const unsigned long TACH_MIN_PULSE_US     = 500;  // Loc nhieu xung gia (> 60.000 RPM)

// ===================== BANG 9 MUC CUNG (NHIET DO GPU -> TAP X9C103S) =====================
// Sua truc tiep 9 gia tri trong LEVEL_TAP[] theo bo cua ban (0..99).
// tap lon = dien tro lon (quat cham), tap nho = dien tro nho (quat nhanh).
const int TAP_AT_MAX_SPEED = 0; // Dung cho Failsafe khan cap (dien tro nho nhat)

const int NUM_LEVELS = 9;
const float LEVEL_TEMP[NUM_LEVELS] = {30.0f, 35.0f, 40.0f, 45.0f, 50.0f, 60.0f, 70.0f, 74.5f, 79.0f};
// Map cho cau hinh noi tiep dien tro 3.3kOhm (tong tro = 3.3k + R(VW,VL)):
const int   LEVEL_TAP[NUM_LEVELS]  = {   99,    88,    80,    74,    68,    52,    34,    16,     0};

const float TEMP_HYSTERESIS = 1.5f;  // Tre 1.5C khi ha nhiet de tranh nhay LED o ranh gioi
const float TEMP_CRITICAL   = 88.0f; // Nguong qua nhiet khan cap -> Failsafe 12V MAX
const float TEMP_EMA_ALPHA  = 0.35f;

const unsigned long RAMP_UP_INTERVAL_MS   = 120;
const unsigned long RAMP_DOWN_INTERVAL_MS = 220;

const unsigned long WATCHDOG_TIMEOUT_MS   = 5000;
const unsigned long TELEMETRY_INTERVAL_MS = 1000;
const unsigned long CONTROL_INTERVAL_MS   = 250;

// ===================== LOP DIEU KHIEN X9C103S =====================
class X9C103S {
public:
  X9C103S(int csPin, int incPin, int udPin)
      : _cs(csPin), _inc(incPin), _ud(udPin), _tap(0) {}

  void begin() {
    pinMode(_cs, OUTPUT);
    pinMode(_inc, OUTPUT);
    pinMode(_ud, OUTPUT);
    digitalWrite(_inc, HIGH);
    digitalWrite(_cs, HIGH);
    digitalWrite(_ud, LOW);
  }

  void homeToZero() {
    moveSteps(105, false);
    _tap = 0;
  }

  void setImmediate(int targetTap) {
    targetTap = constrain(targetTap, 0, 99);
    int diff = targetTap - _tap;
    if (diff == 0) return;
    moveSteps(abs(diff), diff > 0);
    _tap = targetTap;
  }

  bool stepToward(int targetTap) {
    targetTap = constrain(targetTap, 0, 99);
    if (_tap == targetTap) {
      return false;
    }

    bool goUp = (targetTap > _tap);
    moveSteps(1, goUp);
    _tap += goUp ? 1 : -1;
    return true;
  }

  int currentTap() const { return _tap; }

private:
  // Xung cham 500us (1kHz) de day dupont/IC clone khong bao gio bi truot buoc
  void moveSteps(int steps, bool goUp) {
    if (steps <= 0) return;
    digitalWrite(_inc, HIGH);
    digitalWrite(_ud, goUp ? HIGH : LOW);
    delayMicroseconds(100);
    digitalWrite(_cs, LOW);
    delayMicroseconds(100);

    for (int i = 0; i < steps; i++) {
      digitalWrite(_inc, LOW); // Suon xuong dich 1 tap
      delayMicroseconds(500);
      if (i < steps - 1) {
        digitalWrite(_inc, HIGH);
        delayMicroseconds(500);
      }
    }

    digitalWrite(_cs, HIGH); // Giu INC=LOW khi CS len HIGH de khong ghi EEPROM
    delayMicroseconds(100);
    digitalWrite(_inc, HIGH);
    delayMicroseconds(100);
  }

  int _cs;
  int _inc;
  int _ud;
  int _tap;
};

// ===================== BIEN NGAT TACHOMETER =====================
volatile uint32_t tachPulses = 0;
volatile unsigned long lastTachPulseUs = 0;

void onTachPulse() {
  unsigned long nowUs = micros();
  if (nowUs - lastTachPulseUs >= TACH_MIN_PULSE_US) {
    tachPulses++;
    lastTachPulseUs = nowUs;
  }
}

// ===================== TRANG THAI HE THONG =====================
enum ControlMode {
  MODE_FAILSAFE = 0,
  MODE_AUTO     = 1,
  MODE_MANUAL   = 2
};

X9C103S pot(PIN_X9C_CS, PIN_X9C_INC, PIN_X9C_UD);

ControlMode mode = MODE_FAILSAFE;
float rawTemp = 0.0f;
float emaTemp = 0.0f;
bool hasTempSample = false;

float targetPct = 100.0f;
int targetTap = TAP_AT_MAX_SPEED;

// Trang thai Tachometer
uint32_t currentRpm = 0;
bool fanStalled = false;
bool stallLatched = false; // Khoa failsafe neu da tung ket quat de tranh dao mach lien tuc
unsigned long lastTachMs = 0;
unsigned long lastNonZeroRpmMs = 0;
unsigned long modeChangedMs = 0;

int currentLevel = 0; // 0..8 tuong ung Level 1..9

// Moc thoi gian
unsigned long lastPacketMs = 0;
unsigned long lastControlMs = 0;
unsigned long lastRampMs = 0;
unsigned long lastTelemetryMs = 0;
unsigned long lastLedMs = 0;
bool ledState = false;
bool relayControlled = false;

char rxBuf[40];
uint8_t rxLen = 0;

// ===================== HAM HO TRO =====================
void setRelayControlled(bool enableController) {
  relayControlled = enableController;
  bool level = enableController ? RELAY_ACTIVE_HIGH : !RELAY_ACTIVE_HIGH;
  digitalWrite(PIN_RELAY, level ? HIGH : LOW);
}

int pctToTap(float pct) {
  pct = constrain(pct, 0.0f, 100.0f);
  float tapF = (float)LEVEL_TAP[0] +
               (pct / 100.0f) * (float)(LEVEL_TAP[NUM_LEVELS - 1] - LEVEL_TAP[0]);
  return constrain((int)(tapF + 0.5f), 0, 99);
}

bool isMovingFaster(int current, int target) {
  return abs(target - TAP_AT_MAX_SPEED) < abs(current - TAP_AT_MAX_SPEED);
}

int levelForTemp(float tempC) {
  int lvl = 0;
  for (int i = 0; i < NUM_LEVELS; i++) {
    if (tempC >= LEVEL_TEMP[i]) {
      lvl = i;
    }
  }
  return lvl;
}

int selectLevelWithHysteresis(float tempC) {
  int direct = levelForTemp(tempC);
  if (direct > currentLevel) {
    currentLevel = direct;
  } else if (direct < currentLevel && tempC <= (LEVEL_TEMP[currentLevel] - TEMP_HYSTERESIS)) {
    currentLevel = direct;
  }
  return currentLevel;
}

void enterFailsafe(const char *reason, unsigned long now) {
  if (mode != MODE_FAILSAFE) {
    mode = MODE_FAILSAFE;
    modeChangedMs = now;
    setRelayControlled(false); // Nha Relay ve NC -> cap 12V truc tiep cho quat
    currentLevel = NUM_LEVELS - 1;
    targetPct = 100.0f;
    targetTap = TAP_AT_MAX_SPEED;
    pot.setImmediate(TAP_AT_MAX_SPEED);
    Serial.print(F("WARN:FAILSAFE:"));
    Serial.println(reason);
  }
}

void sendStatus() {
  const char *modeStr = (mode == MODE_AUTO)     ? "AUTO"
                      : (mode == MODE_MANUAL)   ? "MANUAL"
                                                : "FAILSAFE";
  Serial.print(F("STAT,mode="));
  Serial.print(modeStr);
  Serial.print(F(",temp="));
  Serial.print(rawTemp, 1);
  Serial.print(F(",ema="));
  Serial.print(emaTemp, 1);
  Serial.print(F(",pct="));
  Serial.print(targetPct, 1);
  Serial.print(F(",tap="));
  Serial.print(pot.currentTap());
  Serial.print(F(",relay="));
  Serial.print(relayControlled ? 1 : 0);
  Serial.print(F(",rpm="));
  Serial.print(TACH_ENABLED ? (long)currentRpm : -1L);
  Serial.print(F(",stall="));
  Serial.println(fanStalled ? 1 : 0);
}

void handleLine(char *line) {
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) {
    line[--len] = '\0';
  }
  if (len == 0) return;

  if (strncmp(line, "T:", 2) == 0) {
    float val = atof(line + 2);
    if (val <= 0.0f || val >= 125.0f) {
      Serial.println(F("ERR:INVALID_TEMP"));
      return;
    }

    rawTemp = val;
    if (!hasTempSample) {
      emaTemp = rawTemp;
      hasTempSample = true;
    } else {
      emaTemp = (TEMP_EMA_ALPHA * rawTemp) + ((1.0f - TEMP_EMA_ALPHA) * emaTemp);
    }

    lastPacketMs = millis();

    if (rawTemp >= TEMP_CRITICAL) {
      enterFailsafe("OVER_TEMP", millis());
      return;
    }

    if (mode == MODE_FAILSAFE && !stallLatched && rawTemp <= (TEMP_CRITICAL - 4.0f)) {
      mode = MODE_AUTO;
      modeChangedMs = millis();
      lastNonZeroRpmMs = modeChangedMs;
      currentLevel = levelForTemp(emaTemp);
      targetPct = (currentLevel * 100.0f) / (float)(NUM_LEVELS - 1);
      targetTap = LEVEL_TAP[currentLevel];
      pot.setImmediate(targetTap);
      setRelayControlled(currentLevel < (NUM_LEVELS - 1));
      Serial.println(F("INFO:AUTO_ACTIVE"));
    }
    Serial.println(F("OK"));
  } else if (strncmp(line, "RAW:", 4) == 0) {
    int tap = constrain(atoi(line + 4), 0, 99);
    stallLatched = false;
    fanStalled = false;
    mode = MODE_MANUAL;
    modeChangedMs = millis();
    lastNonZeroRpmMs = modeChangedMs;
    setRelayControlled(true);
    targetTap = tap;
    pot.setImmediate(tap);
    Serial.print(F("OK:RAW="));
    Serial.println(tap);
  } else if (strncmp(line, "PCT:", 4) == 0) {
    float pct = constrain(atof(line + 4), 0.0f, 100.0f);
    stallLatched = false;
    fanStalled = false;
    mode = MODE_MANUAL;
    modeChangedMs = millis();
    lastNonZeroRpmMs = modeChangedMs;
    setRelayControlled(true);
    targetPct = pct;
    targetTap = pctToTap(pct);
    Serial.print(F("OK:PCT="));
    Serial.println(pct, 1);
  } else if (strcmp(line, "AUTO") == 0) {
    stallLatched = false;
    fanStalled = false;
    mode = MODE_AUTO;
    modeChangedMs = millis();
    lastPacketMs = modeChangedMs;
    lastNonZeroRpmMs = modeChangedMs;
    setRelayControlled(true);
    Serial.println(F("OK:AUTO"));
  } else if (strcmp(line, "FAILSAFE") == 0) {
    enterFailsafe("CMD", millis());
  } else if (strcmp(line, "STATUS") == 0) {
    sendStatus();
  } else if (strcmp(line, "ID") == 0 || strcmp(line, "PING") == 0) {
    Serial.print(F("ID:"));
    Serial.println(DEVICE_ID);
  } else {
    Serial.println(F("ERR:UNKNOWN_CMD"));
  }
}

void processSerial() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n') {
      rxBuf[rxLen] = '\0';
      handleLine(rxBuf);
      rxLen = 0;
    } else if (rxLen < sizeof(rxBuf) - 1) {
      rxBuf[rxLen++] = c;
    } else {
      rxLen = 0;
    }
  }
}

void updateTach(unsigned long now) {
  if (!TACH_ENABLED) return;

  unsigned long dtMs = now - lastTachMs;
  if (dtMs < TACH_SAMPLE_MS) return;

  lastTachMs = now;
  noInterrupts();
  uint32_t pulses = tachPulses;
  tachPulses = 0;
  interrupts();

  currentRpm = (uint32_t)((pulses * 60000ULL) / ((uint64_t)dtMs * TACH_PULSES_PER_REV));

  if (currentRpm > 0) {
    lastNonZeroRpmMs = now;
    if (fanStalled) {
      fanStalled = false;
      Serial.println(F("INFO:FAN_RECOVERED"));
    }
  } else if ((now - modeChangedMs >= TACH_STARTUP_GRACE_MS) &&
             (now - lastNonZeroRpmMs >= TACH_STALL_TIMEOUT_MS)) {
    if (!fanStalled) {
      fanStalled = true;
      Serial.println(F("WARN:FAN_STALL"));
      if (TACH_STALL_FAILSAFE && mode != MODE_FAILSAFE) {
        stallLatched = true;
        enterFailsafe("FAN_STALL", now);
      }
    }
  }
}

// ===================== SETUP & LOOP =====================
void setup() {
  pinMode(PIN_RELAY, OUTPUT);
  setRelayControlled(false); // Khoi dong an toan: Relay o NC (12V MAX)

  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);

  pinMode(PIN_TACH, INPUT_PULLUP);
  if (TACH_ENABLED) {
    attachInterrupt(digitalPinToInterrupt(PIN_TACH), onTachPulse, FALLING);
  }

  pot.begin();
  pot.homeToZero();
  pot.setImmediate(TAP_AT_MAX_SPEED);

  unsigned long now = millis();
  lastTachMs = now;
  lastNonZeroRpmMs = now;
  modeChangedMs = now;

  Serial.begin(115200);
  Serial.println(F("BOOT:P40_FAN_CONTROLLER_READY"));
}

void loop() {
  // Doc Serial truoc roi moi lay now = millis() de tranh tran so am (underflow) khi so sanh
  processSerial();
  unsigned long now = millis();

  updateTach(now);

  // 1. Kiem tra Watchdog trong che do AUTO
  if (mode == MODE_AUTO && (now - lastPacketMs > WATCHDOG_TIMEOUT_MS)) {
    enterFailsafe("WATCHDOG_TIMEOUT", now);
  }

  // 2. Cap nhat muc toc do theo bang 9 muc co dinh (co tre 1.5C)
  if (mode == MODE_AUTO && (now - lastControlMs >= CONTROL_INTERVAL_MS)) {
    lastControlMs = now;

    if (hasTempSample) {
      int lvl = selectLevelWithHysteresis(emaTemp);
      targetPct = (lvl * 100.0f) / (float)(NUM_LEVELS - 1);
      targetTap = LEVEL_TAP[lvl];
      // Muc 9 (>= 79C): nha Relay ve NC cap thang 12V FULL SPEED
      setRelayControlled(lvl < (NUM_LEVELS - 1));
    }
  }

  // 3. Dich chuyen X9C103S tung buoc muot ma (Slew-rate limiter)
  if (mode != MODE_FAILSAFE) {
    int cur = pot.currentTap();
    if (cur != targetTap) {
      unsigned long interval = isMovingFaster(cur, targetTap)
                                   ? RAMP_UP_INTERVAL_MS
                                   : RAMP_DOWN_INTERVAL_MS;
      if (now - lastRampMs >= interval) {
        lastRampMs = now;
        pot.stepToward(targetTap);
      }
    }
  }

  // 4. Den bao trang thai: nhay nhanh = Failsafe/Stall, nhay cham = AUTO/MANUAL
  unsigned long ledPeriod = (mode == MODE_FAILSAFE || fanStalled) ? 150 : 1000;
  if (now - lastLedMs >= ledPeriod) {
    lastLedMs = now;
    ledState = !ledState;
    digitalWrite(PIN_LED, ledState ? HIGH : LOW);
  }

  // 5. Gui telemetry dinh ky ve PC
  if (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS) {
    lastTelemetryMs = now;
    sendStatus();
  }
}
