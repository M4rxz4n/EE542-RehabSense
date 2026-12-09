#!/usr/bin/env python3
"""Mutation check for the host equivalence test (run.sh).

A test that always passes proves nothing. Each mutant below is a small,
deliberate behaviour change made to a throwaway copy of v9; run.sh must report
a difference for every one. Run after changing the scenarios in sim.cpp.

Usage: python3 test/host/mutate.py     (about 2 minutes)
"""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
V9 = os.path.normpath(os.path.join(HERE, "..", ".."))
V8 = os.path.normpath(os.path.join(V9, "..", "rehabsense_v8"))
WORK = os.path.join(tempfile.gettempdir(), "rs_mutants")

MUTANTS = [
    ("partial threshold", "src/session/rep.cpp",
     "if (rep.peakDeg >= 0.5f * P.target_deg) {    // a real attempt",
     "if (rep.peakDeg >= 0.6f * P.target_deg) {    // a real attempt"),
    ("rep event duration", "src/session/rep.cpp",
     "(uint32_t)(dur * 1000));", "(uint32_t)(dur * 1000) + 1);"),
    ("command missing", "src/link/console.cpp", '{"ec?", cmdEmgChannelShow},', ""),
    ("loop order", "src/app/app.cpp",
     "  ml_tick();                         // ML shadow: feed this tick to the rep window\n  rep_update();",
     "  rep_update();\n  if (!sessionDone) console_print_live();\n  ml_tick();"),
    ("swing timing", "src/session/rep.cpp",
     "rep.swingMs += (uint16_t)(1000.0f / SAMPLE_HZ);", "rep.swingMs += (uint16_t)(2000.0f / SAMPLE_HZ);"),
    ("ML changes a sensor value", "src/ml/ml.cpp",
     "void ml_rep_end() {\n  res.valid = 0;", "void ml_rep_end() {\n  res.valid = 0; velDeg -= 4.0f;"),
    ("fatigue order", "src/session/rep.cpp",
     "  RepScore s = reportCountedRep(dur, onRatio);\n  bool tired = checkFatigue(dur);",
     "  bool tired = checkFatigue(dur);\n  RepScore s = reportCountedRep(dur, onRatio);"),
]

ok = True
for i, (name, rel, a, b) in enumerate(MUTANTS):
    root = os.path.join(WORK, f"m{i}")
    if os.path.exists(root):
        shutil.rmtree(root)
    os.makedirs(root)
    shutil.copytree(V9, os.path.join(root, "rehabsense_v9"), ignore=shutil.ignore_patterns("out"))
    os.symlink(V8, os.path.join(root, "rehabsense_v8"))
    p = os.path.join(root, "rehabsense_v9", rel)
    s = open(p).read()
    assert a in s, (name, a)
    open(p, "w").write(s.replace(a, b, 1))
    r = subprocess.run(["bash", os.path.join(root, "rehabsense_v9/test/host/run.sh")],
                       env={**os.environ, "RS_TEST_OUT": os.path.join(root, "out")},
                       capture_output=True, text=True)
    caught = r.returncode != 0
    ok &= caught
    print(f"{'caught ' if caught else 'MISSED '} {name}: {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr[-200:]}")
sys.exit(0 if ok else 1)
