"""
Step 7c - Dress rehearsal: replay recorded sessions through the LIVE code path.

It re-streams logged repetitions as if they were arriving over BLE - feature
frames at 20 Hz, IMU at 100 Hz, a "repetition counted" event at the end of each
confirming hold - and runs LiveRepScorer exactly as the host will. If this
works, the only thing left for the real device is wiring three function calls.

  python -m rsml.replay --data data/sim --subject S01 --session 1
"""
from __future__ import annotations

import argparse

import numpy as np
import pandas as pd

from . import config as C
from .live import LiveRepScorer


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default="data/sim")
    ap.add_argument("--model", default="models/rehabsense_rep_model.joblib")
    ap.add_argument("--subject", default="S01")
    ap.add_argument("--session", type=int, default=1)
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()

    W = pd.read_csv(f"{a.data}/windows.csv.gz")
    R = pd.read_csv(f"{a.data}/reps.csv")
    R = R[(R.subject == a.subject) & (R.session == a.session)].sort_values(["set", "rep"])
    if R.empty:
        raise SystemExit("no reps for that subject/session")

    scorer = LiveRepScorer(a.model, target_angle=float(R.target_angle.iloc[0]))
    t0 = 0.0
    rows = []
    for st, Rset in R.groupby("set"):
        scorer.on_session_start()                       # START_SESSION for each set
        for r in Rset.itertuples():
            w = W[W.rep_uid == r.rep_uid]
            tt = w["t"].to_numpy() + t0
            # 20 Hz feature frames
            for t in np.arange(tt[0], tt[-1], 1 / 20):
                g = lambda c: float(np.interp(t, tt, w[c].to_numpy()))
                ang = g("angle_deg")
                state = 0 if ang < C.START_ANGLE else 1
                mdf = float(w["mdf_hz"].to_numpy()[min(int((t - tt[0]) * C.FS), len(w) - 1)])
                scorer.on_features(t * 1e6, ang, g("env"), mdf, g("upper_dev_deg"), state)
            # 100 Hz IMU (already derived signals in the synthetic log)
            for t in np.arange(tt[0], tt[-1], 1 / 100):
                g = lambda c: float(np.interp(t, tt, w[c].to_numpy()))
                scorer.on_imu_derived(t * 1e6, g("trunk_cm_deg"), g("upper_gyro_dps"),
                                      g("fore_gyro_dps"), g("acc_max_g"))
            res = scorer.on_rep_event(tt[-1] * 1e6, r.fw_score, r.fw_flags)
            t0 = tt[-1] + 2.0                            # 2 s gap between reps
            if res is None:
                continue
            rows.append({"set": st, "rep": r.rep, "true": r.label, "firmware": r.fw_label,
                         "fw_score": r.fw_score, "ml": res["ml_label"],
                         "conf": res["ml_confidence"], "ml_score": res["ml_score"],
                         "therapist": r.therapist_score})
            if not a.quiet:
                ok = "✓" if res["ml_label"] == r.label else "✗"
                print(f"set {st} rep {r.rep:2d}  true={r.label:13s} fw={r.fw_label:13s} "
                      f"ml={res['ml_label']:13s} ({res['ml_confidence']:.2f}) {ok}  "
                      f"score fw={r.fw_score:5.1f} ml={res['ml_score']:5.1f} PT={r.therapist_score:5.1f}")
    D = pd.DataFrame(rows)
    print(f"\nreplayed {len(D)} reps   ML agrees with label: {(D.ml == D.true).mean():.1%}   "
          f"firmware agrees: {(D.firmware == D.true).mean():.1%}")


if __name__ == "__main__":
    main()
