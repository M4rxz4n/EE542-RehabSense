"""
The phone-app version of the recordings model, and the reference the Dart port
is checked against.

WHY A SEPARATE VERSION
  The Flutter app cannot run scikit-learn or SciPy. So the model that runs in
  the app is retrained on features that use only arithmetic Dart reproduces
  exactly: the same 17 angle + EMG features as rsml.real_data, with ONE change:
  the 5 Hz Butterworth (scipy filtfilt) on velocity is replaced by a centred
  9-point moving average. Everything else is plain loops.

  Every function here has a twin in final/app/lib/ml/rep_features.dart, written
  line by line against this file. `python -m rsml.mobile export` writes the
  trained forest to Dart AND a golden test with real reps, so `flutter test`
  proves the two agree.

  python -m rsml.mobile train  --src data/recordings --out models_mobile
  python -m rsml.mobile export --model models_mobile/rehabsense_mobile_model.joblib \
                               --app ../app
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import joblib
import numpy as np
import pandas as pd
from sklearn.ensemble import RandomForestClassifier
from sklearn.metrics import classification_report, f1_score

from .real_data import ANGLE_FEATURES, EMG_FEATURES, REAL_CLASSES, load_session

FS = 50.0
START_ANGLE = 15.0
PRE_ROLL_S = 0.6
POST_ROLL_S = 0.5
ACT_THR = 0.08
MA_HALF = 4                      # centred 9-point moving average
FEATURES = ANGLE_FEATURES + EMG_FEATURES   # 17, same order as the recordings model


# ---------------------------------------------------------------------------
# Window builder: frames (t seconds, angle deg, envelope 0..1) -> 50 Hz window
# ---------------------------------------------------------------------------
def interp(x: float, xs: list[float], ys: list[float]) -> float:
    """np.interp for one point (xs ascending), written so Dart can copy it."""
    n = len(xs)
    if x <= xs[0]:
        return ys[0]
    if x >= xs[n - 1]:
        return ys[n - 1]
    lo, hi = 0, n - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if xs[mid] <= x:
            lo = mid
        else:
            hi = mid
    if xs[hi] == xs[lo]:
        return ys[hi]
    f = (x - xs[lo]) / (xs[hi] - xs[lo])
    return ys[lo] + f * (ys[hi] - ys[lo])


def build_window(ts: list[float], angles: list[float], envs: list[float],
                 t_end: float, last_end: float):
    """Frames since the previous rep ended, up to t_end, resampled to 50 Hz.
    Start = last frame below the 15 deg start line before the peak, minus a
    0.6 s pre-roll. Returns (angle[], env[]) or None."""
    idx = [i for i in range(len(ts)) if last_end < ts[i] <= t_end]
    if len(idx) < 10:
        return None
    t = [ts[i] for i in idx]
    a = [angles[i] for i in idx]
    e = [envs[i] for i in idx]
    i_pk = 0
    for i in range(1, len(a)):
        if a[i] > a[i_pk]:
            i_pk = i
    start_i = 0
    for i in range(i_pk, -1, -1):
        if a[i] < START_ANGLE:
            start_i = i
            break
    t_start = max(t[start_i] - PRE_ROLL_S, t[0])
    n = int(math.floor((t_end - t_start) * FS + 1e-9))
    if n < 25:
        return None
    grid = [t_start + k / FS for k in range(n)]
    return [interp(x, t, a) for x in grid], [interp(x, t, e) for x in grid]


# ---------------------------------------------------------------------------
# The 17 features
# ---------------------------------------------------------------------------
def gradient(x: list[float]) -> list[float]:
    n = len(x)
    if n < 2:
        return [0.0] * n
    g = [0.0] * n
    g[0] = x[1] - x[0]
    g[n - 1] = x[n - 1] - x[n - 2]
    for i in range(1, n - 1):
        g[i] = (x[i + 1] - x[i - 1]) / 2.0
    return g


def moving_average(x: list[float], half: int = MA_HALF) -> list[float]:
    n = len(x)
    out = [0.0] * n
    for i in range(n):
        lo, hi = max(0, i - half), min(n, i + half + 1)
        s = 0.0
        for j in range(lo, hi):
            s += x[j]
        out[i] = s / (hi - lo)
    return out


def count_peaks(x: list[float], thr: float) -> int:
    c = 0
    for i in range(1, len(x) - 1):
        if x[i] > x[i - 1] and x[i] >= x[i + 1] and x[i] > thr:
            c += 1
    return c


def total(x) -> float:
    """Plain left-to-right sum. (Python 3.12's sum() compensates rounding,
    Dart's loop doesn't; this keeps the two bit-identical.)"""
    s = 0.0
    for v in x:
        s += v
    return s


def median(x: list[float]) -> float:
    s = sorted(x)
    n = len(s)
    return s[n // 2] if n % 2 else (s[n // 2 - 1] + s[n // 2]) / 2.0


def pearson(x: list[float], y: list[float]) -> float:
    n = len(x)
    if n <= 3:
        return 0.0
    mx, my = total(x) / n, total(y) / n
    sxx = total((v - mx) * (v - mx) for v in x)
    syy = total((v - my) * (v - my) for v in y)
    if sxx <= 0 or syy <= 0:
        return 0.0
    sxy = total((x[i] - mx) * (y[i] - my) for i in range(n))
    return sxy / math.sqrt(sxx * syy)


def features(ang: list[float], env: list[float], target: float) -> dict:
    n = len(ang)
    fs = FS
    vel = moving_average([g * fs for g in gradient(ang)])
    i_pk = 0
    for i in range(1, n):
        if ang[i] > ang[i_pk]:
            i_pk = i
    peak = ang[i_pk]
    pre = max(3, int(0.3 * fs))
    rest = median(ang[:pre])

    vmax = max(abs(v) for v in vel)
    vthr = 0.10 * max(vmax, 1e-6)
    moving = [i for i in range(n) if abs(vel[i]) > vthr]
    i_on = moving[0] if moving else 0
    i_off = moving[-1] if moving else n - 1
    i_pk = min(max(i_pk, i_on), i_off)

    f = {}
    f["peak_angle"] = peak
    f["rom_ratio"] = peak / target
    f["rest_angle"] = rest
    f["tempo_s"] = (i_off - i_on) / fs
    f["conc_s"] = (i_pk - i_on) / fs
    f["ecc_s"] = (i_off - i_pk) / fs
    f["conc_ecc_ratio"] = f["conc_s"] / max(f["ecc_s"], 1 / fs)

    up = [max(v, 0.0) for v in vel[i_on:i_pk + 1]]
    down = [max(-v, 0.0) for v in vel[i_pk:i_off + 1]]
    f["n_pushes"] = float(max(1, count_peaks(up, vthr)) + max(1, count_peaks(down, vthr)))
    f["peak_vel"] = vmax
    jerk = [g * fs for g in gradient([g * fs for g in gradient(vel)])]
    D = max(f["tempo_s"], 0.2)
    A = max(peak - rest, 1.0)
    jsum = 0.0
    for i in range(i_on, i_off + 1):
        jsum += jerk[i] * jerk[i]
    f["log_jerk"] = math.log(jsum / fs * (D * D * D * D * D) / (A * A) + 1e-9)

    move_env = env[i_on:i_off + 1]
    f["env_peak"] = max(env)
    f["env_mean_move"] = total(move_env) / len(move_env)
    f["effort_per_deg"] = total(move_env) / fs / A * 100.0
    i_act = n - 1
    for i in range(n):
        if env[i] > ACT_THR:
            i_act = i
            break
    f["env_lead_s"] = (i_on - i_act) / fs
    tot = total(move_env) + 1e-9
    f["env_conc_frac"] = total(env[i_on:i_pk + 1]) / tot
    f["env_vel_corr"] = pearson(up, env[i_on:i_pk + 1])
    f["act_frac"] = sum(1 for v in move_env if v > ACT_THR) / len(move_env)
    return {k: float(f[k]) for k in FEATURES}


# ---------------------------------------------------------------------------
# Dataset from the saved sessions, streamed exactly like the app will
# ---------------------------------------------------------------------------
def session_windows(folder: Path):
    sess = load_session(folder)
    s = sess["samples"]
    ts = s["time_s"].astype(float).tolist()
    an = s["angle_deg"].astype(float).tolist()
    en = (s["emg"].astype(float) / 100.0).tolist()
    out, last_end = [], -1e18
    for ev in sess["events"]:
        t_end = ev["time"] + POST_ROLL_S
        w = build_window(ts, an, en, t_end, last_end)
        frames = [(ts[i], an[i], en[i]) for i in range(len(ts)) if last_end < ts[i] <= t_end]
        last_end = t_end
        if w is not None:
            out.append((ev, w, sess["target"], frames))
    return out


def build_dataset(src: Path, exclude=("simulated patient",)):
    rows = []
    for folder in sorted(p.parent for p in Path(src).expanduser().rglob("session.json")):
        if any(x in folder.name for x in exclude):
            continue
        sid = "sess" + folder.name.split(" ")[0]
        for ev, (a, e), target, frames in session_windows(folder):
            if ev["label"] not in REAL_CLASSES:
                continue
            rows.append({"subject": sid, "label": ev["label"], "target": target,
                         "event_t": ev["time"], **features(a, e, target), "_frames": frames})
    return pd.DataFrame(rows)


def make_model(seed=0):
    return RandomForestClassifier(n_estimators=50, max_depth=5, min_samples_leaf=3,
                                  class_weight="balanced", random_state=seed)


def train(src: Path, out: Path):
    out.mkdir(parents=True, exist_ok=True)
    df = build_dataset(src)
    X, y, g = df[FEATURES].to_numpy(np.float32), df["label"].to_numpy(), df["subject"].to_numpy()
    pred = np.empty(len(df), dtype=object)
    for s in np.unique(g):
        tr, te = g != s, g == s
        pred[te] = make_model().fit(X[tr], y[tr]).predict(X[te])
    rep = classification_report(y, pred, labels=REAL_CLASSES, digits=3, zero_division=0)
    macro = f1_score(y, pred, average="macro")
    print(f"{len(df)} labelled reps, {len(np.unique(g))} sessions")
    print(f"leave-one-session-out macro-F1 = {macro:.3f}, agreement = {(pred == y).mean():.3f}\n{rep}")
    m = make_model().fit(X, y)
    joblib.dump({"classifier": m, "features": FEATURES, "classes": list(m.classes_),
                 "version": "mobile-0.1", "loso_macro_f1": round(float(macro), 3)},
                out / "rehabsense_mobile_model.joblib")
    (out / "report.txt").write_text(f"macro-F1 {macro:.3f}\n{rep}")
    df.drop(columns=["_frames"]).to_csv(out / "features.csv", index=False)
    df.to_pickle(out / "dataset.pkl")
    print(f"saved {out}")


# ---------------------------------------------------------------------------
# Export: forest -> Dart, plus a golden parity test
# ---------------------------------------------------------------------------
def _dnum(x: float) -> str:
    if math.isinf(x) or math.isnan(x):
        raise ValueError("non-finite value")
    s = repr(float(x))
    return s if ("." in s or "e" in s) else s + ".0"


def export(model_path: Path, app: Path, dataset: Path, n_golden: int = 12):
    b = joblib.load(model_path)
    clf, feats, classes = b["classifier"], b["features"], b["classes"]
    lines = [
        "// GENERATED by `python -m rsml.mobile export` from final/ml. Do not edit.",
        f"// Model {b['version']}: RandomForest, {len(clf.estimators_)} trees, "
        f"trained on the team's recorded sessions (angle + EMG).",
        f"// Leave-one-session-out macro-F1 {b['loso_macro_f1']}.",
        "",
        "const List<String> kMlFeatures = [" + ", ".join(f"'{f}'" for f in feats) + "];",
        "const List<String> kMlClasses = [" + ", ".join(f"'{c}'" for c in classes) + "];",
        "const String kMlModelVersion = '" + b["version"] + "';",
        "",
        "/// One tree: per node the feature index (-1 = leaf), threshold, left and",
        "/// right child, and at leaves the class probabilities (row-major).",
        "class MlTree {",
        "  const MlTree(this.feature, this.threshold, this.left, this.right, this.value);",
        "  final List<int> feature;",
        "  final List<double> threshold;",
        "  final List<int> left;",
        "  final List<int> right;",
        "  final List<double> value;",
        "}",
        "",
        "const List<MlTree> kMlTrees = [",
    ]
    for est in clf.estimators_:
        t = est.tree_
        val = t.value[:, 0, :]
        val = val / np.clip(val.sum(axis=1, keepdims=True), 1e-12, None)
        feat = [int(f) if l != -1 else -1 for f, l in zip(t.feature, t.children_left)]
        lines.append("  MlTree(")
        lines.append("    [" + ", ".join(map(str, feat)) + "],")
        lines.append("    [" + ", ".join(_dnum(x) for x in t.threshold) + "],")
        lines.append("    [" + ", ".join(map(str, t.children_left)) + "],")
        lines.append("    [" + ", ".join(map(str, t.children_right)) + "],")
        lines.append("    [" + ", ".join(_dnum(x) for x in val.ravel()) + "],")
        lines.append("  ),")
    lines.append("];")
    lines.append("")
    gen = app / "lib" / "ml" / "rep_model.g.dart"
    gen.parent.mkdir(parents=True, exist_ok=True)
    gen.write_text("\n".join(lines))

    # golden test: real reps, raw frames -> expected features and probabilities
    df = pd.read_pickle(dataset)
    per = max(1, n_golden // len(REAL_CLASSES))
    pick = pd.concat([d.head(per) for _, d in df.groupby("label")])
    cases = []
    for _, r in pick.iterrows():
        frames = r["_frames"]
        t_end = r.event_t + POST_ROLL_S
        last_end = frames[0][0] - 1e-6
        ts = [f[0] for f in frames]; an = [f[1] for f in frames]; en = [f[2] for f in frames]
        a, e = build_window(ts, an, en, t_end, last_end)
        fx = features(a, e, r.target)
        x = np.array([[fx[k] for k in feats]], dtype=np.float32)
        proba = clf.predict_proba(x)[0]
        cases.append({"frames": frames, "t_end": t_end, "last_end": last_end, "target": r.target,
                      "features": [fx[k] for k in feats], "proba": proba.tolist(),
                      "label": r.label})
    t = [
        "// GENERATED by `python -m rsml.mobile export`. Real reps from the team's",
        "// recorded sessions: raw frames in, the features and class probabilities",
        "// the Python reference computes out. The Dart port must match.",
        "import 'package:flutter_test/flutter_test.dart';",
        "import 'package:rehabsense/ml/rep_features.dart';",
        "import 'package:rehabsense/ml/rep_model.g.dart';",
        "import 'package:rehabsense/ml/rep_model.dart';",
        "import 'package:rehabsense/ml/ml_scorer.dart';",
        "",
        "class _Case {",
        "  const _Case(this.frames, this.tEnd, this.lastEnd, this.target, this.features, this.proba);",
        "  final List<List<double>> frames;",
        "  final double tEnd, lastEnd, target;",
        "  final List<double> features, proba;",
        "}",
        "",
        "const _cases = <_Case>[",
    ]
    for c in cases:
        fr = ", ".join("[" + ", ".join(_dnum(v) for v in f) + "]" for f in c["frames"])
        t.append(f"  // {c['label']}")
        t.append(f"  _Case([{fr}], {_dnum(c['t_end'])}, {_dnum(c['last_end'])}, {_dnum(c['target'])},")
        t.append("    [" + ", ".join(_dnum(v) for v in c["features"]) + "],")
        t.append("    [" + ", ".join(_dnum(v) for v in c["proba"]) + "]),")
    t += [
        "];",
        "",
        "void main() {",
        "  test('features and model match the Python reference on real reps', () {",
        "    expect(kMlFeatures.length, 17);",
        "    for (var k = 0; k < _cases.length; k++) {",
        "      final c = _cases[k];",
        "      final ts = [for (final f in c.frames) f[0]];",
        "      final an = [for (final f in c.frames) f[1]];",
        "      final en = [for (final f in c.frames) f[2]];",
        "      final w = buildWindow(ts, an, en, c.tEnd, c.lastEnd);",
        "      expect(w, isNotNull, reason: 'case $k: no window');",
        "      final fx = repFeatures(w!.angle, w.envelope, c.target);",
        "      for (var i = 0; i < kMlFeatures.length; i++) {",
        "        final want = c.features[i];",
        "        final got = fx[i];",
        "        expect((got - want).abs() <= 1e-6 * (1 + want.abs()), isTrue,",
        "            reason: 'case $k ${kMlFeatures[i]}: got $got, want $want');",
        "      }",
        "      final p = mlPredictProba(fx);",
        "      for (var j = 0; j < kMlClasses.length; j++) {",
        "        expect((p[j] - c.proba[j]).abs() < 1e-6, isTrue,",
        "            reason: 'case $k ${kMlClasses[j]}: got ${p[j]}, want ${c.proba[j]}');",
        "      }",
        "    }",
        "  });",
        "",
        "  test('live scorer gives the same verdict when frames stream in', () {",
        "    for (var k = 0; k < _cases.length; k++) {",
        "      final c = _cases[k];",
        "      final s = MlScorer();",
        "      final eventUs = ((c.tEnd - kMlPostRollS) * 1e6).round();",
        "      var sent = false;",
        "      for (final f in c.frames) {",
        "        if (!sent && f[0] * 1e6 >= eventUs) {",
        "          s.onRepEvent(eventUs, c.target);",
        "          sent = true;",
        "        }",
        "        s.onFrame((f[0] * 1e6).round(), f[1], f[2]);",
        "      }",
        "      if (!sent) s.onRepEvent(eventUs, c.target);",
        "      final last = c.frames.last;",
        "      s.onFrame(((c.tEnd + 0.05) * 1e6).round(), last[1], last[2]); // releases it if not already",
        "      final v = s.takeVerdicts();",
        "      expect(v.length, 1, reason: 'case $k: no verdict');",
        "      var best = 0;",
        "      for (var j = 1; j < c.proba.length; j++) {",
        "        if (c.proba[j] > c.proba[best]) best = j;",
        "      }",
        "      expect(v.first.label, kMlClasses[best], reason: 'case $k');",
        "      expect(v.first.atUs, eventUs);",
        "    }",
        "  });",
        "}",
        "",
    ]
    # Typical range of each feature on the reps the sleeve called clean
    # (10th-90th percentile). The app compares a rep against these to say
    # exactly what was different: lifted too fast, stopped short, ...
    clean = df[df["label"] == "clean"][feats]
    lo, hi = clean.quantile(0.10), clean.quantile(0.90)
    rng = [
        "// GENERATED by `python -m rsml.mobile export`. Do not edit.",
        f"// 10th-90th percentile of each feature over the {len(clean)} reps the sleeve",
        "// called clean in the recordings, in kMlFeatures order.",
        "",
        "const List<double> kMlCleanLo = [" + ", ".join(_dnum(float(lo[f])) for f in feats) + "];",
        "const List<double> kMlCleanHi = [" + ", ".join(_dnum(float(hi[f])) for f in feats) + "];",
        "",
    ]
    (app / "lib" / "ml" / "clean_ranges.g.dart").write_text("\n".join(rng))

    test = app / "test" / "ml_parity_test.dart"
    test.write_text("\n".join(t))
    print(f"wrote {gen} ({gen.stat().st_size // 1024} kB) and {test} ({len(cases)} real reps)")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    tr = sub.add_parser("train")
    tr.add_argument("--src", default="data/recordings")
    tr.add_argument("--out", default="models_mobile")
    ex = sub.add_parser("export")
    ex.add_argument("--model", default="models_mobile/rehabsense_mobile_model.joblib")
    ex.add_argument("--dataset", default="models_mobile/dataset.pkl")
    ex.add_argument("--app", default="../app")
    a = ap.parse_args()
    if a.cmd == "train":
        train(Path(a.src), Path(a.out))
    else:
        export(Path(a.model), Path(a.app), Path(a.dataset))


if __name__ == "__main__":
    main()
