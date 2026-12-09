// params.h - settings (v8 values, unchanged in v9).
// Params: values a therapist or the host app will change at run time
//         (over BLE from Sat 25 Oct, saved to flash from Fri 24 Oct).
// The constexpr values below them are fixed signal-processing constants.
#pragma once

struct Params {
  // Defaults chosen for people recovering from a stroke: slow, controlled
  // movement, a target set from the patient's own comfortable range, and
  // regular rests. A therapist should review and adjust them per patient.
  float target_deg    = 90.0f;   // replaced at calibration by the patient's comfortable bend
  float peak_fraction = 0.70f;   // v8 demo (was 0.80): target counts as reached at 70% of target_deg
  float start_deg     = 25.0f;   // v8 demo (was 15): a rep starts above this
  float hyst_deg      = 5.0f;    // a rep finishes below start_deg - hyst_deg (v8: below 20 deg, was 10)
  float max_deg       = 150.0f;  // valid angle range 0..max_deg
  float tempo_min_s   = 2.0f;    // v8 demo (was 3.0): faster than this = rushing, gets flagged
  float tempo_max_s   = 8.0f;    // slower than this is noted, never flagged
  float muscle_on_pct = 10.0f;   // (replaced by the adaptive check [FC1]; kept for the PARAMS line)
  float return_vel    = -3.0f;   // deg/s; slow lowering still counts as lowering
  float stall_s       = 2.0f;    // v8 demo (was 1.0): resting low down this long = not a rep yet
  int   reps_per_set  = 10;
  int   sets          = 3;
  int   rest_s        = 60;      // rest between sets
  bool  target_tick   = true;    // short tick when the target is reached (off while pacing)
  bool  flag_too_fast = true;    // only rushing is flagged; slowness is fine

  // ---- False-curl checks (step 1) ----
  float passive_min_on = 0.40f;  // [FC2] v8 demo (was 0.60): biceps on for >= 40% of the lift, else not counted
  float swing_dps      = 60.0f;  // [FC3] v8 demo (was 30): upper arm turning faster than this...
  int   swing_ms       = 300;    // v8 demo (was 200):       ...for this long during the lift = swinging
  float lift_min_s     = 0.3f;   // [FC3] v8 demo (was 0.5): reaching the target faster than this = momentum
  float shoulder_deg   = 35.0f;  // [FC4] v8 demo (was 20): upper arm tilting more than this from its pose = shoulder / lean
  float drop_dps       = 250.0f; // [FC5] v8 demo (was 150): lowering faster than this = dropping the arm
  float rep_timeout_s  = 15.0f;  // [FC6] v8 demo (was 10): a rep not finished within this = partial (PRD)
  int   ded_swing      = 15;     // score deductions (PRD: momentum -15, shoulder -20)
  int   ded_shoulder   = 20;
  int   ded_drop       = 10;

  // ---- Fatigue (step 2) ----
  float fat_range_pct  = 70.0f;  // [FT2] v8 demo (was 85): range below this % of the first reps
  float fat_effort_pct = 200.0f; // [FT2] v8 demo (was 125): effort per degree above this %
  float fat_slow_pct   = 180.0f; // [FT2] v8 demo (was 140): duration above this %
  int   fat_extra_rest_s = 30;   // [FT3] extra rest after a fatigue stop
  int   fat_max_stops  = 2;      // [FT4] this many fatigue stops end the session

  // ---- Auto-pause (step 3) ----
  int   autopause_s    = 60;     // [AP1] still this long between reps = pause
  float ap_still_dps   = 8.0f;   // [AP1] both IMUs turning slower than this = still
  float ap_wake_dps    = 30.0f;  // [AP2] turning faster than this for 100 ms = resume

  // ---- Guided pace (step 4): the motor beats out each curl (command b on/off) ----
  bool  pace_on        = true;   // [GP1]
  int   beat_ms        = 1000;   // one beat
  int   up_beats       = 2;      // pull up: one tick per beat
  int   hold_beats     = 2;      // hold at the top: steady buzz
  int   down_beats     = 2;      // lower: double tick per beat
  int   rest_beats     = 2;      // relax, arm straight: silence
};

extern Params P;

// ---- Fixed signal-processing constants ----
constexpr float SAMPLE_HZ     = 100.0f;
constexpr float DT            = 1.0f / SAMPLE_HZ;
constexpr float BETA_RUN      = 0.05f;  // Madgwick gain during use
constexpr float BETA_SETTLE   = 2.5f;   // high gain to converge quickly at start
constexpr float VEL_CUTOFF_HZ = 5.0f;   // elbow velocity low-pass
constexpr float EMG_SMOOTH    = 0.2f;   // EMG low-pass (0..1)

// ---- Calibration, straight-arm step (calib.cpp) ----
constexpr float CALIB_STILL_MAX_DPS = 35.0f;  // v8 demo (was 20): either IMU faster than this during the hold = moved
constexpr float CALIB_ZERO_MAX_DEG  = 10.0f;  // v8 demo (was 5): angle just after saving must be below this

// ---- PCB EMG (RS_EMG_RAW, emgdsp.cpp) ----
constexpr float EMG_FS_HZ       = 1000.0f;  // per channel
// Tuned 4 Dec from bench data (test-logs/..._p3c_emg): biceps EMG median frequency
// ~80 Hz, squeeze ~80 mV RMS vs rest ~4 mV (ADC noise). 40 Hz / 4th order keeps
// ~31 dB SNR and cuts motion false-activations from ~21% to ~9% of the time vs 20 Hz.
constexpr float EMG_HP_HZ       = 40.0f;    // removes motion artefact and electrode drift
constexpr int   EMG_HP_STAGES   = 2;        // cascaded 2nd-order sections: 2 = 4th order
constexpr int   EMG_OVERSAMPLE  = 4;        // ADC reads averaged per sample (ADC noise ~ /2)
constexpr float EMG_NOTCH_HZ    = 60.0f;    // US mains
constexpr float EMG_NOTCH_Q     = 5.0f;     // about 12 Hz wide
constexpr float EMG_ENV_LP_HZ   = 5.0f;     // envelope smoothing (MyoWare-like response)
// Envelope scale. The rectified PCB signal is roughly 10x smaller than a MyoWare
// ENV reading for the same squeeze, so this brings rest / squeeze levels near the
// MyoWare numbers the app's recalibration rule uses (rest < 550 mV, squeeze > 2500 mV).
// Run "e" (EMG test) after soldering: it prints the value to use for YOUR board.
constexpr float EMG_ENV_GAIN    = 40.0f;    // bench 4 Dec: squeeze ~54 mV before gain -> ~2200 mV
// Which PCB EMG channel drives scoring, calibration, the e test and the app
// (FC1 activation, envelope % of MVC). The other channel is still sampled and
// shown in e as "other".
//   1 = Tri-Electrode1 jack -> U6 INA -> OUT1 -> JP5 jumper   -> GPIO3 (D2)
//   2 = Tri-Electrode2 jack -> U7 INA -> OUT2 -> OUT2 jumper  -> GPIO9 (D10)
// Change at run time with ec1 / ec2 (then recalibrate with c). ec? shows it.
constexpr int   EMG_SCORE_CH_DEFAULT = 2;   // Tri-Electrode2 goes on the biceps (Tri-Electrode1 = triceps)
// Bluetooth transmit power, dBm. ESP32-S3 steps: -24 -21 -18 -15 -12 -9 -6 -3 0 3 6 9 12 15 18 20.
// Tested 8 Dec with no antenna on the XIAO's U.FL (test-logs/20261207-235521_p5_ble):
// 0 dBm dropped within seconds, 20 dBm held 7-43 s, 9 dBm held 80+ s. Change at run
// time with tx<dBm> (e.g. tx12); tx? shows it.
constexpr int   BLE_TX_DBM      = 9;
constexpr float EMG_ADC_LOW_MV  = 30.0f;    // raw samples outside this window count as clipped
constexpr float EMG_ADC_HIGH_MV = 2900.0f;  // (the 3.0 V analog rail can't drive the ADC higher)
