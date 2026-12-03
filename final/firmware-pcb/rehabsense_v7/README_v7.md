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

## PCB pin map

These were read from the pad nets in `rehabsense-main.kicad_pcb`.

| XIAO pin | GPIO | Net | Goes to |
|---|---|---|---|
| D2 | 3 | ADC1 | biceps EMG (OUT1 through JP5, or EXTERN1 pin 2) |
| D4 / D5 | 5 / 6 | SDA0 / SCL0 | main-board BMI270 U4 (**0x68**) + DRV2605L U5 (0x5A) |
| D8 / D9 | 7 / 8 | SDA1 / SCL1 | FFC → second board: BMI270 U1 (**0x69**, SDO pulled high) + DRV2605L U2 (0x5A) |
| D10 | 9 | ADC2 | triceps EMG (OUT2 through the OUT2 jumper, or EXTERN2 pin 2) |
| - | 21 | - | XIAO user LED (status) |
| - | 0 | - | BOOT button (starts calibration, as before) |

The main board (biceps electrodes) is the upper-arm unit and the second board is the forearm unit. This matches v6's bus 0 / bus 1 split. Both pairs of pins are on ADC1, so the EMG keeps working with BLE on.

## The main change: EMG

The PCB front end doesn't produce an envelope. Its signal chain is an OPA4322 two-op-amp INA, then an AC-coupled inverting band-pass, then the ADC pin. What reaches the pin is raw EMG centred on ampref, which is about 1.5 V (half of the 3.0 V analog rail). So `emgdsp.cpp` does in firmware what the MyoWare did in hardware:

```
ADC @ 1 kHz (both channels) → 20 Hz high-pass → 60 Hz notch → |x| → 5 Hz low-pass → × EMG_ENV_GAIN
```

It runs as its own task on core 1, timed by a 1 ms esp_timer. The 100 Hz loop reads the latest envelope through `emg_read_mv()`, so nothing downstream changed. A host test of the filter maths gave these results:
- 1.5 V DC alone gives 0 mV
- 100 mV of 60 Hz hum gives 0 mV
- a 100 mV, 100 Hz signal gives a 630 mV envelope
- 5 Hz motion artefact is cut about 16×

**`EMG_ENV_GAIN` (params.h, default 10)** scales the envelope so rest and squeeze levels come out close to MyoWare numbers. The app's recalibration rule assumes MyoWare scale (rest < 550 mV, squeeze > 2500 mV). The `e` test prints the right gain for your board and electrodes: put that number in and reflash.

The triceps channel is sampled and filtered too (`emgTriMv`) and appears in the `e` test. It isn't used for scoring yet.

To use a MyoWare on the PCB instead, plug it into EXTERN1, leave JP5 open, and build with `-DRS_EMG_SRC=RS_EMG_ENV` (or change the default in `pins.h`).

## First power-up checklist

1. **Boot banner.** It should show `Board: custom PCB (XIAO ESP32S3)`, the bus map, and `EMG front end: biceps sits at ~1500 mV`. If the value is far from 1500, ampref is missing. Check that PWR_EN1 and PWR_EN2 are bridged, that JP5 is bridged, and that the 3VA test point reads about 3.0 V.
2. **IMUs.** No error lines means both started. Expect `Forearm BMI270 started at 0x69` (that's normal: the second board's SDO is pulled high).
3. **`hm`:** both motors buzz. If #2 is missing, check the FFC and the second board's U2.
4. **`e`:** EMG test. Look for PASS, a RAW DC near 1500 mV, and no clipping. Copy the GAIN line into params.h.
5. **`c`, `n`, `n`, `n`, `g`:** calibrate and run, as before.

Status LED: slow blink means waiting to calibrate, solid means running, fast blink means an IMU fault.

## Jumpers the firmware assumes

| Jumper | For the PCB EMG | Notes |
|---|---|---|
| PWR_EN1, PWR_EN2 | bridged | they power the ampref dividers; open = output stuck at 0 V |
| JP5 | bridged | OUT1 → GPIO3 (open only if a MyoWare is on EXTERN1) |
| OUT2 | bridged | OUT2 → GPIO9, triceps (optional) |
| 2-elec (×2), JP3, JP4 | your choice | electrode mode / extra band-pass capacitor; the firmware doesn't care |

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

Every other file is identical to v6.

## Not tested on hardware yet

The code compiles for the real target, and the filter maths has been tested on a host. Nothing has run on the soldered board yet. Two front-end values are placeholders in the KiCad files and they set the real gain: **RG** (R16/R17) and **BPFC_R / BPFC_C** (R30/R32, C22/C25). That's why the gain is calibrated with `e` rather than calculated.

Note: `final/README.md` and `firmware-s3/README.md` describe an earlier PCB revision (SPI IMUs, TCA9543A, ADS131M02 ADC). The fabricated board has none of these. It's all I²C, and the EMG goes straight to the XIAO's ADC.

## Bench mode (second board not connected)

If nothing answers on bus 1 after 3 tries at boot, v7 doesn't wait forever. It prints `Forearm IMU NOT found ... running on the upper IMU alone` and carries on. In this mode the forearm data mirrors the upper IMU, so the elbow angle reads 0 and reps won't count. The EMG, the `e` test, the haptics, BLE and calibration prompts all still work. Plug in the second board and reboot to get full behaviour.
