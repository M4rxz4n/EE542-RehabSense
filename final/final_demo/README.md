# RehabSense: final demo

Everything the demo needs, in one place.

| Folder | What it is |
|---|---|
| `app/` | The phone app (Rusha's version, from `final/app_rusha/app`) |
| `firmware/rehabsense_v9/` | The sleeve firmware, v9, with the on-device ML model |
| `dashboard/` | Backup for the app: one HTML file, opens in Chrome or Edge |
| `ml/` | The training data, and one command to add more and retrain |

## Before the demo

1. **Sleeve.** Open `firmware/rehabsense_v9/rehabsense_v9.ino` in the Arduino IDE. Board
   **XIAO_ESP32S3**, **USB CDC On Boot: Enabled**. Check that `RS_ML_COLLECT` is `0` in
   `src/ml/ml.h`, then upload. The Serial Monitor (115200) should show `RehabSense v9`
   and `ML self-test PASS: 5/5`. Keep the battery switch off while USB is plugged in.
2. **App.** On the Mac, in `app/`: `flutter pub get`, then open `ios/Runner.xcworkspace` in
   Xcode, pick your team under Signing, and run on the iPhone. `app/README.md` and
   `app/SETUP.md` have the details.
3. **Dashboard.** Open the HTML file in Chrome or Edge on the laptop and press
   **Play the v9 demo** once, to check that it works.

## If the app fails during the demo

1. Close the app fully. The sleeve talks to one device at a time.
2. In the dashboard, press **Connect sleeve** and pick **RehabSense**.
3. Calibrate and carry on. The Patient and Therapist tabs replace the app's screens.
4. If Bluetooth itself is the problem, press **Play the v9 demo (simulated)**. It needs no sleeve.

## Where these came from

Copied on 9 Dec 2026 from commit 5fc1b88. The originals are unchanged in `final/app_rusha`,
`final/firmware-pcb` and `final/ml`. From now on, make demo fixes here.
