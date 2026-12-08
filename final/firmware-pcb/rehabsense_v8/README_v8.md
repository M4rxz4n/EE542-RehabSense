# RehabSense v8: demo firmware (7 Dec 2026)

v8 is v7 (Aidan's 4 Dec bench version) with two changes the team agreed on after the
7 Dec full-system test (`test-logs/20261207-222136_p4_v7`):

1. **Looser counting rules for the demo** (Andy, 7 Dec). In the v7 test, normal curls
   were often rejected as "partial" (the arm read 12-30 deg when straight, below 10 was
   needed) and every rep was flagged SHOULDER (25-36 deg) and usually SWING.
2. **Lower Bluetooth transmit power** (Andy, 7 Dec). The XIAO has no antenna on its U.FL
   socket, and the link dropped on small movements.

Everything else is unchanged from v7: same pins, EMG filter (40 Hz 4th-order HP, 60 Hz
notch, 4x oversampling), `EMG_ENV_GAIN` 40, biceps on CH2 / Tri-Electrode2, same BLE
protocol, so the app needs no change.

## Changed settings (`params.h`, `calib.cpp`)

| Setting | v7 | v8 | Effect |
|---|---|---|---|
| `start_deg` / finish below | 15 / 10 deg | **25 / 20 deg** | the arm only has to be "mostly straight" |
| `peak_fraction` | 0.80 | **0.70** | target reached at 70 % of the calibrated bend |
| `rep_timeout_s` | 10 s | **15 s** | more time per curl |
| `stall_s` | 1 s | **2 s** | pausing low down doesn't restart the rep timer as fast |
| `tempo_min_s` | 3 s | **2 s** | only really rushed curls are flagged |
| `passive_min_on` | 60 % | **40 %** | biceps needs to be on for 40 % of the lift |
| `swing_dps` / `swing_ms` | 30 deg/s / 200 ms | **60 deg/s / 300 ms** | SWING only for real swinging |
| `lift_min_s` | 0.5 s | **0.3 s** | momentum flag only for very fast lifts |
| `shoulder_deg` | 20 deg | **35 deg** | SHOULDER only for a clear shoulder lift / lean |
| `drop_dps` | 150 deg/s | **250 deg/s** | DROP only when the arm really falls |
| Fatigue `fat_range_pct` / `fat_effort_pct` / `fat_slow_pct` | 85 / 125 / 140 % | **70 / 200 / 180 %** | a set isn't ended early by normal variation |
| Calibration straight arm: max movement / max angle after saving | 20 deg/s / 5 deg | **35 deg/s / 10 deg** | the straight-arm step (and `z`) passes more easily |
| `BLE_TX_DBM` | library default | **9 dBm** | tested best with no antenna (8 Dec); change live with `tx` |

## Bluetooth transmit power and link stability (fixed 23:30, 7 Dec)

The first v8 `tx` command used `NimBLEDevice::setPower()`, which on the ESP32-S3 does not
reach a live connection and reads back 0 dBm whatever was asked (`tx20` answered "now 0 dBm").
`ble.cpp` now uses `esp_ble_tx_power_set_enhanced()` for advertising, scan, init, default and
the live connection handle, and re-applies the power in `onConnect`. The link's supervision
timeout is now 6 s (was 4 s; 10 s was tried and dropped a Mac within 1 s, Apple allows at most 6 s), so a short fade while the arm moves no longer drops it
(the 7 Dec drops were reason 0x208 = supervision timeout).


`tx?` shows it, `tx-6` sets it (dBm, -24 to 20; the chip uses steps of 3). The boot banner
prints it. Lower power can make a link with no antenna more stable but shortens range:
at the demo, try `tx0`, `tx-6`, `tx-12` with the laptop/phone where it will be, keep the
best, and put that number in `BLE_TX_DBM`. The real fix is an antenna on the U.FL socket.

Measured 8 Dec, Mac dashboard, no antenna (`test-logs/20261207-235521_p5_ble`): **0 dBm**
dropped within seconds; **20 dBm** connections lasted 7-43 s; **9 dBm** held 80+ s. Drops are
reason 0x208 (radio link lost); 0x213 is the dashboard closing the link itself. v8 defaults to 9 dBm.

## Flash

Arduino IDE: board XIAO_ESP32S3, USB CDC On Boot: Enabled, open `rehabsense_v8.ino`,
upload. Battery switch OFF whenever USB is plugged in. Then calibrate again (`c`):
the saved target from v7 sessions is kept.

`verify_build.sh` compiles the PCB, PCB + MyoWare and breadboard builds (all build).
Not yet run on the board.

## For after the demo

Put the stricter v7 values back for real patient use, or tune them from the logged sets.
