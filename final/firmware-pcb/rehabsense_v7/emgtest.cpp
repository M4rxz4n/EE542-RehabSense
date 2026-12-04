#include <Arduino.h>
#include "rs_log.h"
#include "emgtest.h"
#include "haptic.h"
#include "sampler.h"
#include "rep.h"
#include "pins.h"
#include "ble.h"
#include "emg.h"
#include "emgdsp.h"
#include "params.h"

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


// One phase of the test. ENV mode: biceps ADC samples, as in v6.
// RAW mode (PCB): env = firmware envelope (for level, noise and SNR),
// raw = unfiltered ADC (for mains hum, ampref and clipping), tri = triceps envelope.
struct Capture {
  EmgStats env, raw, tri;
  uint32_t clips = 0;
  bool stalled = false;
};

static Capture capture(uint32_t ms) {
  Capture c;
#if RS_EMG_SRC == RS_EMG_RAW
  uint32_t clips0 = emgdsp_clips(EMG_CH_BICEPS);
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
    c.env.add(s.env[EMG_CH_BICEPS]);
    c.raw.add(s.raw[EMG_CH_BICEPS]);
    c.tri.add(s.env[EMG_CH_TRICEPS]);
    got++;
  }
  emgdsp_tap(false);
  c.clips = emgdsp_clips(EMG_CH_BICEPS) - clips0;
#else
  uint32_t t = micros();
  for (uint32_t i = 0; i < ms; i++) {                   // 1 sample per ms
    while (micros() - t < 1000) haptic_update();
    t += 1000;
    float mv = (float)analogReadMilliVolts(PIN_EMG_BICEPS);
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
  Log.printf("# TRICEPS  rest %.0f mV   during biceps squeeze %.0f mV\n", rest.tri.mean, squeeze.tri.mean);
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
    Log.println("# FAIL  Raw signal is not centred near 1.5 V: ampref is missing. Check PWR_EN1/PWR_EN2 are "
                   "bridged, the 3VA test point reads ~3.0 V, and JP5 (biceps -> GPIO3) is bridged.");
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
