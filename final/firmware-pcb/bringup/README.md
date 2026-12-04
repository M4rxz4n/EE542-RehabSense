# PCB bring-up sketches (Andy's steps 2-4)

Flash these one at a time on the XIAO before the full firmware. In Arduino IDE use board **XIAO_ESP32S3** and set **USB CDC On Boot: Enabled**.
Each folder has its own copy of `board_pins.h`.

| Step | Sketch | Pass looks like |
|---|---|---|
| 2 IMU | `bringup_1_imu` | Bus 0 shows 0x5A and 0x68. Bus 1 shows nothing (second board not connected yet). Flat board: az ≈ +1.00 g and gyro ≈ 0. |
| 3 Haptic | `bringup_2_haptic` | `DRV2605L OK`, a 1 s buzz at boot, and `b` / `1`–`9` all play. |
| 4 EMG | `bringup_3_emg` | ~1500 mV at boot. `s` shows rest p-p small and squeeze p-p clearly larger. The `p` envelope rises when you squeeze. |
| 5 All | `../rehabsense_v7` | Boots without the second board ("bench mode", upper IMU only). Run `e` and `hm`. |
| 6 Second board | `bringup_1_imu`, `bringup_2_haptic` again | Bus 1 shows 0x5A and 0x69. `!b` buzzes motor 2. |

EMG sketch commands: `1`/`2` picks the channel, `p`/`r`/`s` picks the view (plot / raw 1 kHz for comparing with the scope / stats), `w`/`b` picks the filter (v7 wide / BioAmp band), and `g<x>` sets the envelope gain.
