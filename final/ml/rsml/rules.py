"""
Step 4a - The baseline: the firmware's own rules, re-implemented in Python.

WHY A BASELINE
  An ML model is only worth shipping if it beats what you already have. What
  you already have is the deterministic grader in grading.c + the compensation
  checks in Firmware 6. This file mirrors them (same thresholds, same
  deductions, same 1/3-1/3-1/3 weights) so we can score the firmware and the
  model on the SAME repetitions with the SAME metric.

  The firmware does not output one "label" - it outputs flags. To compare, we
  collapse flags to one label with a fixed priority: the most serious
  compensation wins (momentum > shoulder > trunk > range > smoothness).
"""
from __future__ import annotations

import numpy as np
import pandas as pd

from . import config as C
from .dsp import lowpass, count_peaks, longest_run


def firmware_grade(w: pd.DataFrame, target: float = C.TARGET_ANGLE) -> dict:
    fs = C.FS
    ang = w["angle_deg"].to_numpy()
    vel = lowpass(np.gradient(ang) * fs, 5.0, fs)          # 5 Hz, as Firmware 8.1

    above = np.where(ang > C.START_ANGLE)[0]
    if len(above) == 0:
        return {"score": 0.0, "label": "partial_range", "flags": "no_start"}
    i_s = above[0]
    i_pk = int(np.argmax(ang))
    after = np.where(ang[i_pk:] < C.FINISH_ANGLE)[0]
    i_f = i_pk + after[0] if len(after) else len(ang) - 1
    tempo = (i_f - i_s) / fs

    # --- components -------------------------------------------------------
    rom = min(ang[i_pk] / target, 1.0) * 100

    w_ = C.TEMPO_MAX - C.TEMPO_MIN
    if C.TEMPO_MIN <= tempo <= C.TEMPO_MAX:
        tempo_s = 100.0
    elif tempo < C.TEMPO_MIN:
        tempo_s = max(0.0, 100 * (1 - (C.TEMPO_MIN - tempo) / w_))
    else:
        tempo_s = max(0.0, 100 * (1 - (tempo - C.TEMPO_MAX) / w_))

    seg = np.abs(vel[i_s:i_f + 1])
    thr = 0.10 * seg.max() if len(seg) else 0
    n_up = count_peaks(np.clip(vel[i_s:i_pk + 1], 0, None), thr)
    n_dn = count_peaks(np.clip(-vel[i_pk:i_f + 1], 0, None), thr)
    pushes = max(1, n_up) + max(1, n_dn)
    smooth = 100.0 * 2 / pushes                            # one push each way = 100

    score = (rom + tempo_s + smooth) / 3.0

    # --- compensation (Firmware 6) ----------------------------------------
    rep = slice(i_s, i_f + 1)
    trunk = w["trunk_cm_deg"].to_numpy()[rep]
    shoulder = (w["upper_dev_deg"].to_numpy()[rep] - np.clip(trunk, 0, None))
    gyro = w["upper_gyro_dps"].to_numpy()[i_s:i_pk + 1]
    flags = []
    if longest_run(gyro > C.SWING_DPS) / fs * 1000 >= C.SWING_MS:
        flags.append("momentum"); score -= C.DEDUCT_SWING
    if shoulder.max() > C.SHOULDER_DEG:
        flags.append("shoulder_hike"); score -= C.DEDUCT_SHOULDER
    if trunk.max() > C.TRUNK_DEG:
        flags.append("trunk_lean"); score -= C.DEDUCT_TRUNK
    if ang[i_pk] < C.PEAK_FRACTION * target:
        flags.append("partial_range")
    if pushes > 2:
        flags.append("jerky")
    score = float(np.clip(score, 0, 100))

    label = "clean"
    for f in ["momentum", "shoulder_hike", "trunk_lean", "partial_range", "jerky"]:
        if f in flags:
            label = f
            break
    return {"score": round(score, 1), "label": label, "flags": "|".join(flags)}
