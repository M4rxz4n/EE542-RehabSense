/*
  RehabSense PCB bring-up 3: EMG front end, one channel at a time (Andy's step 4)

  Board: XIAO_ESP32S3, USB CDC On Boot: Enabled. Serial Plotter (or Monitor) at 115200.
  No libraries needed.

  The front end works like a BioAmp EXG Pill: the op-amp output is RAW EMG riding on
  ampref (about 1.5 V, half of the 3.0 V analog rail). The firmware has to:
    1. sample it at a fixed rate (here 1 kHz, timed by esp_timer)
    2. take out the DC (ampref) and filter it to the EMG band
    3. rectify it and smooth it into an envelope (what the MyoWare gave us for free)

  Before you start: channel 1 (Tri-Electrode1, triceps) needs PWR_EN1 + JP5 bridged; channel 2 (Tri-Electrode2, biceps) needs
  PWR_EN2 + the OUT2 jumper. PWR_ENx feeds the 10k/10k divider that makes ampref (1.5 V);
  left open, ampref sits at 0 V and the output pins to the bottom rail.
  Scope probe on the op-amp side of JP5 (/emg/OUT1) or EXTERN1 pin 2, ground on the AGND test point.
  At rest you should see a flat line at about 1.5 V with a little noise. When you squeeze,
  you should see a burst of spiky, noise-like activity (no clear frequency) on top of that 1.5 V.

  Commands (type, then Enter):
    1 / 2   channel: 1 = Tri-Electrode1 jack (GPIO3), 2 = Tri-Electrode2 jack (GPIO9, the default)
    p       plotter view: raw-DC, filtered, envelope at 100 Hz (floods a terminal; use the IDE plotter)
    r       raw view: every 1 kHz ADC sample in mV, to compare with the scope trace
    d       dual raw CSV for the logger: R,n,ch1_mv,ch2_mv,env (both channels, 1 kHz)
    s       stats every second (default): DC, min/max, peak-to-peak, filtered RMS, envelope, clipping
    w       wide filter (default, same as rehabsense_v7): 40 Hz 4th-order HP + 60 Hz notch
    b       BioAmp mode: an exact copy of upsidedownlabs/BioAmp-EXG-Pill software/EMGEnvelop:
            500 Hz sampling (every 2nd sample), their 4-section 74.5-149.5 Hz band-pass
            coefficients, envelope = 128-sample moving average of |x| x 2 (256 ms).
            Units are mV here; their Arduino UNO counts are ~4.9 mV each.
    g<x>    envelope gain, e.g. g40 (v7 uses EMG_ENV_GAIN = 40)
*/
#include <Arduino.h>
#include <math.h>
#include "esp_timer.h"
#include "board_pins.h"

constexpr float FS = 1000.0f;

struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  float step(float x) { float y = b0*x + b1*x1 + b2*x2 - a1*y1 - a2*y2; x2 = x1; x1 = x; y2 = y1; y1 = y; return y; }
  void reset(float x = 0) { x1 = x2 = x; y1 = y2 = 0; }
};
static void rbj(Biquad &f, int type, float f0, float q) {   // 0 LP, 1 HP, 2 notch
  float w = 2 * M_PI * f0 / FS, c = cosf(w), al = sinf(w) / (2 * q), a0 = 1 + al;
  if (type == 0) { f.b0 = (1 - c) / 2; f.b1 = 1 - c;     f.b2 = (1 - c) / 2; }
  if (type == 1) { f.b0 = (1 + c) / 2; f.b1 = -(1 + c);  f.b2 = (1 + c) / 2; }
  if (type == 2) { f.b0 = 1;           f.b1 = -2 * c;    f.b2 = 1; }
  f.b0 /= a0; f.b1 /= a0; f.b2 /= a0; f.a1 = -2 * c / a0; f.a2 = (1 - al) / a0;
}

// ---- settings (changed from Serial) ----
volatile int  chPin = EMG2;   // Tri-Electrode2 = biceps. Type 1 for Tri-Electrode1 (triceps).
volatile char view = 's';     // stats once a second (readable); p = plotter, d = raw CSV for the logger
volatile bool bioamp = false;
volatile float envGain = 40.0f;   // matches rehabsense_v7 EMG_ENV_GAIN

Biquad s1, s2, s3, s4, envLp;
float dc = 1500;

static void setupFilters(float x0) {
  if (bioamp) {          // BioAmp EMGFilter, designed for 500 Hz (section order as in their code)
    auto set = [](Biquad &f, float b0, float b1, float b2, float a1, float a2) {
      f.b0 = b0; f.b1 = b1; f.b2 = b2; f.a1 = a1; f.a2 = a2; };
    set(s1, 0.01856301f, 0.03712602f, 0.01856301f,  0.05159732f, 0.36347401f);
    set(s2, 1, -2, 1, -0.53945795f, 0.39764934f);
    set(s3, 1,  2, 1,  0.47319594f, 0.70744137f);
    set(s4, 1, -2, 1, -1.00211112f, 0.74520226f);
  } else {               // rehabsense_v7 (4 Dec): 40 Hz 4th-order Butterworth HP + 60 Hz notch
    rbj(s1, 1, 40.0f, 0.5412f); rbj(s2, 2, 60.0f, 5.0f); rbj(s3, 1, 40.0f, 1.3066f);
    s4 = Biquad();
  }
  rbj(envLp, 0, 5.0f, 0.7071f);
  s1.reset(bioamp ? 0 : x0); s2.reset(); s3.reset(); s4.reset(); envLp.reset();
  dc = x0;
}

// ---- 1 kHz sampler: esp_timer wakes a task (analogRead can't run in an ISR) ----
TaskHandle_t sampler;
QueueHandle_t q;
struct Sample { float raw, filt, env, r1, r2; uint32_t n; };

static void onTimer(void *) { xTaskNotifyGive(sampler); }

static void samplerTask(void *) {
  int lastPin = -1; bool lastBio = false;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    static uint32_t sn = 0;
    float x1 = analogReadMilliVolts(EMG1), x2 = analogReadMilliVolts(EMG2);   // both, every tick
    float x = (chPin == EMG1) ? x1 : x2;
    if (chPin != lastPin || bioamp != lastBio) { setupFilters(x); lastPin = chPin; lastBio = bioamp; }
    dc += 0.001f * (x - dc);
    static bool odd = false;
    static float ma[128]; static int mi = 0; static float msum = 0; static float lastY = 0, lastE = 0;
    float y, e;
    if (bioamp) {                  // 500 Hz: process every 2nd sample, hold the output in between
      odd = !odd;
      if (odd) {
        lastY = s4.step(s3.step(s2.step(s1.step(x))));
        float a = fabsf(lastY);
        msum += a - ma[mi]; ma[mi] = a; mi = (mi + 1) % 128;
        lastE = msum / 128 * 2 * envGain / 10.0f;   // g10 (default) = their exact scale
      }
      y = lastY; e = lastE;
    } else {
      y = s4.step(s3.step(s2.step(s1.step(x))));
      e = envLp.step(fabsf(y)) * envGain;
    }
    Sample s{x, y, e, x1, x2, sn++};
    xQueueSend(q, &s, 0);          // drop if the printer falls behind
  }
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  pinMode(LED, OUTPUT);
  analogSetPinAttenuation(EMG1, ADC_11db);
  analogSetPinAttenuation(EMG2, ADC_11db);
  Serial.println("\n# RehabSense bring-up 3: EMG. Commands: 1 2 | p r s d | w b | g<x>");
  float a = analogReadMilliVolts(EMG1), b = analogReadMilliVolts(EMG2);
  Serial.printf("# CH1 Tri-Electrode1 (GPIO3) now %.0f mV, CH2 Tri-Electrode2 (GPIO9) now %.0f mV. Expect ~1500 (ampref).\n", a, b);
  if (a < 500 || a > 2500) Serial.println("# WARNING: CH1 is not near 1.5 V. Is PWR_EN1 bridged? JP5? 3VA = 3.0 V?");
  if (b < 500 || b > 2500) Serial.println("# WARNING: CH2 is not near 1.5 V. Is PWR_EN2 bridged? OUT2 jumper? 3VA = 3.0 V?");
  Serial.printf("# Showing channel %d. Type 1 or 2 to switch.\n", chPin == EMG1 ? 1 : 2);

  q = xQueueCreate(256, sizeof(Sample));
  xTaskCreatePinnedToCore(samplerTask, "emg1k", 4096, nullptr, 5, &sampler, 1);
  esp_timer_create_args_t args = {};
  args.callback = onTimer; args.name = "emg1k";
  esp_timer_handle_t t;
  esp_timer_create(&args, &t);
  esp_timer_start_periodic(t, 1000);
}

static void handleSerial() {
  if (!Serial.available()) return;
  String c = Serial.readStringUntil('\n'); c.trim();
  if (!c.length()) return;
  switch (c[0]) {
    case '1': chPin = EMG1; Serial.println("# channel 1, Tri-Electrode1, GPIO3"); break;
    case '2': chPin = EMG2; Serial.println("# channel 2, Tri-Electrode2, GPIO9"); break;
    case 'p': case 'r': case 's': view = c[0]; break;
    case 'd': view = 'd'; Serial.println("# RAWSTART fs=1000 cols=n,ch1_mv,ch2_mv,env (bring-up dual view)"); break;
    case 'w': bioamp = false; Serial.println("# filter: 40 Hz 4th-order HP + 60 Hz notch (v7)"); break;
    case 'b': bioamp = true;  Serial.println("# filter: BioAmp EMGEnvelop (500 Hz, 74.5-149.5 Hz, 128-sample average x2)"); break;
    case 'g': envGain = c.substring(1).toFloat(); Serial.printf("# envelope gain %.1f\n", envGain); break;
  }
}

void loop() {
  handleSerial();
  static uint32_t n = 0, clips = 0;
  static float mn = 1e9, mx = -1e9, eMax = 0; static double sq = 0, eSum = 0;
  Sample s;
  while (xQueueReceive(q, &s, 0) == pdTRUE) {
    n++;
    if (s.raw < 30 || s.raw > 2900) clips++;
    mn = fminf(mn, s.raw); mx = fmaxf(mx, s.raw); sq += s.filt * s.filt; eSum += s.env; eMax = fmaxf(eMax, s.env);
    if (view == 'r') Serial.printf("%.0f\n", s.raw);
    else if (view == 'd') Serial.printf("R,%lu,%.0f,%.0f,%.1f\n", (unsigned long)s.n, s.r1, s.r2, s.env);
    else if (view == 'p' && n % 10 == 0)
      Serial.printf("raw_minus_dc:%.1f filtered:%.1f envelope:%.1f\n", s.raw - dc, s.filt, s.env);
    if (n % 1000 == 0) {
      if (view == 's')
        Serial.printf("# DC %4.0f mV | raw %4.0f..%4.0f (p-p %4.0f) | filtered RMS %6.1f mV | envelope mean %6.0f max %6.0f | clipped %lu\n",
                      dc, mn, mx, mx - mn, sqrt(sq / 1000), eSum / 1000, eMax, (unsigned long)clips);
      mn = 1e9; mx = -1e9; sq = 0; eSum = 0; eMax = 0; clips = 0;
    }
  }
  digitalWrite(LED, (millis() / 250) % 2);
}
