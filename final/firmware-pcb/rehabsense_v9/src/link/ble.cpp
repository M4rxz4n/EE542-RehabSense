// ble.cpp - what the Bluetooth bytes mean: firmware state -> team protocol, and
// app commands -> firmware actions. The NimBLE plumbing is in ble_link.cpp.
// Split out of v8's ble.cpp in v9; every frame, value and command is unchanged.
#include <Arduino.h>
#include <esp_timer.h>
#include <string.h>
#include "ble.h"
#include "ble_link.h"
#include "rs_proto.h"
#include "../core/rs_log.h"
#include "../sensors/imu.h"
#include "../sensors/emg.h"
#include "../session/rep.h"
#include "../session/calib.h"
#include "console.h"
#include "../session/autopause.h"
#include "../feedback/haptic.h"
#include "../config/params.h"

using blelink::Chr;

volatile bool calibAbort = false;

namespace {

uint32_t featSeq = 0, imuSeq = 0;
uint32_t lastFeatMs = 0, lastStatusMs = 0;
int64_t  hostOffsetUs = 0;
uint32_t hostEpochS = 0;
uint8_t  lastFwState = 0xFF;
bool     rawStream = true;

float    imuUp[wire::IMU_BATCH][6], imuFo[wire::IMU_BATCH][6];
uint8_t  imuN = 0;
uint64_t imuT0 = 0;

uint64_t nowUs() { return (uint64_t)esp_timer_get_time(); }

// ---- mappings from this firmware to the team protocol ----

uint8_t fwState() {
  if (!imuOk)        return wire::S_FAULT;
  if (calibrating)   return wire::S_CALIBRATION;
  if (calibrated && !resting && !sessionDone && !ap_paused()) return wire::S_OPERATIONAL;
  return wire::S_STANDBY;          // waiting, resting between sets, paused, session done
}

uint8_t teamRepState() {
  switch (repState) {
    case ST_RISING:    return wire::R_CONCENTRIC;
    case ST_PEAK:      return wire::R_PEAK;
    case ST_RETURNING: return wire::R_ECCENTRIC;
    default:           return wire::R_READY;
  }
}

wire::Config currentConfig() {
  wire::Config c;
  c.rep_target   = (uint8_t)P.reps_per_set;
  c.set_count    = (uint8_t)P.sets;
  c.rest_seconds = (uint16_t)P.rest_s;
  c.target_deg   = P.target_deg;
  c.start_deg    = P.start_deg;
  c.finish_deg   = P.start_deg - P.hyst_deg;
  c.tempo_min    = P.tempo_min_s;
  c.tempo_max    = P.tempo_max_s;
  c.shoulder_deg = P.shoulder_deg;
  c.trunk_deg    = 0;                         // trunk lean not measured separately (part of FC4)
  c.swing_dps    = P.swing_dps;
  c.ded_shoulder = P.ded_shoulder;
  c.ded_trunk    = 0;
  c.ded_swing    = P.ded_swing;
  c.raw_stream   = rawStream ? 1 : 0;
  return c;
}

// ---- periodic output ----

void sendFeatures() {
  wire::Features f;
  f.t_us          = nowUs();
  f.envelope      = emgPct / 100.0f;
  f.mdf           = 0;
  f.elbow_deg     = angleDeg;
  f.upper_dev_deg = upperTiltDeg;
  f.rep_state     = teamRepState();
  f.rep_count     = (uint16_t)repsInSet;
  f.comp_flags    = (upperTiltDeg > P.shoulder_deg ? wire::COMP_SHOULDER : 0)
                  | (upperGyroDeg > P.swing_dps ? wire::COMP_SWING : 0);
  f.sig_flags     = 0;
  f.activation_on = emgOn ? 1 : 0;
  uint8_t b[wire::FEATURES_BYTES];
  size_t n = wire::features(b, featSeq++, f);
  blelink::notifyIfConnected(blelink::EVENTS, b, n);
}

void pushImuSample() {
  if (imuN == 0) imuT0 = nowUs();
  memcpy(imuUp[imuN], imuRawU, sizeof(imuRawU));
  memcpy(imuFo[imuN], imuRawF, sizeof(imuRawF));
  if (++imuN < wire::IMU_BATCH) return;
  uint8_t b[wire::FRAME_MAX];
  size_t n = wire::imu(b, imuSeq, imuT0, imuUp, imuFo, imuN);
  imuSeq += imuN;
  imuN = 0;
  if (rawStream) blelink::notifyIfConnected(blelink::RAW, b, n);
}

// ---- settings ----

int applyConfig(const uint8_t *tlv, size_t len) {
  wire::Config c = currentConfig();
  int n = wire::config_parse(tlv, len, c);
  if (n < 0) return -1;
  P.reps_per_set  = constrain(c.rep_target, 1, 50);
  P.sets          = constrain(c.set_count, 1, 10);
  P.rest_s        = constrain(c.rest_seconds, 5, 600);
  P.target_deg    = constrain(c.target_deg, 40.0f, 140.0f);
  P.start_deg     = constrain(c.start_deg, 5.0f, 40.0f);
  P.hyst_deg      = constrain(c.start_deg - c.finish_deg, 1.0f, 20.0f);
  P.tempo_min_s   = c.tempo_min;
  P.tempo_max_s   = c.tempo_max;
  P.shoulder_deg  = c.shoulder_deg;
  P.swing_dps     = c.swing_dps;
  P.ded_shoulder  = (int)c.ded_shoulder;
  P.ded_swing     = (int)c.ded_swing;
  rawStream       = c.raw_stream != 0;
  ble_send_config();
  Log.printf("# App: settings updated (%d) reps=%d sets=%d rest=%d target=%.0f\n",
             n, P.reps_per_set, P.sets, P.rest_s, P.target_deg);
  return n;
}

// C_HAPTIC_TEST payload: [pattern] or [pattern, motor] (motor 0 = as usual, 1 upper, 2 forearm, 3 both).
void hapticTest(uint8_t p, uint8_t motor = 0) {
  if (motor >= 1 && motor <= 3) {                // bench test of one motor (PCB): single patterns only
    HapticPattern hp = HP_NONE;
    switch (p) {
      case wire::TP_TICK: case wire::TP_SOFT_CLICK: hp = HP_TICK; break;
      case wire::TP_REP_CLEAN:   case wire::TP_REP_CLEAN_THEN_SET:   hp = HP_REP_OK; break;
      case wire::TP_REP_FLAGGED: case wire::TP_REP_FLAGGED_THEN_SET: hp = HP_REP_FLAGGED; break;
      case wire::TP_SET_COMPLETE: hp = HP_SET_COMPLETE; break;
      case wire::TP_REST:         hp = HP_REST; break;
      case wire::TP_FAULT:        hp = HP_FAULT; break;
      default: break;
    }
    if (hp != HP_NONE) haptic_play_on(hp, motor);
    // Parsed by the app (sleeve_messages.dart _hapticPlayed)
    Log.printf("# HAPTIC pattern=%u motor=%s motors=2 found=%u\n", (unsigned)p,
               motor == 1 ? "upper" : motor == 2 ? "forearm" : "both", (unsigned)haptic_found_mask());
    return;
  }
  switch (p) {
    case wire::TP_TICK:                 haptic_play(HP_TICK); break;
    case wire::TP_REP_CLEAN:            haptic_play(HP_REP_OK); break;
    case wire::TP_REP_FLAGGED:          haptic_play(HP_REP_FLAGGED); break;
    case wire::TP_SET_COMPLETE:         haptic_play(HP_SET_COMPLETE); break;
    case wire::TP_REST:                 haptic_play(HP_REST); break;
    case wire::TP_FAULT:                haptic_play(HP_FAULT); break;
    case wire::TP_SOFT_CLICK:           haptic_play(HP_TICK); break;
    case wire::TP_REP_CLEAN_THEN_SET:   haptic_play_then(HP_REP_OK, HP_SET_COMPLETE, 300); break;
    case wire::TP_REP_FLAGGED_THEN_SET: haptic_play_then(HP_REP_FLAGGED, HP_SET_COMPLETE, 300); break;
    default: break;
  }
}

// Commands that may run while calibration is waiting; the rest wait until it ends.
bool safeDuringCalibration(uint8_t op) {
  return op == wire::C_TEXT || op == wire::C_ABORT_CALIBRATION || op == wire::C_HAPTIC_TEST ||
         op == wire::C_GET_CONFIG || op == wire::C_SET_TIME || op == wire::C_ACK_SEQ ||
         op == wire::C_INTERNAL_CALIB_WRITE;
}

void runCommand(uint8_t op, const uint8_t *pl, size_t pn, bool inCal) {
  switch (op) {
    case wire::C_TEXT: {                         // RehabSense extension: a typed command
      char t[64];
      size_t k = pn < sizeof(t) - 1 ? pn : sizeof(t) - 1;
      memcpy(t, pl, k); t[k] = 0;
      console_inject(t);
      break;
    }
    case wire::C_START_SESSION:
      Log.println("# App: start");
      if (!calibrated)       calibrate(true);    // runs the 3 steps by itself, then starts
      else if (resting)      rep_skip_rest();
      else if (sessionDone)  console_inject("r");
      break;
    case wire::C_STOP_SESSION:
    case wire::C_POWER_OFF:
      Log.println("# App: stop");
      rep_stop();
      ble_set_complete(0xFFFF);
      break;
    case wire::C_START_CALIBRATION:
      if (pn && pl[0] == wire::CP_STRAIGHT) { Log.println("# App: re-zero"); console_inject("z"); }
      else                                  { Log.println("# App: calibrate"); calibrate(true); }
      break;
    case wire::C_REQUEST_RECALIBRATION:
      Log.println("# App: calibrate"); calibrate(true);
      break;
    case wire::C_ABORT_CALIBRATION:
      calibAbort = !inCal ? false : true;        // only meaningful mid-calibration
      break;
    case wire::C_SET_CONFIG:
      if (applyConfig(pl, pn) < 0) Log.println("# App: settings rejected (bad length)");
      break;
    case wire::C_GET_CONFIG: ble_send_config(); break;
    case wire::C_HAPTIC_TEST: if (pn) hapticTest(pl[0], pn >= 2 ? pl[1] : 0); break;
    case wire::C_SET_TIME:
      if (pn >= 8) {
        uint64_t e = 0;
        for (int i = 7; i >= 0; i--) e = (e << 8) | pl[i];
        hostOffsetUs = (int64_t)e - (int64_t)nowUs();
        hostEpochS   = (uint32_t)(e / 1000000ULL);
        ble_send_status();
      }
      break;
    case wire::C_START_TRANSFER: {
      uint8_t x[63] = {0};
      x[0] = 4;                                  // XferState.FAILED: no Wi-Fi transfer on this board
      blelink::setValue(blelink::XFER, x, sizeof(x));
      blelink::notifyIfConnected(blelink::XFER, x, sizeof(x));
      break;
    }
    default: break;                              // ACK_SEQ, BACKFILL, STOP_TRANSFER, calib writes: nothing to do
  }
}

}  // namespace

// ---- setup ----

void ble_begin() {
  blelink::begin(BLE_TX_DBM);
  ble_refresh_calib();
  ble_send_config();
  ble_send_status();
  blelink::startAdvertising();
  Serial.printf("# BLE: transmit power %d dBm (tx<dBm> to change, e.g. tx-6)\n", ble_tx_dbm());
  Log.println("# Bluetooth advertising as \"RehabSense\"");
}

bool ble_set_tx_dbm(int dbm) { return blelink::setTxDbm(dbm); }
int  ble_tx_dbm()            { return blelink::txDbm(); }
bool ble_connected()         { return blelink::connected(); }

void ble_tick() {
  if (!blelink::started()) return;         // not started yet
  uint32_t now = millis();
  uint8_t st = fwState();
  if (st != lastFwState) {                 // EVT_STATE_CHANGE on every transition
    lastFwState = st;
    ble_evt(wire::E_STATE_CHANGE, &st, 1);
    ble_send_status();
  }
  if (now - lastStatusMs >= 1000) { lastStatusMs = now; ble_send_status(); }
  if (!blelink::connected()) { imuN = 0; blelink::clearQueues(); return; }
  blelink::drainEvents();                  // events first: reps, sets and state changes matter most
  blelink::drainText();
  if (blelink::subscribed(blelink::EVENTS) && now - lastFeatMs >= 20) { lastFeatMs = now; sendFeatures(); }   // 50 Hz
  if (blelink::subscribed(blelink::RAW) && imuOk) pushImuSample(); else imuN = 0;
}

void ble_text_line(const char *s, size_t n) {
  if (!blelink::started() || !blelink::connected() || !blelink::subscribed(blelink::TEXT)) return;
  blelink::queueText(s, n);
}

void ble_send_status() {
  if (!blelink::started()) return;
  wire::Status s;
  s.fw_state       = fwState();
  s.fault          = imuOk ? wire::F_NONE : wire::F_IMU_UNRESPONSIVE;
  s.battery_pct    = 100;                  // USB / power-bank powered: no battery to measure
  s.battery_mv     = 5000;
  s.signal_quality = 100;
  s.seq_oldest     = 0;
  s.seq_newest     = 0;
  s.clip_count     = 0;
  s.flags          = 0;
  s.rep_count      = (uint16_t)reps;
  s.host_offset_us = hostOffsetUs;
  uint8_t b[wire::STATUS_BYTES];
  size_t n = wire::status(b, s);
  blelink::setValue(blelink::STATUS, b, n);
  blelink::notifyValue(blelink::STATUS);
}

// ---- events ----

void ble_evt(uint8_t id, const uint8_t *payload, uint8_t len) {
  if (!blelink::connected() || !blelink::subscribed(blelink::EVENTS)) return;
  uint8_t b[wire::HEADER_BYTES + 2 + 16];
  uint8_t n = (uint8_t)wire::event(b, nowUs(), id, payload, len);
  blelink::queueEvent(b, n);
}

void ble_rep(uint16_t idx, uint8_t score, uint8_t rom, float peakDeg, uint16_t comp, uint32_t durMs) {
  wire::RepComplete r = {idx, score, rom, 0, 0, 0, (int16_t)(peakDeg * 10), comp, durMs};
  uint8_t p[16];
  wire::rep_complete(p, r);
  ble_evt(wire::E_REP_COMPLETE, p, 16);
  if (comp & wire::COMP_SHOULDER) ble_evt(wire::E_COMP_SHOULDER);
  if (comp & wire::COMP_SWING)    ble_evt(wire::E_COMP_SWING);
  ble_send_status();
}

void ble_partial(uint16_t nextIndex, float peakDeg) {       // "<Hh": index, peak x10 (as rehab_sim.py)
  int16_t pk = (int16_t)(peakDeg * 10);
  uint8_t p[4] = {(uint8_t)nextIndex, (uint8_t)(nextIndex >> 8), (uint8_t)pk, (uint8_t)((uint16_t)pk >> 8)};
  ble_evt(wire::E_REP_ABANDONED, p, 4);
}

void ble_fatigue(int16_t signs, uint16_t reps) {             // "<hH": signs (1-3, 9 = partial streak), reps
  uint8_t p[4] = {(uint8_t)signs, (uint8_t)((uint16_t)signs >> 8), (uint8_t)reps, (uint8_t)(reps >> 8)};
  ble_evt(wire::E_FATIGUE_WARN, p, 4);
}

void ble_set_complete(uint16_t n) {
  if (n == 0xFFFF) { ble_evt(wire::E_SET_COMPLETE); return; }
  uint8_t p[2] = {(uint8_t)n, (uint8_t)(n >> 8)};
  ble_evt(wire::E_SET_COMPLETE, p, 2);
}

void ble_calib_phase(uint8_t phase, uint8_t pct) {
  uint8_t p[2] = {phase, pct};
  ble_evt(wire::E_CALIB_PHASE_DONE, p, 2);
}

void ble_fault(bool raised) {
  if (raised) { uint8_t f = wire::F_IMU_UNRESPONSIVE; ble_evt(wire::E_FAULT, &f, 1); }
  ble_send_status();                       // cleared: the STATE_CHANGE back says so
}

// ---- settings, calibration record ----

void ble_send_config() {
  if (!blelink::started()) return;
  uint8_t b[128];
  size_t n = wire::config_tlv(b, sizeof(b), currentConfig());
  blelink::setValue(blelink::CONFIG, b, n);
  blelink::notifyIfConnected(blelink::CONFIG, b, n);
}

void ble_refresh_calib() {
  if (!blelink::started()) return;
  wire::Calib c = {};
  c.version   = 2;
  c.timestamp = hostEpochS;
  c.rest_rms  = emgRestMv;
  c.rest_sd   = emgRestSd;
  c.mvc       = emgMaxMv;
  for (int k = 0; k < 3; k++) { c.gyro_bias[k] = biasU[k]; c.gyro_bias[3 + k] = biasF[k]; }
  c.q_upper0[0] = 1;                                   // the sleeve stores only the relative pose
  c.q_fore0[0] = qCal.w; c.q_fore0[1] = qCal.x; c.q_fore0[2] = qCal.y; c.q_fore0[3] = qCal.z;
  c.flexion_axis[2] = 1;
  c.angle_min = 0;
  c.angle_max = P.target_deg;
  uint8_t b[wire::CALIB_BYTES];
  size_t n = wire::calib(b, c);
  blelink::setValue(blelink::CALIB, b, n);
}

// ---- commands ----

void ble_poll(bool inCal) {
  blelink::Cmd c;
  // During calibration, leave anything that would start or stop a session in the queue
  while (blelink::peekCommand(c)) {
    uint8_t op = c.d[0];
    if (inCal && !safeDuringCalibration(op)) return;   // handled after calibration
    blelink::popCommand(c);
    runCommand(op, c.d + 1, c.len ? c.len - 1 : 0, inCal);
  }
}
