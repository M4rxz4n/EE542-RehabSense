#!/usr/bin/env bash
# Copy the on-device ML module from the ESP-IDF tree into this sketch.
#
# Run after every model re-export (tools/export_c.py / make_selftest.py
# regenerate ../firmware/main/ml/). The Arduino IDE ignores this file.
# Generated files are copied verbatim, except:
#
#   rehab_ml_selftest.c  -> src/ml/rehab_ml_selftest_impl.h
#       It logs with ESP_LOGI, which the Arduino core compiles out at its
#       default log level. Renamed to .h so the IDE does not compile it on its
#       own; src/ml/rehab_ml_selftest_arduino.c includes it with ESP_LOGI
#       pointed at Log (Serial Monitor + Bluetooth Messages).
#   rehab_ml_shadow.c    -> not copied; ml.cpp does its job for this sketch.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/../firmware/main/ml"
DST="$HERE/src/ml"
mkdir -p "$DST"
cp "$SRC/rehab_ml.h" "$SRC/rehab_ml_features.c" "$SRC/rehab_ml_model.c" "$DST/"
cp "$SRC/rehab_ml_selftest.c" "$DST/rehab_ml_selftest_impl.h"
echo "ML module synced: $(grep -o 'return "[^"]*"' "$DST/rehab_ml_model.c" | head -1 | cut -d'"' -f2)"
