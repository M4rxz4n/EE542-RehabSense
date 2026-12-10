# RehabSense v9 (8 Dec 2026)

v9 is **v8's firmware, reorganised**, plus the **on-device repetition
classifier from `rehabsense_v6_ml`**, running in shadow mode.

- Everything the patient feels and every Bluetooth byte matches v8: the same
  pins, EMG front end, demo thresholds, calibration, rep counting, FC1–FC6,
  FT1–FT4, AP1–AP2, GP1–GP3, AT1–AT4, 9 dBm transmit power and team protocol.
  A host test checks this (below).
- New: after every counted or passive rep, the sleeve prints the model's
  verdict next to its own rule-based one. It also adds three commands, `m`,
  `m?` and `mt`. The app shows the verdicts.
- `final/firmware-pcb/rehabsense_v8/` is untouched. To go back, flash it.

## Flash

Arduino IDE, PCB: board **XIAO_ESP32S3**, **USB CDC On Boot: Enabled**, default
partition scheme. Breadboard: **ESP32S3 Dev Module**, UART port, USB CDC On
Boot: Disabled. Open `rehabsense_v9.ino` and keep the folder named
`rehabsense_v9`, because the IDE compiles everything under `src/` automatically.
Libraries are the same as v8: SparkFun BMI270, Adafruit DRV2605 and
NimBLE-Arduino 2.x. Keep the battery switch OFF whenever USB is plugged in.

At boot, after the command list, look for:

```
# ML model rehabsense_model_SIMULATED-ab3fdbfc49, 5 classes, self-test on 5 embedded reps
# ML   clean     -> clean     p=0.99  ... us  OK
  ... (one line per class)
# ML self-test PASS: 5/5 match, worst ... us per rep (budget 20000 us)
# ML shadow mode on: logs a verdict per rep, changes nothing the patient feels. Command m toggles.
```

The banner now reads `# RehabSense v9 (...)`. Calibrate as usual (`c`): the
saved target from earlier sessions is kept.

## The ML classifier (shadow mode)

A gradient-boosted tree model (300 trees, 26 features) labels each rep
**clean, momentum, passive, shoulder or trunk**. It only reports:

```
# REP 4  peak=92.0 deg  duration=4.1 s  rom=100  tempo=100 (ok)  score=80  FLAGGED  flags=SHOULDER  biceps=88%
#   [FC4] Your upper arm moved 41 deg: keep your elbow by your side and sit tall (-20).
# ML rep 4: shoulder 100%  rules=SHOULDER  agree  412 us
#   Set 1: 4 of 10
```

| Command | What it does |
|---|---|
| `m`  | verdicts on/off (on at boot) |
| `m?` | model id, boot self-test, how many reps agreed with the rules since boot, worst time per rep |
| `mt` | run the self-test again |

The app can send all three from its Developer tab (**On-device ML** card).

**Be careful with the verdicts.** The model was trained on simulated reps
shaped like the ESP-IDF firmware's signals, not on this sleeve. It gets the
nearest equivalents: elbow angle and velocity, the EMG envelope as a fraction
of the calibrated maximum, upper-arm tilt and turn rate, the [FC1] activation
flag, and a trunk-lean estimate from both IMUs. Median frequency is sent as
missing, and the trees take their trained missing-value branch. The PCB's raw
1 kHz EMG could supply it later. The rules have no separate trunk check, so a
`trunk` verdict always shows `differ`. Collect real sessions and check the
agreement before letting the model change anything a patient feels.

**The rep window.** The model's feature extractor starts a rep at the last
sample at or below 10°, which is how it was trained. v8 starts reps at 25°,
finishes them below 20°, and a straight arm often reads 12–30°, so that
look-back could run ~12 s into idle samples. v9 restarts the extractor at each
rep with at most 1 s of pre-roll, trimmed to the last sample below the
firmware's finish angle. A rep longer than the extractor's 12.8 s buffer gets
`# ML rep N: no verdict (rep longer than the 12.8 s model window)`. The
generated model files are used exactly as `rehabsense_v6_ml` shipped them.

**Cost** (PCB build): +80 KB flash, +26 KB RAM, mostly the model tables, the
self-test's embedded reps and the rep buffer. A rep takes well under 1 ms to
classify, once, when the arm comes back down.

## Layout

```
rehabsense_v9.ino        setup() / loop() -> src/app
src/app/                 app.cpp (start-up order, main loop, session step), version.h
src/config/              pins.h, params.h / params.cpp (v8 values)
src/core/                rs_log (Serial + BLE Messages tee), quat (Madgwick)
src/sensors/             imu (fusion, angle, tilt, trunk), emg, emgdsp (PCB 1 kHz envelope), sampler (100 Hz tick)
src/feedback/            haptic (two DRV2605L), pace (guided pace)
src/session/             calib, rep (state machine, sets, rests), score, fatigue, autopause, progress (adaptive target)
src/link/                ble (protocol), ble_link (NimBLE plumbing), rs_proto (wire format), console (typed commands)
src/diag/                emgtest (e, er, erb)
src/ml/                  ml (shadow-mode glue), model/ (generated model, feature extractor, self-test)
test/host/               v8/v9 equivalence test (run.sh) and its mutation check (mutate.py)
```

## What changed from v8, file by file

| v8 | v9 | Change |
|---|---|---|
| `rehabsense_v8.ino` | `rehabsense_v9.ino` + `src/app/app.cpp` | `setup()`/`loop()` split into named steps (banner, haptics, EMG report; calibration wait, IMU fault, progress, pace) in v8's exact order. `app_session_step()` is the testable control step. Adds `ml_begin()` and `ml_tick()` |
| `rep.cpp` | `src/session/rep.cpp` | Per-rep measurements in one `RepTrack` struct. The 250-line `rep_update()` is now one function per state plus `finishRep` → `reportCountedRep` → `checkFatigue` → `advanceSet`. ML hooks at rep start/end/abort. Unused `restCuePlayed` removed |
| `comms.*` | `src/link/console.*` | Renamed. The command if-chain is now a table of whole-word commands plus argument families (`t100`, `er10`, `tx-6`, `h1u`). Same replies; adds `m`, `m?`, `mt` and their help line |
| `ble.cpp` | `src/link/ble.cpp` + `ble_link.cpp` | Split: what the bytes mean (state mapping, frames, events, commands) vs NimBLE (GATT table, callbacks, queues, transmit power). Two `-Wvolatile` warnings fixed; the deprecated `svc->start()` call is kept (older NimBLE needs it), with its warning silenced |
| `imu.cpp` | `src/sensors/imu.cpp` | Adds `foreTiltDeg` and `trunkDeg` (ML input only, from v6_ml). `imu_save_upper_pose()` also stores the forearm's pose |
| `calib.cpp`, `params.h` | same names | The straight-arm limits (35°/s, 10°) are named constants in `params.h` |
| `emgdsp.cpp` | same name | `-Wvolatile` warning fixed (no behaviour change) |
| — | `src/ml/*`, `sync_ml.sh` | New, from `rehabsense_v6_ml` (see above) |
| everything else | moved under `src/` | Include paths only |

v8 compiled with 5 warnings in its own files; v9 compiles with none.

## How it was checked

**Compiled, not yet run on the board.** `./verify_build.sh` builds all three
configurations with the real ESP32-S3 toolchain (esp32 core 3.3.12,
NimBLE-Arduino 2.5.2) and `--warnings all`:

| Build | Flash | RAM |
|---|---|---|
| XIAO ESP32S3, PCB (raw EMG) | 722,100 B (21%) | 76,316 B (23%) |
| XIAO ESP32S3, MyoWare on EXTERN1 | 719,008 B (21%) | 66,060 B (20%) |
| ESP32S3 Dev Module, breadboard | 748,609 B (57%) | 66,356 B (20%) |

**Same behaviour as v8, by test.** `test/host/run.sh` compiles v8's and v9's
real session code on a laptop: rep counting, scoring, fatigue, auto-pause,
guided pace, adaptive target, the command parser, the main loop's control step
and, for v9, the ML module. Only the hardware is replaced, by recorders. The
script replays 27 scripted sessions (about 790 reps) through both. The sessions
cover clean sets, every form fault, values just either side of each v8
threshold, fatigue stops, partial streaks, auto-pause and resume, the app's
stop and skip-rest, IMU faults and every typed command. Every printed line,
haptic cue and BLE event, with its timestamp, comes out identical, except for
the `# ML` lines, with ML on or off. The ML self-test passes 5/5 on the host
too. `test/host/mutate.py` makes 7 small deliberate behaviour changes to copies
of v9 (a threshold, a timing, a missing command, the loop order, the fatigue
order, an event field, ML touching a sensor value); the test catches every one.

Not covered by that test, so reviewed line by line instead: NimBLE, the IMU
and EMG drivers, calibration's blocking steps and the EMG test. Apart from the
changes in the table above, these are v8's code with new include paths.

## First run on the board

1. Boot: v9 banner, the bus map, both motors, the ML self-test PASS line.
2. `hm`, `h1u`, `h1f`, then `e`, as for v8.
3. `c` to calibrate, then a few curls: each REP (or NOT COUNTED) line is
   followed by one `# ML` line.
4. `m?`: the agreement count goes up with each rep. `m` turns the verdicts off,
   and the session carries on exactly the same.
5. In the app's Session tab, the rep table gains an **ML** column.

## Retraining the model

This copy differs from `final/firmware-pcb/rehabsense_v9` in one way: a switch,
`RS_ML_COLLECT`, in `src/ml/ml.h`.

- `0` (the default, for the demo): the code is exactly v9's.
- `1`: the sleeve also prints the model's 26 inputs after each rep, for training.

Follow `../../ml/README.md`. `python train.py --install` there writes
`src/ml/model/rehab_ml_model.c`; then upload the sketch and look for
`# ML self-test PASS: 5/5`.

## For after the demo

v8's note still applies: put the stricter v7 thresholds back for real patient
use, or tune them from logged sets. The ML agreement numbers from those sets
are the evidence for whether the model is worth more than a second opinion.
