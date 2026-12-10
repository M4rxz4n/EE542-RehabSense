# RehabSense app

The phone app: the host for the sleeve, and the thing that gets demoed. One
Dart codebase for iOS and Android.

It talks to `../firmware-s3/` — the shipping Arduino firmware for the ESP32-S3
/ XIAO. Build and wiring for that are in `../firmware-s3/README.md`.

**Firmware v6** (`../rehabsense_v6/`, the all-I2C DevKitC breadboard build)
speaks the same BLE protocol, so everything works against it. Two differences
the Developer tab knows about: v6 plays every haptic cue on both motors (the
motor picker is switched off) and has no `hm` motor report.

**Firmware v9** (`../firmware-pcb/rehabsense_v9/`, the custom PCB) is v8's
behaviour plus an on-device repetition classifier in shadow mode. The app
reads its `# ML` lines: each rep in the Session tab gets the model's verdict
in an **ML** column (amber where it disagrees with the sleeve's own checks,
and a sentence under **Why**), saved sessions and the CSV export keep it, and
the Developer tab has an **On-device ML** card (self-test, agreement, shadow
mode on/off). Nothing the app counts or scores comes from the model. Against
older firmware the column simply never appears. Demo mode prints ML lines too.

**The Therapist tab now carries everything the HTML session viewer's
Therapist tab did**: messages to the patient (quick messages, a suggested
one, free text, an optional motor tick, and a "seen" receipt when the patient
taps **Got it**), a standing note for the patient, the therapist's own
session notes (saved with the session, shown in the history and the report),
the suggested next prescription with its reasons and **Accept** /
**Accept and send**, the six-field prescription form with **Keep this
target**, this session's reps newest first, the session history with notes
and a history CSV, and a printable one-page session report. Progress opens
without a sleeve, and a pasted Serial Monitor log becomes a saved session.
See *The Therapist tab* below.

### On a Windows laptop

Double-click `run_web.bat`. It enables web support, runs `flutter analyze`
and `flutter test` (logs in `build/devlogs/`), then opens the app in Chrome
(Edge if Chrome is missing). Use **Start demo mode** to see every tab without
a sleeve; in the console window `r` hot-reloads after an edit. Saving
sessions to Progress does not work in a browser (no documents folder); it
does on the phone.

---

## Run it

```bash
flutter pub get
flutter analyze && flutter test
flutter run            # a phone, or -d chrome for the layout only
```

**Do `flutter analyze` first.** Large parts of this app were written in an
environment with no Dart toolchain, and verified instead by two checkers of
its own (below). Those catch what goes wrong *across* files; they are not a
compiler.

### iOS

`ios/Runner/Info.plist` already carries the Bluetooth usage strings. On a
device you need a signing team in Xcode — open `ios/Runner.xcworkspace`, set
it under Signing & Capabilities, then `flutter run`.

With a free personal team, change the Bundle Identifier to one of your own
(for example `com.<you>.rehabsense`), and reinstall every 7 days.

- **The screen stays on while a sleeve or the demo is connected**
  (`lib/ble/screen_awake.dart`, with a few lines in `AppDelegate.swift` and
  `MainActivity.kt`). Without it the iPhone auto-locks mid-set, iOS suspends
  the app and the Bluetooth link drops.
- **Saved reports show up in the Files app** under On My iPhone → RehabSense
  → rehabsense → reports (`UIFileSharingEnabled` in `Info.plist`). From there
  they can be shared, AirDropped or printed.
- **Progress → Open an export file** reads an export from a file: the app's
  own, or the HTML Session Viewer's *Export progress (.json)*
  (`session/viewer_import.dart`). A viewer export's sessions, with their
  traces, reps, partials, phases, [FT1] readings, ratings and notes, are
  saved for the patient selected above. Importing it twice adds nothing.

### Android

See `platform/AndroidManifest.xml`: Android 12+ splits Bluetooth into
`BLUETOOTH_SCAN` / `BLUETOOTH_CONNECT`, and Android 11 and below need location
for a BLE scan. A scan without those permissions returns an empty list and
reports nothing, which is the single most common way to lose an afternoon to
this.

---

## The five tabs

| Tab | Reader | Question it answers |
| --- | --- | --- |
| **Exercise** | the patient, mid-curl | Am I high enough, is my elbow drifting, is the muscle doing the work |
| **Calibrate** | patient and therapist | Is this set up so the numbers mean anything |
| **Session** | therapist, between sets | What happened, and which rep went wrong |
| **Progress** | therapist, between visits | Is this person getting better |
| **Therapist** | therapist, live | Is this prescription working, and is it safe to carry on |

Without a sleeve, **Progress** on the connect screen opens all five tabs in
browsing mode (the app bar says *no sleeve connected* and offers **Connect**),
so saved sessions, imported logs and reports can be looked at anywhere.

**Developer tools** are in the overflow menu, not a sixth tab. A bench tool one
tap from a patient's screen is a bench tool that gets opened by accident
mid-session.

### What is on the Developer screen

The sleeve's own command line, the twelve haptic patterns with a blind test and
a per-motor selector, the EMG signal test, every printed line the sleeve sent,
the binary event log, the adaptive-target controls, link diagnostics, the
clinician bridge and the Wi-Fi fetch.

The sleeve has two ERMs, upper arm and forearm. The haptic tester defaults to
playing each cue wherever it normally plays, and **Check motors** asks the
sleeve which of its two DRV2605Ls actually answered — nothing else reports a
motor that quietly failed to come up, and a sleeve running on one motor keeps
working while feeling subtly wrong.

---

## The Therapist tab

Top to bottom, after the live alerts, readouts, charts, fatigue, pain and
effort, prescription summary and flag cards that were already there:

| Card | What it does |
| --- | --- |
| Patient bar | Whose session this is; **Switch** changes patient for the whole app |
| Flags | Now also too fast, fatigue stops [FT3/FT4], auto-pauses [AP1] and sensor faults |
| This session's reps | Newest 20, tap one for its "why" and biceps share |
| Session history | This patient's saved sessions with your notes; **Copy history (CSV)** |
| Messages to the patient | A suggested message (from live flags, fatigue, the last rep), eight quick messages, up to 140 characters of your own. Shown in big type on the Exercise screen until the patient taps **Got it**, then marked *seen*. The switch also plays haptic 6 so the patient looks up |
| Suggested next prescription | The viewer's `suggestNext()`: the sleeve's own [AT2] target if the session reached its end, otherwise from how many reps reached the target; reps from completion, scores, fatigue stops, pain and effort; a set fewer at pain 7+; more rest after fatigue. Each line says why. **Accept** fills the form (highlighted), **Accept and send** sends it |
| Prescription | Reps, sets, rest, target, ideal rep time from–to. Sent as config TLVs 0x03–0x06 and 0x09, then `i` for the sleeve's `# PARAMS` read-back. Values are clamped to what the firmware accepts. **Keep this target after calibration** also sends `t<deg>` [AT3] |
| Note for the patient | Up to 300 characters, kept per patient on the phone, shown at the top of the Exercise screen |
| Session notes (therapist) | Up to 2000 characters, a draft per patient until **Save to progress** on the Session tab stores it in the record and clears it |
| Session report | One self-contained HTML page: summary tiles, prescription vs performance, flags, angle / effort / fatigue charts (inline SVG), ratings, alerts, the suggestion, every rep (with the ML verdict when present), your notes and a signature line. **Print from a laptop** serves it at `/report` on the clinician bridge (open it on a laptop on the same Wi-Fi, then Print or save as PDF); **Save on this phone** writes it under `Documents/rehabsense/reports/`; **Copy as HTML** puts it on the clipboard |

When a saved session is open on the Session tab, the suggestion and the report
describe that session instead of the live one.

The logic is in `session/therapist_tools.dart` and `session/session_report.dart`
with no widgets in either, so the tests run it directly; the cards are in
`ui/therapist_tools_cards.dart`.

---

## How this relates to the HTML session viewer

The viewer (`prototype/prototype demo final file/RehabSense Session Viewer.html`)
was the reference for this port, and nearly all of it is here:

| Viewer feature | Where it went |
| --- | --- |
| Live readouts, chips, status | Exercise + Therapist |
| Calibration tool and console | Calibrate |
| Session summary tiles | Session |
| Whole-session overview strip | Session |
| Elbow-angle and biceps-effort charts | Session |
| Peak-angle and duration bar charts | Session |
| Rep table with per-rep "why" | Session |
| Progress-over-time charts | Progress |
| Session comparison, saved list | Progress |
| Export / import progress | Progress |
| Patient kiosk screen | Exercise, plus the pain/effort rating |
| Therapist dashboard, fatigue trend, flags | Therapist |
| Haptic tester, event log, command box, CSV | Developer |
| Messages to the patient, Got it | Therapist → Exercise |
| Note for the patient | Therapist → Exercise |
| Therapist session notes | Therapist, saved with the session |
| Suggested next prescription, Accept | Therapist |
| Prescription form, Keep this target | Therapist |
| Session history with notes, history CSV | Therapist |
| Session report (print / PDF) | Therapist |
| Patient profiles | Progress, and the Therapist patient bar |
| Load / paste a Serial log | Progress → **Open a Serial Monitor log** |
| How to read this page | Session, at the bottom |

**A Serial Monitor log** pasted under Progress → *Export and import* becomes a
saved session for the selected patient (`session/log_import.dart`): the trace
from the plotter lines (timed by `t:` with detailed logging `l`, otherwise
taken as 20 Hz, and with the lift / hold / lower split rebuilt from the
`state:` field), reps from every firmware's `REP` format since v2, partial and
not-counted reps, sets, fatigue, faults, `# PARAMS` thresholds and `# ML`
verdicts. Pain and effort are not in a log. The Developer tab's **Copy the
whole log** still produces the viewer's input format, so the two tools meet in
both directions.

---

## Sets: which one, resting, done

`session/set_tracker.dart` holds the set position as one immutable value
(`SetPosition`: set, sets, reps in set, resting, done), replaced whole. It used
to be read off the `# LIVE` line, which the sleeve prints only when asked, so
the app showed "Set 1 of 3" all session, never saw the rest, offered **Start
set** during it (which cleared the recording) and filed every rating under
set 1.

Now every signal moves it: the SET_COMPLETE event and the "Set N of M complete
… Rest for S s" line start the rest; "Rep start! Set N", "Set N: k of R",
"Carry on with set N" and a counted rep arriving 4 s or more into a rest end
it; SESSION COMPLETE / STOPPED / [FT4] end the session; "New session" resets
it. Within a session it only moves forward; only a `# LIVE` snapshot, a new
session, or Start after the session ended can take it back to set 1. The app
asks for `# LIVE` again when a rest should be over, on returning to the app,
on switching back to Exercise, and after the rating is answered or skipped.

During a rest the Exercise button is **Skip the rest** (never Stop), and Start
only clears the recording when a new session begins.

---

## Two things that are easy to get wrong

### The target the sleeve is using is not the target you configured

Calibration replaces the target angle with an adaptive one derived from the
patient's own comfortable bend, capped at that bend plus 15°, and it announces
the change **only in a printed line**. A screen reading the TLV config would
tell a therapist their 110° target was in force when the sleeve had quietly
eased it to 95°.

So everything reads `state.effectiveTargetDeg` and friends, which prefer what
the sleeve says over what the app wrote, and the Therapist tab says plainly
when the two differ. The Developer tab can lock the therapist's number.

### Three things arrive only as text

The Messages characteristic (`000A`) is not a debug channel. These exist
nowhere else:

- the `[FT1]` fatigue percentages — `EVT_FATIGUE_WARN` carries only a *count*
  of signs, so without the text the therapist's fatigue chart is empty
- the per-rep `biceps=NN%` activation ratio — the `[FC2]` criterion
- all of calibration's results: the rest level, the noise floor, the maximum
  contraction, the comfortable bend

`lib/protocol/sleeve_messages.dart` parses them. A regex that silently stops
matching does not throw — it yields a line classified as `other`, which looks
exactly like a line the firmware never sent. That is why the parser has its
own checker.

---

## Verification

```bash
flutter analyze && flutter test       # the real thing — run this
python3 tool/check_dart.py            # structural cross-check, no SDK needed
python3 tool/check_message_patterns.py
```

### `tool/check_dart.py`

Checks, across every file in `lib/` and `test/`: delimiters balance, every
import resolves (relative and `package:rehabsense/…`), no public top-level
name is declared twice, every capitalised identifier is declared or imported
or a known SDK name, every `Type.member` access names a real member, and every
named argument matches a real constructor parameter.

Name-level, not a compile: a clean run means the names line up. It is the
reason a few thousand lines of Dart written without a toolchain are not simply
unchecked. An SDK name it has not heard of shows up as a finding; adding it to
the list in that file is a one-line fix.

### `tool/check_message_patterns.py`

Extracts the regexes from the parser and runs them against sample lines built
from the firmware's own `Log.printf` format strings — 28 positive cases and 9
negative ones, each commented with the firmware file it came from. Both halves
come from real source, so if `rep.cpp` changes its format the sample changes
with it and the pattern fails here.

`test/sleeve_messages_test.dart` runs the same corpus in Dart. The Python
version exists because it can run with no SDK.

---

## Layout

```
lib/
  main.dart                 app, device, session state, saved-session store
  protocol/                 the wire format. Mirrors the firmware; change both sides together
    constants.dart          UUIDs, frame sizes, scaling
    enums.dart              opcodes, events, states, flag bits
    frames.dart             frame encode/decode, incl. the features_t pad byte
    commands.dart           command builders, event payloads, TEXT (0x20)
    sleeve_messages.dart    the printed lines: reassembly and parsing
    config_tlv.dart         runtime configuration
    calib.dart status.dart xfer.dart
  ble/
    rehab_device.dart       the link, and nothing else
    permissions.dart seq_tracker.dart
  session/
    session_state.dart      one place holding what the sleeve has said
    rep_log.dart            the rep log, and the phase reconstruction
    session_record.dart     a finished session, saveable and comparable
    session_store.dart      saved sessions on the phone, per patient; notes.json
    therapist_tools.dart    prescription, suggestion, stats, messages, history CSV
    session_report.dart     the printable one-page report (HTML + inline SVG)
    log_import.dart         a pasted Serial Monitor log, as a session
  sim/demo_driver.dart      a synthetic sleeve, frames and printed lines
  ui/
    app.dart                the shell: five tabs, the connect pane
    patient_screen.dart calibration_screen.dart session_screen.dart
    progress_screen.dart therapist_screen.dart developer_screen.dart
    therapist_tools_cards.dart  the Therapist tab's messaging, notes,
                            prescription, history and report cards
    settings_screen.dart
    arm_pose_painter.dart   the anatomical arm
    charts/                 chart kit: palette, scales, traces, bars, trends
    theme.dart
  bridge/                   the clinician bridge: an HTTP + WebSocket page
  xfer/session_fetch.dart   the post-session Wi-Fi fetch (ESP-IDF firmware only)
tool/                       the two checkers, and the golden-vector generator
```

---

## The arm visualizer

`ui/arm_pose_painter.dart`. An anatomical limb rather than two sticks, because
a line with a dot on it answers only the first of the patient's three
questions.

The biceps belly carries **two signals on two channels, deliberately kept
apart**:

- **shape** follows the elbow angle — the belly shortens and thickens as the
  elbow flexes, because that is what a contracting biceps does, and it happens
  whether or not the muscle is doing the work
- **colour** follows the EMG envelope — cool and flat at rest, warm under load

So an arm somebody else is lifting shows a flexed shape in a cold colour. That
is visibly different from a rep the patient drove, and it is the exact case a
motion-only device cannot show at all.

Both arms are still drawn from the two numbers the device already derives —
`elbow_angle_deg` and `upper_arm_dev_deg`. Nothing here re-derives orientation
from raw accelerometer and gyroscope data.

---

## The charts

`ui/charts/`. Two rules they do not break.

**No dual axes.** Elbow angle is degrees and muscle effort is a percentage of
a calibrated squeeze. On two y-scales in one frame they appear to cross, and
the crossing point is an artefact of the two scalings — it means nothing and it
is the first thing the eye goes to. They are two panels sharing one time axis,
which makes the true comparison (*when* the muscle worked against *when* the
arm moved) the easy one to read. That comparison is what diagnoses a passive
lift.

**Status colours stay status.** Green, amber and red mean on target, needs
attention, problem. They are never pressed into service as "series 4", and
they always carry a label or a shape as well.

The series palette is not the UI palette. `RehabColors.actual` and `.muscle`
are bright because the patient view is read at arm's length; both sit at OKLCH
L ≈ 0.77, outside the 0.48–0.67 band a dark chart surface needs, so two series
in those colours fight each other and the surface. `ChartPalette.series` is
three validated darker siblings of the same hues — lightness band, chroma
floor, CVD separation (worst adjacent pair ΔE 20.4 protan / 13.6 tritan),
normal-vision floor (ΔE 21.2) and contrast all pass against surface
`#181D23`. Three slots, assigned in fixed order, never cycled.

---

## What the sleeve does not report

Stated here because each one is a place where the app could be made to look
more capable than the hardware is, and should not be.

| Not reported | Consequence |
| --- | --- |
| Lift / hold / lower split | Reconstructed in the app by timing `rep_state` at 20 Hz. Labelled as reconstructed everywhere it appears, including the CSV column names |
| Median frequency | Always zero: it needs the MyoWare's RAW output and the prototype uses ENV. The therapist view leans on the sleeve's `[FT1]` comparison instead |
| Trunk lean | Separating a lean from a shoulder hike needs common-mode rotation of both IMUs. A lean is reported as a shoulder hike, and the Therapist tab says so |
| `RepState.extendedHold` | The sleeve's cycle is four states and it counts on crossing the finish angle, not after a confirming hold. Nothing may *require* this state |
| Wi-Fi session transfer | Every `START_TRANSFER` is answered `FAILED`. The fetch card says so rather than letting someone wait |
| Session backfill | Nothing is buffered, so there is no gap recovery. The app therefore does not subscribe to the raw stream by default — see below |

### The raw stream is off by default

Not an optimisation. NimBLE has about a dozen notification buffers, and
subscribing to the raw characteristic costs ~17 IMU frames a second whether or
not anything decodes them. That burst is what used to exhaust the buffers and
silently discard printed lines and rep events — the bug the firmware's 28 Oct
fix was written for. Not asking for data nothing reads keeps the headroom that
fix bought.

Against the ESP-IDF firmware, which does buffer a session and serve backfill,
set `RehabDevice.wantRawSamples` before connecting: it also controls gap
detection and the ACK that frees the device's storage.

---

## Demo mode

No sleeve needed. It builds **real wire-format frames** with the same builders
the golden tests use and pushes them through
`RehabDevice.injectNotification`, so the same decoders, sequence tracker and
session state run as with a real sleeve. If the pad byte in `features_t` were
wrong, demo mode would show wrong rep counts too.

It also emits the **printed lines**, in the firmware's own formats — otherwise
it would exercise none of the paths most likely to be wrong: the fatigue chart
would be empty, the rep table's pace column blank and the calibration console
silent.

Scripted so the interesting cases show up rather than twenty identical reps: a
shoulder-hike rep flagged and scored down, a passive swing that counts
nothing, a partial that stops short, the fatigue comparison walking up to a
sign, and the set-complete rating prompt.

It proves nothing about Bluetooth itself — connection intervals, permissions,
MTU, throughput. Every screen says DEMO while it runs, because synthetic data
that is not obviously synthetic is how a demo ends up quoted as a result.

---

## Saved sessions

One JSON file per session under the app's documents directory, indexed by
reading the directory. One corrupt file costs one session rather than the whole
history, and a session is written once and then only read.

**The configuration snapshot is data, not metadata.** A rep that reached 95°
means something different against a 90° target than against a 120° one, so the
thresholds in force are part of the record. Without them the progress charts
would quietly become meaningless the first time a therapist changed the
target.

Per patient, always: one sleeve and one phone get shared between people, and
merging two patients' reps into one trend line is worse than having no trend
line — it produces a chart that looks like data and is not.

Export is the files concatenated into one JSON document, so it restores on
another phone and can be read by hand. Import is additive and keyed on session
id, so importing the same file twice changes nothing.

A record also keeps the therapist's session notes and `trace_t0_us`, the
device time of its first trace sample, so rep markers sit on the right moment
of the trace instead of being measured from the first rep. Both are optional:
older files load unchanged. The note for the patient and the unsaved session
draft live in `notes.json` beside `patients.json`, per patient, written 0.7 s
after the last keystroke.

---

## Still open

| Open | Needs |
| --- | --- |
| `flutter analyze` and `flutter test` | A machine with the SDK. Neither has been run — see the top of this file |
| A real connection to the S3 firmware | The firmware has never been flashed. Both sides are built; neither has met the other |
| The MTU path on Android | Android starts every connection at 23 bytes. iOS negotiates 185 on its own, which is why frames are capped at 180 |
| Rep-complete fidelity | `RepComplete`'s 16-byte layout is the proposal from `rehab_protocol.py`. The Arduino firmware emits it; the ESP-IDF firmware does not wire it up yet |
| Pain/effort scale wording | Clinical review. The 0–10 anchors here are the usual ones, not a validated instrument |
| Saved reports in the iOS Files app | `Documents/` is only visible in Files with `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace` set to YES in `ios/Runner/Info.plist`. Until then use **Print from a laptop** or **Copy as HTML** on iOS |
| Message receipts over the bridge | Patient messages and "seen" receipts go out on the clinician bridge feed (`patient_message`, `patient_message_seen`); the bridge page does not draw them yet |
