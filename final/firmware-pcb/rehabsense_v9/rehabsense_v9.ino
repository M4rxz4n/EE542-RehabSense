/*
  RehabSense v9 - firmware for the custom PCB (rehabsense-main + rehabsense-second)
  = v8's behaviour, reorganised into src/, plus the on-device repetition-quality
  classifier from rehabsense_v6_ml running in shadow mode (it only reports).

  Everything the patient feels and every Bluetooth byte is v8's: same pins, EMG
  front end, thresholds, calibration, rep counting, FC1-FC6, FT1-FT4, AP1-AP2,
  GP1-GP3, AT1-AT4 and the team BLE protocol. New: one "# ML ..." line per rep,
  and the commands m, m?, mt. See README.md.

  One sketch, two boards (src/config/pins.h picks by the board selected in the IDE):
    XIAO_ESP32S3        -> the PCB:        I2C0 GPIO5/6, I2C1 GPIO7/8 (FFC to the second board),
                                           biceps EMG GPIO9 (Tri-Electrode2), triceps GPIO3 (Tri-Electrode1), LED GPIO21
    ESP32S3 Dev Module  -> the breadboard: I2C0 GPIO8/9, I2C1 GPIO17/18, MyoWare ENV GPIO4

  Arduino IDE, PCB:  board "XIAO_ESP32S3", USB CDC On Boot: Enabled (the XIAO has
                     only native USB; with it disabled the Serial Monitor stays blank).
                     PSRAM can stay disabled. Default partition scheme.
  Arduino IDE, breadboard: ESP32S3 Dev Module, UART port, USB CDC On Boot: Disabled.
  Keep this folder named rehabsense_v9: the IDE compiles everything under src/.
  Serial Monitor 115200. Type ? for commands. First run on a new board: hm, h1u, h1f, then e.
  Libraries: SparkFun BMI270 Arduino Library, Adafruit DRV2605 Library, NimBLE-Arduino 2.x.

  Status LED (PCB): slow blink = waiting to calibrate, solid = calibrated and running,
  fast blink = IMU fault.
*/

#include "src/app/app.h"

void setup() { app_setup(); }
void loop()  { app_loop(); }
