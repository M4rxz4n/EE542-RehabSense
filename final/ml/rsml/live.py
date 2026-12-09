"""
Step 7b - Live integration with the Python host (bleak client).

HOW IT PLUGS IN
  Your host already parses three kinds of frames (Firmware 13.2). Add three
  calls in the place where each parsed frame is handled - NOT inside the BLE
  notification callback (PRD 5.9: the callback must only push to a queue):

      ml = LiveRepScorer("models/rehabsense_rep_model.joblib", target_angle=110)

      # frame type 0x03, 20 Hz
      ml.on_features(t_us, angle, envelope, mdf, deviation, state)
      # frame type 0x02, 100 Hz  (raw_stream_enable must be ON)
      ml.on_imu(t_us, upper_acc_xyz, upper_gyro_xyz, fore_acc_xyz, fore_gyro_xyz)
      # frame type 0x04, when the event is "repetition counted" (or partial)
      result = ml.on_rep_event(t_us)        # -> dict, or None
      # also: ml.on_session_start() on START, ml.set_target(angle) after SET_CONFIG

  The device stays authoritative (PRD 5.9): its count, score and haptic are
  untouched. The ML result is a SECOND OPINION shown next to the firmware score
  and published to MQTT for the therapist side.

UNITS (from Firmware 5): BMI270 at +-4 g and +-500 dps, int16 ->
  8192 LSB/g and 65.536 LSB/dps. Pass physical units (g, dps) or set raw=True.
"""
from __future__ import annotations

import json
from collections import deque

import numpy as np
import pandas as pd

from . import config as C
from .predict import RepQualityModel, SetContext

ACC_LSB_PER_G = 8192.0
GYRO_LSB_PER_DPS = 65.536


def tilt_deg(acc: np.ndarray, ref: np.ndarray) -> float:
    """Angle between the current gravity direction and a reference one."""
    a = acc / (np.linalg.norm(acc) + 1e-9)
    r = ref / (np.linalg.norm(ref) + 1e-9)
    return float(np.degrees(np.arccos(np.clip(np.dot(a, r), -1, 1))))


class LiveRepScorer:
    def __init__(self, bundle_path="models/rehabsense_rep_model.joblib", target_angle=C.TARGET_ANGLE,
                 buffer_s: float = 30.0, ready_state: int = 0, mqtt_client=None,
                 mqtt_topic: str = "rehabsense/patient/rep_ml"):
        self.model = RepQualityModel(bundle_path) if bundle_path else None  # None = record only
        self.target = float(target_angle)
        self.ctx = SetContext()
        self.ready_state = ready_state     # value of the 'state' field meaning READY (check rehab_types.h)
        self.mqtt, self.topic = mqtt_client, mqtt_topic
        n20, n100 = int(buffer_s * 20), int(buffer_s * 100)
        self.feat = deque(maxlen=n20)      # (t, angle, env, mdf, dev, state)
        self.imu = deque(maxlen=n100)      # (t, trunk_cm, upper_gyro, fore_gyro, acc_max)
        self.ref_up = self.ref_fo = None   # gravity reference, taken while still in READY
        self.history = []
        self.last_end = -1e18              # end time of the previous repetition

    # ---- configuration --------------------------------------------------------
    def set_target(self, angle: float):
        self.target = float(angle)

    def on_session_start(self):
        self.ctx.reset()
        self.last_end = -1e18
        self.ref_up = self.ref_fo = None

    # ---- frame handlers ----------------------------------------------------------
    def on_features(self, t_us, angle, envelope, mdf, deviation, state=None):
        self.feat.append((t_us / 1e6, angle, envelope, mdf, deviation, -1 if state is None else state))

    def on_imu(self, t_us, up_acc, up_gyro, fo_acc, fo_gyro, raw: bool = False):
        up_acc, fo_acc = np.asarray(up_acc, float), np.asarray(fo_acc, float)
        up_gyro, fo_gyro = np.asarray(up_gyro, float), np.asarray(fo_gyro, float)
        if raw:
            up_acc, fo_acc = up_acc / ACC_LSB_PER_G, fo_acc / ACC_LSB_PER_G
            up_gyro, fo_gyro = up_gyro / GYRO_LSB_PER_DPS, fo_gyro / GYRO_LSB_PER_DPS
        ug, fg = float(np.linalg.norm(up_gyro)), float(np.linalg.norm(fo_gyro))
        # (re)take the gravity reference whenever the arm is still at rest
        if self.ref_up is None or (ug < 3 and fg < 3 and self._in_ready()):
            self.ref_up, self.ref_fo = up_acc.copy(), fo_acc.copy()
        # trunk lean = rotation BOTH sensors share -> the smaller of the two tilts
        # (same idea as fusion.c's common-mode figure, Firmware 6)
        cm = min(tilt_deg(up_acc, self.ref_up), tilt_deg(fo_acc, self.ref_fo))
        acc_max = max(np.linalg.norm(up_acc), np.linalg.norm(fo_acc))
        self.on_imu_derived(t_us, cm, ug, fg, acc_max)

    def on_imu_derived(self, t_us, trunk_cm_deg, upper_gyro_dps, fore_gyro_dps, acc_max_g):
        self.imu.append((t_us / 1e6, trunk_cm_deg, upper_gyro_dps, fore_gyro_dps, acc_max_g))

    def _in_ready(self):
        return bool(self.feat) and self.feat[-1][5] in (self.ready_state, -1)

    # ---- the moment that matters -----------------------------------------------------
    def build_window(self, t_end: float) -> pd.DataFrame | None:
        F = np.array(self.feat)
        if len(F) < 10 or not self.imu:
            return None
        I = np.array(self.imu)
        # only frames since the previous repetition ended - otherwise an earlier,
        # higher peak still in the buffer would be mistaken for this one
        F = F[(F[:, 0] > self.last_end) & (F[:, 0] <= t_end)]
        if len(F) < 10:
            return None
        i_pk = int(np.argmax(F[:, 1]))
        # start = last READY frame before the peak (or angle below start threshold),
        # minus a 0.6 s pre-roll so the features see the rest posture and EMG onset
        before = F[: i_pk + 1]
        if (before[:, 5] >= 0).any():
            idx = np.where(before[:, 5] == self.ready_state)[0]
        else:
            idx = np.where(before[:, 1] < C.START_ANGLE)[0]
        t_start = (before[idx[-1], 0] if len(idx) else before[0, 0]) - 0.6
        t = np.arange(max(t_start, F[0, 0]), t_end, 1 / C.FS)
        if len(t) < 20:
            return None

        def interp(tt, col, src):
            return np.interp(tt, src[:, 0], src[:, col])

        mdf = F[:, 3]
        mdf_held = mdf[np.clip(np.searchsorted(F[:, 0], t, side="right") - 1, 0, len(F) - 1)]
        return pd.DataFrame({
            "t": t - t[0],
            "angle_deg": interp(t, 1, F), "env": interp(t, 2, F), "mdf_hz": mdf_held,
            "upper_dev_deg": interp(t, 4, F),
            "trunk_cm_deg": interp(t, 1, I), "upper_gyro_dps": interp(t, 2, I),
            "fore_gyro_dps": interp(t, 3, I), "acc_max_g": interp(t, 4, I),
        })

    def on_rep_event(self, t_us, firmware_score=None, firmware_flags=None) -> dict | None:
        w = self.build_window(t_us / 1e6)
        self.last_end = t_us / 1e6
        if w is None:
            return None
        res = self.model.predict_window(w, self.target, self.ctx)
        res.update({"t_us": int(t_us), "firmware_score": firmware_score,
                    "firmware_flags": firmware_flags, "target_angle": self.target})
        self.history.append(res)
        if self.mqtt is not None:
            payload = {k: v for k, v in res.items() if k != "features"}
            self.mqtt.publish(self.topic, json.dumps(payload), qos=1)
        return res
