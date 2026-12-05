# RehabSense v7: firmware for the custom PCB (3 Dec 2026)

v7 is v6 plus the pin map and EMG front end of the soldered PCB (`rehabsense-main` + `rehabsense-second`).
Calibration, rep counting, FC/FT/AP/GP/AT and the BLE protocol work the same as in v6, so the app needs no changes.

The sketch also still builds for the breadboard. `pins.h` picks the board from what you select in the IDE:

| IDE board | Builds for | EMG |
|---|---|---|
| **XIAO_ESP32S3** | the PCB | PCB front end, raw → 1 kHz firmware envelope |
| ESP32S3 Dev Module | the breadboard (same as v6) | MyoWare ENV on GPIO4 |

## Flash the PCB

Arduino IDE settings:
- **Board:** XIAO_ESP32S3
- **USB CDC On Boot: Enabled.** This one matters. The XIAO only has native USB, so if it's left disabled the Serial Monitor stays blank.
- PSRAM: leave as is (not used)
- Partition scheme: default

Libraries are the same as v6: SparkFun BMI270, Adafruit DRV2605, NimBLE-Arduino 2.x. Open the Serial Monitor at 115200.

`verify_build.sh` compiles all three configurations without the IDE. All three built cleanly on core 3.3.12: the PCB build uses 634 KB of flash (18%) and 42 KB of RAM (12%).

## Bench test status (4 Dec 2026)

Full results and next steps are in [`../TESTING.md`](../TESTING.md); test logs are in `../test-logs/`.

- **Working:** both IMUs; the main-board haptic; biceps EMG (Tri-Electrode2 / CH2), after the jack fix below. The EMG filter (40 Hz 4th-order HP) and `EMG_ENV_GAIN` (40) were tuned from that data.
- **Board fixes needed:**
  1. On both electrode jacks, IN− is wired to the ring-switch pin (pad 4) and the ring (pad 5) goes nowhere. **Bridge jack pins 4 and 5.** Done on Tri-Electrode2.
  2. The second board's DRV2605L (U2) has OUT− shorted to GND. Replace U2. Until then v7 prints a boot warning and `hm` reports `forearm=SHORTED`.
  3. The triceps channel (CH1) shows no gain. Not diagnosed yet.
  4. Don't power from USB and the battery at once: the XIAO 3V3 and the LTC3113 both drive +3V3D.
- **Not yet run:** full v7 on the arm (phase 4) and the app (phase 5).

## PCB pin map

These were read from the pad nets in `rehabsense-main.kicad_pcb`.

| XIAO pin | GPIO | Net | Goes to |
|---|---|---|---|
| D2 | 3 | ADC1 | CH1, Tri-Electrode1 = **triceps** EMG (OUT1 through JP5, or EXTERN1 pin 2) |
| D4 / D5 | 5 / 6 | SDA0 / SCL0 | main-board BMI270 U4 (**0x68**) + DRV2605L U5 (0x5A) |
| D8 / D9 | 7 / 8 | SDA1 / SCL1 | FFC → second board: BMI270 U1 (**0x69**, SDO pulled high) + DRV2605L U2 (0x5A) |
| D10 | 9 | ADC2 | CH2, Tri-Electrode2 = **biceps** EMG, scored (OUT2 through the OUT2 jumper, or EXTERN2 pin 2) |
| - | 21 | - | XIAO user LED (status) |
| - | 0 | - | BOOT button (starts calibration, as before) |

The main board (both electrode jacks) is the upper-arm unit and the second board is the forearm unit. This matches v6's bus 0 / bus 1 split. Both pairs of pins are on ADC1, so the EMG keeps working with BLE on.

## The main change: EMG

The PCB front end doesn't produce an envelope. Its signal chain is an OPA4322 two-op-amp INA, then an AC-coupled inverting band-pass, then the ADC pin. What reaches the pin is raw EMG centred on ampref, which is about 1.5 V (half of the 3.0 V analog rail). So `emgdsp.cpp` does in firmware what the MyoWare did in hardware:

```
ADC @ 1 kHz (both channels, 4× oversampled) → 40 Hz 4th-order high-pass → 60 Hz notch → |x| → 5 Hz low-pass → × EMG_ENV_GAIN
```

It runs as its own task on core 1, timed by a 1 ms esp_timer. The 100 Hz loop reads the latest envelope through `emg_read_mv()`, so nothing downstream changed. A host test of the filter maths gave these results:
- 1.5 V DC alone gives 0 mV
- 100 mV of 60 Hz hum gives 0 mV
- a 100 mV, 100 Hz signal gives a 630 mV envelope
- 5 Hz motion artefact is cut about 16×

**`EMG_ENV_GAIN` (params.h, 40 since the 4 Dec bench test: a full biceps squeeze ≈ 2300 mV, rest ≈ 130 mV)** scales the envelope so rest and squeeze levels come out close to MyoWare numbers. The app only ever receives EMG as % of MVC plus an on/off flag, so the gain doesn't change what the app shows; it matters for the firmware's own 100 mV "very little EMG change" check and for comparing numbers with old MyoWare logs. The `e` test prints the right gain for your board and electrodes: put that number in and reflash.

Both channels are always sampled and filtered. **Which one is scored is selectable** (added 4 Dec, see below); the other appears in the `e` test as "OTHER" (`emgTriMv`).

### Which EMG channel is scored

| Jack | Muscle | INA | Output jumper | ampref jumper | GPIO | Select with |
|---|---|---|---|---|---|---|
| Tri-Electrode1 | triceps | U6 | JP5 | PWR_EN1 | 3 (D2) | `ec1` |
| Tri-Electrode2 | **biceps** | U7 | OUT2 | PWR_EN2 | 9 (D10) | `ec2` (default) |

`EMG_SCORE_CH_DEFAULT` in params.h sets the channel at boot. It is **2** because Tri-Electrode2 goes on the biceps. `ec?` shows the current choice; recalibrate (`c`) after switching. A jack with nothing plugged in leaves the INA inputs floating, so that channel shows large hum and a high envelope. That's expected, so ignore it.

To use a MyoWare on the PCB instead, plug it into EXTERN1, leave JP5 open, and build with `-DRS_EMG_SRC=RS_EMG_ENV` (or change the default in `pins.h`).

## Test and logging commands (4 Dec)

| Command | What it does |
|---|---|
| `er10` | Raw 1 kHz EMG, both channels, 10 s (1-60): `R,n,ch1_mv,ch2_mv,ch1_env,ch2_env` between `# RAWSTART` and `# RAWEND` (with dropped-sample count) |
| `erb10` | Same, with the motors buzzing 1 s on / 1 s off, to measure haptic noise on the EMG |
| `ir10` | Both IMUs raw + angle, velocity, tilt, EMG at 100 Hz, 10 s (1-120): `I,...` lines; any key stops |
| `p` then `l` | Detailed 20 Hz live line, now also with `emv` (scored envelope mV), `tmv` (other channel), `rest`, `max`, `onmv` |

These print on USB serial only (not over Bluetooth). Record them with `../tools/rs_serial_log.py`, and see `../TESTING.md` for the full test procedure.

## First power-up checklist

1. **Boot banner.** It should show `Board: custom PCB (XIAO ESP32S3)`, the bus map, and `EMG front end: CH1 ... CH2 ... sits at ~1500 mV`. If a value is far from 1500, that channel's ampref is missing. Check that PWR_EN1 and PWR_EN2 are bridged, that JP5 and OUT2 are bridged, and that the 3VA test point reads about 3.0 V.
2. **IMUs.** No error lines means both started. Expect `Forearm BMI270 started at 0x69` (that's normal: the second board's SDO is pulled high).
3. **`hm`** prints `# HAPTIC motors=2 found=3 upper=ok forearm=ok`. Then `h1u` (upper-arm motor only), `h1f` (forearm only), and `h1b` (both). If forearm is MISSING, check the FFC and the second board's U2.
4. **`e`:** EMG test on the scored channel (the `# Channel:` line says which). Look for PASS, a RAW DC near 1500 mV, and no clipping. Copy the GAIN line into params.h.
5. **`c`, `n`, `n`, `n`, `g`:** calibrate and run, as before.

Status LED: slow blink means waiting to calibrate, solid means running, fast blink means an IMU fault.

## Jumpers the firmware assumes

| Jumper | For the PCB EMG | Notes |
|---|---|---|
| PWR_EN1, PWR_EN2 | bridged | they power the ampref dividers; open = output stuck at 0 V |
| JP5 | bridged | OUT1 → GPIO3, Tri-Electrode1 / triceps (open only if a MyoWare is on EXTERN1) |
| OUT2 | bridged | OUT2 → GPIO9, Tri-Electrode2 / **biceps. Required.** |
| 2-elec (×2) | **open** for 3-electrode cables | bridged = 1 MΩ bias from each input to the reference, for 2-electrode use only |
| JP3, JP4 | your choice | extra band-pass capacitor; the firmware doesn't care |

## What changed from v6

| File | Change |
|---|---|
| `pins.h` | Board select, plus the PCB pin map |
| `emgdsp.h/.cpp` | **New.** 1 kHz two-channel sampler and envelope |
| `emg.h/.cpp` | Reads the firmware envelope on the PCB; adds `emgTriMv` and `emg_source_name()` |
| `emgtest.cpp` | Raw-mode statistics: ampref, raw clipping, hum on the raw signal, triceps, suggested gain |
| `params.h` | EMG DSP constants and `EMG_ENV_GAIN` |
| `calib.cpp` | Low-EMG warning text |
| `rehabsense_v7.ino` | Banner with board/bus/EMG info, pin-accurate messages, wait for native USB, status LED |
| `verify_build.sh` | Compiles the PCB, PCB+MyoWare and breadboard builds |

| `imu.h/.cpp` | Bench mode when the second board is missing (see below) |
| `ble.cpp` | Same as v6 (the 4 Dec review restored v6's `# BLE:` connect/subscribe debug prints, which the first port dropped), plus the app's motor byte in C_HAPTIC_TEST |
| `haptic.h/.cpp`, `comms.cpp` | (4 Dec) `hm`, `h<n>u/f/b` per-motor routing, `ec1`/`ec2`/`ec?` EMG channel select |

Every other file is identical to v6.

## Not tested on hardware yet

The code compiles for the real target, and the filter maths has been tested on a host. Nothing has run on the soldered board yet. Two front-end values are placeholders in the KiCad files and they set the real gain: **RG** (R16/R17) and **BPFC_R / BPFC_C** (R30/R32, C22/C25). That's why the gain is calibrated with `e` rather than calculated.

Note: `final/README.md` and `firmware-s3/README.md` describe an earlier PCB revision (SPI IMUs, TCA9543A, ADS131M02 ADC). The fabricated board has none of these. It's all I²C, and the EMG goes straight to the XIAO's ADC.

## Bench mode (second board not connected)

If nothing answers on bus 1 after 3 tries at boot, v7 doesn't wait forever. It prints `Forearm IMU NOT found ... running on the upper IMU alone` and carries on. In this mode the forearm data mirrors the upper IMU, so the elbow angle reads 0 and reps won't count. The EMG, the `e` test, the haptics, BLE and calibration prompts all still work. Plug in the second board and reboot to get full behaviour.
