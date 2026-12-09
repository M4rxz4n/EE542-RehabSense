"""
Steps 4-6 - Train, compare against the firmware, evaluate, save.

  python -m rsml.train --data data/sim --out models

WHAT HAPPENS, IN ORDER
  1. Build the feature table (cached to <data>/features.csv).
  2. Lock away TEST subjects. They are never seen until the very end. Splitting
     by SUBJECT, not by repetition, is the most important decision in this file:
     reps from one person look alike, so a random split lets the model "recognise
     the person" and report a score you will never see on a new patient.
  3. On the remaining DEV subjects, run leave-subjects-out cross-validation
     (GroupKFold) for each candidate model AND for the firmware rules.
  4. Pick the candidate with the best mean macro-F1 (every fault class counts
     equally - "clean" being common must not hide a missed "momentum").
  5. Refit the winner on all DEV subjects, evaluate ONCE on TEST subjects.
  6. Train the quality-score regressor (target = therapist rating) the same way.
  7. Save everything the host needs into one bundle + a model card + plots.
"""
from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

import joblib
import numpy as np
import pandas as pd
from scipy.stats import spearmanr
from sklearn.ensemble import (HistGradientBoostingClassifier, HistGradientBoostingRegressor,
                              RandomForestClassifier)
from sklearn.inspection import permutation_importance
from sklearn.linear_model import LogisticRegression
from sklearn.metrics import (accuracy_score, classification_report, confusion_matrix,
                             f1_score, mean_absolute_error)
from sklearn.model_selection import GroupKFold
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from . import config as C
from .features import FEATURES, build_dataset

BUNDLE_VERSION = "1.0.0"


def candidates(seed: int) -> dict:
    """Four model families, from simplest to most flexible. Why each one is
    here is explained in the guide (Step 5)."""
    return {
        "logistic_regression": make_pipeline(
            StandardScaler(), LogisticRegression(max_iter=3000, C=1.0, class_weight="balanced")),
        "random_forest": RandomForestClassifier(
            n_estimators=300, min_samples_leaf=2, class_weight="balanced", n_jobs=-1, random_state=seed),
        "random_forest_small_mcu": RandomForestClassifier(   # small enough to compile into firmware
            n_estimators=15, max_depth=7, min_samples_leaf=3, class_weight="balanced",
            n_jobs=-1, random_state=seed),
        "gradient_boosting": HistGradientBoostingClassifier(
            max_iter=300, learning_rate=0.06, max_leaf_nodes=15, l2_regularization=1.0,
            class_weight="balanced", random_state=seed),
    }


def make_regressor(seed: int):
    return HistGradientBoostingRegressor(max_iter=400, learning_rate=0.05, max_leaf_nodes=15,
                                         l2_regularization=1.0, random_state=seed)


def split_subjects(df: pd.DataFrame, n_test: int, seed: int):
    subs = np.array(sorted(df["subject"].unique()))
    rng = np.random.default_rng(seed)
    test = set(rng.choice(subs, size=n_test, replace=False))
    return df[~df["subject"].isin(test)].copy(), df[df["subject"].isin(test)].copy(), [str(s) for s in sorted(test)]


def cv_compare(dev: pd.DataFrame, seed: int, folds: int) -> pd.DataFrame:
    X, y, g = dev[FEATURES].to_numpy(), dev["label"].to_numpy(), dev["subject"].to_numpy()
    gkf = GroupKFold(n_splits=folds)
    rows = []
    for k, (tr, va) in enumerate(gkf.split(X, y, g)):
        rows.append({"model": "firmware_rules", "fold": k,
                     "macro_f1": f1_score(y[va], dev["fw_label"].to_numpy()[va], average="macro"),
                     "accuracy": accuracy_score(y[va], dev["fw_label"].to_numpy()[va])})
        for name, m in candidates(seed).items():
            m.fit(X[tr], y[tr])
            p = m.predict(X[va])
            rows.append({"model": name, "fold": k,
                         "macro_f1": f1_score(y[va], p, average="macro"),
                         "accuracy": accuracy_score(y[va], p)})
    return pd.DataFrame(rows)


def plot_confusions(y, p_fw, p_ml, path: Path, note: str):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.colors import LinearSegmentedColormap
    cmap = LinearSegmentedColormap.from_list("blue", ["#ffffff", "#cce3fd", "#519ced", "#1b64be", "#0e3d7e"])
    fig, axes = plt.subplots(1, 2, figsize=(13, 5.4))
    for ax, p, title in [(axes[0], p_fw, "Firmware rules"), (axes[1], p_ml, "ML model")]:
        cm = confusion_matrix(y, p, labels=C.CLASSES, normalize="true")
        ax.imshow(cm, cmap=cmap, vmin=0, vmax=1)
        ax.set_xticks(range(len(C.CLASSES)), C.CLASSES, rotation=35, ha="right", fontsize=9)
        ax.set_yticks(range(len(C.CLASSES)), C.CLASSES, fontsize=9)
        for i in range(len(C.CLASSES)):
            for j in range(len(C.CLASSES)):
                if cm[i, j] >= 0.01:
                    ax.text(j, i, f"{cm[i, j]:.0%}", ha="center", va="center", fontsize=8,
                            color="white" if cm[i, j] > 0.55 else "#191919")
        ax.set_xlabel("predicted"); ax.set_ylabel("true (staged) label")
        ax.set_title(f"{title} - macro-F1 {f1_score(y, p, average='macro'):.2f}", fontsize=11)
        for s in ax.spines.values():
            s.set_visible(False)
    fig.suptitle(f"Held-out test subjects, row-normalised  ({note})", fontsize=10, color="#666666")
    fig.tight_layout(); fig.savefig(path, dpi=130); plt.close(fig)


def plot_importance(imp: pd.Series, path: Path, note: str):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    imp = imp.sort_values().tail(15)
    fig, ax = plt.subplots(figsize=(7.5, 5.5))
    ax.barh(imp.index, imp.values, color="#257de0", height=0.6)
    ax.set_xlabel("drop in macro-F1 when this feature is shuffled")
    ax.set_title(f"Which features the model relies on ({note})", fontsize=10)
    ax.grid(axis="x", color="#e5e5e5"); ax.set_axisbelow(True)
    for s in ["top", "right"]:
        ax.spines[s].set_visible(False)
    fig.tight_layout(); fig.savefig(path, dpi=130); plt.close(fig)


def plot_scores(y, fw, ml, path: Path, note: str):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.6), sharey=True)
    for ax, p, title in [(axes[0], fw, "Firmware score"), (axes[1], ml, "ML quality score")]:
        ax.scatter(y, p, s=9, alpha=0.45, color="#257de0", edgecolors="none")
        ax.plot([0, 100], [0, 100], color="#9c9c9c", lw=1, ls="--")
        rho = spearmanr(y, p).statistic
        ax.set_title(f"{title}: Spearman ρ = {rho:.2f}, MAE = {mean_absolute_error(y, p):.1f}", fontsize=10)
        ax.set_xlabel("therapist rating (0-100)")
        ax.set_xlim(0, 100); ax.set_ylim(0, 100)
        for s in ["top", "right"]:
            ax.spines[s].set_visible(False)
    axes[0].set_ylabel("predicted score")
    fig.suptitle(f"Held-out test subjects ({note})", fontsize=10, color="#666666")
    fig.tight_layout(); fig.savefig(path, dpi=130); plt.close(fig)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", default="data/sim")
    ap.add_argument("--out", default="models")
    ap.add_argument("--test-subjects", type=int, default=3)
    ap.add_argument("--folds", type=int, default=5)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--rebuild-features", action="store_true")
    a = ap.parse_args()
    data, out = Path(a.data), Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    src = json.loads((data / "README.json").read_text()).get("source", "unknown") if (data / "README.json").exists() else "real"
    note = "SYNTHETIC data" if "synthetic" in src else "recorded data"

    # 1 ---- features --------------------------------------------------------
    fcache = data / "features.csv"
    if fcache.exists() and not a.rebuild_features:
        df = pd.read_csv(fcache)
    else:
        t0 = time.time()
        df = build_dataset(data)
        df.to_csv(fcache, index=False)
        print(f"[1] features: {len(df)} reps x {len(FEATURES)} features ({time.time()-t0:.1f}s)")
    df[FEATURES] = df[FEATURES].fillna(0.0)
    df = df[df["label"].isin(C.CLASSES)].copy()          # unlabeled reps are ignored
    has_scores = "therapist_score" in df and df["therapist_score"].notna().sum() >= 50

    # 2 ---- subject split ------------------------------------------------------
    dev, test, test_subs = split_subjects(df, a.test_subjects, a.seed)
    print(f"[2] dev subjects: {dev.subject.nunique()}  test subjects (locked): {test_subs}")

    # 3 ---- cross-validated comparison ----------------------------------------------
    cv = cv_compare(dev, a.seed, min(a.folds, dev.subject.nunique()))
    summary = cv.groupby("model")[["macro_f1", "accuracy"]].agg(["mean", "std"]).round(3)
    summary = summary.sort_values(("macro_f1", "mean"), ascending=False)
    print("[3] leave-subjects-out CV on dev subjects:\n" + summary.to_string())
    summary.to_csv(out / "cv_comparison.csv")

    # 4 ---- pick the winner (best ML model, never the rules) ------------------------
    # "One-standard-error rule": among models whose CV score is within one
    # standard deviation of the best, take the SIMPLEST. Differences smaller than
    # the fold-to-fold noise are not real, and simpler models are easier to
    # explain, faster, and (for the small forest) can run on the ESP32.
    ml_only = summary.drop(index="firmware_rules")
    top_mean = ml_only[("macro_f1", "mean")].iloc[0]
    top_std = ml_only[("macro_f1", "std")].iloc[0]
    simplicity = ["logistic_regression", "random_forest_small_mcu", "gradient_boosting", "random_forest"]
    best = next(m for m in simplicity if ml_only.loc[m, ("macro_f1", "mean")] >= top_mean - top_std)
    print(f"[4] best CV = {ml_only.index[0]} ({top_mean:.3f} ± {top_std:.3f}); "
          f"simplest within 1 SD -> selected: {best}")

    # 5 ---- refit on all dev, evaluate once on test ---------------------------------
    clf = candidates(a.seed)[best]
    clf.fit(dev[FEATURES].to_numpy(), dev["label"].to_numpy())
    p_test = clf.predict(test[FEATURES].to_numpy())
    y_test = test["label"].to_numpy()
    fw_test = test["fw_label"].to_numpy()
    rep_ml = classification_report(y_test, p_test, labels=C.CLASSES, digits=3, zero_division=0)
    rep_fw = classification_report(y_test, fw_test, labels=C.CLASSES, digits=3, zero_division=0)
    print("[5] TEST - firmware rules\n" + rep_fw + "\n[5] TEST - ML model\n" + rep_ml)
    plot_confusions(y_test, fw_test, p_test, out / "confusion_test.png", note)

    imp = permutation_importance(clf, test[FEATURES].to_numpy(), y_test, scoring="f1_macro",
                                 n_repeats=8, random_state=a.seed, n_jobs=-1)
    imp_s = pd.Series(imp.importances_mean, index=FEATURES).sort_values(ascending=False)
    imp_s.round(4).to_csv(out / "feature_importance.csv", header=["importance"])
    plot_importance(imp_s, out / "feature_importance.png", note)

    # 5b ---- ablation: does EMG earn its place? ------------------------------------
    # The whole PRD rests on "EMG + IMU beats IMU alone". Test it directly:
    # retrain the same model without the EMG features, and with ONLY them.
    emg = [f for f in FEATURES if f.startswith(("env", "effort", "act_", "mdf"))]
    ablation = {}
    for name, fs in [("all_features", FEATURES),
                     ("imu_only", [f for f in FEATURES if f not in emg]),
                     ("emg_only", emg)]:
        m = candidates(a.seed)[best].fit(dev[fs].to_numpy(), dev["label"].to_numpy())
        ablation[name] = round(float(f1_score(y_test, m.predict(test[fs].to_numpy()), average="macro")), 3)
    print("[5b] ablation (test macro-F1):", ablation)

    # 6 ---- quality score regressor --------------------------------------------------
    reg_metrics, reg_final = None, None
    if has_scores:
        # raw features only (no classifier outputs as inputs) - simple and leak-free
        d_dev, d_test = dev.dropna(subset=["therapist_score"]), test.dropna(subset=["therapist_score"])
        reg = make_regressor(a.seed).fit(d_dev[FEATURES].to_numpy(), d_dev["therapist_score"].to_numpy())
        s_ml = np.clip(reg.predict(d_test[FEATURES].to_numpy()), 0, 100)
        s_y, s_fw = d_test["therapist_score"].to_numpy(), d_test["fw_score"].to_numpy()
        plot_scores(s_y, s_fw, s_ml, out / "score_test.png", note)
        reg_metrics = {
            "ml_mae": round(float(mean_absolute_error(s_y, s_ml)), 2),
            "ml_spearman": round(float(spearmanr(s_y, s_ml).statistic), 3),
            "fw_mae": round(float(mean_absolute_error(s_y, s_fw)), 2),
            "fw_spearman": round(float(spearmanr(s_y, s_fw).statistic), 3),
        }
        print("[6] quality score on TEST:", reg_metrics)
        d_all = df.dropna(subset=["therapist_score"])
        reg_final = make_regressor(a.seed).fit(d_all[FEATURES].to_numpy(), d_all["therapist_score"].to_numpy())
    else:
        print("[6] no therapist_score column (or < 50 rated reps) - skipping the quality-score regressor")

    # 7 ---- final model = refit on ALL subjects, then save -----------------------------
    clf_final = candidates(a.seed)[best].fit(df[FEATURES].to_numpy(), df["label"].to_numpy())

    metrics = {
        "classifier": best,
        "test_subjects": test_subs,
        "test_macro_f1_ml": round(float(f1_score(y_test, p_test, average="macro")), 3),
        "test_macro_f1_firmware": round(float(f1_score(y_test, fw_test, average="macro")), 3),
        "test_accuracy_ml": round(float(accuracy_score(y_test, p_test)), 3),
        "test_accuracy_firmware": round(float(accuracy_score(y_test, fw_test)), 3),
        "regressor": reg_metrics,
        "ablation_test_macro_f1": ablation,
        "cv_summary": {m: {"macro_f1_mean": float(summary.loc[m, ("macro_f1", "mean")]),
                           "macro_f1_std": float(summary.loc[m, ("macro_f1", "std")])}
                       for m in summary.index},
    }
    bundle = {
        "version": BUNDLE_VERSION,
        "trained_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "data_source": src,
        "n_reps": int(len(df)), "n_subjects": int(df.subject.nunique()),
        "features": FEATURES, "classes": list(clf_final.classes_),
        "fs_hz": C.FS, "classifier": clf_final, "regressor": reg_final,
        "metrics": metrics,
    }
    joblib.dump(bundle, out / "rehabsense_rep_model.joblib")
    card = {k: v for k, v in bundle.items() if k not in ("classifier", "regressor")}
    (out / "model_card.json").write_text(json.dumps(card, indent=2))
    (out / "test_report.txt").write_text(
        f"Data: {note}\nTest subjects: {test_subs}\n\nFIRMWARE RULES\n{rep_fw}\nML MODEL ({best})\n{rep_ml}\n"
        f"Quality score: {json.dumps(reg_metrics)}\n")
    print(f"[7] saved {out/'rehabsense_rep_model.joblib'} and model_card.json")


if __name__ == "__main__":
    main()
