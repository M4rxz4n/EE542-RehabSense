// app.cpp - start-up order and the 100 Hz main loop.
//
// v8's rehabsense_v8.ino setup() and loop(), split into named steps. The order
// of every call is v8's; v9 adds ml_begin() at the end of start-up and
// ml_tick() just before rep counting (rehabsense_v6_ml's two hooks).
#include <Arduino.h>
#include <Wire.h>
#include "app.h"
#include "version.h"
#include "../core/rs_log.h"
#include "../config/pins.h"
#include "../config/params.h"
#include "../sensors/imu.h"
#include "../sensors/emg.h"
#include "../sensors/emgdsp.h"
#include "../sensors/sampler.h"
#include "../feedback/haptic.h"
#include "../feedback/pace.h"
#include "../session/calib.h"
#include "../session/rep.h"
#include "../session/autopause.h"
#include "../session/progress.h"
#include "../link/console.h"
#include "../link/ble.h"
#include "../ml/ml.h"

namespace {

bool paceActive = false;             // [GP1] restart the beat cycle whenever counting resumes
bool wasDone = false;                // [AT2] session end seen

// ---- status LED (PCB): slow blink = waiting to calibrate, solid = running, fast blink = IMU fault ----

void led(bool on) {
  if (PIN_LED < 0) return;
  digitalWrite(PIN_LED, (on != LED_ACTIVE_LOW) ? HIGH : LOW);
}

// BOOT button, debounced: true once per press
bool buttonPressed() {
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

// ---- start-up steps ----

void printBanner() {
  Log.println("\n# RehabSense " RS_FW_VERSION " (" RS_FW_SUMMARY ")");
  Log.printf("# Board: %s\n", RS_BOARD_NAME);
  Log.printf("# I2C0 GPIO%d/%d: upper-arm IMU + haptic #1 | I2C1 GPIO%d/%d: forearm IMU + haptic #2\n",
             PIN_I2C1_SDA, PIN_I2C1_SCL, PIN_I2C2_SDA, PIN_I2C2_SCL);
  Log.printf("# EMG: %s\n", emg_source_name());
}

void startHaptics() {
  while (!haptic_begin(Wire, &Wire1)) {
    Log.printf("DRV2605L #1 not found at 0x5A on GPIO%d/%d. Check solder joints on U5 and +VMOT...\n",
               PIN_I2C1_SDA, PIN_I2C1_SCL);
    delay(1000);
  }
  if (haptic_second_ok()) Log.printf("# Haptic driver #2 found on GPIO%d/%d: both motors active\n", PIN_I2C2_SDA, PIN_I2C2_SCL);
  else Log.printf("# Haptic driver #2 NOT found at 0x5A on GPIO%d/%d: running with one motor\n", PIN_I2C2_SDA, PIN_I2C2_SCL);
}

void reportEmgFrontEnd() {
#if RS_EMG_SRC == RS_EMG_RAW
  Log.printf("# EMG front end: CH1 (Tri-Electrode1, GPIO%d) sits at %.0f mV, CH2 (Tri-Electrode2, GPIO%d) at %.0f mV (expect ~1500 = ampref)\n",
             emg_ch_gpio(0), emgdsp_dc_mv(0), emg_ch_gpio(1), emgdsp_dc_mv(1));
  Log.printf("# EMG scoring channel: CH%d (Tri-Electrode%d). Type ec1 / ec2 to change, then recalibrate.\n",
             emgScoreCh + 1, emgScoreCh + 1);
  float dc = emgdsp_dc_mv(emgScoreCh);
  if (dc < 500 || dc > 2500)
    Log.printf("# WARNING: CH%d EMG is not centred on ampref. Bridge PWR_EN%d and the %s jumper, check 3VA = 3.0 V.\n",
               emgScoreCh + 1, emgScoreCh + 1, emg_ch_jumper(emgScoreCh));
#endif
}

// ---- loop steps: each returns true when it handled this tick ----

bool waitingForCalibration() {
  if (calibrated) return false;
  led((millis() / 500) % 2);         // slow blink
  static uint32_t lastNote = 0;
  if (millis() - lastNote > 4000) {
    Log.println("# Waiting to calibrate. Put the sleeve on, sit comfortably, then type c (or press BOOT).");
    lastNote = millis();
  }
  return true;
}

bool imuFault() {
  static bool faultShown = false;    // Bluetooth FAULT event on each change
  if (!imuOk != faultShown) { faultShown = !imuOk; ble_fault(faultShown); }
  if (imuOk) return false;
  led((millis() / 100) % 2);         // fast blink
  static uint32_t lastWarn = 0, lastCue = 0;
  if (millis() - lastWarn > 1000) { Log.println("# FAULT: IMU read failed"); lastWarn = millis(); }
  if (millis() - lastCue > 5000)  { haptic_play(HP_FAULT); lastCue = millis(); }
  return true;
}

// [AT2] Session just ended: update and save the target for next time
void saveProgressAtSessionEnd() {
  if (sessionDone && !wasDone) prog_session_end(reps, repsAtTarget, partials, fatigueStopCount > 0);
  wasDone = sessionDone;
}

// [GP1] Guided pace runs only while curls are being counted
void updatePace() {
  bool active = !resting && !sessionDone;
  if (active && !paceActive) pace_reset();
  paceActive = active;
  if (active) pace_update();
}

}  // namespace

void app_setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) delay(10);   // native USB: give the monitor a moment
  delay(300);
  if (PIN_LED >= 0) { pinMode(PIN_LED, OUTPUT); led(true); }
  printBanner();

  imu_begin();                       // also starts both I2C buses
  startHaptics();
  emg_begin();
  reportEmgFrontEnd();
  console_begin();
  prog_begin();                      // [AT1] saved target from earlier sessions
  ble_begin();                       // Bluetooth: advertise as "RehabSense"
  Log.println(imuForeAbsent ? "# Upper IMU and haptic #1 OK (forearm IMU missing: bench mode)" : "# Upper IMU, forearm IMU and haptic driver OK");
  console_help();
  ml_begin();                        // ML shadow mode: model id + embedded self-test

  pinMode(PIN_BUTTON, INPUT_PULLUP); // BOOT button starts calibration

  haptic_play(HP_TICK);              // startup tick = haptics work
  haptic_wait(300);
  sampler_reset();
  // No calibration at boot: the user may still be putting the sleeve on or
  // opening the Serial Monitor. Calibration starts on "c" or the BOOT button.
}

void app_session_step(bool btn) {
  // BOOT: resumes an auto-pause [AP2]; otherwise starts calibration
  if (btn && !ap_paused()) { haptic_play(HP_TICK); calibrate(); return; }
  if (waitingForCalibration()) return;
  if (imuFault()) return;
  led(true);
  if (ap_update(btn)) { paceActive = false; return; }   // [AP1] paused: no counting, beats or live data
  ml_tick();                         // ML shadow: feed this tick to the rep window
  rep_update();
  saveProgressAtSessionEnd();
  updatePace();
  console_print_live();
}

void app_loop() {
  console_poll();
  sampler_tick();
  ble_poll(false);                   // commands from the app / session viewer
  app_session_step(buttonPressed());
}
