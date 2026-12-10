"""
Real data - import the sessions saved by the RehabSense app and train on them.

  python -m rsml.real_data import --src "~/Desktop/DataSet" --out data/real
  python -m rsml.real_data train  --data data/real --out models_real

WHAT THE SAVED SESSIONS CONTAIN (one folder per session)
  samples.csv   time_s, angle_deg, emg (0-100+ % of calibrated max), ~17-20 Hz
  reps.csv      one row per counted rep / partial, with the firmware's verdict
  session.json  the same plus per-rep flags (shoulder, momentum, drop), the
                session's therapist settings (target angle, tempo window) and
                calibration
  There is NO IMU channel in the saved file - only angle and EMG. So the model
  here uses the angle + EMG features only (19 of the 28).

WHERE THE LABELS COME FROM
  There is no staged ground truth in these files, so the labels are the
  firmware's own decisions:
    form_flagged   counted, but shoulder / swing / drop flagged (from the IMU)
    low_biceps     not counted: biceps activation too low (passive-looking lift)
    partial_range  not counted: did not reach the peak line
    clean          counted, no form flag
  The interesting question is form_flagged: those flags came from the IMU,
  which the model never sees. If angle + EMG can still recognise them, the EMG
  carries the compensation signal - the core claim of the PRD.

HOW IT'S EVALUATED
  Leave-one-session-out: train on all sessions but one, test on the one left
  out, repeat for every session. All recordings look like one volunteer, so
  this measures "does it work on a new day", not "on a new person".
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import joblib
import numpy as np
import pandas as pd
from sklearn.ensemble import RandomForestClassifier
from sklearn.linear_model import LogisticRegression
from sklearn.metrics import classification_report, confusion_matrix, f1_score
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from . import config as C
from .features import FEATURES, extract_features
from .live import LiveRepScorer

REAL_CLASSES = ["clean", "form_flagged", "low_biceps", "partial_range"]

# features computable from angle + EMG (no IMU, no MDF in the saved files)
ANGLE_FEATURES = ["peak_angle", "rom_ratio", "rest_angle", "tempo_s", "conc_s", "ecc_s",
                  "conc_ecc_ratio", "n_pushes", "peak_vel", "log_jerk"]
EMG_FEATURES = ["env_peak", "env_mean_move", "effort_per_deg", "env_lead_s",
                "env_conc_frac", "env_vel_corr", "act_frac"]
REAL_FEATURES = ANGLE_FEATURES + EMG_FEATURES

POST_ROLL_S = 0.5     # keep a little after the event so the return is complete


# ---------------------------------------------------------------------------
# Import
# ---------------------------------------------------------------------------
def load_session(folder: Path) -> dict:
    s = pd.read_csv(folder / "samples.csv")
    tr = json.loads((folder / "session.json").read_text())["sessions"][0]["trace"]
    has_form = bool(tr["reps"]) and "shoulder" in tr["reps"][0]
    events = []
    for r in tr["reps"]:
        form = [k for k in ("shoulder", "momentum", "drop") if r.get(k)]
        label = ("form_flagged" if form else "clean") if has_form else None
        events.append({"time": float(r["time"]), "kind": "rep", "label": label, "set": r.get("set"),
                       "fw_score": r.get("score"), "fw_flags": "|".join(form),
                       "tempo": r.get("tempo"), "peak_fw": r.get("peak")})
    for p in tr["partials"]:
        label = "low_biceps" if p.get("passive") is not None else (
            "partial_range" if p.get("needed") else None)
        events.append({"time": float(p["time"]), "kind": "partial", "label": label, "set": None,
                       "fw_score": None, "fw_flags": "passive" if p.get("passive") is not None else "needed",
                       "tempo": None, "peak_fw": p.get("peak")})
    events.sort(key=lambda e: e["time"])
    return {"samples": s, "events": events, "target": float(tr["p"]["target"]),
            "tempo_window": (tr["p"]["tempoMin"], tr["p"]["tempoMax"]), "has_form": has_form}


def cut_windows(sess: dict) -> list[tuple[dict, pd.DataFrame]]:
    """Stream the samples through the SAME window builder the live host uses."""
    sc = LiveRepScorer(bundle_path=None, target_angle=sess["target"])
    s = sess["samples"]
    t, a, e = s["time_s"].to_numpy(), s["angle_deg"].to_numpy(float), s["emg"].to_numpy(float) / 100.0
    out, i = [], 0
    for ev in sess["events"]:
        t_end = ev["time"] + POST_ROLL_S
        while i < len(t) and t[i] <= t_end:
            sc.on_features(t[i] * 1e6, a[i], e[i], 0.0, 0.0, None)
            sc.on_imu_derived(t[i] * 1e6, 0.0, 0.0, 0.0, 1.0)   # no IMU in saved files
            i += 1
        w = sc.build_window(t_end)
        sc.last_end = t_end
        if w is not None and len(w) >= 25:
            out.append((ev, w))
    return out


def do_import(src: Path, out: Path, exclude: list[str]):
    src = Path(src).expanduser()
    if not src.exists():
        raise SystemExit(f"Folder not found: {src}\nCheck the path (drag the folder into Terminal to paste it).")
    try:
        list(src.iterdir())
    except PermissionError:
        raise SystemExit(f"macOS is blocking access to {src}.\nOpen System Settings > Privacy & Security > "
                         "Files and Folders (or Full Disk Access), allow Terminal, then reopen Terminal.")
    folders = sorted(p.parent for p in src.rglob("session.json"))
    if not folders:
        raise SystemExit(f"No session.json files found under {src}.\n"
                         "If the folder looks right, macOS may be hiding its contents from Terminal: "
                         "System Settings > Privacy & Security > Files and Folders > Terminal > Desktop Folder.")
    print(f"found {len(folders)} sessions under {src}")
    out.mkdir(parents=True, exist_ok=True)
    W, R, uid = [], [], 0
    for f in folders:
        sid = f.name.split(" ")[0]
        if any(x in f.name for x in exclude):
            print(f"  skip  {f.name}  (excluded)")
            continue
        sess = load_session(f)
        wins = cut_windows(sess)
        for ev, w in wins:
            w = w.copy(); w.insert(0, "rep_uid", uid); W.append(w)
            R.append({"rep_uid": uid, "subject": f"sess{sid}", "session": 1, "set": ev["set"] or 0,
                      "rep": uid, "target_angle": sess["target"], "kind": ev["kind"],
                      "label": ev["label"], "fw_score": ev["fw_score"], "fw_flags": ev["fw_flags"],
                      "fw_tempo": ev["tempo"], "fw_peak": ev["peak_fw"], "folder": f.name})
            uid += 1
        n_lab = sum(1 for ev, _ in wins if ev["label"])
        print(f"  {f.name:45s} {len(wins):3d} windows, {n_lab:3d} labelled"
              + ("" if sess["has_form"] else "  (old firmware: no form flags -> counted reps unlabelled)"))
    pd.concat(W).round(4).to_csv(out / "windows.csv.gz", index=False)
    Rdf = pd.DataFrame(R)
    Rdf.to_csv(out / "reps.csv", index=False)
    (out / "README.json").write_text(json.dumps({"source": "recorded (RehabSense app saved sessions)",
                                                 "classes": REAL_CLASSES, "excluded": exclude}, indent=2))
    print("\nlabels:", Rdf["label"].value_counts(dropna=False).to_dict())


# ---------------------------------------------------------------------------
# Train / evaluate
# ---------------------------------------------------------------------------
def models(seed=0):
    return {
        "logistic_regression": make_pipeline(StandardScaler(), LogisticRegression(
            max_iter=5000, C=0.5, class_weight="balanced")),
        "random_forest_small_mcu": RandomForestClassifier(
            n_estimators=50, max_depth=5, min_samples_leaf=3, class_weight="balanced", random_state=seed),
    }


def featurize(data: Path) -> pd.DataFrame:
    W = pd.read_csv(data / "windows.csv.gz")
    R = pd.read_csv(data / "reps.csv")
    g = dict(tuple(W.groupby("rep_uid")))
    rows = [{"rep_uid": r.rep_uid, **extract_features(g[r.rep_uid], r.target_angle)} for r in R.itertuples()]
    return R.merge(pd.DataFrame(rows), on="rep_uid")


def loso(df, feats, model_name, seed=0):
    """Leave-one-session-out predictions for every labelled rep."""
    pred = pd.Series(index=df.index, dtype=object)
    for s in df["subject"].unique():
        tr, te = df["subject"] != s, df["subject"] == s
        m = models(seed)[model_name].fit(df.loc[tr, feats], df.loc[tr, "label"])
        pred[te] = m.predict(df.loc[te, feats])
    return pred


def plot_confusion(y, p, path, title):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.colors import LinearSegmentedColormap
    cmap = LinearSegmentedColormap.from_list("b", ["#ffffff", "#cce3fd", "#519ced", "#1b64be", "#0e3d7e"])
    cm = confusion_matrix(y, p, labels=REAL_CLASSES)
    norm = cm / np.clip(cm.sum(1, keepdims=True), 1, None)
    fig, ax = plt.subplots(figsize=(6.4, 5.2))
    ax.imshow(norm, cmap=cmap, vmin=0, vmax=1)
    ax.set_xticks(range(4), REAL_CLASSES, rotation=25, ha="right"); ax.set_yticks(range(4), REAL_CLASSES)
    for i in range(4):
        for j in range(4):
            if cm[i, j]:
                ax.text(j, i, f"{cm[i, j]}\n{norm[i, j]:.0%}", ha="center", va="center", fontsize=9,
                        color="white" if norm[i, j] > 0.55 else "#191919")
    ax.set_xlabel("model (angle + EMG only)"); ax.set_ylabel("firmware decision")
    ax.set_title(title, fontsize=10)
    for sp in ax.spines.values():
        sp.set_visible(False)
    fig.tight_layout(); fig.savefig(path, dpi=130); plt.close(fig)


def do_train(data: Path, out: Path):
    out.mkdir(parents=True, exist_ok=True)
    df = featurize(data)
    df.to_csv(data / "features.csv", index=False)
    lab = df[df["label"].isin(REAL_CLASSES)].reset_index(drop=True)
    lab[REAL_FEATURES] = lab[REAL_FEATURES].fillna(0.0)
    print(f"[1] {len(lab)} labelled reps from {lab.subject.nunique()} sessions")
    print(pd.crosstab(lab["subject"], lab["label"]).to_string(), "\n")

    # [2] model comparison + ablation, all leave-one-session-out
    res = {}
    for name in models():
        for fs_name, fs in [("angle+EMG", REAL_FEATURES), ("angle only", ANGLE_FEATURES), ("EMG only", EMG_FEATURES)]:
            p = loso(lab, fs, name)
            res[(name, fs_name)] = {
                "macro_f1": round(f1_score(lab.label, p, average="macro"), 3),
                "form_flagged_f1": round(f1_score(lab.label, p, labels=["form_flagged"], average="macro"), 3),
                "low_biceps_f1": round(f1_score(lab.label, p, labels=["low_biceps"], average="macro"), 3),
            }
    table = pd.DataFrame(res).T
    print("[2] leave-one-session-out results\n" + table.to_string(), "\n")
    table.to_csv(out / "loso_comparison.csv")

    best = "random_forest_small_mcu"
    p = loso(lab, REAL_FEATURES, best)
    rep = classification_report(lab.label, p, labels=REAL_CLASSES, digits=3, zero_division=0)
    print("[3] per-class, held-out sessions, angle+EMG\n" + rep)
    plot_confusion(lab.label, p, out / "confusion_loso.png",
                   "Real data, each session held out in turn (8 sessions, one volunteer)")

    # [4] per-session view - where does it fail?
    per = lab.assign(pred=p).groupby("subject").apply(
        lambda d: pd.Series({"reps": len(d), "agree": round((d.pred == d.label).mean(), 3),
                             "flagged": int((d.label == "form_flagged").sum()),
                             "flagged_caught": int(((d.label == "form_flagged") & (d.pred == "form_flagged")).sum())}),
        include_groups=False)
    print("[4] per held-out session\n" + per.to_string(), "\n")
    per.to_csv(out / "per_session.csv")

    # [5] final model on all labelled data
    m = models()[best].fit(lab[REAL_FEATURES], lab["label"])
    imp = pd.Series(m.feature_importances_, index=REAL_FEATURES).sort_values(ascending=False)
    print("[5] top features (impurity importance):", imp.head(6).round(3).to_dict())
    bundle = {"version": "real-0.1", "trained_utc": pd.Timestamp.now("UTC").isoformat(),
              "data_source": "recorded sessions (angle + EMG only)", "n_reps": len(lab),
              "n_subjects": int(lab.subject.nunique()), "features": REAL_FEATURES,
              "classes": list(m.classes_), "fs_hz": C.FS, "classifier": m, "regressor": None,
              "metrics": {"loso": {f"{k[0]}|{k[1]}": v for k, v in res.items()}}}
    joblib.dump(bundle, out / "rehabsense_rep_model.joblib")
    card = {k: v for k, v in bundle.items() if k not in ("classifier", "regressor")}
    (out / "model_card.json").write_text(json.dumps(card, indent=2, default=str))
    (out / "report.txt").write_text(table.to_string() + "\n\n" + rep + "\n" + per.to_string() + "\n")
    print(f"[6] saved {out/'rehabsense_rep_model.joblib'}")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    i = sub.add_parser("import")
    i.add_argument("--src", required=True)
    i.add_argument("--out", default="data/real")
    i.add_argument("--exclude", nargs="*", default=["simulated patient"],
                   help="folder-name fragments to skip (09 duplicates 08)")
    t = sub.add_parser("train")
    t.add_argument("--data", default="data/real")
    t.add_argument("--out", default="models_real")
    a = ap.parse_args()
    if a.cmd == "import":
        do_import(Path(a.src), Path(a.out), a.exclude)
    else:
        do_train(Path(a.data), Path(a.out))


if __name__ == "__main__":
    main()
