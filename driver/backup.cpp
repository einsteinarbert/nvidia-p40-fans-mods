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
 */

#include <Arduino.h>
#include <math.h>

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

// ===================== CAU HINH BIEN TRO X9C103S & CAM BIEN NTC =====================
// Dau kieu VL <-> VW(+VH): tap 0 ~ 40 Ohm (max speed), tap 99 ~ 10 kOhm (min speed)
const int TAP_AT_MAX_SPEED = 0;  // Dung cho Failsafe khan cap (dien tro nho nhat)
const int TAP_AT_MIN_SPEED = 99;

// Thong so mach T3C FA01 (9 LED): AUTO mac dinh 25C (tat) -> 45C (max).
// Giu >= 26C de khong tat quat o muc 1/9, va 46C de dat chac 9/9 MAX.
const float BOARD_NTC_LOW  = 26.0f; // Nhiet do NTC muc 1/9 (~9.56 kOhm, tap ~95)
const float BOARD_NTC_HIGH = 46.0f; // Nhiet do NTC muc 9/9 (~4.18 kOhm, tap ~41)
const float NTC_BETA       = 3950.0f;
const float NTC_R25_OHM    = 10000.0f;
const float X9C_SPAN_OHM   = 10000.0f;
const float X9C_WIPER_OHM  = 40.0f;

// ===================== CAU HINH DUONG CONG GPU 9 MUC (30C -> 80C) =====================
// Bang 9 muc theo yeu cau: {30, 35, 40, 45, 50, 60, 70, 75, 80} C
const int CURVE_POINTS = 9;
const float GPU_CURVE_TEMP[CURVE_POINTS] = {30.0f, 35.0f, 40.0f, 45.0f, 50.0f, 60.0f, 70.0f, 75.0f, 80.0f};
const float GPU_CURVE_PCT[CURVE_POINTS]  = { 0.0f, 12.5f, 25.0f, 37.5f, 50.0f, 62.5f, 75.0f, 87.5f, 100.0f};

const float TEMP_TARGET   = 72.0f; // Nguong PID bat dau bu them toc do khi tai cao
const float TEMP_CRITICAL = 88.0f; // Nguong qua nhiet khan cap -> Failsafe 12V MAX

const float FAN_MIN_PCT   = 0.0f;   // 0% = dung muc 1/9 cua board (tang len 12.5 neu muc 1 yeu)
const float FAN_MAX_PCT   = 100.0f;

const float TEMP_EMA_ALPHA = 0.20f;

// PID chi bu tang (0..+15%) khi GPU vuot 70C, giu tuyen tinh 9 muc o dai 25C..70C
const float PID_KP = 0.8f;
const float PID_KI = 0.04f;
const float PID_KD = 0.4f;
const float PID_OUT_MIN = 0.0f;
const float PID_OUT_MAX = 15.0f;

const unsigned long RAMP_UP_INTERVAL_MS   = 60;
const unsigned long RAMP_DOWN_INTERVAL_MS = 180;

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
    digitalWrite(_inc, LOW);
    digitalWrite(_cs, HIGH);
    digitalWrite(_ud, LOW);
  }

  void homeToZero() {
    digitalWrite(_ud, LOW);
    digitalWrite(_cs, LOW);
    delayMicroseconds(5);
    for (int i = 0; i < 105; i++) {
      pulseInc();
    }
    digitalWrite(_cs, HIGH); // INC dang LOW -> khong luu EEPROM
    _tap = 0;
  }

  void setImmediate(int targetTap) {
    targetTap = constrain(targetTap, 0, 99);
    while (_tap != targetTap) {
      stepToward(targetTap);
    }
  }

  bool stepToward(int targetTap) {
    targetTap = constrain(targetTap, 0, 99);
    if (_tap == targetTap) {
      return false;
    }

    bool goUp = (targetTap > _tap);
    digitalWrite(_ud, goUp ? HIGH : LOW);
    digitalWrite(_cs, LOW);
    delayMicroseconds(3);
    pulseInc();
    digitalWrite(_cs, HIGH); // INC dang LOW -> khong luu EEPROM

    _tap += goUp ? 1 : -1;
    return true;
  }

  int currentTap() const { return _tap; }

private:
  void pulseInc() {
    digitalWrite(_inc, HIGH);
    delayMicroseconds(2);
    digitalWrite(_inc, LOW);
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

// Bien PID
float pidIntegral = 0.0f;
float prevEmaTemp = 0.0f;
bool pidInitialized = false;

// Moc thoi gian
unsigned long lastPacketMs = 0;
unsigned long lastControlMs = 0;
unsigned long lastRampMs = 0;
unsigned long lastTelemetryMs = 0;
unsigned long lastLedMs = 0;
bool ledState = false;

char rxBuf[40];
uint8_t rxLen = 0;

// ===================== HAM HO TRO =====================
void setRelayControlled(bool enableController) {
  bool level = enableController ? RELAY_ACTIVE_HIGH : !RELAY_ACTIVE_HIGH;
  digitalWrite(PIN_RELAY, level ? HIGH : LOW);
}

int pctToTap(float pct) {
  pct = constrain(pct, 0.0f, 100.0f);
  // Doi phan tram (0..100%) sang nhiet do NTC gia lap (25C..66C) roi tinh dien tro 10k NTC
  float boardTempC = BOARD_NTC_LOW + (pct / 100.0f) * (BOARD_NTC_HIGH - BOARD_NTC_LOW);
  float tempK = boardTempC + 273.15f;
  float rTarget = NTC_R25_OHM * expf(NTC_BETA * ((1.0f / tempK) - (1.0f / 298.15f)));
  float tapF = ((rTarget - X9C_WIPER_OHM) / X9C_SPAN_OHM) * 99.0f;
  return constrain((int)(tapF + 0.5f), 0, 99);
}

bool isMovingFaster(int current, int target) {
  return abs(target - TAP_AT_MAX_SPEED) < abs(current - TAP_AT_MAX_SPEED);
}

void resetPid() {
  pidIntegral = 0.0f;
  pidInitialized = false;
}

void enterFailsafe(const char *reason, unsigned long now) {
  if (mode != MODE_FAILSAFE) {
    mode = MODE_FAILSAFE;
    modeChangedMs = now;
    setRelayControlled(false); // Nha Relay ve NC -> cap 12V truc tiep cho quat
    targetPct = 100.0f;
    targetTap = TAP_AT_MAX_SPEED;
    pot.setImmediate(TAP_AT_MAX_SPEED);
    resetPid();
    Serial.print(F("WARN:FAILSAFE:"));
    Serial.println(reason);
  }
}

float computeFanCurve(float tempC) {
  if (tempC <= GPU_CURVE_TEMP[0]) return GPU_CURVE_PCT[0];
  if (tempC >= GPU_CURVE_TEMP[CURVE_POINTS - 1]) return GPU_CURVE_PCT[CURVE_POINTS - 1];

  for (int i = 0; i < CURVE_POINTS - 1; i++) {
    if (tempC <= GPU_CURVE_TEMP[i + 1]) {
      float t0 = GPU_CURVE_TEMP[i];
      float t1 = GPU_CURVE_TEMP[i + 1];
      float p0 = GPU_CURVE_PCT[i];
      float p1 = GPU_CURVE_PCT[i + 1];
      return p0 + ((tempC - t0) / (t1 - t0)) * (p1 - p0);
    }
  }
  return GPU_CURVE_PCT[CURVE_POINTS - 1];
}

float computeDesiredPct(float tempC, float dtSec) {
  float basePct = computeFanCurve(tempC);

  if (!pidInitialized) {
    prevEmaTemp = tempC;
    pidInitialized = true;
  }

  float error = tempC - TEMP_TARGET;
  float derivative = (dtSec > 0.001f) ? ((tempC - prevEmaTemp) / dtSec) : 0.0f;
  prevEmaTemp = tempC;

  float candidateIntegral = pidIntegral + (error * dtSec);
  float candidatePid = (PID_KP * error) + (PID_KI * candidateIntegral) + (PID_KD * derivative);
  if (candidatePid > PID_OUT_MIN && candidatePid < PID_OUT_MAX) {
    pidIntegral = candidateIntegral;
  }

  float pidTrim = constrain((PID_KP * error) + (PID_KI * pidIntegral) + (PID_KD * derivative),
                            PID_OUT_MIN, PID_OUT_MAX);

  return constrain(basePct + pidTrim, FAN_MIN_PCT, FAN_MAX_PCT);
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
  Serial.print(mode == MODE_FAILSAFE ? 0 : 1);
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
      resetPid();
      targetPct = computeFanCurve(emaTemp);
      targetTap = pctToTap(targetPct);
      pot.setImmediate(targetTap);
      setRelayControlled(true);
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
    resetPid();
    setRelayControlled(true);
    Serial.println(F("OK:AUTO"));
  } else if (strcmp(line, "FAILSAFE") == 0) {
    enterFailsafe("CMD", millis());
  } else if (strcmp(line, "STATUS") == 0) {
    sendStatus();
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

  // 2. Cap nhat thuat toan dieu khien theo chu ky CONTROL_INTERVAL_MS
  if (mode == MODE_AUTO && (now - lastControlMs >= CONTROL_INTERVAL_MS)) {
    float dtSec = (now - lastControlMs) / 1000.0f;
    lastControlMs = now;

    if (hasTempSample) {
      targetPct = computeDesiredPct(emaTemp, dtSec);
      targetTap = pctToTap(targetPct);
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
