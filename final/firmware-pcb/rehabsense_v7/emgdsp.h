// emgdsp.h - 1 kHz EMG sampling and envelope for the custom PCB (RS_EMG_RAW).
//
// The PCB's front end (OPA4322 two-op-amp INA -> AC-coupled inverting band-pass)
// outputs raw EMG centred on ampref (~1.5 V, half of the 3.0 V analog rail).
// A MyoWare gives an envelope; this board does not, so the firmware makes one:
//
//   ADC (1 kHz, 4x oversampled) -> high-pass 40 Hz (4th order) -> notch 60 Hz -> |x| -> low-pass 5 Hz -> x EMG_ENV_GAIN
//
// Both channels (CH1 = Tri-Electrode1/GPIO3 = triceps, CH2 = Tri-Electrode2/GPIO9 = biceps) run in a FreeRTOS task on
// core 1, paced by a 1 ms esp_timer. The rest of the firmware still runs at
// 100 Hz and just reads the latest envelope, so calibration, rep counting,
// fatigue and BLE are unchanged from v6.
#pragma once
#include <stdint.h>

enum { EMG_CH1 = 0, EMG_CH2 = 1, EMG_NCH = 2 };

struct EmgTapSample {
  uint32_t n;           // sample number since boot (gaps = samples the reader missed)
  float raw[EMG_NCH];   // ADC reading, mV (unfiltered)
  float env[EMG_NCH];   // envelope, scaled mV
};

void     emgdsp_begin();
bool     emgdsp_running();
float    emgdsp_env_mv(int ch);    // latest envelope, "MyoWare-equivalent" mV
float    emgdsp_dc_mv(int ch);     // slow average of the raw signal: should sit near ampref (~1500 mV)
float    emgdsp_raw_mv(int ch);    // latest raw sample, mV
uint32_t emgdsp_clips(int ch);     // samples at the ADC limits since boot
uint32_t emgdsp_overruns();        // 1 ms ticks the task missed since boot

// Tap: every 1 kHz sample, for the EMG test. Turn on, pop until done, turn off.
void emgdsp_tap(bool on);
bool emgdsp_tap_pop(EmgTapSample &s);
uint32_t emgdsp_tap_dropped();      // samples dropped because the reader was slow (since tap on)
