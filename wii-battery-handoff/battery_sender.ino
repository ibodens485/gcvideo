/*
  battery_sender.ino - sends battery level to a patched GCVideo over its
  "IRReceiver" pin, using a NEC-format frame. For ATmega32U4 (Leonardo /
  Pro Micro). 16 MHz or 8 MHz crystal.

  WIRING
    IR_PIN  -> GCVideo IRReceiver pin (direct wire) + common ground
               The pin only ever pulls low or floats. It never drives high,
               so a 5 V ATmega is safe here. The FPGA's own 3.3 V pull-up
               makes the high level. Do NOT add a pull-up to 5 V.
    VBAT_PIN-> middle of a 100k/100k divider from the single Li-ion cell,
               plus 100 nF to ground (not used with USE_MAX17048)
    CHG_PIN -> charger STAT output, open drain, low = charging (optional)
*/

#define USE_MAX17048 0        // 1 = MAX17048 fuel gauge on SDA/SCL

const uint8_t IR_PIN   = 9;
const uint8_t VBAT_PIN = A0;
const uint8_t CHG_PIN  = 7;

const float DIVIDER = 2.0;    // (Rtop + Rbottom) / Rbottom
const float VREF_MV = 2560.0; // internal reference, calibrate for your chip

#if USE_MAX17048
#include <Wire.h>
#endif

// ---------- non-blocking NEC transmitter ----------
uint32_t txData;
uint8_t  txSeg = 255;         // 255 = idle
uint32_t txEdge;              // time of the next edge
uint16_t txLen;

uint16_t segmentLength(uint8_t seg) {
  if (seg == 0) return 9500;  // start mark, slightly long for extra margin
  if (seg == 1) return 4500;  // start space
  if (seg & 1)                // data space: long = 1, short = 0
    return (txData >> (31 - (seg - 3) / 2)) & 1 ? 1690 : 560;
  return 560;                 // data mark and final mark
}

void sendStart(uint32_t data) {
  txData = data;
  txSeg  = 0;
  txLen  = segmentLength(0);
  txEdge = micros();
  pinMode(IR_PIN, OUTPUT);    // PORT bit is 0, so this pulls the line low
}

void sendTask() {
  if (txSeg == 255 || micros() - txEdge < txLen) return;
  txEdge += txLen;
  if (++txSeg == 67) {        // final mark done
    pinMode(IR_PIN, INPUT);
    txSeg = 255;
    return;
  }
  pinMode(IR_PIN, (txSeg & 1) ? INPUT : OUTPUT);
  txLen = segmentLength(txSeg);
}

// ---------- battery measurement ----------
uint8_t percentFromMillivolts(uint16_t mv) {
  // rough curve for a generic Li-ion cell under light load
  static const uint16_t v[] = {3300, 3500, 3600, 3680, 3740, 3800, 3870, 3950, 4040, 4150};
  static const uint8_t  p[] = {   0,    5,   10,   20,   35,   50,   65,   78,   90,  100};
  if (mv <= v[0]) return 0;
  for (uint8_t i = 1; i < 10; i++)
    if (mv < v[i])
      return p[i-1] + (uint32_t)(mv - v[i-1]) * (p[i] - p[i-1]) / (v[i] - v[i-1]);
  return 100;
}

int16_t readPercent() {       // returns -1 if there is no reading
#if USE_MAX17048
  Wire.beginTransmission(0x36);
  Wire.write(0x04);           // SOC register, high byte = whole percent
  if (Wire.endTransmission(false) != 0) return -1;
  if (Wire.requestFrom(0x36, 2) != 2) return -1;
  uint8_t soc = Wire.read();
  Wire.read();
  return soc > 100 ? 100 : soc;
#else
  static float avg = 0;
  uint32_t sum = 0;
  for (uint8_t i = 0; i < 16; i++) sum += analogRead(VBAT_PIN);
  float mv = sum / 16.0 * VREF_MV / 1024.0 * DIVIDER;
  avg = avg == 0 ? mv : avg * 0.9 + mv * 0.1;   // hides load spikes
  return percentFromMillivolts(avg);
#endif
}

void setup() {
  digitalWrite(IR_PIN, LOW);
  pinMode(IR_PIN, INPUT);
  pinMode(CHG_PIN, INPUT_PULLUP);
#if USE_MAX17048
  Wire.begin();
#else
  analogReference(INTERNAL);  // 2.56 V on the 32U4
  analogRead(VBAT_PIN);       // first reading after a change is wrong
#endif
}

void loop() {
  static uint32_t last = 0;
  sendTask();

  // measure only between frames, so it cannot disturb the timing
  if (txSeg == 255 && millis() - last >= 1000) {
    last = millis();
    int16_t pct = 74;//readPercent();
    if (pct >= 0) {
      uint8_t status = pct;
      if (digitalRead(CHG_PIN) == LOW) status |= 0x80;
      sendStart(0xB7480000UL | ((uint32_t)status << 8) | (uint8_t)~status);
    }
  }
}
