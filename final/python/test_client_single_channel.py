#!/usr/bin/env python3
"""
Regression test: the client's drain task must survive a one-channel device.

With EMG_N_CHANNELS = 1 the recorder used to index clip_count[1] and unpack
(a, b) from one-channel samples. The first status frame raised IndexError
inside the drain task, the task died silently, and every later frame piled up
in the queue: `rehab_client.py --sim` logged 0 features and ~24,000 "gaps".
test_sim_session.py did not catch it because it drives its own drain, not the
client's Recorder.

Also checks the optional ML second opinion end to end (skipped if
scikit-learn is not installed).

    python3 test_client_single_channel.py
"""
import asyncio
import pathlib
import sys
import tempfile

import rehab_client as rc
import rehab_protocol as p
import rehab_sim

fails = 0


def check(cond, msg):
    global fails
    print(("  ok:   " if cond else "  FAIL: ") + msg)
    fails += 0 if cond else 1


async def run_session(ml=None, seconds=120.0):
    prof = rehab_sim.demo_scenario()
    prof.speed = 400.0
    sim = rehab_sim.SimulatedDevice(prof)
    client = rehab_sim.LoopbackClient(sim)
    with tempfile.TemporaryDirectory() as d:
        rec = rc.Recorder(pathlib.Path(d))
        sess = rc.Session(rec, ml=ml)
        dev = asyncio.create_task(sim.run(duration_s=seconds))
        await asyncio.sleep(0)
        async with client:
            for u in (p.UUID_RAW, p.UUID_EVENTS, p.UUID_BACKFILL, p.UUID_STATUS):
                await client.start_notify(u, sess.on_notify)
            await client.write_gatt_char(p.UUID_CONTROL, p.cmd_start(0), response=False)
            drain = asyncio.create_task(sess.drain(client))
            await dev
            for _ in range(200):                     # let the queue empty
                if sess.queue.empty():
                    break
                await asyncio.sleep(0.01)
            drain.cancel()
            await asyncio.gather(drain, return_exceptions=True)
        rec.close()
        lines = (rec.dir / "features.csv").read_text().splitlines()
        ml_lines = (rec.dir / "ml.csv").read_text().splitlines()
    return sess, lines, ml_lines


print(f"\n[1] one-channel device (EMG_N_CHANNELS = {p.EMG_N_CHANNELS}) through the client's recorder")
sess, feat_lines, _ = asyncio.run(run_session())
check(sess.counts["status"] > 0, f"status frames recorded ({sess.counts['status']})")
check(sess.counts["features"] > 1000, f"feature frames recorded ({sess.counts['features']})")
check(sess.counts["emg"] > 0 and sess.counts["imu"] > 0, "EMG and IMU frames recorded")
check(sess.gaps == 0, f"no queue overflow ({sess.gaps} gaps)")
check(sess.bad_frames == 0, f"no frame raised ({sess.bad_frames} bad)")
check(len(sess.results) > 0, f"repetitions recorded ({len(sess.results)})")
header = feat_lines[0].split(",")
row = feat_lines[1].split(",")
check(len(row) == len(header), "features.csv rows line up with the header")
check(row[header.index("env_b")] == "" and row[header.index("angle_deg")] != "",
      "a missing second channel is blank, and the angle stays in its column")

print("\n[2] ML second opinion (optional)")
try:
    from rsml.live import LiveRepScorer
except ImportError as exc:
    print(f"  skip: {exc}")
else:
    model = pathlib.Path(__file__).parent / "rsml_models/real/rehabsense_rep_model.joblib"
    ml = LiveRepScorer(str(model), target_angle=110, ready_state=int(p.RepState.READY))
    sess, _, ml_lines = asyncio.run(run_session(ml=ml))
    check(len(sess.ml_results) >= len(sess.results), f"every repetition scored ({len(sess.ml_results)})")
    check(len(ml_lines) == len(sess.ml_results) + 1, "ml.csv has one row per scored repetition")
    check(all(r["ml_label"] in ml.model.classes for r in sess.ml_results), "labels come from the model's classes")
    check(sess.bad_frames == 0, "scoring never broke frame handling")

print(f"\n{'all checks passed' if not fails else f'{fails} FAILED'} ({fails} failures)")
sys.exit(1 if fails else 0)
