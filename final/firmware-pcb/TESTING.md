# RehabSense PCB test procedure (v7)

## Status: where we left off (4 Dec 2026)

| Phase | Result | Log folder (`test-logs/`) |
|---|---|---|
| 1 IMUs | ✅ **Pass.** Both BMI270s stream at 20 Hz, no read errors in 250 s. Gyro bias and noise ~0.1 °/s, no dropouts while flexing the FFC. Boot scan not captured (`:reset` bug, since fixed). | `20261204-134804_p1_imu` |
| 2 Haptics | ⚠️ **Main board pass, second board FAIL.** U2 on the second board reports OVERCURRENT (status 0xE1) and fails the built-in check. Diode mode: **U2 pin 9 (OUT−) reads 0 V to GND both ways** (U5 on the main board reads 1.2 V). The motor itself is fine (32 Ω). Library effects 1–9 untested in practice (too short for the ERM; try `e14`, `e47`, `e118`). | `..._p2_haptic`, `..._p2b_haptic` |
| 3 EMG (biceps, CH2) | ✅ **Pass, after a board fix.** The jacks had IN− on the ring-switch pin, so one electrode was disconnected with a plug in. Fixed on the biceps jack by bridging jack pins 4 and 5. After the fix: squeeze ~80 mV RMS vs rest ~4 mV (~31 dB SNR), no clipping, EMG median ~80 Hz, hum ~2 mV. Firmware filter and gain retuned from this run (see README_v7). | `..._p3c_emg` (after the fix); `..._p3_emg`, `..._p3b_emg` (before) |
| 3 EMG (triceps, CH1) | ❌ **Not working.** No gain even unplugged (sits at 1481 mV, ADC noise only). Jack not bridged yet. | – |
| 4 Full v7 | ⏳ **Not started** | – |
| 5 App | ⏳ **Not started** | – |

### Open hardware issues
1. **Electrode jacks (both):** IN− goes to pad 4 (ring *switch*); pad 5 (ring) has no trace on any layer. Fix: bridge pins 4 and 5 on each jack. Done on Tri-Electrode2 (biceps), **still to do on Tri-Electrode1 (triceps)**. Correct this in the KiCad symbol and footprint for any respin.
2. **Second board haptic:** OUT− (U2 pin 9) is shorted to GND. Likely a failed DRV2605L output stage (no visible bridge). Next step: replace U2, or run the low-voltage hot-spot test (0.3–0.5 V, 300–500 mA limit, TP2 to GND).
3. **Triceps channel (CH1):** no signal reaches GPIO3. Bridge its jack first, then compare U6 pin 7 with U7 pin 7 (both cables unplugged), and check C19 (47 µF) and R28 (1 kΩ).
4. **Power:** the XIAO's 3V3 pin and the LTC3113 both drive +3V3D. **Don't connect USB and the battery at the same time** until this has been looked at.
5. **EMG band-pass (design note):** both corners sit at ~3.4 Hz (C20/C19 47 µF with 1 kΩ; R33/R31 1 MΩ with C26/C23 47 nF), so gain peaks at 1–10 Hz, where motion is. Fine for now. If curls clip on motion: C20/C19 → 10 µF, and for a respin C26/C23 → 10 nF with R33/R31 → ~27 kΩ.

### Next session
1. Bridge pins 4 and 5 on the Tri-Electrode1 jack, then re-check CH1 (bring-up 3, type `1`, then `d`).
2. Flash `rehabsense_v7` and run **Phase 4** (`--label p4_v7`). Check `er20` shows `overruns=0` (the new 4× oversampling), and that `e` gives PASS with GAIN near 40.
3. Phase 5 with the app.
4. Replace U2 on the second board when convenient.

---

We test one part at a time, then build up to the whole system: IMUs → haptics → EMG front end → full firmware on the bench → worn on the arm → with the phone app.
Every step is recorded by the serial logger, so the data can be analysed afterwards: EMG noise spectrum, hum, motion artefact, crosstalk between channels, motor noise on the EMG, IMU noise and bias, dropped samples, and rep detection checked against your notes.

**Setup used throughout:** Tri-Electrode2 = **biceps**, Tri-Electrode1 = **triceps**, both references on the elbow. Jumpers: PWR_EN1, PWR_EN2, JP5 and OUT2 bridged; both 2-elec jumpers open.

---

## 0. One-time setup

1. **Python logger.** In a terminal:
   ```
   py -m pip install pyserial
   cd C:\AREAS\skool\Q5\cse475\EE542-RehabSense\final\firmware-pcb\tools
   ```
2. **Arduino IDE:** Board **XIAO_ESP32S3**, **USB CDC On Boot: Enabled**. Libraries: SparkFun BMI270, Adafruit DRV2605, NimBLE-Arduino 2.x.
3. **Power: USB only, no battery on J1.** The XIAO's 3V3 pin is wired straight to the board's +3V3D rail, which the LTC3113 battery regulator (U1) also drives. With USB and the battery both connected, the XIAO's own regulator and U1 fight over the same rail. Test the battery on its own later, with USB unplugged.
4. **Laptop on battery** (charger unplugged) unless a step says otherwise. Chargers inject mains noise into the EMG.

### How to use the logger

**Flash first, then log.** The IDE upload and the logger can't share the COM port. Close the IDE Serial Monitor too.

```
py rs_serial_log.py --label p1_imu
```

- Type board commands exactly as in the Serial Monitor (`c`, `e`, `hm`, …).
- `:step 1.2 flat_still` marks the start of a step. Please type the step names given below, so the log lines up with this document.
- `:note <text>` records what you did or felt. Notes are timestamped, so type them as things happen ("squeeze now", "relaxed", "motor 2 weaker than motor 1").
- `:reset` reboots the board so the boot banner is captured. Pressing the XIAO's **R** button does the same thing.
- `:quit` ends the session. Do this before flashing the next sketch.
- If nothing prints at all, restart with `--dtr`.

Each session goes to `final\firmware-pcb\test-logs\<date>-<time>_<label>\`. Use one session per phase (labels `p1_imu`, `p2_haptic`, …).

---

## Phase 1: IMUs (`bringup/bringup_1_imu`)

Flash, then `py rs_serial_log.py --label p1_imu --quiet-plot`, then `:reset`.

| Step | Do this | Pass |
|---|---|---|
| `:step 1.1 scan` | Just boot (`:reset`) | Bus 0 lists **0x5A 0x68**; bus 1 lists **0x5A 0x69**; both BMI270s say `STARTED` |
| `:step 1.2 flat_still` | Both boards flat on the table, don't touch anything for **30 s** | az ≈ +1.00 g and ax, ay ≈ 0 on both; gyro within a few deg/s of 0 |
| `:step 1.3 tilt` | Tip each board 90° onto each edge, hold each about 3 s (`:note` each one: "main +x up" …) | The 1 g moves to the right axis |
| `:step 1.4 rotate` | Spin each board slowly by hand, then quickly | Gyro follows, no `read_error` |
| `:step 1.5 ffc_flex` | Stream for **20 s** while bending and wiggling the flex cable | Second-board values never freeze or error |

If something fails: type `s` to rescan and note what you see. `:quit`

## Phase 2: Haptics (`bringup/bringup_2_haptic`)

Flash, `py rs_serial_log.py --label p2_haptic`, `:reset`.

| Step | Do this | Pass |
|---|---|---|
| `:step 2.1 boot` | Boot | `DRV2605L OK` on both buses; a 1 s buzz on the main board, then on the second board |
| `:step 2.2 buzz` | `b`, then `!b` | Each motor buzzes on its own. `:note` the relative strength |
| `:step 2.3 effects` | `1` … `9`, then `!1` … `!9` | All play on the right board. `:note` any that feel weak or wrong |

`:quit`

## Phase 3: EMG front end (`bringup/bringup_3_emg`)

**Electrodes** (skin wiped with alcohol and dry, fresh gel electrodes):
- **Biceps → Tri-Electrode2:** two signal electrodes on the biceps belly, along the muscle, 2–3 cm apart (about ⅓ of the way from the elbow crease to the shoulder).
- **Triceps → Tri-Electrode1:** two signal electrodes on the back of the upper arm (long head, about halfway between shoulder and elbow), 2–3 cm apart.
- **Both references on the elbow bone** (olecranon or the lateral bump), not on muscle.
- Sit with the arm resting on a table. Keep leads short and away from the laptop's power brick.

Flash, `py rs_serial_log.py --label p3_emg`, `:reset`. The boot line should show **CH1 and CH2 both ≈ 1500 mV**.

Type `d` to start the dual raw stream (both channels at 1 kHz into `raw_emg_XX.csv`). It runs until you type another view (`s`, `p`). For each step, type `d`, do the action, then type `s` to stop. That gives one CSV per step.

| Step | Do this (`d` … `s`) | What it tells us |
|---|---|---|
| `:step 3.0 unplugged` | Unplug **both** electrode cables, stream **10 s** | Front-end and ADC noise floor, with hum picked up by floating inputs |
| `:step 3.1 rest` | Plug both in, arm fully relaxed, **20 s** | Baseline noise and hum at rest |
| `:step 3.2 biceps` | 3 cycles: 5 s relaxed, 5 s **hard biceps squeeze** (fist, curl against the table edge). `:note squeeze` / `:note relax` at each change | Biceps SNR, frequency content, clipping |
| `:step 3.3 triceps` | 3 cycles: 5 s relaxed, 5 s **push down** on the table (triceps) | Crosstalk: does the biceps channel see triceps activity? |
| `:step 3.4 motion` | Arm relaxed: tap the cables, then swing the arm gently with the muscles loose, **15 s** | Motion-artefact band, which sets the high-pass corner |
| `:step 3.5 charger` | Plug the laptop charger in, arm relaxed, **15 s**. Unplug again afterwards | Mains hum: is the 60 Hz notch enough? |
| `:step 3.6 stats` | Type `2`, then `s`: watch 10 s relaxed, then 10 s squeezing | A quick human-readable check |

`:quit`

## Phase 4: Full firmware on the arm (`rehabsense_v7`)

Strap the **main board to the upper arm** (electrodes as in phase 3) and the **second board to the forearm**. Mounting orientation doesn't matter, but the straps must be snug.
Flash v7, `py rs_serial_log.py --label p4_v7 --quiet-plot`, `:reset`.

| Step | Do this | Pass / what to look for |
|---|---|---|
| `:step 4.1 boot` | `:reset` | `Board: custom PCB`, no IMU error lines, `Forearm BMI270 started at 0x69`, `Haptic driver #2 found`, CH1 and CH2 ≈ 1500 mV, `EMG scoring channel: CH2` |
| `:step 4.2 motors` | `hm`, then `h1u`, `h1f`, `h1b`, `ha` | `found=3 upper=ok forearm=ok`; h1u buzzes only the upper arm, h1f only the forearm |
| `:step 4.3 imu_still` | Arm resting still on the table: `ir20` | IMU noise and gyro bias with the full firmware running |
| `:step 4.4 imu_bend` | `ir30`: 5 slow full bends of the elbow (straight → fully bent → straight) | Raw elbow-angle behaviour (not calibrated yet) |
| `:step 4.5 emg_rest` | Relaxed: `er20` | Same as 3.1, but through the full firmware with BLE advertising |
| `:step 4.6 emg_squeeze` | `er20`: 3 × (3 s relax, 3 s squeeze). `:note` each change | Envelope and SNR as the firmware sees them |
| `:step 4.7 emg_motor` | Relaxed: `erb20` (motors buzz 1 s on, 1 s off) | Does motor current show up on the EMG? |
| `:step 4.8 emg_test` | `e`, twice | `PASS`, RAW DC near 1500, and the suggested GAIN. **Don't change params.h yet.** I'll pick the gain from the data |
| `:step 4.9 calibrate` | `c`, then follow the prompts (`n`, `n`, `n`), then `g` | Calibration finishes with no warnings. `:note` anything confusing |
| `:step 4.10 set` | `p`, then `l` (detailed live). One set, `:note` each type of rep **before** doing it: 4 good slow curls; 2 fast swinging curls; 2 half-way curls; 1 passive lift (other hand lifts the arm, biceps relaxed); 1 with a shrug | Each rep counted or flagged correctly. `:note` what the haptics did on each rep |
| `:step 4.11 set_raw` | `p` (live off), then `ir60` and do 6 good curls | Full-rate data for checking the rep-detection thresholds |

`:quit`

## Phase 5: With the phone app

Keep the USB cable plugged in so the logger still records (`py rs_serial_log.py --label p5_app --quiet-plot`). Open the app on the iPhone.

| Step | Do this | Pass |
|---|---|---|
| `:step 5.1 connect` | Connect from the app | Log shows `# BLE: connected … MTU …` and `client subscribed to …` lines |
| `:step 5.2 dev_haptics` | Developer tab: haptic tester, each pattern on **Upper**, **Forearm**, **Both**, plus the motors check | `# HAPTIC pattern=… motor=…` lines; the right motor buzzes |
| `:step 5.3 app_emg_test` | Run the EMG test from the app | The app shows REST/SQUEEZE/SNR and a verdict matching the log |
| `:step 5.4 app_calibrate` | Calibrate from the app | The calibration steps advance in the app; no `FAIL` |
| `:step 5.5 app_set` | Do one set of 8 good curls from the app | The app's rep count matches what you did; the arm visualiser follows your arm |
| `:step 5.6 emg_ble` | While connected: type `er20` in the logger, arm relaxed | Compared with 4.5: does an active BLE link add noise? |
| `:step 5.7 disconnect` | Close the app | `# BLE: disconnected`, then advertising again |

`:quit`

---

## When you're done

Tell me which session folders to look at (or just "the logs are in"). I'll read `test-logs/` and come back with:
- **EMG:** a spectrum per step, the hum level (60/120/180 Hz), the motion-artefact band, biceps SNR, triceps→biceps crosstalk, motor and BLE coupling. Then concrete filter changes (high-pass corner, notch harmonics or a band-pass, envelope smoothing) and `EMG_ENV_GAIN`, checked by running the logged data through the candidate filters.
- **IMU:** noise, gyro bias, any dropouts on the flex cable, and the raw angle during curls.
- **Reps:** detection against your notes, plus threshold changes if any rep was miscounted.
- **Haptics and app:** anything that didn't match the expected log lines.

If a step fails badly, stop and send me the folder. There's no point carrying on until it's fixed.
