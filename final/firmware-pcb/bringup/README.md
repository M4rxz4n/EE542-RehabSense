# PCB bring-up sketches (Andy's steps 2-4)

Flash these one at a time on the XIAO before the full firmware. In Arduino IDE use board **XIAO_ESP32S3** and set **USB CDC On Boot: Enabled**.
Each folder has its own copy of `board_pins.h`.

| Step | Sketch | Pass looks like |
|---|---|---|
| 2 IMU | `bringup_1_imu` | Bus 0 shows 0x5A and 0x68. Bus 1 shows nothing (second board not connected yet). Flat board: az ≈ +1.00 g and gyro ≈ 0. |
| 3 Haptic | `bringup_2_haptic` | `DRV2605L OK` and diagnostic `PASS` for each board, a 1 s buzz from each at boot, `b` / `!b` buzz. `s` / `!s` decodes the status register (OVERCURRENT = shorted output), `x` / `!x` re-runs the motor check. Effects 1–9 are short clicks; try `e14`, `e47`, `e118`. |
| 4 EMG | `bringup_3_emg` | Both channels ~1500 mV at boot. Starts on channel 2 (Tri-Electrode2 = biceps) in the 1-line-per-second `s` view; squeeze p-p should be clearly larger than rest. `d` streams both channels raw at 1 kHz for the logger. |
| 5 All | `../rehabsense_v7` | Boots without the second board ("bench mode", upper IMU only). Run `e` and `hm`. |
| 6 Second board | `bringup_1_imu`, `bringup_2_haptic` again | Bus 1 shows 0x5A and 0x69. `!b` buzzes motor 2. |

EMG sketch commands: `1`/`2` picks the channel (1 = Tri-Electrode1 / triceps, 2 = Tri-Electrode2 / biceps), `p`/`r`/`s`/`d` picks the view (plot / raw 1 kHz / stats / dual raw CSV), `w`/`b` picks the filter (v7: 40 Hz 4th-order HP + 60 Hz notch / BioAmp band), and `g<x>` sets the envelope gain (v7 uses 40).

Record any of these with `../tools/rs_serial_log.py`. See `../TESTING.md` for the full procedure and current status.
