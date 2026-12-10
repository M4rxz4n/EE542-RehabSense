"""
Step 3 - Feature extraction: turn one repetition (a 50 Hz window) into one row
of ~30 numbers.

WHY HAND-CRAFTED FEATURES (and not a deep net on raw samples)
  * Data size. You will have hundreds to a few thousand labelled repetitions,
    not millions. Small tabular data + good features beats deep learning here.
  * Explainability. A therapist can understand "biceps effort per degree was
    40% lower than usual". Nobody can understand neuron 17.
  * Portability. Every feature below is a running max / mean / count / time,
    computable in a few hundred lines of C inside the 50 Hz analysis task.

Each feature exists for a reason. They are grouped by the question they
answer; the comment says which compensation or fault it is meant to expose.
"""
from __future__ import annotations

from pathlib import Path

import numpy as np
import pandas as pd

from . import config as C
from .dsp import lowpass, count_peaks, longest_run

ACT_THR = 0.08  # normalised envelope that counts as "biceps on" (see guide)

FEATURES = [
    # Range of motion - did the arm get where the therapist asked?
    "peak_angle", "rom_ratio", "rest_angle",
    # Tempo - too fast is momentum, too slow is guarding or stalling
    "tempo_s", "conc_s", "ecc_s", "conc_ecc_ratio",
    # Smoothness - one push or several?
    "n_pushes", "peak_vel", "log_jerk",
    # EMG - did the biceps actually do the work? (THE key RehabSense idea)
    "env_peak", "env_mean_move", "effort_per_deg", "env_lead_s",
    "env_conc_frac", "env_vel_corr", "act_frac",
    # Fatigue - spectral shift
    "mdf_mean", "mdf_drop",
    # Compensation - shoulder, trunk, swing
    "upper_dev_max", "upper_dev_rise", "trunk_max", "trunk_rise",
    "shoulder_only_max", "upper_gyro_max", "swing_ms", "fore_upper_ratio",
    "acc_peak",
]


def extract_features(w: pd.DataFrame, target: float, mdf_baseline: float | None = None) -> dict:
    fs = C.FS
    ang = w["angle_deg"].to_numpy(float)
    env = w["env"].to_numpy(float)
    mdf = w["mdf_hz"].to_numpy(float)
    up = w["upper_dev_deg"].to_numpy(float)
    tr = w["trunk_cm_deg"].to_numpy(float)
    ug = w["upper_gyro_dps"].to_numpy(float)
    fg = w["fore_gyro_dps"].to_numpy(float)
    acc = w["acc_max_g"].to_numpy(float)
    n = len(ang)

    vel = lowpass(np.gradient(ang) * fs, 5.0, fs)
    i_pk = int(np.argmax(ang))
    peak = float(ang[i_pk])
    pre = max(3, int(0.3 * fs))
    rest = float(np.median(ang[:pre]))

    # movement onset/offset: velocity above 10% of its peak (robust to rest angle)
    vthr = 0.10 * max(np.abs(vel).max(), 1e-6)
    moving = np.abs(vel) > vthr
    idx = np.where(moving)[0]
    i_on = int(idx[0]) if len(idx) else 0
    i_off = int(idx[-1]) if len(idx) else n - 1
    i_pk = int(np.clip(i_pk, i_on, i_off))
    move = slice(i_on, i_off + 1)
    conc = slice(i_on, i_pk + 1)

    f = {}
    # ---- range ------------------------------------------------------------
    f["peak_angle"] = peak
    f["rom_ratio"] = peak / target                      # scale-free: what the therapist asked for
    f["rest_angle"] = rest

    # ---- tempo -------------------------------------------------------------
    f["conc_s"] = (i_pk - i_on) / fs
    f["ecc_s"] = (i_off - i_pk) / fs
    f["tempo_s"] = (i_off - i_on) / fs
    f["conc_ecc_ratio"] = f["conc_s"] / max(f["ecc_s"], 1 / fs)

    # ---- smoothness -----------------------------------------------------------
    n_up = count_peaks(np.clip(vel[conc], 0, None), vthr)
    n_dn = count_peaks(np.clip(-vel[i_pk:i_off + 1], 0, None), vthr)
    f["n_pushes"] = max(1, n_up) + max(1, n_dn)
    f["peak_vel"] = float(np.abs(vel).max())
    # dimensionless jerk: normalised by duration^5 / amplitude^2 so slow movers
    # are NOT rewarded (the bug Firmware 8.1 describes in v0.1)
    jerk = np.gradient(np.gradient(vel) * fs) * fs
    D = max(f["tempo_s"], 0.2)
    A = max(peak - rest, 1.0)
    f["log_jerk"] = float(np.log(np.sum(jerk[move] ** 2) / fs * D**5 / A**2 + 1e-9))

    # ---- EMG -------------------------------------------------------------------
    f["env_peak"] = float(env.max())
    f["env_mean_move"] = float(env[move].mean())
    # effort per degree: biceps area / range. Compensations move the arm with
    # LESS biceps, so this drops even when the angle trace looks normal.
    f["effort_per_deg"] = float(env[move].sum() / fs / A * 100)
    act = np.where(env > ACT_THR)[0]
    i_act = int(act[0]) if len(act) else n - 1
    # positive = biceps fired before the arm moved (normal);
    # negative = arm moved first (passive swing / momentum)
    f["env_lead_s"] = (i_on - i_act) / fs
    tot = env[move].sum() + 1e-9
    f["env_conc_frac"] = float(env[conc].sum() / tot)
    vc, ec = np.clip(vel[conc], 0, None), env[conc]
    f["env_vel_corr"] = float(np.corrcoef(vc, ec)[0, 1]) if len(vc) > 3 and vc.std() > 0 and ec.std() > 0 else 0.0
    f["act_frac"] = float(np.mean(env[move] > ACT_THR))

    # ---- fatigue ------------------------------------------------------------------
    active = mdf[mdf > 0]
    f["mdf_mean"] = float(active.mean()) if len(active) else 0.0
    f["mdf_drop"] = (mdf_baseline - f["mdf_mean"]) if (mdf_baseline and f["mdf_mean"]) else 0.0

    # ---- compensation ---------------------------------------------------------------
    up0, tr0 = float(np.median(up[:pre])), float(np.median(tr[:pre]))
    f["upper_dev_max"] = float(up[move].max())          # vs calibration pose (what firmware uses)
    f["upper_dev_rise"] = float(up[move].max() - up0)   # vs this rep's own start: immune to sleeve slip
    f["trunk_max"] = float(tr[move].max())
    f["trunk_rise"] = float(tr[move].max() - tr0)
    f["shoulder_only_max"] = float((up[move] - up0 - np.clip(tr[move] - tr0, 0, None)).max())
    f["upper_gyro_max"] = float(ug[conc].max()) if f["conc_s"] > 0 else float(ug.max())
    f["swing_ms"] = longest_run(ug[conc] > C.SWING_DPS) / fs * 1000
    # elbow-driven movement: forearm rotates a lot more than the upper arm
    f["fore_upper_ratio"] = float(fg[conc].mean() / (ug[conc].mean() + 1.0))
    f["acc_peak"] = float(acc[move].max())
    return f


def set_baselines(reps: pd.DataFrame, per_rep_mdf: pd.Series, k: int = 3) -> pd.Series:
    """MDF baseline per set = mean of the first k repetitions of that set.
    Live, the predictor does the same thing as the set progresses."""
    df = reps[["rep_uid", "subject", "session", "set", "rep"]].copy()
    df["mdf"] = df["rep_uid"].map(per_rep_mdf)
    keys = ["subject", "session", "set"]
    base = df[df["rep"] <= k].groupby(keys)["mdf"].mean().rename("base").reset_index()
    df = df.merge(base, on=keys, how="left")
    return pd.Series(df["base"].to_numpy(), index=df["rep_uid"].to_numpy())


def build_dataset(data_dir: Path) -> pd.DataFrame:
    """windows.csv.gz + reps.csv  ->  one row per repetition with all features + labels."""
    data_dir = Path(data_dir)
    W = pd.read_csv(data_dir / "windows.csv.gz")
    R = pd.read_csv(data_dir / "reps.csv")
    groups = dict(tuple(W.groupby("rep_uid")))

    # pass 1: MDF per rep (needed for the set baseline)
    mdf = {u: (g["mdf_hz"][g["mdf_hz"] > 0].mean() if (g["mdf_hz"] > 0).any() else 0.0)
           for u, g in groups.items()}
    base = set_baselines(R, pd.Series(mdf))

    rows = []
    for r in R.itertuples(index=False):
        feats = extract_features(groups[r.rep_uid], r.target_angle, base.get(r.rep_uid))
        rows.append({"rep_uid": r.rep_uid, **feats})
    F = pd.DataFrame(rows)
    return R.merge(F, on="rep_uid")
