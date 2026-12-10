#!/usr/bin/env bash
# Equivalence test: v9's session logic must behave exactly like v8's.
#
# Builds the same scenario driver (sim.cpp) twice, against the real sources of
# rehabsense_v8 and rehabsense_v9, with the hardware replaced by recorders
# (stubs.cpp). Each scenario's transcript - every printed line, haptic cue and
# Bluetooth event, with its time - must be identical, once the "# ML" lines
# that only v9 prints are set aside. Then it checks those ML lines exist.
#
# Usage: ./run.sh            (needs g++; about 20 s)
# Exit:  0 identical, 1 a difference (the first lines of the diff are printed).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
V9="$HERE/../.."
V8="${RS_V8:-$V9/../../../firmware-pcb/rehabsense_v8}"      # v8 stays in final/firmware-pcb
OUT="${RS_TEST_OUT:-$HERE/out}"
mkdir -p "$OUT"
CXX="${CXX:-g++}"
FLAGS=(-std=gnu++17 -O1 -g -Wall -Wno-unused-function -I"$HERE/stubs" -I"$HERE")

# v8: a flat folder. The modules under test, as they are in the repo.
"$CXX" "${FLAGS[@]}" -DRS_V8 -I"$V8" -o "$OUT/sim_v8" \
  "$HERE/sim.cpp" "$HERE/stubs.cpp" \
  "$V8"/{rep,score,fatigue,pace,autopause,progress,params,rs_log,comms}.cpp

# v9: the src/ tree, including the ML module and the app's control step.
gcc -O1 -DESP_PLATFORM -I"$HERE/stubs" -c "$V9/src/ml/model/rehab_ml_features.c" -o "$OUT/f.o"
gcc -O1 -DESP_PLATFORM -I"$HERE/stubs" -c "$V9/src/ml/model/rehab_ml_model.c" -o "$OUT/m.o"
gcc -O1 -DESP_PLATFORM -I"$HERE/stubs" -c "$V9/src/ml/model/rehab_ml_selftest_arduino.c" -o "$OUT/s.o"
"$CXX" "${FLAGS[@]}" -I"$V9/src" -o "$OUT/sim_v9" \
  "$HERE/sim.cpp" "$HERE/stubs.cpp" \
  "$V9"/src/session/{rep,score,fatigue,autopause,progress}.cpp \
  "$V9"/src/feedback/pace.cpp "$V9"/src/config/params.cpp "$V9"/src/core/rs_log.cpp \
  "$V9"/src/link/console.cpp "$V9"/src/ml/ml.cpp "$V9"/src/app/app.cpp \
  "$OUT/f.o" "$OUT/m.o" "$OUT/s.o"

fail=0; n=0; mlLines=0; mlVerdicts=0; agree=0
for s in $("$OUT/sim_v8" --list); do
  "$OUT/sim_v8" "$s"          > "$OUT/$s.v8.txt"
  "$OUT/sim_v9" "$s"          > "$OUT/$s.v9.txt"
  "$OUT/sim_v9" "$s" --ml-off > "$OUT/$s.v9off.txt"
  # v9-only output: the ML lines, and the m / m? / mt line in the help text
  grep -v ' L # ML \| L #   m   ML shadow' "$OUT/$s.v9.txt"    > "$OUT/$s.v9.noml.txt" || true
  grep -v ' L # ML \| L #   m   ML shadow' "$OUT/$s.v9off.txt" > "$OUT/$s.v9off.noml.txt" || true
  for v in v9 v9off; do
    if ! diff -q "$OUT/$s.v8.txt" "$OUT/$s.$v.noml.txt" > /dev/null; then
      echo "DIFFERENT: $s ($v vs v8)"; diff "$OUT/$s.v8.txt" "$OUT/$s.$v.noml.txt" | head -20; fail=1
    fi
  done
  # With ML off, the only ML lines are the boot self-test and "shadow mode off"
  if grep -q ' L # ML rep\| L # ML not counted' "$OUT/$s.v9off.txt"; then
    echo "ML printed a verdict with shadow mode off: $s"; fail=1
  fi
  n=$((n + 1))
  mlLines=$((mlLines + $(grep -c ' L # ML rep\| L # ML not counted' "$OUT/$s.v9.txt" || true)))
  mlVerdicts=$((mlVerdicts + $(grep ' L # ML rep\| L # ML not counted' "$OUT/$s.v9.txt" | grep -vc 'no verdict' || true)))
  agree=$((agree + $(grep -c ' L # ML .* agree ' "$OUT/$s.v9.txt" || true)))
done

reps=$(cat "$OUT"/*.v8.txt | grep -c ' L # REP \| L # NOT COUNTED' || true)
echo "scenarios: $n   counted + passive reps: $reps   ML lines: $mlLines (verdicts $mlVerdicts, agree with rules $agree)"
if grep -q 'self-test PASS: 5/5' "$OUT/clean_session.v9.txt"; then echo "ML self-test: PASS 5/5 on the host"
else echo "ML self-test did not pass on the host"; fail=1; fi
[ "$reps" = "$mlLines" ] || { echo "expected one ML line per counted or passive rep ($reps), got $mlLines"; fail=1; }
[ $fail = 0 ] && echo "v9 matches v8 in every scenario" || echo "v9 differs from v8"
exit $fail
