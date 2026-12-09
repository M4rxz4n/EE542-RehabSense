"""
End-to-end checks. Run:  python -m pytest -q tests

They pin the things that would otherwise fail silently:
  * the rule baseline matches the firmware's behaviour on obvious cases
  * the live window builder produces the same features as training (no skew)
  * the recorder -> label -> train path works on "real-format" data
  * raw IMU (int16) is converted with the right BMI270 scale factors
  * the C export gives the same answer as Python
"""
import subprocess
import sys
from pathlib import Path

import numpy as np
import pandas as pd
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from rsml import config as C                      # noqa: E402
from rsml.features import extract_features        # noqa: E402
from rsml.live import LiveRepScorer, tilt_deg     # noqa: E402
from rsml.record import SessionRecorder, attach_labels  # noqa: E402
from rsml.rules import firmware_grade             # noqa: E402
from rsml.simulate import make_rep, make_subject, simulate  # noqa: E402


def run(*args, cwd):
    return subprocess.run([sys.executable, "-m", *args], cwd=cwd, check=True,
                          capture_output=True, text=True).stdout


@pytest.fixture(scope="module")
def work(tmp_path_factory):
    d = tmp_path_factory.mktemp("rsml")
    simulate(d / "sim", n_subjects=6, n_sessions=1, sets=2, reps=12, seed=3)
    run("rsml.train", "--data", str(d / "sim"), "--out", str(d / "models"),
        "--test-subjects", "2", "--folds", "3", cwd=ROOT)
    return d


def stream(scorer, w, t0):
    tt = w["t"].to_numpy() + t0
    for t in np.arange(tt[0], tt[-1], 1 / 20):
        g = lambda c: float(np.interp(t, tt, w[c].to_numpy()))
        a = g("angle_deg")
        mdf = float(w["mdf_hz"].to_numpy()[min(int((t - tt[0]) * C.FS), len(w) - 1)])
        scorer.on_features(t * 1e6, a, g("env"), mdf, g("upper_dev_deg"), 0 if a < C.START_ANGLE else 1)
    for t in np.arange(tt[0], tt[-1], 1 / 100):
        g = lambda c: float(np.interp(t, tt, w[c].to_numpy()))
        scorer.on_imu_derived(t * 1e6, g("trunk_cm_deg"), g("upper_gyro_dps"), g("fore_gyro_dps"), g("acc_max_g"))
    return tt[-1]


def test_rules_on_obvious_cases():
    rng = np.random.default_rng(0)
    s = make_subject(1, rng); s["session_gain"] = 1.0
    hits = {"shoulder_hike": 0, "partial_range": 0}
    for _ in range(20):
        w, _ = make_rep("partial_range", s, 110, 0, 90, rng)
        hits["partial_range"] += "partial_range" in firmware_grade(w, 110)["flags"]
    assert hits["partial_range"] >= 14   # a few are deliberately borderline (80-89%)


def test_live_window_matches_training_features():
    rng = np.random.default_rng(1)
    s = make_subject(2, rng); s["session_gain"] = 1.0
    sc = LiveRepScorer(bundle_path=None, target_angle=100)
    t0 = 0.0
    for label in ["clean", "shoulder_hike", "momentum"]:
        w, _ = make_rep(label, s, 100, 0, 90, rng)
        t_end = stream(sc, w, t0)
        lw = sc.build_window(t_end)
        sc.last_end = t_end
        a, b = extract_features(w, 100), extract_features(lw, 100)
        for k in ["rom_ratio", "tempo_s", "trunk_max", "upper_dev_rise", "effort_per_deg"]:
            # pre-roll start differs by a few samples, so allow a small tolerance
            assert abs(a[k] - b[k]) <= 0.15 * abs(a[k]) + 0.5, (label, k, a[k], b[k])
        t0 = t_end + 3


def test_raw_imu_scaling():
    sc = LiveRepScorer(bundle_path=None)
    sc.on_imu(0, [0, 0, 8192], [0, 0, 0], [0, 0, 8192], [0, 0, 0], raw=True)       # 1 g, still
    lean = np.radians(15)
    acc = [0, int(8192 * np.sin(lean)), int(8192 * np.cos(lean))]
    sc.on_imu(10_000, acc, [65.536 * 10, 0, 0], acc, [0, 0, 0], raw=True)
    t, cm, ug, fg, amax = sc.imu[-1]
    assert abs(cm - 15) < 0.5 and abs(ug - 10) < 1e-6 and abs(amax - 1.0) < 0.01
    assert abs(tilt_deg(np.array([1, 0, 0.]), np.array([0, 0, 1.])) - 90) < 1e-6


def test_record_label_train(work, tmp_path):
    W = pd.read_csv(work / "sim" / "windows.csv.gz")
    R = pd.read_csv(work / "sim" / "reps.csv")
    proto = []
    for subj, Rs in R.groupby("subject"):
        rec = SessionRecorder(tmp_path / "real", subject=subj, session=1, target_angle=float(Rs.target_angle.iloc[0]))
        t0 = 0.0
        for st, Rset in Rs.groupby("set"):
            rec.start_set(int(st))
            for r in Rset.itertuples():
                t_end = stream(rec, W[W.rep_uid == r.rep_uid], t0)
                rec.on_rep_event(t_end * 1e6, r.fw_score, r.fw_flags)
                proto.append((subj, 1, st, r.rep, r.rep, r.label))
                t0 = t_end + 2
        rec.save()
    pd.DataFrame(proto, columns=["subject", "session", "set", "rep_from", "rep_to", "label"]).to_csv(
        tmp_path / "protocol.csv", index=False)
    attach_labels(tmp_path / "real", tmp_path / "protocol.csv", None)
    out = run("rsml.train", "--data", str(tmp_path / "real"), "--out", str(tmp_path / "m"),
              "--test-subjects", "2", "--folds", "3", cwd=ROOT)
    assert "skipping the quality-score regressor" in out
    assert (tmp_path / "m" / "rehabsense_rep_model.joblib").exists()


def test_model_beats_rules_and_c_export(work):
    import json
    card = json.loads((work / "models" / "model_card.json").read_text())
    assert card["metrics"]["test_macro_f1_ml"] > card["metrics"]["test_macro_f1_firmware"]
    if "forest" in card["metrics"]["classifier"]:
        out = run("rsml.export_c", "--model", str(work / "models" / "rehabsense_rep_model.joblib"),
                  "--out", str(work / "c"), "--features", str(work / "sim" / "features.csv"), cwd=ROOT)
        assert "same class 100.0%" in out
