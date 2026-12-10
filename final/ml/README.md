# RehabSense ML: learned repetition quality

A machine-learning second opinion for every repetition the sleeve counts. The firmware stays authoritative for the count, the score and the haptic cues (PRD 5.9). The model adds:

* **a label** for each rep, with a confidence value
* **a 0–100 quality score** (only when therapist ratings are available to train on)

The full step-by-step explanation, covering every decision, feature and result, is in the team guide:
**[RehabSense ML: Step-by-Step Guide](https://claude.ai/artifact/8ebopK2jx4aApEGfFrF1fj)**. A PDF or Markdown copy can be exported from the guide's menu into this folder.

---

## What's in this folder

| Path | What it is |
|---|---|
| `rsml/` | The ML pipeline: simulator, real-data importer, features, firmware-rule baseline, training, live scorer, C export |
| `tests/` | End-to-end tests (`python -m pytest -q tests`) |
| `models/` | Model trained on **synthetic** data (28 features: angle + EMG + IMU), with its report, CV table and plots |
| `models_real/` | Model trained on **our recorded sessions** (17 features: angle + EMG only), with its report and plots |
| `firmware_export/` | The synthetic-data model compiled to C for the ESP32-S3 (51.5 kB), checked against Python |
| `data/recordings/` | The 10 saved sessions from the RehabSense app (`samples.csv`, `reps.csv`, `session.json` each) |
| `data/real/` | Those recordings cut into per-rep windows (what training reads) |

The live integration with the host is in `final/python`. There, `rehab_client.py --ml` scores every rep, using a copy of the runtime part of `rsml/` and both model bundles in `rsml_models/`.

---

## Results

### On our recorded sessions (one volunteer, 8 sessions, 185 labelled reps)

Labels are the firmware's own decisions (no staged ground truth yet). Each session was held out in turn and tested on a model trained on the others.

| Inputs | Macro-F1 | form_flagged F1 | low_biceps F1 |
|---|---|---|---|
| Angle + EMG (selected) | 0.70 | 0.75 | 0.57 |
| Angle only | 0.54 | 0.73 | 0.00 |
| EMG only | 0.48 | 0.54 | 0.68 |

* The model agrees with the firmware on **78%** of reps.
* **Form flags are visible from the angle alone.** Flagged reps were fast swings, and removing EMG costs only 0.02. This data does **not** yet show that EMG detects compensation, the PRD's central claim.
* **EMG is essential for the low-biceps check.** That is partly circular, since the firmware made that decision from EMG.
* **Limits:** 40 of the 46 flagged reps come from sessions 04 and 07. The EMG scale varies about 4× between sessions. Session 09 duplicates 08 and is excluded.

### On synthetic data (12 simulated subjects, 3 held out)

| | Firmware rules | ML model |
|---|---|---|
| Macro-F1 (6 classes) | 0.64 | 0.90 |
| Momentum reps caught | 5% | 91% |
| Quality score vs. rating (Spearman ρ) | 0.52 | 0.84 |

These numbers only show the pipeline works end to end: the simulator was written by us, so a model beating rules on it partly reflects our own assumptions.

---

## How to run it

Python 3.10+:
```bash
cd final/ml
pip install -r requirements.txt
```

**Our recordings** (about 30 s):
```bash
python -m rsml.real_data import --src data/recordings --out data/real
python -m rsml.real_data train  --data data/real --out models_real
```

**Synthetic pipeline** (about 1 min; `data/sim` is regenerated, not stored in git):
```bash
python -m rsml.simulate --out data/sim
python -m rsml.train    --data data/sim --out models
python -m rsml.replay   --subject S01 --session 2     # rehearse the live code path
python -m rsml.export_c                               # compile to C and verify
python -m pytest -q tests
```

**Live, with the sleeve or its simulator** (from `final/python`):
```bash
python3 rehab_client.py --sim --speed 20 --start --ml                       # simulator
python3 rehab_client.py --start --ml --target-angle 90                      # real sleeve
```
Keep `--target-angle` equal to the device's target angle.

---

## What would make the result real

1. **Save the IMU signals in the session export.** Today the app saves only angle and EMG, so the 9 IMU features can't be used on real data.
2. **Record staged sessions.** For example, 5 clean, 5 shoulder hike, 5 passive and 5 partial reps per set, with a `protocol.csv` saying which block was which (guide, Step 3). Labels that don't come from the firmware let the model be compared against the firmware, instead of only imitating it.

## ML inside the phone app (`models_mobile/`, `rsml/mobile.py`)

The Flutter app scores every rep on the phone and shows `ML: <label> · <confidence>%`
under each row of the Session tab's rep table (tap a row for the reason).

- **Model:** same random forest and 17 angle + EMG features as `models_real/`, retrained
  with one change so Dart can reproduce it exactly: velocity is smoothed with a 9-point
  moving average instead of SciPy's Butterworth filter. Leave-one-session-out macro-F1
  **0.694** (agreement 79.5%), the same as the SciPy version (0.70).
- **App code:** `final/app/lib/ml/` (`rep_features.dart` = port of `rsml/mobile.py`,
  `rep_model.g.dart` = generated forest, `ml_scorer.dart` = live scorer).
  `SessionState` feeds it every FeatureFrame and every rep event; a rep is scored 0.5 s
  after its event. Verdicts are stored in `mlByAtUs`, next to `repRows`, so saved
  sessions and RepRow are unchanged. Passive swings advance the window but get no verdict.
- **Parity test:** `final/app/test/ml_parity_test.dart` runs 12 real reps from the
  recordings through the Dart code and checks features and probabilities against Python.

Retrain and re-export after recording more sessions:

    python -m rsml.mobile train  --src data/recordings --out models_mobile
    python -m rsml.mobile export --app ../app
    cd ../app && flutter test test/ml_parity_test.dart
