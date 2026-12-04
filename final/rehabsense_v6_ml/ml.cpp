// ml.cpp - shadow-mode glue between rehabsense_v6 and the generated model.
// See ml.h for what shadow mode does and does not change.
//
// Signal mapping. The model was designed against the ESP-IDF firmware's
// 50 Hz analysis signals; this is what each input is in this sketch:
//
//   model input   v6 sketch                      notes
//   -----------   ----------------------------   ------------------------------
//   angle_deg     angleDeg                       same 0 = straight-arm pose
//   vel_dps       velDeg                         both low-passed at 5 Hz
//   env           emgPct / 100                   1.0 = calibrated max. MyoWare
//                                                ENV, not RMS of raw EMG, and
//                                                capped at 1.5 by emg.cpp
//   dev_deg       upperTiltDeg                   gravity tilt, not full rotation
//                                                (no magnetometer either way)
//   trunk_deg     trunkDeg                       added to imu.cpp, same rule as
//                                                fusion.c's common_mode_deg
//   gyro_dps      upperGyroDeg                   same
//   act           emgOn                          same [FC1] detector
//   mdf_hz        NaN                            MyoWare ENV has no raw EMG, so
//                                                no median frequency. The trees
//                                                route NaN down their trained
//                                                missing-value branch
//
// The rates differ (100 Hz here, 50 Hz in the model): every second tick is
// pushed. velDeg and emgMv are already smoothed well below 25 Hz.
#include <Arduino.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
#include "rs_log.h"
#include "ml.h"
#include "imu.h"
#include "emg.h"
#include "params.h"
#include "src/ml/rehab_ml.h"

static_assert((int)SAMPLE_HZ == 2 * (int)RML_FS_HZ,
              "ml.cpp decimates by 2: the sketch must run at twice the model's rate");
static constexpr uint8_t DECIM = 2;

bool mlOn = true;

static rml_result_t res;            // latched result for the rep in progress
static bool     inRep = false;
static uint8_t  phase = 0;
static uint32_t worstUs = 0;
static int      nScored = 0, nAgree = 0;
static int      selftestOk = -1, selftestN = 0;

// Where the generated self-test's ESP_LOGI lands (see src/ml/rehab_ml_selftest_arduino.c).
extern "C" void rml_log_printf(const char *tag, const char *fmt, ...) {
  (void)tag;
  char b[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  Log.printf("# ML %s\n", b);
}

static void runSelftest() {
  inRep = false; res.valid = 0;     // the self-test resets the extractor
  selftestOk = rml_selftest();
  selftestN = 5;
  rml_reset();
  phase = 0;
}

void ml_begin() {
  rml_reset();
  runSelftest();
  Log.printf("# ML shadow mode %s: logs a verdict per rep, changes nothing the patient feels. Command m toggles.\n",
             mlOn ? "on" : "off");
}

void ml_tick() {
  if (!mlOn) return;
  if (++phase < DECIM) return;
  phase = 0;
  rml_sample_t s;
  s.angle_deg = angleDeg;
  s.vel_dps   = velDeg;
  s.env       = emgPct / 100.0f;
  s.dev_deg   = upperTiltDeg;
  s.trunk_deg = trunkDeg;
  s.gyro_dps  = upperGyroDeg;
  s.act       = emgOn ? 1.0f : 0.0f;
  s.mdf_hz    = NAN;
  rml_push(&s);
}

void ml_rep_start() {
  res.valid = 0;
  inRep = false;
  if (!mlOn) return;
  rml_rep_begin();
  inRep = true;
}

void ml_rep_abort() {
  rml_rep_abort();
  res.valid = 0;
  inRep = false;
}

void ml_rep_end() {
  res.valid = 0;
  if (!mlOn || !inRep) { inRep = false; return; }
  inRep = false;
  float f[RML_N_FEATURES];
  uint32_t t0 = micros();
  if (rml_rep_end(0.0f, f)) {       // mdf_ref unused: there is no MDF on this sleeve
    res.cls = rml_predict(f, res.proba);
    res.valid = 1;
  }
  res.us = micros() - t0;
  if (res.us > worstUs) worstUs = res.us;
}

// Does the rule-based verdict name the same thing the model does?
static bool agrees(const char *cls, bool counted, bool swing, bool shoulder) {
  if (!strcmp(cls, "passive"))  return !counted;
  if (!counted)                 return false;
  if (!strcmp(cls, "momentum")) return swing;
  if (!strcmp(cls, "shoulder")) return shoulder;
  if (!strcmp(cls, "clean"))    return !swing && !shoulder;
  return false;                 // trunk: the v6 rules have no trunk check
}

void ml_report(int repNo, bool counted, bool swing, bool shoulder, bool drop) {
  if (!mlOn) return;
  char rules[40];
  if (!counted) snprintf(rules, sizeof rules, "PASSIVE");
  else if (!swing && !shoulder && !drop) snprintf(rules, sizeof rules, "clean");
  else snprintf(rules, sizeof rules, "%s%s%s%s%s",
                swing ? "SWING" : "", swing && (shoulder || drop) ? "+" : "",
                shoulder ? "SHOULDER" : "", shoulder && drop ? "+" : "",
                drop ? "DROP" : "");
  char who[16];
  if (counted) snprintf(who, sizeof who, "rep %d", repNo);
  else         snprintf(who, sizeof who, "not counted");
  if (!res.valid) {
    Log.printf("# ML %s: no verdict (rep window not captured)\n", who);
    return;
  }
  const char *cls = rml_class_name(res.cls);
  bool ok = agrees(cls, counted, swing, shoulder);
  nScored++;
  if (ok) nAgree++;
  Log.printf("# ML %s: %s %.0f%%  rules=%s  %s  %lu us\n", who, cls, res.proba[res.cls] * 100.0f,
             rules, ok ? "agree" : "differ", (unsigned long)res.us);
  res.valid = 0;
}

void ml_status() {
  Log.printf("# ML model %s, %d classes, shadow mode %s\n", rml_model_id(), rml_n_classes(),
             mlOn ? "on" : "off");
  if (selftestOk >= 0)
    Log.printf("# ML self-test at boot: %d/%d match\n", selftestOk, selftestN);
  Log.printf("# ML this boot: %d reps scored, %d agree with the rules, worst %lu us per rep\n",
             nScored, nAgree, (unsigned long)worstUs);
  Log.println("# ML inputs: no median frequency on the MyoWare ENV path (sent as missing)");
}

void ml_selftest() { runSelftest(); }
