// ml.h - on-device repetition-quality classifier, in shadow mode.
//
// The model (src/ml/model, generated from the team's scikit-learn pipeline and
// copied in by sync_ml.sh) labels every repetition clean, momentum, passive,
// shoulder or trunk. In shadow mode it only reports: one "# ML" line per rep,
// next to the rule-based verdict. Counting, scoring, haptics and every
// Bluetooth byte are exactly v8's, so nothing the patient feels or the app's
// counts depend on it until it has been checked against real reps.
//
// Printed lines (Serial Monitor and BLE Messages 000A; the app parses them):
//   # ML rep 4: shoulder 100%  rules=SHOULDER  agree  412 us
//   # ML not counted: passive 97%  rules=PASSIVE  agree  380 us
//   # ML rep 5: no verdict (rep longer than the 12.8 s model window)
//
// Hooks, all from the 100 Hz loop:
//   ml_tick()         every tick while counting (decimated to the model's 50 Hz)
//   ml_rep_start()    ST_REST -> ST_RISING
//   ml_rep_end()      arm back below the finish angle (before the [FC2] check)
//   ml_report(...)    once the rep is counted or rejected as passive
//   ml_rep_abort()    partial, timeout, stall, reset, stop, pause
#pragma once
#include <stdint.h>

extern bool mlOn;            // command m toggles (on at boot)

void ml_begin();             // model id + embedded self-test; call at the end of setup()
void ml_tick();
void ml_rep_start();
void ml_rep_end();
void ml_rep_abort();
// repNo: the rep number as printed on the REP line (0 for a rep that was not counted).
// counted=false means rejected by [FC2] passive. swing/shoulder/drop: the rule flags.
void ml_report(int repNo, bool counted, bool swing, bool shoulder, bool drop);
void ml_set_enabled(bool on);  // command m
void ml_status();              // command m?
void ml_selftest();            // command mt
