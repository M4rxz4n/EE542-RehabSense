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
    !         prefix any command to send it to bus 1 (second board), e.g. !b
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
  if (ok0) { Serial.println("# Start-up buzz on bus 0..."); buzz(drv0); }
  Serial.println("# Commands: b, 1..9, e<n>, a; prefix ! for bus 1");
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
  if (cmd == "b") { Serial.println("# buzz 1 s"); buzz(d); }
  else if (cmd == "a") {
    for (uint8_t n = 1; n <= 20; n++) { Serial.printf("# effect %d\n", n); effect(d, n); delay(1000); }
  } else if (cmd[0] == 'e') { int n = cmd.substring(1).toInt(); if (n >= 1 && n <= 123) { Serial.printf("# effect %d\n", n); effect(d, n); } }
  else if (isdigit(cmd[0])) { int n = cmd.toInt(); Serial.printf("# effect %d\n", n); effect(d, n); }
}
