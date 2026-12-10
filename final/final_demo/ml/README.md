# Adding training data

```
pip install -r requirements.txt       # once, Python 3.10 or newer
python train.py                       # read new_data/, retrain, print before / after
python train.py --install             # also put a better model into ../firmware
python train.py --restore             # put v9's original model back
```

There are two models. They learn from different files:

| | Sleeve model | Recordings model |
|---|---|---|
| Runs on | the sleeve; the app and dashboard show its verdicts | a laptop only |
| Labels | clean, momentum, passive, shoulder, trunk | clean, form_flagged, low_biceps, partial_range |
| Trained on so far | 65 real reps from one person, plus variations | our 10 recorded sessions (185 labelled reps) |
| Learns from | training logs, recorded as below | saved sessions exported from the app or dashboard |

**For the demo, the sleeve model is the one that matters.**

**Installed now:** a model trained on 65 real reps plus synthetic variations. See
`data/sleeve_reps/README.md` for its scores and limits. `train.py --install` replaces it with one built
on v9's original model and your new logs, so compare the two reports first.

## Recording data for the sleeve model

1. In `../firmware/rehabsense_v9/src/ml/ml.h`, set `RS_ML_COLLECT` to `1` and upload.
   Each rep now also prints the 26 numbers the model saw.
2. Open the dashboard, connect, and calibrate.
3. Under **Record ML training data**, enter the person (P1, P2...) and choose what the next
   reps will be, for example **Shoulder**. Do 10 of them. Change the label, do the next 10.
   If one goes wrong, press **Discard last rep**.
4. Press **Download training log** and move the file into `new_data/`.
5. Run `python train.py`. If it says **Worth installing: yes**, run it with `--install`.
6. Set `RS_ML_COLLECT` back to `0`, upload, and check for `ML self-test PASS: 5/5`.

**How much:** it starts training at 40 labelled reps with at least 8 of each label used.
Aim for 3 or more people doing 10 to 20 of each of the five labels, over 2 or more sessions.
Stage the faults gently and on purpose, and never push anyone into pain.

**What "worth installing" means:** the new model is tested on people (or recordings) it was not
trained on. It must clearly beat the current one there and still pass the sleeve's self-test.

## How the sleeve model is retrained

The code that trained v9's model is not in the repo, so it can't be refitted from scratch.
`sleeve_model/sleeve.py` keeps its 300 trees and adds new ones that correct it on your reps.
It always starts from the original (`sleeve_model/base/`), so nothing builds up between runs.

## What's here

| Path | What it is |
|---|---|
| `new_data/` | Drop new files here |
| `train.py` | The one command |
| `sleeve_model/` | The on-device model: the original, the trainer, and `out/` with the latest result |
| `data/recordings/` | The saved sessions. New ones are added as 11, 12... |
| `data/real/`, `models_real/` | Those sessions cut into reps, and the recordings model with its report |
| `rsml/` | The team's original ML pipeline, unchanged |

The synthetic-data model and its C export stay in `final/ml`. v9 can't run that one.
