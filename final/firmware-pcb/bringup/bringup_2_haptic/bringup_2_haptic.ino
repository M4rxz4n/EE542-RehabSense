/*
  RehabSense PCB bring-up 2: haptic driver (Andy's step 3, after the motor is soldered on)

  Board: XIAO_ESP32S3, USB CDC On Boot: Enabled. Serial Monitor at 115200.
  Library: Adafruit DRV2605 Library.

  Finds the DRV2605L at 0x5A on bus 0 (and on bus 1 if the second board is connected),
  sets ERM mode, and buzzes once at start-up. Commands:
    b         1 s full-strength buzz (real-time mode). The best "does the motor spin" test
    1..9      play a library effect (1 strong click, 7 soft bump, 14 strong buzz, ...)
    e<n>      play effect number n (1-123), e.g. e47
    a         step through effects 1..20, one per second
    s         status register, decoded (overcurrent = motor output shorted)
    x         built-in actuator diagnostic: PASS = motor connected and not shorted
    !         prefix any command to send it to bus 1 (second board), e.g. !b  !s  !x
  Effects 1-9 are short clicks (10-60 ms). A small ERM motor barely spins up in that
  time, so they can feel like nothing. Long ones to try: e14 (strong buzz), e47 (buzz 100%),
  e118 (long ramp). The rehabsense_v7 firmware doesn't use library effects at all:
  every cue is real-time mode, like b.
  If 0x5A is found but nothing moves: check the motor's solder joints on MOT1+/MOT1-,
  and that +VMOT reads 3.3 V (EN is tied to +VMOT, so the chip is always enabled).
*/
#include <Wire.h>
#include "Adafruit_DRV2605.h"
#include "board_pins.h"

Adafruit_DRV2605 drv0, drv1;
bool ok0 = false, ok1 = false;

static bool startDrv(Adafruit_DRV2605 &d, TwoWire &bus, const char *name) {
  bus.beginTransmission(0x5A);
  if (bus.endTransmission() != 0) { Serial.printf("# %s: no DRV2605L at 0x5A\n", name); return false; }
  if (!d.begin(&bus)) { Serial.printf("# %s: 0x5A answers but begin() failed\n", name); return false; }
  d.useERM();
  d.selectLibrary(1);
  d.setMode(DRV2605_MODE_INTTRIG);
  uint8_t status = d.readRegister8(DRV2605_REG_STATUS);
  Serial.printf("# %s: DRV2605L OK (status 0x%02X, device id %d)\n", name, status, status >> 5);
  return true;
}

static void status(Adafruit_DRV2605 &d, const char *name) {
  uint8_t s = d.readRegister8(DRV2605_REG_STATUS);
  Serial.printf("# %s STATUS 0x%02X: device id %d%s%s%s%s\n", name, s, s >> 5,
                (s & 0x08) ? ", DIAG_RESULT=1 (last diagnostic/calibration FAILED)" : "",
                (s & 0x02) ? ", OVER_TEMP" : "",
                (s & 0x01) ? ", OVERCURRENT: motor output shorted (OUT+/OUT- to each other or to GND pin 8)" : "",
                (s & 0x0B) ? "" : ", no faults");
}

static void diagnose(Adafruit_DRV2605 &d, const char *name) {
  d.writeRegister8(DRV2605_REG_MODE, 0x06);         // auto-diagnostic mode
  d.writeRegister8(DRV2605_REG_GO, 1);
  uint32_t t0 = millis();
  while ((d.readRegister8(DRV2605_REG_GO) & 1) && millis() - t0 < 3000) delay(5);
  uint8_t s = d.readRegister8(DRV2605_REG_STATUS);
  Serial.printf("# %s diagnostic: %s (status 0x%02X, %lu ms)\n", name,
                (s & 0x08) ? "FAIL - motor open (not connected) or shorted"
                           : "PASS - motor connected, not shorted", s, (unsigned long)(millis() - t0));
  d.setMode(DRV2605_MODE_INTTRIG);
}

static void effect(Adafruit_DRV2605 &d, uint8_t n) {
  d.setMode(DRV2605_MODE_INTTRIG);
  d.setWaveform(0, n);
  d.setWaveform(1, 0);
  d.go();
}

static void buzz(Adafruit_DRV2605 &d) {
  d.setMode(DRV2605_MODE_REALTIME);
  d.setRealtimeValue(0x7F);       // full strength
  delay(1000);
  d.setRealtimeValue(0);
  d.setMode(DRV2605_MODE_INTTRIG);
  status(d, "after buzz");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  Wire.begin(SDA0, SCL0, 400000);
  Wire1.begin(SDA1, SCL1, 400000);
  Serial.println("\n# RehabSense bring-up 2: haptic");
  ok0 = startDrv(drv0, Wire,  "Bus 0 / main board (U5)");
  ok1 = startDrv(drv1, Wire1, "Bus 1 / second board");
  if (ok0) diagnose(drv0, "Bus 0 / main board");
  if (ok1) diagnose(drv1, "Bus 1 / second board");
  if (ok0) { Serial.println("# Start-up buzz on bus 0 (main board)..."); buzz(drv0); }
  if (ok1) { delay(500); Serial.println("# Start-up buzz on bus 1 (second board)..."); buzz(drv1); }
  Serial.println("# Commands: b, s, x, 1..9, e<n>, a; prefix ! for bus 1");
}

void loop() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (!cmd.length()) return;
  bool second = cmd[0] == '!';
  if (second) cmd.remove(0, 1);
  Adafruit_DRV2605 &d = second ? drv1 : drv0;
  if (!(second ? ok1 : ok0)) { Serial.println("# That driver wasn't found"); return; }
  const char *nm = second ? "Bus 1 / second board" : "Bus 0 / main board";
  if (cmd == "s") status(d, nm);
  else if (cmd == "x") diagnose(d, nm);
  else if (cmd == "b") { Serial.println("# buzz 1 s"); buzz(d); }
  else if (cmd == "a") {
    for (uint8_t n = 1; n <= 20; n++) { Serial.printf("# effect %d\n", n); effect(d, n); delay(1000); }
  } else if (cmd[0] == 'e') { int n = cmd.substring(1).toInt(); if (n >= 1 && n <= 123) { Serial.printf("# effect %d\n", n); effect(d, n); } }
  else if (isdigit(cmd[0])) { int n = cmd.toInt(); Serial.printf("# effect %d\n", n); effect(d, n); }
}
