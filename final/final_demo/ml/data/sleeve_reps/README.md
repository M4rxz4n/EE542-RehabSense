# Sleeve model, 9 Dec 2026

**Installed in the firmware:** `rehabsense_real65_synth1950-a0182fa7ae`

Trained on 65 real reps from one person (P1), 1,950 synthetic variations of them, and variations of the
five self-test reps. Each variation changes speed, range, biceps level, arm tilt and timing, with added noise.

| Tested on real reps held back from training | Old model | New model |
|---|---|---|
| Five blocks, each held back in turn | 60% | 86% |
| Train on the first half of each label, test on the second | 58% | 77% |

With arm tilt shifted by 8 degrees (a different fit or calibration) it gets about 75%.

Limits: one person, one session, and each label done in one stretch. It has not been tested on anyone else.

- Labels: from the names the session was saved under. Reps 1-20 clean, 21-30 shoulder, 31-40 trunk, 41-53 momentum, 54-77 passive.
- 12 reps left out: 10 with large Bluetooth gaps, and 2 marked passive that were real lifts (54, 55).
- The recording firmware was not on the sleeve, so the inputs were rebuilt from the 20 Hz log with the sleeve's own code.
  Trunk, turn rate, peak angle, timing-shape and frequency inputs are not used: they could not be rebuilt
  reliably, and the elbow angle was stuck at 150 degrees for every trunk rep.

Go back to the old model: `python train.py --restore`. Retrain this one: `python sleeve_model/live_log/train_live_log.py`.
