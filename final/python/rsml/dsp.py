"""Small signal helpers shared by the rules, the features and the live predictor."""
from __future__ import annotations

import numpy as np
from scipy.signal import butter, filtfilt


def lowpass(x: np.ndarray, fc: float, fs: float, order: int = 2) -> np.ndarray:
    """Zero-phase Butterworth low-pass. Offline we can look ahead; on-device
    the firmware uses a causal biquad, which only adds a small delay."""
    if len(x) < 3 * (order + 1) * 2:
        return x.astype(float)
    b, a = butter(order, fc / (fs / 2))
    return filtfilt(b, a, x)


def count_peaks(x: np.ndarray, thr: float) -> int:
    """Number of local maxima above thr (a 'push' in Firmware 8.1)."""
    if len(x) < 3:
        return 0
    mid = x[1:-1]
    return int(np.sum((mid > x[:-2]) & (mid >= x[2:]) & (mid > thr)))


def longest_run(mask: np.ndarray) -> int:
    """Length of the longest run of True values (for 'sustained for 200 ms')."""
    best = cur = 0
    for m in mask:
        cur = cur + 1 if m else 0
        best = max(best, cur)
    return best
