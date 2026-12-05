/*
  RehabSense v7 - firmware for the custom PCB (rehabsense-main + rehabsense-second)
  = v6 with the PCB pin map and the PCB's own EMG front end. Behaviour is unchanged:
  calibration, rep counting, FC1-FC6, FT1-FT4, AP1-AP2, GP1-GP3, AT1-AT4 and
  Bluetooth LE (team protocol, see BLE_PROTOCOL.md).

  One sketch, two boards (pins.h picks by the board selected in the IDE):
    XIAO_ESP32S3        -> the PCB:        I2C0 GPIO5/6, I2C1 GPIO7/8 (FFC to the second board),
                                           biceps EMG GPIO9 (Tri-Electrode2), triceps GPIO3 (Tri-Electrode1), LED GPIO21
    ESP32S3 Dev Module  -> the breadboard: exactly v6 (I2C0 GPIO8/9, I2C1 GPIO17/18, MyoWare ENV GPIO4)

  What changed from v6:
    pins.h      board select + PCB pin map (read from the KiCad PCB pad nets)
    emgdsp.*    NEW: 1 kHz sampling of both PCB EMG channels -> 20 Hz HP -> 60 Hz notch
                -> rectify -> 5 Hz LP envelope. The PCB outputs raw EMG, not an envelope.
    emg.*       reads that envelope on the PCB, the MyoWare directly on the breadboard
    emgtest.*   reports ampref, raw clipping, triceps, and the EMG_ENV_GAIN for your board
    params.h    EMG DSP constants and EMG_ENV_GAIN
    calib.cpp   one warning message
    this file   banner with the bus map, pin-accurate messages, status LED

  Arduino IDE, PCB:  board "XIAO_ESP32S3", USB CDC On Boot: Enabled (the XIAO has
                     only native USB; with it disabled the Serial Monitor stays blank).
                     PSRAM can stay disabled. Default partition scheme.
  Arduino IDE, breadboard: as v6 (ESP32S3 Dev Module, UART port, USB CDC On Boot: Disabled).
  Serial Monitor 115200. Type ? for commands. First run on a new board: hm, h1u, h1f, then e.
  Libraries: SparkFun BMI270 Arduino Library, Adafruit DRV2605 Library, NimBLE-Arduino 2.x.

  Status LED (PCB): slow blink = waiting to calibrate, solid = calibrated and running,
  fast blink = IMU fault.
*/

#include <Wire.h>
#include "rs_log.h"
#include "pins.h"
#include "params.h"
#include "imu.h"
#include "emg.h"
#include "haptic.h"
#include "sampler.h"
#include "calib.h"
#include "rep.h"
#include "comms.h"
#include "autopause.h"
#include "pace.h"
#include "progress.h"
#include "ble.h"
#include "emgdsp.h"

static void led(bool on) {
  if (PIN_LED < 0) return;
  digitalWrite(PIN_LED, (on != LED_ACTIVE_LOW) ? HIGH : LOW);
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) delay(10);   // native USB: give the monitor a moment
  delay(300);
  if (PIN_LED >= 0) { pinMode(PIN_LED, OUTPUT); led(true); }
  Log.println("\n# RehabSense v7 (v6 on the custom PCB: FC1-FC6, FT1-FT4, AP1-AP2, GP1-GP3, AT1-AT4)");
  Log.printf("# Board: %s\n", RS_BOARD_NAME);
  Log.printf("# I2C0 GPIO%d/%d: upper-arm IMU + haptic #1 | I2C1 GPIO%d/%d: forearm IMU + haptic #2\n",
             PIN_I2C1_SDA, PIN_I2C1_SCL, PIN_I2C2_SDA, PIN_I2C2_SCL);
  Log.printf("# EMG: %s\n", emg_source_name());

  imu_begin();                       // also starts both I2C buses
  while (!haptic_begin(Wire, &Wire1)) {
    Log.printf("DRV2605L #1 not found at 0x5A on GPIO%d/%d. Check solder joints on U5 and +VMOT...\n",
               PIN_I2C1_SDA, PIN_I2C1_SCL);
    delay(1000);
  }
  if (haptic_second_ok()) Log.printf("# Haptic driver #2 found on GPIO%d/%d: both motors active\n", PIN_I2C2_SDA, PIN_I2C2_SCL);
  else Log.printf("# Haptic driver #2 NOT found at 0x5A on GPIO%d/%d: running with one motor\n", PIN_I2C2_SDA, PIN_I2C2_SCL);
  emg_begin();
#if RS_EMG_SRC == RS_EMG_RAW
  {
    Log.printf("# EMG front end: CH1 (Tri-Electrode1, GPIO%d) sits at %.0f mV, CH2 (Tri-Electrode2, GPIO%d) at %.0f mV (expect ~1500 = ampref)\n",
               emg_ch_gpio(0), emgdsp_dc_mv(0), emg_ch_gpio(1), emgdsp_dc_mv(1));
    Log.printf("# EMG scoring channel: CH%d (Tri-Electrode%d). Type ec1 / ec2 to change, then recalibrate.\n",
               emgScoreCh + 1, emgScoreCh + 1);
    float dc = emgdsp_dc_mv(emgScoreCh);
    if (dc < 500 || dc > 2500)
      Log.printf("# WARNING: CH%d EMG is not centred on ampref. Bridge PWR_EN%d and the %s jumper, check 3VA = 3.0 V.\n",
                 emgScoreCh + 1, emgScoreCh + 1, emg_ch_jumper(emgScoreCh));
  }
#endif
  comms_begin();
  prog_begin();                      // [AT1] saved target from earlier sessions
  ble_begin();                       // Bluetooth: advertise as "RehabSense"
  Log.println(imuForeAbsent ? "# Upper IMU and haptic #1 OK (forearm IMU missing: bench mode)" : "# Upper IMU, forearm IMU and haptic driver OK");
  comms_help();

  pinMode(PIN_BUTTON, INPUT_PULLUP);  // BOOT button starts calibration

  haptic_play(HP_TICK);              // startup tick = haptics work
  haptic_wait(300);
  sampler_reset();
  // No calibration at boot: the user may still be putting the sleeve on or
  // opening the Serial Monitor. Calibration starts on "c" or the BOOT button.
}

static bool paceActive = false;      // [GP1] restart the beat cycle whenever counting resumes

// BOOT button, debounced: true once per press
static bool buttonPressed() {
  static bool last = HIGH;
  static uint32_t changedAt = 0;
  bool now = digitalRead(PIN_BUTTON);
  if (now != last && millis() - changedAt > 30) {
    changedAt = millis();
    last = now;
    return now == LOW;
  }
  return false;
}

void loop() {
  comms_poll();
  sampler_tick();
  ble_poll(false);                   // commands from the app / session viewer

  bool btn = buttonPressed();
  // BOOT: resumes an auto-pause [AP2]; otherwise starts calibration
  if (btn && !ap_paused()) { haptic_play(HP_TICK); calibrate(); return; }

  if (!calibrated) {                 // waiting for the user
    led((millis() / 500) % 2);       // slow blink
    static uint32_t lastNote = 0;
    if (millis() - lastNote > 4000) {
      Log.println("# Waiting to calibrate. Put the sleeve on, sit comfortably, then type c (or press BOOT).");
      lastNote = millis();
    }
    return;
  }

  static bool faultShown = false;   // Bluetooth FAULT event on each change
  if (!imuOk != faultShown) { faultShown = !imuOk; ble_fault(faultShown); }
  if (!imuOk) {
    led((millis() / 100) % 2);       // fast blink
    static uint32_t lastWarn = 0, lastCue = 0;
    if (millis() - lastWarn > 1000) { Log.println("# FAULT: IMU read failed"); lastWarn = millis(); }
    if (millis() - lastCue > 5000)  { haptic_play(HP_FAULT); lastCue = millis(); }
    return;
  }
  led(true);
  if (ap_update(btn)) { paceActive = false; return; }   // [AP1] paused: no counting, beats or live data
  rep_update();

  // [AT2] Session just ended: update and save the target for next time
  static bool wasDone = false;
  if (sessionDone && !wasDone) prog_session_end(reps, repsAtTarget, partials, fatigueStopCount > 0);
  wasDone = sessionDone;

  // [GP1] Guided pace runs only while curls are being counted
  bool active = !resting && !sessionDone;
  if (active && !paceActive) pace_reset();
  paceActive = active;
  if (active) pace_update();

  comms_print_live();
}
