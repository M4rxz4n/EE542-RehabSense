#include <Arduino.h>
#include "../core/rs_log.h"
#include "emgtest.h"
#include "../feedback/haptic.h"
#include "../sensors/sampler.h"
#include "../session/rep.h"
#include "../config/pins.h"
#include "../link/ble.h"
#include "../sensors/emg.h"
#include "../sensors/emgdsp.h"
#include "../config/params.h"

static const float CLIP_MV = 3000.0f;   // ESP32 ADC (11 dB) tops out near 3.1 V

void EmgStats::add(float mv) {
  if (first) { x0 = mv; first = false; }
  n += 1;
  double d = mv - mean;
  mean += d / n;
  m2 += d * (mv - mean);
  if (mv < mn) mn = mv;
  if (mv > mx) mx = mv;
  if (mv >= CLIP_MV) clipped++;
  double x = mv - x0;                   // remove the offset to keep Goertzel precise
  double ca = 2.0 * cos(2.0 * M_PI * 60.0 / fs);
  double cb = 2.0 * cos(2.0 * M_PI * 120.0 / fs);
  double sa = x + ca * s1a - s2a; s2a = s1a; s1a = sa;
  double sb = x + cb * s1b - s2b; s2b = s1b; s1b = sb;
}

float EmgStats::sd() const { return n > 1 ? (float)sqrt(m2 / (n - 1)) : 0; }

float EmgStats::humRms(double hz) const {
  if (n < 2) return 0;
  bool a = hz < 90;
  double s1 = a ? s1a : s1b, s2 = a ? s2a : s2b;
  double c = 2.0 * cos(2.0 * M_PI * hz / fs);
  double power = s1 * s1 + s2 * s2 - c * s1 * s2;
  double amp = 2.0 * sqrt(power > 0 ? power : 0) / n;   // sine peak amplitude
  return (float)(amp / sqrt(2.0));
}


// One phase of the test. ENV mode: MyoWare ADC samples, as in v6.
// RAW mode (PCB): env = firmware envelope (for level, noise and SNR),
// raw = unfiltered ADC (for mains hum, ampref and clipping), tri = envelope of the other channel.
struct Capture {
  EmgStats env, raw, tri, otherRaw;
  uint32_t clips = 0;
  bool stalled = false;
};

static Capture capture(uint32_t ms) {
  Capture c;
#if RS_EMG_SRC == RS_EMG_RAW
  const int sc = emgScoreCh, oc = 1 - emgScoreCh;   // scored / other channel
  uint32_t clips0 = emgdsp_clips(sc);
  emgdsp_tap(true);
  uint32_t got = 0, lastAt = millis();
  while (got < ms) {
    EmgTapSample s;
    if (!emgdsp_tap_pop(s)) {
      haptic_update();
      if (millis() - lastAt > 100) { c.stalled = true; break; }   // sampler task not running
      continue;
    }
    lastAt = millis();
    c.env.add(s.env[sc]);
    c.raw.add(s.raw[sc]);
    c.tri.add(s.env[oc]);
    c.otherRaw.add(s.raw[oc]);
    got++;
  }
  emgdsp_tap(false);
  c.clips = emgdsp_clips(sc) - clips0;
#else
  uint32_t t = micros();
  for (uint32_t i = 0; i < ms; i++) {                   // 1 sample per ms
    while (micros() - t < 1000) haptic_update();
    t += 1000;
    float mv = (float)analogReadMilliVolts(PIN_EMG_CH1);
    c.env.add(mv);
    c.raw.add(mv);
  }
  c.clips = c.raw.clipped;
#endif
  return c;
}

static void prompt(const char *msg) {
  Log.printf("# %s in 3...", msg);
  for (int i = 2; i >= 0; i--) {
    haptic_play(HP_TICK);
    for (int k = 0; k < 10; k++) { haptic_wait(100); ble_tick(); }   // keep Bluetooth (and the viewer) up to date
    if (i > 0) Log.printf(" %d...", i);
  }
  Log.println(" now");
}

void emg_test() {
  Log.println("\n# === EMG signal-quality test ===");
  Log.printf("# Source: %s\n", emg_source_name());
#if RS_EMG_SRC == RS_EMG_RAW
  Log.printf("# Channel: CH%d = Tri-Electrode%d jack -> %s -> GPIO%d (ec1 / ec2 to change)\n",
             emgScoreCh + 1, emgScoreCh + 1, emg_ch_jumper(emgScoreCh), emg_ch_gpio(emgScoreCh));
#endif
  Log.println("# Sit still. Laptop on battery, unplugged from the charger.");

  prompt("Relax your arm completely for 3 s");
  haptic_wait(300);                                     // let the arm settle
  Log.println("# Measuring: stay relaxed...");
  ble_tick();
  Capture rest = capture(3000);
  haptic_play(HP_TICK);

  prompt("Squeeze your biceps as hard as you can for 3 s");
  Log.println("# Measuring: keep squeezing...");
  ble_tick();
  Capture squeeze = capture(3000);
  haptic_play(HP_REP_OK);

  float noise = rest.env.sd();
  float rise  = (float)(squeeze.env.mean - rest.env.mean);
  float snr   = (noise > 0.1f && rise > 0) ? 20.0f * log10f(rise / noise) : 0;
  float h60 = rest.raw.humRms(60), h120 = rest.raw.humRms(120);
  float rawSd = rest.raw.sd();
  float humPct = rawSd > 0 ? 100.0f * (h60 * h60 + h120 * h120) / (rawSd * rawSd) : 0;

  Log.println("#");
  Log.printf("# REST     mean %6.0f mV   noise (SD) %5.1f mV   range %4.0f..%4.0f mV\n",
                rest.env.mean, noise, rest.env.mn, rest.env.mx);
  Log.printf("#          mains hum: 60 Hz %.1f mV RMS, 120 Hz %.1f mV RMS (%.0f%% of the raw rest signal)\n",
                h60, h120, humPct);
  Log.printf("# SQUEEZE  mean %6.0f mV   peak %4.0f mV   rise above rest %5.0f mV\n",
                squeeze.env.mean, squeeze.env.mx, rise);
  Log.printf("# SNR      %.1f dB (squeeze rise / rest noise)\n", snr);
#if RS_EMG_SRC == RS_EMG_RAW
  Log.printf("# RAW      DC %.0f mV (ampref, expect ~1500)   rest %.0f..%.0f mV   squeeze %.0f..%.0f mV\n",
                rest.raw.mean, rest.raw.mn, rest.raw.mx, squeeze.raw.mn, squeeze.raw.mx);
  Log.printf("# OTHER    CH%d (Tri-Electrode%d, GPIO%d): envelope rest %.0f mV, during squeeze %.0f mV, raw DC %.0f mV, raw SD %.1f mV\n",
                2 - emgScoreCh, 2 - emgScoreCh, emg_ch_gpio(1 - emgScoreCh),
                rest.tri.mean, squeeze.tri.mean, rest.otherRaw.mean, rest.otherRaw.sd());
  Log.println("#          (nothing plugged into that jack = floating INA inputs: big hum, high envelope, ignore it)");
  if (squeeze.env.mean > 50)
    Log.printf("# GAIN     EMG_ENV_GAIN is %.1f. To put this squeeze at ~2500 mV (MyoWare scale), set it to %.1f in params.h\n",
                  EMG_ENV_GAIN, EMG_ENV_GAIN * 2500.0f / squeeze.env.mean);
#endif
  Log.println("#");

  // Verdicts
#if RS_EMG_SRC == RS_EMG_RAW
  if (rest.stalled || squeeze.stalled)
    Log.println("# FAIL  The 1 kHz EMG sampler stopped delivering samples (firmware fault: reboot and report).");
  else if (rest.raw.mean < 500 || rest.raw.mean > 2500)
    Log.printf("# FAIL  Raw signal is not centred near 1.5 V: ampref is missing. Check PWR_EN%d is "
                  "bridged, the 3VA test point reads ~3.0 V, and the %s jumper (-> GPIO%d) is bridged.\n",
                  emgScoreCh + 1, emg_ch_jumper(emgScoreCh), emg_ch_gpio(emgScoreCh));
  else if (rest.clips > rest.raw.n * 0.05)
#else
  if (rest.raw.mx < 5 && squeeze.raw.mx < 5)
    Log.println("# FAIL  Signal is flat at 0 V: MyoWare not powered, or ENV not on the EMG pin.");
  else if (rest.clips > 0)
#endif
    Log.println("# FAIL  Signal is at the ADC limit even at rest: gain far too high, or an electrode is off.");
  else {
    if (snr >= 20)      Log.println("# PASS  SNR at least 20 dB: clean enough for rep detection and scoring.");
    else if (snr >= 10) Log.println("# WEAK  SNR 10-20 dB: usable, but improve contact or gain (see tips).");
    else                Log.println("# FAIL  SNR under 10 dB: rest and squeeze are hard to tell apart.");
    if (squeeze.clips > squeeze.raw.n * 0.01)
      Log.printf("# WARN  Squeeze clipped at the ADC limit for %.0f%% of samples: front-end gain too high "
                    "(lower RG / the band-pass gain).\n", 100.0 * squeeze.clips / squeeze.raw.n);
    if (humPct > 30)
      Log.println("# WARN  Much of the raw signal is mains hum: check the reference (DRL) electrode, "
                     "keep leads short and away from cables, unplug the laptop charger.");
    if (rest.env.mean > 600)
      Log.println("# NOTE  Rest level is high: arm not fully relaxed, or gain set high.");
  }
  Log.println("# Tips: reseat electrodes with fresh gel, reference on the elbow bone, "
                 "the two signal electrodes 2-3 cm apart along the muscle, then run e again.");
  Log.println("# === End of EMG test ===\n");

  sampler_reset();
  rep_reset();
}

// ---- raw dump for offline analysis (er / erb) ----
void emg_raw_dump(uint32_t seconds, bool buzz) {
  if (seconds < 1) seconds = 10;
  if (seconds > 60) seconds = 60;
  const uint32_t want = seconds * 1000;
  Serial.printf("# RAWSTART fs=1000 sec=%lu scored=CH%d buzz=%d src=%s cols=n,ch1_mv,ch2_mv,ch1_env,ch2_env\n",
                (unsigned long)seconds, emgScoreCh + 1, buzz ? 1 : 0, RS_EMG_SRC == RS_EMG_RAW ? "raw" : "env");
  uint32_t got = 0, lastBle = millis(), lastBuzz = 0, t0 = millis();
  bool stalled = false;
#if RS_EMG_SRC == RS_EMG_RAW
  emgdsp_tap(true);
  uint32_t lastAt = millis();
  while (got < want) {
    if (buzz && millis() - lastBuzz >= 2000) { haptic_play_on(HP_SET_LONG, HM_BOTH); lastBuzz = millis(); }  // 1 s on, 1 s off
    EmgTapSample s;
    if (!emgdsp_tap_pop(s)) {
      haptic_update();
      if (millis() - lastBle > 100) { ble_tick(); lastBle = millis(); }
      if (millis() - lastAt > 200) { stalled = true; break; }
      continue;
    }
    lastAt = millis();
    Serial.printf("R,%lu,%.0f,%.0f,%.1f,%.1f\n", (unsigned long)s.n, s.raw[0], s.raw[1], s.env[0], s.env[1]);
    got++;
  }
  uint32_t dropped = emgdsp_tap_dropped();
  emgdsp_tap(false);
#else
  uint32_t dropped = 0, t = micros();
  (void)lastBle;
  while (got < want) {
    if (buzz && millis() - lastBuzz >= 2000) { haptic_play_on(HP_SET_LONG, HM_BOTH); lastBuzz = millis(); }
    while (micros() - t < 1000) haptic_update();
    t += 1000;
    float mv = (float)analogReadMilliVolts(PIN_EMG_CH1);
    Serial.printf("R,%lu,%.0f,0,%.0f,0\n", (unsigned long)got, mv, mv);
    got++;
  }
#endif
  haptic_stop();
  Serial.printf("# RAWEND n=%lu dropped=%lu stalled=%d ms=%lu overruns=%lu\n", (unsigned long)got, (unsigned long)dropped,
                stalled ? 1 : 0, (unsigned long)(millis() - t0), (unsigned long)emgdsp_overruns());
  sampler_reset();
}
