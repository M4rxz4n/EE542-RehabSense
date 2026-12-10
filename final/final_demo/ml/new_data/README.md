# Put new training files here

| File | Where it comes from | Trains |
|---|---|---|
| `training-P1-....txt` | Dashboard: **Download training log** | sleeve model |
| any sleeve log, `.txt` or `.log` | Serial Monitor, with `RS_ML_COLLECT 1` | sleeve model |
| `.json` | Dashboard: **Export progress** | recordings model |
| `.json` | Phone app: **Progress**, export | recordings model, plus the sleeve model if recorded with `RS_ML_COLLECT 1` |

In the phone app, save each block as its own session with the label as its Note (`shoulder`).

Labels come from the dashboard's training panel. For any other log, start the file name with
the label, and the whole file gets it: `shoulder_1.txt`, `clean_monday.txt`.
The labels are clean, momentum, passive, shoulder and trunk.

To keep people apart, use a folder each: `new_data/P2/shoulder_1.txt`.

Use P1, P2 and so on, not names: this folder is in the git repo.
