#!/usr/bin/env bash
# Copy the on-device ML module into this sketch (src/ml/model/).
#
# Run after a model re-export. The Arduino IDE ignores this file. Sources, first
# one found wins (or pass a folder as the only argument):
#
#   ../../firmware/main/ml        the ESP-IDF tree's generated module, if present
#                                 (tools/export_c.py / make_selftest.py write it)
#   ../../rehabsense_v6_ml/src/ml the copy rehabsense_v6_ml shipped with (v9's source)
#
# Copied verbatim: rehab_ml.h, rehab_ml_features.c, rehab_ml_model.c, and the
# generated self-test, renamed rehab_ml_selftest_impl.h so the IDE does not
# compile it on its own. src/ml/model/rehab_ml_selftest_arduino.c (hand-written,
# never overwritten) includes it with ESP_LOGI pointed at the Serial Monitor and
# Bluetooth. src/ml/ml.cpp is the glue and is not touched either.
#
# Note: final/ml (the rsml pipeline) exports a different model - 28 features,
# 6 classes, and no C feature extractor - so it cannot be dropped in here.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DST="$HERE/src/ml/model"
if [ $# -ge 1 ]; then SRC="$1"
elif [ -d "$HERE/../../firmware/main/ml" ]; then SRC="$HERE/../../firmware/main/ml"
else SRC="$HERE/../../rehabsense_v6_ml/src/ml"; fi

mkdir -p "$DST"
cp "$SRC/rehab_ml.h" "$SRC/rehab_ml_features.c" "$SRC/rehab_ml_model.c" "$DST/"
if [ -f "$SRC/rehab_ml_selftest.c" ]; then cp "$SRC/rehab_ml_selftest.c" "$DST/rehab_ml_selftest_impl.h"
else cp "$SRC/rehab_ml_selftest_impl.h" "$DST/rehab_ml_selftest_impl.h"; fi
echo "ML module synced from $SRC: $(grep -o 'return "[^"]*"' "$DST/rehab_ml_model.c" | head -1 | cut -d'"' -f2)"
echo "Now rebuild, check the boot line '# ML self-test PASS', and run test/host/run.sh."
