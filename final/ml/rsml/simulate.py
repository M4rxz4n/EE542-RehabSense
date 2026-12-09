"""
Step 2b - Synthetic RehabSense sessions.

WHY THIS EXISTS
  PRD 11 says it plainly: "no labelled dataset yet exists". You cannot train a
  model without data, and you should not wait for data to build the pipeline.
  So this script produces data with *exactly the same shape* as what the host
  will log from the real sleeve (the 50 Hz per-repetition window defined in
  config.SIGNALS, plus one metadata row per repetition).

  Every part of the pipeline after this file - features, training, evaluation,
  export, live inference - is written against that shape. When real volunteer
  data arrives you swap the input folder and re-run. Nothing else changes.

WHAT IT MODELS (and where the numbers come from)
  * Angle: minimum-jerk curl up to a peak and back, plus a 1 s confirming hold
    (Firmware 7.1). Volunteers peaked at 89-98 deg (PRD 5.5, 21 Oct test).
  * EMG envelope: rises ~100-200 ms BEFORE the arm moves when the biceps really
    drives the movement; lower and later when momentum or compensation does
    the work. That timing/effort relationship is the core idea of the PRD.
  * Median frequency: 70-110 Hz baseline, falling across a fatiguing set
    (Firmware 4.3: slope below -0.5 Hz/rep = fatigue).
  * Compensation signatures from Firmware 6: shoulder > 20 deg, trunk > 10 deg,
    swing > 30 deg/s for 200 ms. Crucially we also generate BORDERLINE cases
    (e.g. a 16 deg shoulder hike) - real patients don't stage textbook errors,
    and borderline cases are exactly where fixed thresholds struggle.

  This is NOT real physiology. Results on synthetic data only prove the
  pipeline works; they do not prove the model is clinically useful.

RUN
  python -m rsml.simulate --out data/sim --subjects 12 --sessions 3 --seed 7
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import pandas as pd

from . import config as C
from .rules import firmware_grade


# ---------------------------------------------------------------------------
# Building blocks
# ---------------------------------------------------------------------------
def min_jerk(n: int) -> np.ndarray:
    """0 -> 1 minimum-jerk profile (the shape of a smooth human reach)."""
    s = np.linspace(0.0, 1.0, max(n, 2))
    return 10 * s**3 - 15 * s**4 + 6 * s**5


def multi_push(n: int, pushes: int, rng) -> np.ndarray:
    """0 -> 1 profile made of several sub-movements with stalls between them."""
    cuts = np.sort(rng.uniform(0.15, 0.85, pushes - 1))
    levels = np.concatenate([[0.0], cuts, [1.0]])
    seg_len = np.diff(np.linspace(0, n, pushes + 1).astype(int))
    out = []
    for i, L in enumerate(seg_len):
        move = int(L * rng.uniform(0.55, 0.75))
        stall = L - move
        out.append(levels[i] + (levels[i + 1] - levels[i]) * min_jerk(move))
        out.append(np.full(stall, levels[i + 1]))
    prof = np.concatenate(out)[:n]
    return np.pad(prof, (0, n - len(prof)), constant_values=1.0)


def smooth_noise(n: int, scale: float, rng, k: int = 9) -> np.ndarray:
    x = rng.normal(0, 1, n + k)
    x = np.convolve(x, np.ones(k) / k, mode="same")[:n]
    return scale * x / (x.std() + 1e-9)


def ramp(n: int, start: int, rise: int, fall_at: int, fall: int) -> np.ndarray:
    """Trapezoid 0->1->0 used for compensation excursions."""
    y = np.zeros(n)
    a, b = start, min(n, start + rise)
    y[a:b] = np.linspace(0, 1, b - a)
    y[b:fall_at] = 1.0
    c = min(n, fall_at + fall)
    y[fall_at:c] = np.linspace(1, 0, c - fall_at)
    return y


# ---------------------------------------------------------------------------
# One repetition
# ---------------------------------------------------------------------------
def make_rep(label: str, subj: dict, target: float, fatigue_level: float,
             mdf_now: float, rng) -> tuple[pd.DataFrame, dict]:
    fs = C.FS
    sev = rng.beta(1.2, 1.6)  # severity of the fault, 0 = borderline, 1 = obvious (skewed mild)

    # ---- timing ----------------------------------------------------------
    tempo = rng.normal(subj["tempo"], 0.25)
    if label == "momentum":
        tempo = rng.uniform(0.9, 1.4) + (1 - sev) * rng.uniform(0.0, 0.8)  # mild swings are not much faster
    elif label == "jerky":
        tempo = rng.uniform(2.3, 5.0)
    tempo = float(np.clip(tempo, 0.8, 6.0))
    conc_frac = rng.uniform(0.42, 0.55) if label != "momentum" else rng.uniform(0.30, 0.42)
    n_conc = int(tempo * conc_frac * fs)
    n_ecc = int(tempo * (1 - conc_frac) * fs)
    n_pre = int(rng.uniform(0.5, 0.8) * fs)
    n_top = int(rng.uniform(0.05, 0.3) * fs)        # brief pause at the top
    n_hold = int(rng.uniform(1.0, 1.2) * fs)        # confirming hold (1000 ms)
    n = n_pre + n_conc + n_top + n_ecc + n_hold
    t = np.arange(n) / fs

    # ---- peak angle -------------------------------------------------------
    peak = target * rng.uniform(0.90, 1.04)
    if label == "partial_range":
        peak = target * rng.uniform(0.55, 0.89)      # some just above 80% (borderline)
    elif label == "momentum":
        peak = target * rng.uniform(0.95, 1.12)      # often overshoots
    peak = min(peak, subj["rom_cap"] + rng.normal(0, 3))
    rest = rng.uniform(2.0, 6.0)

    # ---- angle trajectory -------------------------------------------------
    if label == "jerky":
        up = multi_push(n_conc, 2 if sev < 0.4 else int(rng.integers(3, 5)), rng)
    else:
        up = min_jerk(n_conc)
    down = 1 - min_jerk(n_ecc)
    prof = np.concatenate([np.zeros(n_pre), up, np.ones(n_top), down, np.zeros(n_hold)])
    angle = rest + (peak - rest) * prof
    angle += smooth_noise(n, subj["tremor"], rng, k=11) + rng.normal(0, 0.08, n)
    vel = np.gradient(angle) * fs

    i0 = n_pre                       # movement onset
    i_top = n_pre + n_conc
    i_end = i_top + n_top + n_ecc    # back at extension

    # ---- EMG envelope -------------------------------------------------------
    effort = subj["emg_gain"] * subj["session_gain"] * rng.uniform(0.85, 1.15) * (0.55 + 0.45 * (peak - rest) / max(target, 1))
    lead = int(rng.uniform(0.08, 0.20) * fs)        # biceps fires before motion
    env_shape = np.zeros(n)
    on = max(0, i0 - lead)
    env_shape[on:i_top] = min_jerk(i_top - on) ** 0.5
    env_shape[i_top:i_top + n_top] = 1.0
    ecc = np.linspace(1.0, 0.35, i_end - (i_top + n_top))   # eccentric needs less drive
    env_shape[i_top + n_top:i_end] = ecc
    env_shape[i_end:] = np.exp(-np.arange(n - i_end) / (0.15 * fs)) * 0.35

    if label == "momentum":
        # brief late burst, then the arm coasts: low, late activation
        env_shape = np.zeros(n)
        burst_on = i0 + int(rng.uniform(0.0, 0.12) * fs)
        burst_len = int(rng.uniform(0.15, 0.3) * fs)
        env_shape[burst_on:burst_on + burst_len] = np.hanning(burst_len)
        env_shape[i_top:i_end] += 0.3
        effort *= 0.4 + 0.5 * (1 - sev) * rng.uniform(0.6, 1.0)  # mild swings still use the biceps
    elif label == "shoulder_hike":
        effort *= 1.0 - 0.35 * (0.3 + 0.7 * sev)    # shoulder does part of the work
    elif label == "trunk_lean":
        effort *= 1.0 - 0.20 * (0.3 + 0.7 * sev)
    elif label == "jerky":
        env_shape *= 1 + 0.35 * np.abs(np.sin(np.linspace(0, rng.uniform(6, 14), n)))

    effort *= 1 + 0.25 * fatigue_level              # amplitude rises with fatigue
    env = np.clip(effort * env_shape + np.abs(rng.normal(0, subj["emg_noise"], n)), 0, 1.2)

    # ---- median frequency (step-held, ~128 ms update, only while active) ----
    mdf = np.zeros(n)
    hop = int(0.128 * fs) or 1
    for k in range(0, n, hop):
        if env[k] > subj["act_thr"]:
            mdf[k:k + hop] = mdf_now + rng.normal(0, 3.0)
    if label == "momentum":
        mdf[mdf > 0] += rng.normal(4, 2)  # short burst, fewer fatigued fibres

    # ---- upper-arm deviation and trunk common mode ------------------------
    upper = subj["mount_bias"] + smooth_noise(n, subj["sway"], rng, k=15) * 0.5
    upper += np.abs(vel) / 200.0 * subj["coupling"]          # natural wobble with the curl
    trunk = smooth_noise(n, 0.8, rng, k=15) + rng.normal(0, 0.3, n)
    if label == "shoulder_hike":
        amp = 7 + 27 * sev                                   # 7..34 deg (rule fires at 20)
        upper += amp * ramp(n, i0, int(0.4 * n_conc), i_end - int(0.1 * fs), int(0.4 * fs))
    elif label == "trunk_lean":
        amp = 4 + 16 * sev                                   # 4..20 deg (rule fires at 10)
        lean = amp * ramp(n, max(0, i0 - int(0.1 * fs)), int(0.5 * n_conc), i_end, int(0.5 * fs))
        trunk += lean
        upper += lean + rng.normal(0, 1.0)                   # upper arm rides on the trunk
    elif label == "momentum":
        upper += (3 + 8 * sev) * ramp(n, i0, int(0.2 * n_conc), i_top, int(0.3 * fs))

    if label == "clean":
        # good reps are not perfect: a little shoulder drift and trunk sway
        upper += rng.uniform(0, 9) * ramp(n, i0, int(0.5 * n_conc), i_end, int(0.4 * fs))
        trunk += rng.uniform(0, 5) * ramp(n, i0, int(0.6 * n_conc), i_end, int(0.4 * fs))
    upper_gyro = np.abs(np.gradient(upper) * fs) + np.abs(rng.normal(0, 2.0, n))
    if label == "momentum":
        # the swing itself: upper-arm angular velocity burst 20..80 deg/s, 120..400 ms
        b_len = int(rng.uniform(0.12, 0.40) * fs)
        b_on = max(0, i0 - int(0.05 * fs))
        upper_gyro[b_on:b_on + b_len] += (12 + 68 * sev) * np.hanning(b_len)
    fore_gyro = np.abs(vel) + upper_gyro * 0.5 + np.abs(rng.normal(0, 2.0, n))

    acc = 1.0 + 0.002 * np.abs(vel) + np.abs(rng.normal(0, 0.03, n))
    if label == "momentum":
        acc[i0:i0 + int(0.2 * fs)] += rng.uniform(0.3, 1.5)
    if rng.random() < 0.02:                                   # rare bump / jolt
        acc[rng.integers(0, n)] += rng.uniform(1.5, 2.5)

    # The host only receives angle / envelope / MDF / deviation in the 20 Hz
    # feature frame (Firmware 13.2). Train on what you will serve: decimate
    # those four to 20 Hz and interpolate back, exactly as live.py does.
    t20 = np.arange(0, t[-1] + 1e-9, 1 / 20)
    angle, env, upper = (np.interp(t, t20, np.interp(t20, t, x)) for x in (angle, env, upper))
    mdf = mdf[np.clip(np.searchsorted(t, t20, side="right") - 1, 0, n - 1)][
        np.clip(np.searchsorted(t20, t, side="right") - 1, 0, len(t20) - 1)]

    df = pd.DataFrame({
        "t": t, "angle_deg": angle, "env": env, "mdf_hz": mdf,
        "upper_dev_deg": upper, "trunk_cm_deg": trunk,
        "upper_gyro_dps": upper_gyro, "fore_gyro_dps": fore_gyro, "acc_max_g": acc,
    })

    # ---- "therapist" rating (the regression target) -----------------------
    # In real life a PT watches the video and rates 0-100. Here it is built
    # from the TRUE fault and severity, never from the sensor signals.
    base = rng.normal(92, 4)
    penalty = {
        "clean": 0, "shoulder_hike": 15 + 25 * sev, "trunk_lean": 12 + 20 * sev,
        "momentum": 20 + 25 * sev, "partial_range": 100 * max(0, 0.95 - peak / target),
        "jerky": 15 + 20 * sev,
    }[label]
    rating = float(np.clip(base - penalty - 6 * fatigue_level + rng.normal(0, 4), 0, 100))

    meta = {"label": label, "severity": round(sev, 3), "true_peak": round(peak, 1),
            "tempo_true": round(tempo, 2), "therapist_score": round(rating, 1)}
    return df, meta


# ---------------------------------------------------------------------------
# Sessions
# ---------------------------------------------------------------------------
def make_subject(sid: int, rng) -> dict:
    return {
        "subject": f"S{sid:02d}",
        "rom_cap": rng.uniform(88, 128),
        "tempo": rng.uniform(2.0, 3.0),
        "emg_gain": rng.uniform(0.45, 0.95),
        "emg_noise": rng.uniform(0.01, 0.03),
        "act_thr": 0.08,
        "mdf_base": rng.uniform(70, 110),
        "tremor": rng.uniform(0.15, 0.6),
        "sway": rng.uniform(1.5, 5.0),
        "mount_bias": rng.uniform(-3, 6),   # sleeve never sits exactly the same
        "coupling": rng.uniform(1.0, 4.0),
        "fatigue_rate": rng.uniform(0.0, 1.6),  # Hz per rep in fatiguing sets
    }


# How often each fault appears. Volunteers stage faults deliberately, so the
# protocol in the guide asks for roughly balanced blocks; we mirror that.
LABEL_NOISE = 0.05   # ~5% of labels disagree with what happened (real raters disagree too)
CLASS_P = np.array([0.34, 0.14, 0.12, 0.13, 0.13, 0.14])


def simulate(out: Path, n_subjects: int, n_sessions: int, sets: int, reps: int, seed: int):
    rng = np.random.default_rng(seed)
    out.mkdir(parents=True, exist_ok=True)
    windows, rows = [], []
    uid = 0
    for s in range(1, n_subjects + 1):
        subj = make_subject(s, rng)
        for sess in range(1, n_sessions + 1):
            # therapist sets a target the subject can roughly reach
            subj["session_gain"] = rng.uniform(0.65, 1.4)   # electrode placement differs per session
            target = float(np.clip(subj["rom_cap"] * rng.uniform(0.85, 0.98), 85, 120))
            for st in range(1, sets + 1):
                fatiguing = rng.random() < 0.5
                for r in range(1, reps + 1):
                    fatigue_level = (r / reps) if fatiguing else 0.15 * r / reps
                    mdf_now = subj["mdf_base"] - (subj["fatigue_rate"] * r if fatiguing else 0.1 * r)
                    p = CLASS_P.copy()
                    if fatiguing and r > reps * 0.6:      # tired people compensate more
                        p[0] *= 0.6
                    p /= p.sum()
                    label = rng.choice(C.CLASSES, p=p)
                    df, meta = make_rep(label, subj, target, fatigue_level, mdf_now, rng)
                    if rng.random() < LABEL_NOISE:   # rater disagreement / ambiguous staging
                        meta["label"] = rng.choice([c for c in C.CLASSES if c != label])
                    df.insert(0, "rep_uid", uid)
                    windows.append(df)
                    fw = firmware_grade(df, target)
                    rows.append({
                        "rep_uid": uid, "subject": subj["subject"], "session": sess,
                        "set": st, "rep": r, "target_angle": round(target, 1),
                        "fatiguing_set": int(fatiguing), **meta,
                        "fw_score": fw["score"], "fw_label": fw["label"],
                        "fw_flags": fw["flags"],
                    })
                    uid += 1
    W = pd.concat(windows, ignore_index=True)
    R = pd.DataFrame(rows)
    W.round(4).to_csv(out / "windows.csv.gz", index=False)
    R.to_csv(out / "reps.csv", index=False)
    (out / "README.json").write_text(json.dumps({
        "source": "synthetic (rsml.simulate)", "seed": seed, "subjects": n_subjects,
        "sessions": n_sessions, "sets": sets, "reps": reps, "fs_hz": C.FS,
        "signals": C.SIGNALS, "classes": C.CLASSES,
    }, indent=2))
    print(f"wrote {len(R)} repetitions, {len(W)} samples -> {out}")
    print(R["label"].value_counts().to_string())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default="data/sim")
    ap.add_argument("--subjects", type=int, default=12)
    ap.add_argument("--sessions", type=int, default=3)
    ap.add_argument("--sets", type=int, default=3)
    ap.add_argument("--reps", type=int, default=20)
    ap.add_argument("--seed", type=int, default=7)
    a = ap.parse_args()
    simulate(Path(a.out), a.subjects, a.sessions, a.sets, a.reps, a.seed)


if __name__ == "__main__":
    main()
