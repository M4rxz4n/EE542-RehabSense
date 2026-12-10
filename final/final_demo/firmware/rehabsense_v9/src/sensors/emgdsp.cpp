// emgdsp.cpp - 1 kHz sampling and firmware envelope for the PCB EMG front end (see emgdsp.h).
#include <Arduino.h>
#include <math.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "emgdsp.h"
#include "../config/params.h"
#include "../config/pins.h"

// ---- Biquad (RBJ cookbook), direct form I ----
struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  float step(float x) {
    float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    return y;
  }
  void prime(float x, float y) { x1 = x2 = x; y1 = y2 = y; }   // start settled at a DC level
};

static void setLowpass(Biquad &f, float fs, float f0, float q) {
  float w = 2 * M_PI * f0 / fs, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
  f.b0 = (1 - c) / 2 / a0; f.b1 = (1 - c) / a0; f.b2 = f.b0;
  f.a1 = -2 * c / a0;      f.a2 = (1 - al) / a0;
}
static void setHighpass(Biquad &f, float fs, float f0, float q) {
  float w = 2 * M_PI * f0 / fs, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
  f.b0 = (1 + c) / 2 / a0; f.b1 = -(1 + c) / a0; f.b2 = f.b0;
  f.a1 = -2 * c / a0;      f.a2 = (1 - al) / a0;
}
static void setNotch(Biquad &f, float fs, float f0, float q) {
  float w = 2 * M_PI * f0 / fs, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
  f.b0 = 1 / a0; f.b1 = -2 * c / a0; f.b2 = 1 / a0;
  f.a1 = -2 * c / a0; f.a2 = (1 - al) / a0;
}

struct Channel {
  int pin;
  Biquad hp[EMG_HP_STAGES], notch, lp;
  float dc = 0;
  volatile float env = 0, raw = 0, dcOut = 0;
  volatile uint32_t clips = 0;
};

static Channel ch[EMG_NCH];
static TaskHandle_t task = nullptr;
static esp_timer_handle_t timer = nullptr;
static volatile uint32_t overruns = 0;

// Single-producer / single-consumer ring for the EMG test
static constexpr int TAP_N = 512;     // ~0.5 s of slack for the raw dump (er)
static EmgTapSample tapBuf[TAP_N];
static volatile uint16_t tapHead = 0, tapTail = 0;
static volatile bool tapOn = false;
static volatile uint32_t tapDropped = 0, sampleNo = 0;

static void onTimer(void *) {
  // Runs in the esp_timer task: wake the sampler. If it is still busy from the
  // last tick, the notification count goes above 1 and we count an overrun.
  if (task) xTaskNotifyGive(task);
}

static void samplerTask(void *) {
  for (;;) {
    uint32_t pending = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (pending > 1) overruns = overruns + (pending - 1);

    EmgTapSample s;
    s.n = sampleNo;
    sampleNo = sampleNo + 1;
    for (int i = 0; i < EMG_NCH; i++) {
      Channel &c = ch[i];
      uint32_t acc = 0;
      for (int k = 0; k < EMG_OVERSAMPLE; k++) acc += analogReadMilliVolts(c.pin);
      float x = (float)acc / EMG_OVERSAMPLE;
      if (x < EMG_ADC_LOW_MV || x > EMG_ADC_HIGH_MV) c.clips = c.clips + 1;
      c.dc += 0.001f * (x - c.dc);                  // ~1 s average, for the ampref check
      float y = x;
      for (int k = 0; k < EMG_HP_STAGES; k++) y = c.hp[k].step(y);
      y = c.notch.step(y);
      float e = c.lp.step(fabsf(y)) * EMG_ENV_GAIN;
      if (e < 0) e = 0;
      c.raw = x; c.env = e; c.dcOut = c.dc;
      s.raw[i] = x; s.env[i] = e;
    }
    if (tapOn) {
      uint16_t next = (tapHead + 1) % TAP_N;
      if (next != tapTail) { tapBuf[tapHead] = s; tapHead = next; }   // drop if the reader is slow
      else tapDropped = tapDropped + 1;
    }
  }
}

void emgdsp_begin() {
  if (task) return;
  const int pins[EMG_NCH] = {PIN_EMG_CH1, PIN_EMG_CH2};
  for (int i = 0; i < EMG_NCH; i++) {
    Channel &c = ch[i];
    c.pin = pins[i];
    analogSetPinAttenuation(c.pin, ADC_11db);
    // 4th-order Butterworth as two biquads (Q 0.541 and 1.307); one stage = plain 2nd order
    for (int k = 0; k < EMG_HP_STAGES; k++)
      setHighpass(c.hp[k], EMG_FS_HZ, EMG_HP_HZ, EMG_HP_STAGES == 2 ? (k ? 1.3066f : 0.5412f) : 0.7071f);
    setNotch(c.notch, EMG_FS_HZ, EMG_NOTCH_HZ, EMG_NOTCH_Q);
    setLowpass(c.lp, EMG_FS_HZ, EMG_ENV_LP_HZ, 0.7071f);
    float x0 = (float)analogReadMilliVolts(c.pin);
    c.dc = x0;
    c.hp[0].prime(x0, 0);    // high-pass starts with the DC level removed
  }
  xTaskCreatePinnedToCore(samplerTask, "emg1k", 4096, nullptr, 5, &task, 1);
  esp_timer_create_args_t a = {};
  a.callback = onTimer;
  a.name = "emg1k";
  esp_timer_create(&a, &timer);
  esp_timer_start_periodic(timer, (uint64_t)(1000000.0f / EMG_FS_HZ));
}

bool     emgdsp_running()        { return task != nullptr; }
float    emgdsp_env_mv(int i)    { return ch[i].env; }
float    emgdsp_dc_mv(int i)     { return ch[i].dcOut; }
float    emgdsp_raw_mv(int i)    { return ch[i].raw; }
uint32_t emgdsp_clips(int i)     { return ch[i].clips; }
uint32_t emgdsp_overruns()       { return overruns; }

void emgdsp_tap(bool on) {
  tapOn = false;
  tapTail = tapHead;         // empty the ring
  tapDropped = 0;
  tapOn = on;
}

uint32_t emgdsp_tap_dropped() { return tapDropped; }

bool emgdsp_tap_pop(EmgTapSample &s) {
  if (tapTail == tapHead) return false;
  s = tapBuf[tapTail];
  tapTail = (tapTail + 1) % TAP_N;
  return true;
}
