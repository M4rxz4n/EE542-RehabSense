// ml.cpp - shadow-mode glue between the v9 firmware and the generated model.
// See ml.h for what shadow mode does and does not change. Ported from
// rehabsense_v6_ml/ml.cpp; the differences are the rep window (below) and
// "no verdict" reasons.
//
// Signal mapping. The model was designed against the ESP-IDF firmware's
// 50 Hz analysis signals; this is what each input is here:
//
//   model input   v9 sketch                      notes
//   -----------   ----------------------------   ------------------------------
//   angle_deg     angleDeg                       same 0 = straight-arm pose
//   vel_dps       velDeg                         both low-passed at 5 Hz
//   env           emgPct / 100                   1.0 = calibrated max. The PCB's
//                                                firmware envelope (or MyoWare
//                                                ENV), capped at 1.5 by emg.cpp
//   dev_deg       upperTiltDeg                   gravity tilt, not full rotation
//   trunk_deg     trunkDeg                       imu.cpp, same rule as fusion.c's
//                                                common_mode_deg
//   gyro_dps      upperGyroDeg                   same
//   act           emgOn                          same [FC1] detector
//   mdf_hz        NaN                            no median-frequency estimate yet
//                                                (the PCB's raw 1 kHz EMG could
//                                                give one). The trees route NaN
//                                                down their trained missing branch
//
// Rates: the sketch runs at 100 Hz, the model at 50 Hz, so every second tick
// is used. velDeg and the EMG envelope are already smoothed well below 25 Hz.
//
// The rep window. The model's extractor starts a rep at the last sample at or
// below 10 deg before the rise (RML_FINISH_DEG, as in training). v8 starts reps
// at 25 deg and finishes them below 20 deg, and a straight arm often reads
// 12-30 deg, so that walk-back could run back ~12 s through idle samples. Here
// the extractor is restarted at every rep with at most 1 s of pre-roll, itself
// trimmed to the last sample below the firmware's own finish angle. The
// generated files are used exactly as synced; only what is fed to them changes.
#include <Arduino.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
#include "../core/rs_log.h"
#include "ml.h"
#include "../sensors/imu.h"
#include "../sensors/emg.h"
#include "../config/params.h"
#include "model/rehab_ml.h"

static_assert((int)SAMPLE_HZ == 2 * (int)RML_FS_HZ,
              "ml.cpp decimates by 2: the sketch must run at twice the model's rate");

namespace {

constexpr uint8_t  DECIM = 2;
constexpr int      PREROLL = (int)RML_FS_HZ;          // 1 s of model-rate samples
constexpr uint32_t GAP_MS = 100;                      // a longer gap between ticks = loop was elsewhere
constexpr int      SELFTEST_CASES = 5;                // embedded reps in rehab_ml_selftest_impl.h

// Pre-roll: the last second of samples, so a rep's window includes its start.
rml_sample_t pre[PREROLL];
int      preN = 0, preHead = 0;                       // count, next write index
uint32_t lastPushMs = 0;

rml_result_t res;                                     // latched result for the rep in progress
bool     inRep = false;
int      repSamples = 0;                              // samples fed to the extractor this rep
uint8_t  phase = 0;
uint32_t worstUs = 0;
int      nScored = 0, nAgree = 0;
int      selftestOk = -1;
const char *noVerdictWhy = "rep window not captured";
#if RS_ML_COLLECT
float lastF[RML_N_FEATURES];                          // the features behind the latched result

void printFeatures(const char *who, const char *rules) {
  const int half = RML_N_FEATURES / 2;
  for (int part = 0; part < 2; part++) {
    char b[190];
    int n = part == 0 ? snprintf(b, sizeof b, "# MLF1 %s rules=%s v=", who, rules)
                      : snprintf(b, sizeof b, "# MLF2 %s v=", who);
    for (int i = part * half; i < (part + 1) * half; i++) {
      const char *sep = i == part * half ? "" : ",";
      if (isnan(lastF[i])) n += snprintf(b + n, sizeof b - n, "%snan", sep);
      else                 n += snprintf(b + n, sizeof b - n, "%s%.5g", sep, lastF[i]);
    }
    Log.println(b);
  }
}
#endif

void runSelftest() {
  inRep = false; res.valid = 0;                       // the self-test resets the extractor
  selftestOk = rml_selftest();
  rml_reset();
  phase = 0;
}

rml_sample_t sampleNow() {
  rml_sample_t s;
  s.angle_deg = angleDeg;
  s.vel_dps   = velDeg;
  s.env       = emgPct / 100.0f;
  s.dev_deg   = upperTiltDeg;
  s.trunk_deg = trunkDeg;
  s.gyro_dps  = upperGyroDeg;
  s.act       = emgOn ? 1.0f : 0.0f;
  s.mdf_hz    = NAN;
  return s;
}

const rml_sample_t &preAt(int k) {                    // k = 0 oldest .. preN-1 newest
  return pre[(preHead - preN + k + PREROLL) % PREROLL];
}

// Does the rule-based verdict name the same thing the model does?
bool agrees(const char *cls, bool counted, bool swing, bool shoulder) {
  if (!strcmp(cls, "passive"))  return !counted;
  if (!counted)                 return false;
  if (!strcmp(cls, "momentum")) return swing;
  if (!strcmp(cls, "shoulder")) return shoulder;
  if (!strcmp(cls, "clean"))    return !swing && !shoulder;
  return false;                 // trunk: the rules have no separate trunk check
}

}  // namespace

bool mlOn = true;

// Where the generated self-test's ESP_LOGI lands (see model/rehab_ml_selftest_arduino.c).
extern "C" void rml_log_printf(const char *tag, const char *fmt, ...) {
  (void)tag;
  char b[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  Log.printf("# ML %s\n", b);
}

void ml_begin() {
  rml_reset();
  runSelftest();
  Log.printf("# ML shadow mode %s: logs a verdict per rep, changes nothing the patient feels. Command m toggles.\n",
             mlOn ? "on" : "off");
#if RS_ML_COLLECT
  Log.println("# ML training data on: prints the model's inputs after each rep (RS_ML_COLLECT in ml.h). Set it back to 0 for a demo.");
#endif
}

void ml_tick() {
  if (!mlOn) return;
  if (++phase < DECIM) return;
  phase = 0;
  uint32_t now = millis();
  if (preN && now - lastPushMs > GAP_MS) preN = 0;    // paused, calibrating or resting elsewhere: stale
  lastPushMs = now;
  rml_sample_t s = sampleNow();
  pre[preHead] = s;
  preHead = (preHead + 1) % PREROLL;
  if (preN < PREROLL) preN++;
  if (inRep) { rml_push(&s); repSamples++; }
}

void ml_rep_start() {
  res.valid = 0;
  inRep = false;
  if (!mlOn) return;
  // Start the window at the last pre-roll sample below the finish angle (the
  // end of the rest before this rep), or the oldest one if there is none.
  const float finishDeg = P.start_deg - P.hyst_deg;
  int from = 0;
  for (int k = preN - 1; k >= 0; k--)
    if (preAt(k).angle_deg < finishDeg) { from = k; break; }
  rml_reset();
  for (int k = from; k < preN; k++) rml_push(&preAt(k));
  repSamples = preN - from;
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
  if (!mlOn || !inRep) { inRep = false; noVerdictWhy = "rep window not captured"; return; }
  inRep = false;
  float f[RML_N_FEATURES];
  uint32_t t0 = micros();
  if (rml_rep_end(0.0f, f)) {                         // mdf_ref unused: no MDF estimate yet
    res.cls = rml_predict(f, res.proba);
    res.valid = 1;
#if RS_ML_COLLECT
    memcpy(lastF, f, sizeof lastF);
#endif
  } else {
    noVerdictWhy = repSamples > RML_RING ? "rep longer than the 12.8 s model window" : "rep too short";
  }
  res.us = micros() - t0;
  if (res.us > worstUs) worstUs = res.us;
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
    Log.printf("# ML %s: no verdict (%s)\n", who, noVerdictWhy);
    return;
  }
  const char *cls = rml_class_name(res.cls);
  bool ok = agrees(cls, counted, swing, shoulder);
  nScored++;
  if (ok) nAgree++;
  Log.printf("# ML %s: %s %.0f%%  rules=%s  %s  %lu us\n", who, cls, res.proba[res.cls] * 100.0f,
             rules, ok ? "agree" : "differ", (unsigned long)res.us);
#if RS_ML_COLLECT
  printFeatures(who, rules);
#endif
  res.valid = 0;
}

void ml_set_enabled(bool on) {
  mlOn = on;
  ml_rep_abort();
  preN = 0;
  Log.printf("# ML shadow mode %s\n", mlOn ? "on" : "off");
}

void ml_status() {
  Log.printf("# ML model %s, %d classes, shadow mode %s\n", rml_model_id(), rml_n_classes(),
             mlOn ? "on" : "off");
  if (selftestOk >= 0)
    Log.printf("# ML self-test at boot: %d/%d match\n", selftestOk, SELFTEST_CASES);
  Log.printf("# ML this boot: %d reps scored, %d agree with the rules, worst %lu us per rep\n",
             nScored, nAgree, (unsigned long)worstUs);
  Log.println("# ML inputs: no median frequency yet (sent as missing)");
}

void ml_selftest() {
  bool wasInRep = inRep;
  runSelftest();
  if (wasInRep) Log.println("# ML (the rep in progress gets no verdict: the self-test reset the window)");
}
