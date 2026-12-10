#!/usr/bin/env python3
"""
Add training data and retrain, in one step.

  1. Put your files in  new_data/   (see new_data/README.md)
  2. python train.py               read everything, retrain, print before / after
  3. python train.py --install     also copy a better sleeve model into ../firmware

Two models learn from the data, depending on what a file contains:
  sleeve model      runs on the sleeve; the app and dashboard show its verdicts
  recordings model  runs on a laptop only; angle + EMG, learns from saved sessions
Nothing already in data/ is removed, and running it twice adds nothing twice.
"""
from __future__ import annotations

import argparse
import csv
import json
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
NEW, REC = ROOT / "new_data", ROOT / "data" / "recordings"
FW_MODEL = ROOT.parent / "firmware" / "rehabsense_v9" / "src" / "ml" / "model" / "rehab_ml_model.c"
sys.path.insert(0, str(ROOT))


def say(s=""):
    print(s, flush=True)


# ---------------------------------------------------------------- saved sessions -> data/recordings
def from_dashboard(s: dict):
    """One session of the dashboard's 'Export progress (.json)'."""
    t, m = s.get("trace"), s.get("summary") or {}
    if not t or not t.get("ang"):
        return None
    col = lambda k: [float(v) for v in str(t[k]).split(",")]
    for p in t.get("partials", []):      # went high enough but timed out [FC6]: not a short rep
        if p.get("timeout") is not None or (p.get("needed") and p["peak"] >= p["needed"]):
            p["needed"] = None
    return {"key": m.get("fp"), "date": m.get("date", "undated"), "name": m.get("name") or "dashboard session", "trace": t,
            "samples": list(zip((v / 100 for v in col("tm")), (v / 10 for v in col("ang")), col("emg")))}


def from_app(s: dict):
    """One session of the phone app's export."""
    if s.get("source") == "demo" or not s.get("trace"):
        return None
    c, t0 = s.get("config", {}), s.get("trace_t0_us")
    if t0 is None:
        return None
    first = s["trace"][0]["t"]
    reps, partials = [], []
    for r in s.get("reps", []):
        time, f = (r["at_us"] - t0) / 1e6, int(r.get("comp_flags", 0))
        if r["outcome"] in ("partial", "passive"):
            need = r.get("needed_deg")
            partials.append({"time": time, "peak": r["peak_angle_deg"],
                             "passive": r.get("biceps_percent", 0) if r["outcome"] == "passive" else None,
                             "needed": need if r["outcome"] == "partial" and need and r["peak_angle_deg"] < need else None})
        else:
            reps.append({"time": time, "peak": r["peak_angle_deg"], "set": r.get("set"), "score": r.get("score"),
                         "tempo": r.get("tempo_text"), "shoulder": bool(f & 1), "momentum": bool(f & 4), "drop": bool(f & 8)})
    trace = {"reps": reps, "partials": partials, "p": {"target": c.get("target_angle_deg", 90), "tempoMin": c.get("tempo_min_s", 2),
                                                       "tempoMax": c.get("tempo_max_s", 8), "peakLine": c.get("peak_angle_deg", 63)}}
    return {"key": s.get("id"), "date": str(s.get("started_at", "undated"))[:10], "name": s.get("note") or "app session", "trace": trace,
            "samples": [((x["t"] - first) / 1000, x["a"], x["e"]) for x in s["trace"]]}


def fingerprint(samples):
    return (len(samples), round(sum(a for _, a, _ in samples)), round(sum(e for *_, e in samples)))


def add_recordings(sessions) -> int:
    REC.mkdir(parents=True, exist_ok=True)
    have, top = set(), 0
    for d in REC.iterdir():
        if (d / "samples.csv").exists():
            with open(d / "samples.csv", newline="") as fh:
                have.add(fingerprint([(float(r["time_s"]), float(r["angle_deg"]), float(r["emg"] or -1)) for r in csv.DictReader(fh)]))
        if m := re.match(r"(\d+)", d.name):
            top = max(top, int(m[1]))
    added = 0
    for s in sessions:
        fp = fingerprint(s["samples"])
        if fp in have:
            say(f"  already here: {s['date']} {s['name']}")
            continue
        if not s["trace"].get("reps") and not s["trace"].get("partials"):
            say(f"  no reps, skipped: {s['date']} {s['name']}")
            continue
        have.add(fp); top += 1; added += 1
        d = REC / re.sub(r"[^\w .-]", "", f"{top:02d} {s['date']} {s['name']}")[:70].strip()
        d.mkdir()
        with open(d / "samples.csv", "w", newline="") as fh:
            w = csv.writer(fh); w.writerow(["time_s", "angle_deg", "emg"])
            w.writerows((f"{t:.2f}", f"{a:.1f}", f"{e:.0f}") for t, a, e in s["samples"])
        (d / "session.json").write_text(json.dumps({"rehabsense": "saved-sessions", "v": 1, "sessions": [{"trace": s["trace"]}]}))
        say(f"  added: {d.name} ({len(s['trace']['reps'])} reps, {len(s['trace']['partials'])} partial or not counted)")
    return added


# ---------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", action="store_true", help="copy the new sleeve model into ../firmware if it beats the current one")
    ap.add_argument("--force", action="store_true", help="with --install: copy it even if it does not")
    ap.add_argument("--restore", action="store_true", help="put v9's original model back into ../firmware and stop")
    ap.add_argument("--retrain", action="store_true", help="retrain the recordings model even if no session was added")
    a = ap.parse_args()
    from sleeve_model import sleeve
    if a.restore:
        shutil.copyfile(sleeve.BASE_C, FW_MODEL); say("v9's original model is back in the firmware. Upload the sketch again."); return

    files = sorted(p for p in NEW.rglob("*") if p.suffix.lower() in (".txt", ".log", ".json"))
    say(f"[1] new_data: {len(files)} file{'' if len(files) == 1 else 's'}")
    rows, sessions = [], []
    for f in files:
        rel = f.relative_to(NEW)
        person = rel.parts[0] if len(rel.parts) > 1 else "unknown"
        word = re.match(r"[a-z]+", f.name.lower())
        label = word[0] if word and word[0] in sleeve.CLASSES else None
        text = f.read_text(encoding="utf-8", errors="replace")
        got, saved = [], []
        if f.suffix.lower() == ".json":
            try:
                j = json.loads(text)
            except ValueError:
                say(f"  {rel}: not readable as JSON, skipped"); continue
            if j.get("rehabsense") == "saved-sessions":
                saved = [from_dashboard(s) for s in j["sessions"]]
            elif j.get("format") == "rehabsense-progress":
                for k, s in enumerate(j["sessions"]):
                    if s.get("source") == "demo":
                        continue
                    # the app keeps earlier lines, so only read from where this session began
                    msg = s.get("messages", [])
                    begins = [i for i, x in enumerate(msg) if "# New session" in x or "=== Calibration done" in x]
                    words = re.findall(r"[a-z]+", str(s.get("note", "")).lower())
                    mine = next((w for w in words if w in sleeve.CLASSES), label)      # the note is the label
                    got += sleeve.read_lines(msg[begins[-1]:] if begins else msg, f"{rel}#{s.get('id', k)}",
                                             person if person != "unknown" else str(s.get("patient_id")), mine)
                saved = [from_app(s) for s in j["sessions"]]
            else:
                say(f"  {rel}: not a dashboard or app export, skipped"); continue
            saved = [s for s in saved if s]
        elif re.search(r"^# SIMULATED", text, re.M):
            say(f"  {rel}: simulated demo, skipped"); continue
        else:
            got = sleeve.read_lines(text.splitlines(), str(rel), person, label)
        rows += got; sessions += saved
        lab = sum(1 for r in got if r["label"])
        say(f"  {rel}: " + (", ".join(x for x in (f"{len(got)} reps with model inputs ({lab} labelled)" if got else "",
                                                  f"{len(saved)} saved sessions" if saved else "") if x) or "nothing to train on"
            + (" (no # MLF lines: was RS_ML_COLLECT set to 1?)" if f.suffix.lower() != ".json" else "")))
    # the same log dropped in twice (or a log and its phone export) must not count twice
    seen, uniq = set(), []
    for r in sorted(rows, key=lambda r: r["label"] is None):      # keep the labelled copy
        k = tuple(round(r[n], 3) if r[n] == r[n] else None for n in sleeve.FEATURES)
        if k not in seen:
            seen.add(k); uniq.append(r)
    if len(uniq) < len(rows):
        say(f"  {len(rows) - len(uniq)} duplicate reps ignored")

    say("\n[2] Sleeve model (what the app and dashboard show)")
    res = sleeve.train(uniq, ROOT / "sleeve_model" / "out", say)
    if a.install and res:
        if res["ok"] or a.force:
            shutil.copyfile(res["c"], FW_MODEL)
            say(f"\n  Installed in the firmware: {res['id']}\n  Now set RS_ML_COLLECT back to 0 in src/ml/ml.h, upload the sketch, and check for 'ML self-test PASS: 5/5'.")
        else:
            say("\n  Not installed. (--install --force copies it anyway.)")
    elif res and res["ok"]:
        say("\n  To put it on the sleeve: python train.py --install")

    say("\n[3] Recordings model (laptop only, angle + EMG)")
    added = add_recordings(sessions)
    if added or a.retrain:
        from rsml import real_data
        real_data.do_import(REC, ROOT / "data" / "real", ["simulated patient"])
        real_data.do_train(ROOT / "data" / "real", ROOT / "models_real")
    else:
        say("  No new sessions, so it stays as it is.")


if __name__ == "__main__":
    main()
