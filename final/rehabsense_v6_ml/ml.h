// ml.h - on-device repetition-quality classifier, in shadow mode.
//
// The model (src/ml, generated from the team's scikit-learn pipeline and
// copied in by sync_ml.sh) classifies every repetition as clean, momentum,
// passive, shoulder or trunk. In shadow mode it only reports: one "# ML" line
// per repetition, next to the rule-based verdict. Counting, scoring, haptics
// and every Bluetooth byte are unchanged, so nothing the patient feels or the
// app shows depends on it until it has been checked against real reps.
//
// Hooks, all from loop() (the 100 Hz control loop):
//   ml_tick()         every 100 Hz tick (decimated to the model's 50 Hz)
//   ml_rep_start()    ST_REST -> ST_RISING
//   ml_rep_end()      arm back below the finish angle (before the FC2 check)
//   ml_report(...)    once the rep is counted or rejected as passive
//   ml_rep_abort()    partial, timeout, stall, reset, pause
#pragma once
#include <stdint.h>

extern bool mlOn;            // command m toggles

void ml_begin();             // model id + embedded self-test; call at the end of setup()
void ml_tick();
void ml_rep_start();
void ml_rep_end();
void ml_rep_abort();
// repNo: the rep number as printed on the REP line (0 for a rep that was not counted).
// counted=false means rejected by [FC2] passive. swing/shoulder/drop: the rule flags.
void ml_report(int repNo, bool counted, bool swing, bool shoulder, bool drop);
void ml_status();            // command m?
void ml_selftest();          // command mt
