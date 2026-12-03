#include <Arduino.h>
#include "emg.h"
#include "emgdsp.h"
#include "params.h"
#include "pins.h"

float emgMv = 0, emgPct = 0;
float emgTriMv = 0;
float emgRestMv = 0, emgMaxMv = 1000;
float emgRestSd = 0;
bool  emgOn = false;
float emgOnMv = 0, emgOffMv = 0;
static uint16_t aboveMs = 0, belowMs = 0;

void emg_begin() {
#if RS_EMG_SRC == RS_EMG_RAW
  emgdsp_begin();
  delay(800);                                   // let the 20 Hz high-pass and 5 Hz envelope settle
  emgMv = emg_read_mv();
#else
  analogSetPinAttenuation(PIN_EMG_BICEPS, ADC_11db);
  emgMv = emg_read_mv();
#endif
}

float emg_read_mv() {
#if RS_EMG_SRC == RS_EMG_RAW
  return emgdsp_env_mv(EMG_CH_BICEPS);          // already a smoothed envelope
#else
  uint32_t sum = 0;
  for (int i = 0; i < 4; i++) sum += analogReadMilliVolts(PIN_EMG_BICEPS);
  return sum / 4.0f;
#endif
}

void emg_update() {
#if RS_EMG_SRC == RS_EMG_RAW
  emgMv    = emg_read_mv();                     // the 5 Hz envelope filter does the smoothing
  emgTriMv = emgdsp_env_mv(EMG_CH_TRICEPS);
#else
  emgMv += EMG_SMOOTH * (emg_read_mv() - emgMv);
#endif
  float span = max(emgMaxMv - emgRestMv, 50.0f);
  emgPct = constrain((emgMv - emgRestMv) / span * 100.0f, 0.0f, 150.0f);

  // [FC1] Adaptive biceps-on (PRD): on above rest + 3 SD for 50 ms, off below
  // rest + 2 SD for 100 ms. Floors of 5% / 3% of the calibrated span stop a very
  // quiet rest recording from making the check too touchy.
  emgOnMv  = emgRestMv + max(3.0f * emgRestSd, 0.05f * span);
  emgOffMv = emgRestMv + max(2.0f * emgRestSd, 0.03f * span);
  const uint16_t tickMs = (uint16_t)(1000.0f / SAMPLE_HZ);
  if (emgMv > emgOnMv)  { aboveMs += tickMs; belowMs = 0; }
  else if (emgMv < emgOffMv) { belowMs += tickMs; aboveMs = 0; }
  else { aboveMs = 0; belowMs = 0; }
  if (!emgOn && aboveMs >= 50)  emgOn = true;
  if (emgOn  && belowMs >= 100) emgOn = false;
}

const char *emg_source_name() {
#if RS_EMG_SRC == RS_EMG_RAW
  return "PCB front end, raw EMG -> 1 kHz firmware envelope";
#else
  return "MyoWare ENV (envelope read directly)";
#endif
}
