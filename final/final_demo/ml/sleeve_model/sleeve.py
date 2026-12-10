"""
Retrain the model that runs ON THE SLEEVE (the one the app and dashboard show).

v9's model was trained on simulated reps only, and the code that trained it is not
in the repo. So it can't be refitted from scratch. What we do have is the finished
model (300 small decision trees, base/rehab_ml_model.c). This keeps those trees and
ADDS new ones that correct it on real, labelled reps: gradient boosting simply
carried on from where it stopped. The result is the same kind of C file, so it drops
into the firmware with no other change.

Where the numbers come from: with RS_ML_COLLECT set to 1 in src/ml/ml.h, the sleeve
prints the 26 values its model saw for each rep (# MLF1 / # MLF2). Training uses
those exact values, so there is nothing to keep in step between laptop and sleeve.

Normally run through ../train.py.
"""
from __future__ import annotations

import hashlib
import json
import re
from pathlib import Path

import numpy as np
import pandas as pd
from sklearn.metrics import confusion_matrix, f1_score
from sklearn.model_selection import StratifiedGroupKFold, StratifiedKFold
from sklearn.tree import DecisionTreeRegressor

HERE = Path(__file__).resolve().parent
BASE_C = HERE / "base" / "rehab_ml_model.c"
SELFTEST = HERE / "base" / "selftest_features.json"
CLASSES = ["clean", "momentum", "passive", "shoulder", "trunk"]     # the model's own order
FEATURES = ["peak_angle", "duration_s", "time_to_peak_frac", "conc_vel_max", "ecc_vel_max", "vel_peaks",
            "vel_cv", "peak_vel_time_frac", "dev_max", "dev_mean", "dev_at_peak", "trunk_max", "trunk_mean",
            "gyro_max", "gyro_above_s", "gyro_mean", "env_mean", "env_max", "env_area", "env_peak_time_frac",
            "env_conc_ecc_ratio", "env_per_deg", "act_frac", "act_longest_s", "mdf_mean", "mdf_rel"]
USABLE = list(range(24))            # the two median-frequency inputs are always missing on this sleeve

ROUNDS, RATE, DEPTH, L2 = 60, 0.15, 3, 1.0
MIN_REPS, MIN_PER_CLASS = 40, 8     # below this the result would be noise


# ---------------------------------------------------------------- the model file
class SleeveModel:
    """The trees in rehab_ml_model.c, evaluated exactly as rml_predict() does."""

    def __init__(self, text: str):
        self.text = text
        body = lambda name: re.search(name + r"\[[^\]]*\] = \{(.*?)\n\};", text, re.S).group(1)
        self.root = np.array(re.findall(r"\d+", body("ROOT")), int)
        self.tree_class = np.array(re.findall(r"\d+", body("TREE_CLASS")), int)
        n = re.findall(r"\{\s*([^,{}]+?)f?\s*,\s*(-?\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}", body("NODES"))
        self.v = np.array([float(a) for a, *_ in n], np.float32)
        self.f, self.ml, self.l, self.r = (np.array([int(x[i]) for x in n]) for i in (1, 2, 3, 4))
        self.id = re.search(r'rml_model_id\(void\) \{ return "([^"]+)"', text).group(1)
        assert len(self.root) == len(self.tree_class) and len(self.v) == int(re.search(r"NODES\[(\d+)\]", text).group(1))

    def raw(self, X) -> np.ndarray:
        X = np.asarray(X, np.float32)
        out = np.zeros((len(X), len(CLASSES)))
        for root, k in zip(self.root, self.tree_class):
            at = np.full(len(X), root)
            while True:
                go = self.f[at] >= 0
                if not go.any():
                    break
                i = np.where(go)[0]; node = at[i]; x = X[i, self.f[node]]
                left = np.where(np.isnan(x), self.ml[node] == 1, x <= self.v[node])
                at[i] = np.where(left, self.l[node], self.r[node])
            out[:, k] += self.v[at]
        return out


def softmax(r):
    e = np.exp(r - r.max(1, keepdims=True))
    return e / e.sum(1, keepdims=True)


# ---------------------------------------------------------------- reading logs
def read_lines(lines, source: str, person: str, default_label: str | None):
    """Feature rows from one log. Labels: '# LABEL x' lines (the dashboard's Training data
    panel writes them), else the label the file name starts with."""
    rows, part, label = [], None, default_label
    for L in lines:
        L = re.sub(r"^\[\s*\d+\.\d{3}\]\s?", "", "".join(c for c in L if " " <= c <= "~")).strip()
        if m := re.match(r"# LABEL (\S+)", L):
            w = m[1].lower()
            if w == "discard-last":
                if rows: rows.pop()
            else:
                label = w if w in CLASSES else None
        elif m := re.match(r"# SUBJECT (\S+)", L):
            person = m[1]
        elif m := re.match(r"# MLF1 (rep \d+|not counted) rules=(\S+) v=(\S+)", L):
            part = (m[1], m[2], m[3].split(","))
        elif (m := re.match(r"# MLF2 (rep \d+|not counted) v=(\S+)", L)) and part and part[0] == m[1]:
            v = part[2] + m[2].split(",")
            if len(v) == len(FEATURES):
                rows.append({"source": source, "person": person, "rep": m[1], "rules": part[1], "label": label,
                             **dict(zip(FEATURES, map(float, v)))})
            part = None
    return rows


# ---------------------------------------------------------------- training
def boost(raw, X, y):
    """Trees that correct `raw` towards y. Classes with no examples are left as they are."""
    raw, X32 = raw.copy(), np.asarray(X, np.float32)[:, USABLE]
    count = np.bincount(y, minlength=len(CLASSES))
    w = np.sqrt(len(y) / np.maximum(count, 1))[y]
    w = w / w.mean()
    trees, leaf = [], max(4, len(y) // 40)
    for r in range(ROUNDS):
        p = softmax(raw)
        for k in np.where(count > 0)[0]:
            g = (y == k) - p[:, k]
            h = p[:, k] * (1 - p[:, k])
            t = DecisionTreeRegressor(max_depth=DEPTH, min_samples_leaf=leaf, random_state=r).fit(X32, g, sample_weight=w)
            at = t.apply(X32)
            val = np.zeros(t.tree_.node_count)
            for n in np.unique(at):
                i = at == n
                val[n] = RATE * np.clip((w[i] * g[i]).sum() / ((w[i] * h[i]).sum() + L2), -4, 4)
            raw[:, k] += val[at]
            trees.append((k, t.tree_, val))
    return trees


def add_trees(base: SleeveModel, trees, tag: str) -> str:
    """The base model's C file with the new trees appended."""
    root, cls = list(base.root), list(base.tree_class)
    v, f, ml, l, r = (list(a) for a in (base.v, base.f, base.ml, base.l, base.r))
    for k, t, val in trees:
        off = len(v)
        root.append(off); cls.append(int(k))
        for n in range(t.node_count):
            if t.children_left[n] < 0:
                v.append(np.float32(val[n])); f.append(-1); ml.append(0); l.append(0); r.append(0)
            else:
                th = np.float32(t.threshold[n])
                if float(th) > t.threshold[n]:
                    th = np.nextafter(th, np.float32(-np.inf))   # same split for every float the sleeve can hold
                v.append(th); f.append(USABLE[t.feature[n]]); ml.append(1)
                l.append(off + t.children_left[n]); r.append(off + t.children_right[n])
    assert len(v) < 65536, "too many nodes for the sleeve's 16-bit links"

    def num(x):
        s = f"{float(x):.9g}"
        return (s if re.search(r"[.e]", s) else s + ".0") + "f"

    def wrap(items, n):
        return "\n".join("  " + ", ".join(items[i:i + n]) + "," for i in range(0, len(items), n))

    nodes = wrap([f"{{{num(a)}, {b}, {c}, {d}, {e}}}" for a, b, c, d, e in zip(v, f, ml, l, r)], 6)
    new_id = f"rehabsense_{tag}-{hashlib.sha1(nodes.encode()).hexdigest()[:10]}"
    s = base.text
    s = re.sub(r"/\* GENERATED.*?\*/", f"/* GENERATED by final_demo/ml/train.py - do not edit.\n * {base.id} plus {len(trees)} trees "
               f"trained on real labelled reps ({tag}).\n * {len(root)} trees, {len(v)} nodes, 26 features, 5 classes. */", s, count=1, flags=re.S)
    s = re.sub(r"#define N_TREES \d+", f"#define N_TREES {len(root)}", s)
    s = re.sub(r"(ROOT\[N_TREES\] = \{).*?\n\};", lambda m: m[1] + "\n" + wrap([str(x) for x in root], 16) + "\n};", s, flags=re.S)
    s = re.sub(r"(TREE_CLASS\[N_TREES\] = \{).*?\n\};", lambda m: m[1] + "\n" + wrap([str(x) for x in cls], 32) + "\n};", s, flags=re.S)
    s = re.sub(r"NODES\[\d+\] = \{.*?\n\};", lambda m: f"NODES[{len(v)}] = {{\n{nodes}\n}};", s, flags=re.S)
    return s.replace(f'return "{base.id}"', f'return "{new_id}"')


def folds(df, y):
    """Test on people (or recordings) the new trees have not seen, when there are enough."""
    for col, word in (("person", "people"), ("source", "recordings")):
        g = df[col].to_numpy()
        per_class = [len(set(g[y == k])) for k in np.unique(y)]
        if min(per_class) >= 2:
            n = min(5, min(per_class))
            return list(StratifiedGroupKFold(n, shuffle=True, random_state=0).split(df, y, g)), f"held-out {word}", True
    n = min(5, np.bincount(y)[np.unique(y)].min())
    return list(StratifiedKFold(n, shuffle=True, random_state=0).split(df, y)), "held-out reps from the SAME recordings (optimistic)", False


def train(rows: list[dict], out: Path, log=print) -> dict | None:
    """Returns {'ok': worth installing, 'c': path} or None when there is not enough data."""
    df = pd.DataFrame(rows)
    n_all = len(df)
    if n_all:
        df = df[df["label"].isin(CLASSES)].reset_index(drop=True)
    log(f"  {n_all} reps with model inputs, {len(df)} of them labelled")
    if len(df):
        log("  " + ", ".join(f"{c} {int((df.label == c).sum())}" for c in CLASSES))
    have = df["label"].value_counts() if len(df) else pd.Series(dtype=int)
    thin = [c for c in have.index if have[c] < MIN_PER_CLASS]
    if len(df) < MIN_REPS or len(have) < 2 or thin:
        log(f"  Not enough to train yet. Needs {MIN_REPS}+ labelled reps, 2+ labels, and {MIN_PER_CLASS}+ of each label you use"
            + (f" (short of: {', '.join(thin)})" if thin else "") + ". The sleeve keeps its current model.")
        return None
    if len(have) < len(CLASSES):
        log(f"  No examples of {', '.join(c for c in CLASSES if c not in have.index)}: those parts of the model stay as they are.")

    base = SleeveModel(BASE_C.read_text())
    X, y = df[FEATURES].to_numpy(float), df["label"].map(CLASSES.index).to_numpy()
    raw = base.raw(X)
    split, how, fair = folds(df, y)
    pred = np.zeros(len(y), int)
    for tr, te in split:
        m = SleeveModel(add_trees(base, boost(raw[tr], X[tr], y[tr]), "cv"))
        pred[te] = m.raw(X[te]).argmax(1)
    labels = sorted(set(y))
    now = raw.argmax(1)
    f1 = lambda p: f1_score(y, p, labels=labels, average="macro", zero_division=0)
    a0, a1, f0, f1_ = (now == y).mean(), (pred == y).mean(), f1(now), f1(pred)

    trees = boost(raw, X, y)
    text = add_trees(base, trees, f"sim_plus_real{len(df)}")
    new = SleeveModel(text)
    st = json.loads(SELFTEST.read_text())
    Xs = np.array([[np.nan if v is None else v for v in c["features"]] for c in st])
    want = [CLASSES.index(c["expect"]) for c in st]
    st_ok = int((new.raw(Xs).argmax(1) == want).sum())
    check = raw.copy()
    X32 = np.asarray(X, np.float32)[:, USABLE]
    for k, t, val in trees:
        check[:, k] += val[t.apply(X32)]
    assert np.abs(new.raw(X) - check).max() < 1e-3, "the written C file disagrees with the trained trees"

    ok = bool(f1_ > f0 + 0.02 and st_ok == len(st))
    lines = [f"Sleeve model, {len(df)} labelled reps, tested on {how}", "",
             f"                     correct   macro-F1",
             f"  current v9 model    {a0:6.1%}     {f0:.2f}",
             f"  with your data      {a1:6.1%}     {f1_:.2f}", "",
             "With your data: rows = what the rep was, columns = what the model said",
             pd.DataFrame(confusion_matrix(y, pred, labels=range(5)), CLASSES, CLASSES).loc[[CLASSES[k] for k in labels]].to_string(), "",
             f"Start-up self-test on the sleeve: {st_ok}/{len(st)}" + ("" if st_ok == len(st) else "  <- it would report FAIL at boot"),
             f"Model id: {new.id}", "",
             "Worth installing: " + ("yes" if ok else "no, it did not beat the current model" if st_ok == len(st) else "no, it fails the self-test")]
    if not fair:
        lines.append("Careful: a label appears in only one recording, so this test is easier than real life. Record each label in 2+ sessions.")
    out.mkdir(parents=True, exist_ok=True)
    (out / "report.txt").write_text("\n".join(lines) + "\n")
    (out / "rehab_ml_model.c").write_text(text, newline="\n")
    df.to_csv(out / "training_reps.csv", index=False)
    log("\n".join("  " + x for x in lines))
    return {"ok": ok, "c": out / "rehab_ml_model.c", "id": new.id}
