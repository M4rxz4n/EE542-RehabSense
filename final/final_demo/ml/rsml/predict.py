"""
Step 7a - Load the trained bundle and score one repetition.

This is the only file the host application needs to import (plus features.py,
config.py, dsp.py). It knows nothing about BLE - give it a 50 Hz window and
the therapist's target angle, get back a label, class probabilities, a 0-100
quality score and a short human-readable reason.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path

import joblib
import numpy as np
import pandas as pd

from .features import extract_features

# What to tell the patient/therapist for each predicted class
REASON = {
    "clean": "Good repetition - biceps-driven, full range, steady tempo.",
    "shoulder_hike": "Shoulder lifted to help the movement.",
    "trunk_lean": "Body leaned to carry the arm.",
    "momentum": "Arm was swung up; the biceps did little of the lifting.",
    "partial_range": "Stopped short of the target angle.",
    "jerky": "Movement came in several pushes instead of one smooth curl.",
    # labels of the model trained on the team's recorded sessions
    "form_flagged": "Looks like a swing or compensation - lift slowly with the biceps.",
    "low_biceps": "The biceps did little of the work - lift with the muscle, not momentum.",
}


@dataclass
class SetContext:
    """Remembers the median-frequency baseline of the current set (first 3 reps),
    exactly like features.set_baselines does in training. Call reset() at START."""
    k: int = 3
    mdfs: list = field(default_factory=list)

    def reset(self):
        self.mdfs.clear()

    @property
    def baseline(self):
        good = [m for m in self.mdfs[: self.k] if m > 0]
        return float(np.mean(good)) if len(self.mdfs) >= self.k and good else None


class RepQualityModel:
    def __init__(self, bundle_path: str | Path = "models/rehabsense_rep_model.joblib"):
        b = joblib.load(bundle_path)
        self.bundle = b
        self.features = b["features"]
        self.classes = list(b["classes"])
        self.clf = b["classifier"]
        self.reg = b["regressor"]
        self.version = b["version"]

    def predict_window(self, window: pd.DataFrame, target_angle: float,
                       ctx: SetContext | None = None) -> dict:
        f = extract_features(window, target_angle, ctx.baseline if ctx else None)
        if ctx is not None:
            ctx.mdfs.append(f["mdf_mean"])
        x = pd.DataFrame([[f.get(k, 0.0) or 0.0 for k in self.features]], columns=self.features)
        if not hasattr(self.clf, "feature_names_in_"):
            x = x.to_numpy()                 # model was fitted on a plain array
        proba = self.clf.predict_proba(x)[0]
        i = int(np.argmax(proba))
        label = self.classes[i]
        score = float(np.clip(self.reg.predict(x)[0], 0, 100)) if self.reg is not None else None
        return {
            "ml_label": label,
            "ml_confidence": round(float(proba[i]), 3),
            "ml_probs": {c: round(float(p), 3) for c, p in zip(self.classes, proba)},
            "ml_score": round(score, 1) if score is not None else None,
            "ml_reason": REASON.get(label, label),
            "ml_low_confidence": bool(proba[i] < 0.5),
            "model_version": self.version,
            "features": {k: round(float(f[k]), 3) for k in self.features},
        }
