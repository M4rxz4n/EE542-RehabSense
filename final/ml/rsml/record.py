"""
Step 2a - Recording REAL training data from the sleeve.

SessionRecorder uses the exact same window builder as the live scorer
(LiveRepScorer.build_window). That is deliberate: if training windows and live
windows are cut differently, the model is tested on data that looks different
from what it learned on ("train/serve skew"). Our replay test caught exactly
that bug during development - one shared code path prevents it.

In the host, during a data-collection session:

    rec = SessionRecorder("data/real", subject="V03", session=1, target_angle=100)
    rec.start_set(set_no=1)                       # on every START_SESSION
    rec.on_features(...); rec.on_imu(...)         # same calls as LiveRepScorer
    rec.on_rep_event(t_us, firmware_score, firmware_flags)
    ...
    rec.save()                                    # appends to windows.csv.gz / reps.csv

Then attach labels from the staging protocol sheet:

    python -m rsml.record label --data data/real --protocol protocol.csv [--scores scores.csv]

protocol.csv  (one row per staged block - see guide Step 3):
    subject,session,set,rep_from,rep_to,label
    V03,1,1,1,5,clean
    V03,1,1,6,10,shoulder_hike
scores.csv   (optional, therapist ratings from video):
    subject,session,set,rep,therapist_score
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import pandas as pd

from . import config as C
from .live import LiveRepScorer
from .rules import firmware_grade


class SessionRecorder(LiveRepScorer):
    def __init__(self, out_dir, subject: str, session: int, target_angle: float, **kw):
        super().__init__(bundle_path=None, target_angle=target_angle, **kw)  # no model needed
        self.out = Path(out_dir)
        self.subject, self.session = subject, int(session)
        self.set_no, self.rep_no = 1, 0
        self.windows, self.rows = [], []

    def start_set(self, set_no: int):
        self.set_no, self.rep_no = int(set_no), 0
        self.last_end = -1e18

    def on_rep_event(self, t_us, firmware_score=None, firmware_flags=None, partial=False):
        w = self.build_window(t_us / 1e6)
        self.last_end = t_us / 1e6
        if w is None:
            return None
        self.rep_no += 1
        fw = firmware_grade(w, self.target)
        self.windows.append(w)
        self.rows.append({
            "subject": self.subject, "session": self.session, "set": self.set_no,
            "rep": self.rep_no, "target_angle": self.target, "partial": int(partial),
            "device_score": firmware_score, "device_flags": firmware_flags,
            "fw_score": fw["score"], "fw_label": fw["label"], "fw_flags": fw["flags"],
        })
        return self.rows[-1]

    def save(self):
        self.out.mkdir(parents=True, exist_ok=True)
        wpath, rpath = self.out / "windows.csv.gz", self.out / "reps.csv"
        start = int(pd.read_csv(rpath)["rep_uid"].max()) + 1 if rpath.exists() else 0
        W = []
        for k, w in enumerate(self.windows):
            w = w.copy()
            w.insert(0, "rep_uid", start + k)
            W.append(w)
        R = pd.DataFrame(self.rows)
        R.insert(0, "rep_uid", range(start, start + len(R)))
        if W:
            pd.concat(W).round(4).to_csv(wpath, mode="a", header=not wpath.exists(), index=False)
            R.to_csv(rpath, mode="a", header=not rpath.exists(), index=False)
        (self.out / "README.json").write_text(json.dumps(
            {"source": "recorded", "fs_hz": C.FS, "signals": C.SIGNALS, "classes": C.CLASSES}, indent=2))
        print(f"saved {len(R)} reps to {self.out}")
        self.windows, self.rows = [], []


def attach_labels(data: Path, protocol: Path, scores: Path | None):
    R = pd.read_csv(data / "reps.csv")
    P = pd.read_csv(protocol)
    bad = set(P["label"]) - set(C.CLASSES)
    if bad:
        raise SystemExit(f"unknown labels in protocol: {bad}; allowed: {C.CLASSES}")
    R["label"] = None
    for p in P.itertuples():
        m = ((R.subject == p.subject) & (R.session == p.session) & (R.set == p.set)
             & (R.rep >= p.rep_from) & (R.rep <= p.rep_to))
        R.loc[m, "label"] = p.label
    if scores is not None:
        S = pd.read_csv(scores)
        R = R.drop(columns=["therapist_score"], errors="ignore").merge(
            S, on=["subject", "session", "set", "rep"], how="left")
    n_missing = R["label"].isna().sum()
    R.to_csv(data / "reps.csv", index=False)
    print(f"labelled {len(R) - n_missing}/{len(R)} reps"
          + (f" - {n_missing} have no label and will be ignored in training" if n_missing else ""))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    lab = sub.add_parser("label")
    lab.add_argument("--data", required=True)
    lab.add_argument("--protocol", required=True)
    lab.add_argument("--scores")
    a = ap.parse_args()
    attach_labels(Path(a.data), Path(a.protocol), Path(a.scores) if a.scores else None)


if __name__ == "__main__":
    main()
