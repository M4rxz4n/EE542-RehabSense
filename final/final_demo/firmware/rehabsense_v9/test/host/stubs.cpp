// stubs.cpp - the hardware the session logic talks to, replaced by recorders.
//
// Everything a module under test does to the outside world - a printed line, a
// haptic cue, a Bluetooth event - is appended to one transcript in the order it
// happened, stamped with the simulated time. Two firmware builds that behave
// the same produce byte-identical transcripts from the same input.
//
// Compiled once per firmware (v8 and v9); the declarations come from that
// firmware's own headers, so a signature change shows up as a compile error.
#include <Arduino.h>
#include <string>
#include <deque>
#include "harness.h"

#if defined(RS_V8)
  #include "imu.h"
  #include "emg.h"
  #include "emgdsp.h"
  #include "haptic.h"
  #include "ble.h"
  #include "calib.h"
  #include "sampler.h"
  #include "emgtest.h"
#else
  #include "sensors/imu.h"
  #include "sensors/emg.h"
  #include "sensors/emgdsp.h"
  #include "feedback/haptic.h"
  #include "link/ble.h"
  #include "session/calib.h"
  #include "sensors/sampler.h"
  #include "diag/emgtest.h"
#endif

// ---- clock, transcript, Serial ------------------------------------------------

uint64_t g_simUs = 0;
HostSerial Serial;
TwoWire Wire, Wire1;

static std::string transcript;
static std::string serialLine;
static std::deque<char> serialIn;

void tr_event(const char *fmt, ...) {
  char b[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  char head[32];
  snprintf(head, sizeof head, "%9lu ", (unsigned long)millis());
  transcript += head;
  transcript += b;
  transcript += '\n';
}

const std::string &tr_text() { return transcript; }
void tr_flush_serial() { if (!serialLine.empty()) { tr_event("L %s", serialLine.c_str()); serialLine.clear(); } }

size_t HostSerial::write(uint8_t c) {
  if (c == '\r') return 1;
  if (c == '\n') { tr_event("L %s", serialLine.c_str()); serialLine.clear(); return 1; }
  serialLine += (char)c;
  return 1;
}
int HostSerial::available() { return (int)serialIn.size(); }
int HostSerial::read() {
  if (serialIn.empty()) return -1;
  char c = serialIn.front();
  serialIn.pop_front();
  return (uint8_t)c;
}
void sim_type(const char *s) { while (*s) serialIn.push_back(*s++); serialIn.push_back('\n'); }

void delay(uint32_t ms) { g_simUs += (uint64_t)ms * 1000; }
bool g_button = false;
int  digitalRead(int) { return g_button ? LOW : HIGH; }

static uint32_t rngState = 12345;
long random(long lo, long hi) { rngState = rngState * 1103515245u + 12345u; return lo + (long)((rngState >> 8) % (uint32_t)(hi - lo)); }
void randomSeed(unsigned long s) { rngState = (uint32_t)s; }
uint32_t esp_random() { return 42; }

// ---- sensors: values are written by the harness every tick ------------------------

Quat  qUpper = {1, 0, 0, 0}, qFore = {1, 0, 0, 0}, qCal = {1, 0, 0, 0};
float imuBeta = 0, biasU[3] = {0, 0, 0}, biasF[3] = {0, 0, 0};
float angleDeg = 0, angle3dDeg = 0, gyroMagDeg = 0, upperGyroDeg = 0, upperTiltDeg = 0, velDeg = 0;
float imuRawU[6] = {0}, imuRawF[6] = {0};
bool  imuOk = true, imuForeAbsent = false;
#if !defined(RS_V8)
float foreTiltDeg = 0, trunkDeg = 0;
#endif
void imu_begin() {}
void imu_update(float *, float *) {}
Quat imu_relative() { return Quat{1, 0, 0, 0}; }
void imu_down(const Quat &, float d[3]) { d[0] = 0; d[1] = 0; d[2] = 1; }
void imu_save_upper_pose() {}

float emgMv = 0, emgPct = 0, emgRestMv = 400, emgMaxMv = 2400, emgRestSd = 20;
bool  emgOn = false;
float emgOnMv = 500, emgOffMv = 450, emgTriMv = 0;
int   emgScoreCh = 0;
void  emg_begin() {}
float emg_read_mv() { return emgMv; }
void  emg_update() {}
bool  emg_set_channel(int n) { return n == 1; }
int   emg_ch_gpio(int c) { return c == 0 ? 4 : 5; }
const char *emg_ch_jumper(int c) { return c == 0 ? "JP5 (OUT1)" : "OUT2"; }
const char *emg_source_name() { return "host stub"; }
float emgdsp_dc_mv(int) { return 1500; }

void sampler_reset() {}
void sampler_tick(float *, float *) { g_simUs += 10000; }

// ---- calibration and the EMG test are not under test here --------------------------

bool calibrated = true;
bool calibrating = false;
volatile bool calibAbort = false;
void calibrate(bool fromApp) { tr_event("X calibrate(%d)", fromApp ? 1 : 0); }
bool calib_straight() { tr_event("X calib_straight"); return true; }
void emg_test() { tr_event("X emg_test"); }
void emg_raw_dump(uint32_t s, bool buzz) { tr_event("X emg_raw_dump %lu %d", (unsigned long)s, buzz ? 1 : 0); }

// ---- haptics -------------------------------------------------------------------------

static const char *HP_NAMES[] = {"none", "rep counted", "rep counted, form flagged", "set complete", "rest now",
                                 "fault", "tick", "set complete (long)", "countdown start (single)",
                                 "ready, 10 s left (double)", "rep start (long)", "pace: hold (steady buzz)",
                                 "pace: down (double tick)"};
bool haptic_begin(TwoWire &, TwoWire *) { return true; }
bool haptic_second_ok() { return true; }
void haptic_play(HapticPattern p) { tr_event("H play %d", (int)p); }
void haptic_play_then(HapticPattern a, HapticPattern b, uint16_t gap) { tr_event("H play %d then %d after %u", (int)a, (int)b, gap); }
void haptic_stop() { tr_event("H stop"); }
void haptic_update() {}
bool haptic_busy() { return false; }
const char *haptic_name(HapticPattern p) { return (int)p < HP_COUNT ? HP_NAMES[p] : "?"; }
uint32_t haptic_duration_ms(HapticPattern p) { return 100u * (uint32_t)p; }
void haptic_wait(uint32_t ms) { g_simUs += (uint64_t)ms * 1000; }
void haptic_play_on(HapticPattern p, uint8_t mask) { tr_event("H play %d on %u", (int)p, mask); }
uint8_t haptic_found_mask() { return 3; }
uint8_t haptic_fault_mask() { return 0; }

// ---- Bluetooth -----------------------------------------------------------------------

void ble_begin() {}
bool ble_set_tx_dbm(int d) { return d >= -24 && d <= 20; }
int  ble_tx_dbm() { return 9; }
bool ble_connected() { return true; }
void ble_tick() {}
void ble_text_line(const char *, size_t) {}       // the same text is already in the transcript via Serial
void ble_poll(bool) {}
void ble_rep(uint16_t i, uint8_t s, uint8_t rom, float pk, uint16_t comp, uint32_t durMs) {
  tr_event("B rep idx=%u score=%u rom=%u peak=%.2f comp=%u dur=%lu", i, s, rom, pk, comp, (unsigned long)durMs);
}
void ble_evt(uint8_t id, const uint8_t *p, uint8_t n) {
  std::string hex;
  char b[4];
  for (uint8_t i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", p[i]); hex += b; }
  tr_event("B evt %u %s", id, hex.c_str());
}
void ble_partial(uint16_t i, float pk) { tr_event("B partial %u %.2f", i, pk); }
void ble_fatigue(int16_t s, uint16_t r) { tr_event("B fatigue %d %u", s, r); }
void ble_set_complete(uint16_t n) { tr_event("B set_complete %u", n); }
void ble_calib_phase(uint8_t ph, uint8_t pct) { tr_event("B calib %u %u", ph, pct); }
void ble_fault(bool r) { tr_event("B fault %d", r ? 1 : 0); }
void ble_send_status() {}
void ble_send_config() {}
void ble_refresh_calib() {}
