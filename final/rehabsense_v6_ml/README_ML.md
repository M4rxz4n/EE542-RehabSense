# rehabsense_v6_ml: v6 firmware + on-device ML (shadow mode)

`rehabsense_v6` with the team's repetition-quality classifier running on the
sleeve. The model is a gradient-boosted tree (300 trees, 26 features). It labels
each repetition as **clean, momentum, passive, shoulder or trunk**.

**Shadow mode:** the model only reports. Rep counting, scores, haptics and
every Bluetooth byte are exactly as in v6. After each rep, one extra line goes
to the Serial Monitor and to the BLE Messages characteristic:

```
# ML rep 4: shoulder 100%  rules=SHOULDER  agree  412 us
# ML not counted: passive 97%  rules=PASSIVE  agree  380 us
```

## Build

Same as v6: Arduino IDE, board **ESP32S3 Dev Module**, UART port,
**USB CDC On Boot: Disabled**, partition scheme Huge APP if needed. The
libraries are the same as v6, with nothing new to install. Open
`rehabsense_v6_ml.ino`, and keep the folder named `rehabsense_v6_ml`. The IDE
compiles `src/ml/` automatically.

At boot, after the command list, you should see:

```
# ML model rehabsense_model_SIMULATED-ab3fdbfc49, 5 classes, self-test on 5 embedded reps
...
# ML self-test PASS: 5/5 match, worst ... us per rep (budget 20000 us)
# ML shadow mode on: logs a verdict per rep, changes nothing the patient feels. Command m toggles.
```

If it says FAIL, the model and feature extractor are out of step. Run
`./sync_ml.sh` and rebuild.

## Commands

| Command | What it does |
|---|---|
| `m`  | shadow mode on/off (on by default) |
| `m?` | model id, boot self-test result, how many reps the model agreed with the rules on, worst time per rep |
| `mt` | run the self-test again |

## What changed from rehabsense_v6

| File | Change |
|---|---|
| `ml.h`, `ml.cpp` | New. Map v6 signals to the model inputs, decimate 100 Hz to 50 Hz, latch the verdict, print the `# ML` line |
| `src/ml/` | Generated model, feature extractor and self-test, copied from `../firmware/main/ml/` by `sync_ml.sh`. `rehab_ml_selftest_arduino.c` (hand-written) sends the self-test output to Serial |
| `imu.h`, `imu.cpp` | New `trunkDeg` (and `foreTiltDeg`). The forearm's straight-arm pose is saved alongside the upper arm's |
| `rep.cpp` | Hooks: start at rep start, classify at rep end, report after the REP or NOT COUNTED line, abort on partial/timeout/stall/reset/pause |
| `comms.cpp` | Commands `m`, `m?`, `mt` |
| `rehabsense_v6_ml.ino` | Renamed. `ml_begin()` at the end of setup, `ml_tick()` before `rep_update()` |
| `sync_ml.sh` | Re-copies the model after a re-export |

Cost: about 70 KB more flash (43 KB of model tables plus 26 KB of the self-test's embedded
reps) and about 23 KB more RAM (the rep-window buffer). It takes well under
1 ms per rep, once, when the arm comes back down.

## Signal mapping, and why to be careful with the verdicts

The model was trained on **simulated** reps shaped like the ESP-IDF firmware's
signals. v6 feeds it the nearest equivalents:

| Model input | v6 signal | Note |
|---|---|---|
| angle | `angleDeg` | same |
| velocity | `velDeg` | both low-passed at 5 Hz |
| EMG envelope | `emgPct / 100` | ENV output, not RMS of raw EMG. Capped at 150% |
| upper-arm deviation | `upperTiltDeg` | gravity tilt, not full rotation |
| trunk | `trunkDeg` | new. Same rule as `fusion.c`'s common-mode rotation |
| upper-arm gyro | `upperGyroDeg` | same |
| EMG active | `emgOn` | same [FC1] detector |
| median frequency | missing (NaN) | the ENV pin has no raw EMG. The trees take their trained missing-value branch |

The v6 rules have no trunk check, so a rep the model calls `trunk` always
shows `differ`. Collect real sessions and look at the `m?` agreement before
letting the model change anything a patient feels.

## After a model re-export

```
./sync_ml.sh      # copies ../firmware/main/ml/ into src/ml/
```

Then rebuild and check the boot self-test line.
