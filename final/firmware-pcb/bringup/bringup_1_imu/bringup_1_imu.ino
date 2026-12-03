/*
  RehabSense PCB bring-up 1: IMU (Andy's step 2)

  Board: XIAO_ESP32S3, USB CDC On Boot: Enabled. Serial Monitor or Plotter at 115200.
  Library: SparkFun BMI270 Arduino Library.

  1. Scans both I2C buses and lists every address that answers.
     Bus 0 (GPIO5/6) should show 0x68 (BMI270) and 0x5A (DRV2605L).
     Bus 1 (GPIO7/8) should show nothing until the second board is on the FFC
     (then 0x69 and 0x5A).
  2. Starts every BMI270 it finds and prints accel (g) and gyro (deg/s) at 20 Hz,
     in Serial Plotter format.
  What to check: flat on the bench, az is about +1.00 and the gyro reads about 0.
  Tip the board 90 degrees and the 1 g should move to ax or ay. Rotate it and the gyro should move.
  Type 's' to rescan.
*/
#include <Wire.h>
#include "SparkFun_BMI270_Arduino_Library.h"
#include "board_pins.h"

BMI270 imu0, imu1;
bool ok0 = false, ok1 = false;

static void scan(TwoWire &bus, const char *name) {
  Serial.printf("# %s:", name);
  int n = 0;
  for (uint8_t a = 1; a < 127; a++) {
    bus.beginTransmission(a);
    if (bus.endTransmission() == 0) { Serial.printf(" 0x%02X", a); n++; }
  }
  Serial.println(n ? "" : " nothing answers");
}

static bool startImu(BMI270 &dev, TwoWire &bus, const char *name) {
  for (uint8_t addr : {BMI2_I2C_PRIM_ADDR, BMI2_I2C_SEC_ADDR}) {
    bus.beginTransmission(addr);
    if (bus.endTransmission() != 0) continue;
    int8_t rc = dev.beginI2C(addr, bus);
    Serial.printf("# %s BMI270 at 0x%02X: %s (rc %d)\n", name, addr, rc == BMI2_OK ? "STARTED" : "answers but FAILED to start", rc);
    return rc == BMI2_OK;
  }
  Serial.printf("# %s BMI270: not found\n", name);
  return false;
}

static void bringUp() {
  scan(Wire,  "Bus 0 (GPIO5 SDA / GPIO6 SCL)");
  scan(Wire1, "Bus 1 (GPIO7 SDA / GPIO8 SCL)");
  ok0 = startImu(imu0, Wire,  "Bus 0 / main-board");
  ok1 = startImu(imu1, Wire1, "Bus 1 / second-board");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  pinMode(LED, OUTPUT);
  Wire.begin(SDA0, SCL0, 400000);
  Wire1.begin(SDA1, SCL1, 400000);
  Serial.println("\n# RehabSense bring-up 1: IMU");
  bringUp();
}

void loop() {
  if (Serial.available() && Serial.read() == 's') bringUp();
  static uint32_t last = 0;
  if (millis() - last < 50) return;
  last = millis();
  digitalWrite(LED, (millis() / 500) % 2);
  if (ok0 && imu0.getSensorData() == BMI2_OK) {
    auto &d = imu0.data;
    Serial.printf("ax:%.2f ay:%.2f az:%.2f gx:%.1f gy:%.1f gz:%.1f", d.accelX, d.accelY, d.accelZ, d.gyroX, d.gyroY, d.gyroZ);
  } else if (ok0) Serial.print("main_read_error:1");
  if (ok1 && imu1.getSensorData() == BMI2_OK) {
    auto &d = imu1.data;
    Serial.printf(" ax2:%.2f ay2:%.2f az2:%.2f gx2:%.1f gy2:%.1f gz2:%.1f", d.accelX, d.accelY, d.accelZ, d.gyroX, d.gyroY, d.gyroZ);
  }
  if (ok0 || ok1) Serial.println();
}
