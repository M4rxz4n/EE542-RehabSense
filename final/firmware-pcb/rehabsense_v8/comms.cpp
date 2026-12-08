#include <Arduino.h>
#include <ctype.h>
#include <string.h>
#include "rs_log.h"
#include "comms.h"
#include "calib.h"
#include "emgtest.h"
#include "haptic.h"
#include "rep.h"
#include "imu.h"
#include "emg.h"
#include "sampler.h"
#include "params.h"
#include "autopause.h"
#include "pace.h"
#include "progress.h"
#include "ble.h"

static char     buf[24];
static uint8_t  len = 0;
static uint32_t lastCharMs = 0;
static bool     plotOn = true;
static bool     logDetail = false;   // l: add time, velocity, state, reps (for the session viewer)
static uint32_t lastPrintMs = 0;
static HapticPattern mystery = HP_NONE;   // for the blind pattern test

// Commands from Bluetooth (opcode 0x20) are queued here and read exactly as if typed.
static char     inj[128];
static uint8_t  injHead = 0, injTail = 0;

void comms_inject(const char *text) {
  for (const char *p = text; ; p++) {
    char ch = *p ? *p : '\n';                  // each command ends with Enter
    uint8_t nx = (injHead + 1) % sizeof(inj);
    if (nx == injTail) break;                   // full: drop the rest
    inj[injHead] = ch; injHead = nx;
    if (!*p) break;
  }
}

int comms_read_injected() {
  if (injTail == injHead) return -1;
  char ch = inj[injTail];
  injTail = (injTail + 1) % sizeof(inj);
  return (uint8_t)ch;
}

static int nextChar() {                         // Serial first, then Bluetooth
  if (Serial.available()) return Serial.read();
  return comms_read_injected();
}

void comms_help() {
  Log.println(
    "# Commands (type, then Enter):\n"
    "#   c   calibrate: 3 steps, type n (or press BOOT) to move to the next step,\n"
    "#       then g to start the reps\n"
    "#   r   new session (counts and sets to zero)\n"
    "#   b   guided pace on/off (UP tick, HOLD steady buzz, DOWN double tick)\n"
    "#   t?  show target and saved progress   t100  therapist: set and lock target to 100 deg\n"
    "#   tl  lock / unlock the target          tr    clear saved progress\n"
    "#   z   re-zero: hold the arm straight 2 s (no EMG steps)\n"
    "#   e   EMG signal-quality test (3 s relaxed, 3 s squeeze)\n"
    "#   tx?  Bluetooth transmit power      tx-6  set it in dBm (-24 to 20)\n"
    "#   ec1 / ec2  score EMG from Tri-Electrode1 (GPIO3) / Tri-Electrode2 (GPIO9), then c   ec?  show\n"
    "#   er10  raw 1 kHz EMG, both channels, 10 s (1-60) as R,... CSV   erb10  same with motor bursts\n"
    "#   ir10  IMUs + angle + EMG at 100 Hz, 10 s (1-120) as I,... CSV (any key stops)\n"
    "#   p   plotter output on/off ?   this help   i   status and settings\n"
    "#   (Bluetooth: the app or session viewer can send any of these commands)\n"
    "#   l   detailed logging on/off (adds t, vel, state, reps, a3, on = biceps working,\n"
    "#       ug = upper-arm turn rate, tilt = upper-arm tilt)\n"
    "#   h1  rep counted (1 click)          h2  rep flagged (3 pulses)\n"
    "#   h3  set complete (2 short + long)  h4  rest now (1 s ramp)\n"
    "#   h5  fault (2 long)                 h6  tick (40 ms)\n"
    "#   h7  set complete (long)            h8  countdown start (single)\n"
    "#   h9  ready, 10 s left (double)      h10 rep start (long)\n"
    "#   h11 pace: hold (steady buzz)       h12 pace: down (double tick)\n"
    "#   ha  play all, 1.5 s apart          h0  stop\n"
    "#   hm  which motors answered          add u / f / b to pick a motor: h1u upper, h1f forearm, h1b both\n"
    "#   hx  blind test: play a random pattern   h?  reveal which one it was");
}

void comms_begin() { randomSeed(esp_random()); }

static void playAll() {
  bool was = plotOn; plotOn = false;
  for (uint8_t p = HP_REP_OK; p < HP_COUNT; p++) {
    Log.printf("# h%d: %s (%lu ms)\n", p, haptic_name((HapticPattern)p),
                  (unsigned long)haptic_duration_ms((HapticPattern)p));
    haptic_play((HapticPattern)p);
    haptic_wait(haptic_duration_ms((HapticPattern)p) + 1500);
  }
  plotOn = was;
  sampler_reset();
}

// ir<s>: both IMUs raw + filter outputs + EMG at 100 Hz, for offline analysis. Serial only.
static void imuDump(uint32_t sec) {
  if (sec < 1) sec = 10;
  if (sec > 120) sec = 120;
  bool was = plotOn; plotOn = false;
  Serial.printf("# IMUSTART fs=100 sec=%lu calibrated=%d bench=%d cols=ms,uax,uay,uaz,ugx,ugy,ugz,fax,fay,faz,fgx,fgy,fgz,"
                "angle,a3,vel,tilt,emgpct,emgmv,othermv,on,imuok\n", (unsigned long)sec, calibrated ? 1 : 0, imuForeAbsent ? 1 : 0);
  while (Serial.available()) Serial.read();
  sampler_reset();
  uint32_t t0 = millis(), n = 0;
  while (millis() - t0 < sec * 1000) {
    if (Serial.available()) break;                 // any key stops early
    sampler_tick();
    const float *u = imuRawU, *f = imuRawF;
    Serial.printf("I,%lu,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f,%.1f,%.1f,%.0f,%.1f,%.1f,%.0f,%.0f,%d,%d\n",
                  (unsigned long)millis(), u[0], u[1], u[2], u[3], u[4], u[5], f[0], f[1], f[2], f[3], f[4], f[5],
                  angleDeg, angle3dDeg, velDeg, upperTiltDeg, emgPct, emgMv, emgTriMv, emgOn ? 1 : 0, imuOk ? 1 : 0);
    n++;
  }
  Serial.printf("# IMUEND n=%lu ms=%lu\n", (unsigned long)n, (unsigned long)(millis() - t0));
  plotOn = was; sampler_reset();
}

static void run(const char *cmd) {
  if (!strcmp(cmd, "c"))      { calibrate(); return; }
  if (!strcmp(cmd, "z"))      { calibAbort = false; bool was = plotOn; plotOn = false; if (calib_straight()) haptic_play(HP_REP_OK);
                                else Log.println("# Not saved: couldn't get a still, straight arm in 3 tries. Type z to try again.");
                                plotOn = was; sampler_reset(); return; }
  if (!strcmp(cmd, "b"))      { P.pace_on = !P.pace_on; pace_reset();
                                Log.printf("# [GP1] Guided pace %s\n", P.pace_on ? "on: tick = UP, steady buzz = HOLD, double tick = DOWN" : "off");
                                return; }
  if (!strcmp(cmd, "e"))      { bool was = plotOn; plotOn = false; emg_test(); plotOn = was; return; }
  if (!strcmp(cmd, "r"))      { rep_clear(); ap_reset(); Log.printf("# New session: set 1 of %d\n", P.sets); return; }
  if (!strcmp(cmd, "p"))      { plotOn = !plotOn; Log.printf("# Plotter output %s\n", plotOn ? "on" : "off"); return; }
  if (!strcmp(cmd, "l"))      { logDetail = !logDetail; Log.printf("# Detailed logging %s\n", logDetail ? "on" : "off"); return; }
  if (!strcmp(cmd, "?"))      { comms_help(); return; }
  if (!strcmp(cmd, "i"))      {   // status, for the session viewer when it connects mid-session
    Log.printf("# LIVE calibrated=%d set=%d/%d reps=%d partials=%d resting=%d done=%d paused=%d pace=%d\n",
               calibrated ? 1 : 0, setNo, P.sets, reps, partials, resting ? 1 : 0, sessionDone ? 1 : 0, ap_paused() ? 1 : 0,
               P.pace_on ? 1 : 0);
    Log.printf("# PARAMS target=%.0f peak=%.2f start=%.0f hyst=%.0f tempo=%.1f-%.1f muscle=%.0f sets=%dx%d rest=%d\n",
               P.target_deg, P.peak_fraction, P.start_deg, P.hyst_deg,
               P.tempo_min_s, P.tempo_max_s, P.muscle_on_pct, P.sets, P.reps_per_set, P.rest_s);
    return; }
  if (prog_command(cmd))      return;                       // [AT3] [AT4] t?, tl, tr, t<deg>
  if (cmd[0] == 'e' && cmd[1] == 'r') {            // er<s>, erb<s>
    bool buzz = cmd[2] == 'b';
    const char *num = cmd + (buzz ? 3 : 2);
    bool was = plotOn; plotOn = false;
    emg_raw_dump(*num ? (uint32_t)atoi(num) : 10, buzz);
    plotOn = was; return; }
  if (cmd[0] == 'i' && cmd[1] == 'r') { imuDump(cmd[2] ? (uint32_t)atoi(cmd + 2) : 10); return; }
  if (cmd[0] == 't' && cmd[1] == 'x') {             // tx? / tx<dBm>: Bluetooth transmit power
    if (cmd[2] == '?' || !cmd[2]) { Log.printf("# BLE transmit power: %d dBm\n", ble_tx_dbm()); return; }
    int d = atoi(cmd + 2);
    if (ble_set_tx_dbm(d)) Log.printf("# BLE transmit power now %d dBm (asked %d)\n", ble_tx_dbm(), d);
    else Log.println("# tx: use a value from -24 to 20 dBm, e.g. tx-6");
    return; }
  if (!strcmp(cmd, "ec?"))    { Log.printf("# EMG scoring channel: CH%d (Tri-Electrode%d, GPIO%d)\n",
                                           emgScoreCh + 1, emgScoreCh + 1, emg_ch_gpio(emgScoreCh)); return; }
  if (!strcmp(cmd, "ec1") || !strcmp(cmd, "ec2")) {
    if (!emg_set_channel(cmd[2] - '0')) { Log.println("# Only one EMG channel in this build (MyoWare)."); return; }
    Log.printf("# EMG scoring channel: CH%d (Tri-Electrode%d, GPIO%d). Recalibrate (c) before counting reps.\n",
               emgScoreCh + 1, emgScoreCh + 1, emg_ch_gpio(emgScoreCh));
    return; }
  if (!strcmp(cmd, "hm"))     {   // format parsed by the app (sleeve_messages.dart _hapticReport)
    uint8_t f = haptic_found_mask(), x = haptic_fault_mask();
    Log.printf("# HAPTIC motors=2 found=%u upper=%s forearm=%s\n", (unsigned)(f & ~x),
               (x & HM_UPPER) ? "SHORTED" : (f & HM_UPPER) ? "ok" : "MISSING",
               (x & HM_FORE) ? "SHORTED" : (f & HM_FORE) ? "ok" : "MISSING");
    return; }
  if (!strcmp(cmd, "h0"))     { haptic_stop(); Log.println("# Haptics stopped"); return; }
  if (!strcmp(cmd, "ha"))     { playAll(); return; }
  if (!strcmp(cmd, "hx"))     { mystery = (HapticPattern)random(HP_REP_OK, HP_COUNT);
                                haptic_play(mystery); Log.println("# Played a pattern. Guess, then type h?"); return; }
  if (!strcmp(cmd, "h?"))     { Log.printf("# It was h%d: %s\n", mystery, haptic_name(mystery)); return; }
  if (cmd[0] == 'h' && isdigit(cmd[1])) {
    int n = atoi(cmd + 1);
    const char *s = cmd + 1;
    while (isdigit(*s)) s++;                       // optional motor suffix: u, f or b
    uint8_t mask = *s == 'u' ? HM_UPPER : *s == 'f' ? HM_FORE : *s == 'b' ? HM_BOTH : 0;
    if (n >= 1 && n < HP_COUNT && (*s == 0 || (mask && s[1] == 0))) {
      HapticPattern p = (HapticPattern)n;
      if (mask) haptic_play_on(p, mask); else haptic_play(p);
      Log.printf("# h%d: %s (%lu ms)%s\n", n, haptic_name(p), (unsigned long)haptic_duration_ms(p),
                 mask == HM_UPPER ? " on the upper-arm motor only" : mask == HM_FORE ? " on the forearm motor only" : "");
      if ((mask & HM_FORE) && !(haptic_found_mask() & HM_FORE))
        Log.println("# (forearm driver #2 did not answer at boot: nothing will play there)");
      return;
    }
  }
  Log.printf("# Unknown command \"%s\". Type ? for help.\n", cmd);
}

void comms_poll() {
  for (int c; (c = nextChar()) >= 0; ) {
    char ch = (char)c;
    lastCharMs = millis();
    if (ch == '\n' || ch == '\r') {
      if (len) { buf[len] = 0; run(buf); len = 0; }
    } else if (len < sizeof(buf) - 1 && ch != ' ') {
      buf[len++] = ch;
    }
  }
  // Serial Monitor set to "No Line Ending": run after 100 ms of quiet
  if (len && millis() - lastCharMs > 100) { buf[len] = 0; run(buf); len = 0; }
}

void comms_print_live() {
  if (!plotOn || millis() - lastPrintMs < 50) return;   // 20 Hz, like the BLE live rate
  if (resting || sessionDone) return;                   // countdown / session over: no live data
  lastPrintMs = millis();
  if (logDetail)
    Serial.printf("t:%lu angle:%.1f target:%.0f emg:%.0f vel:%.0f state:%d reps:%d a3:%.1f on:%d ug:%.0f tilt:%.0f pace:%s"
                  " emv:%.0f tmv:%.0f rest:%.0f max:%.0f onmv:%.0f\n",
                  (unsigned long)millis(), angleDeg, P.peak_fraction * P.target_deg, emgPct, velDeg, (int)repState,
                  reps, angle3dDeg, emgOn ? 1 : 0, upperGyroDeg, upperTiltDeg, P.pace_on ? pace_phase_name() : "off",
                  emgMv, emgTriMv, emgRestMv, emgMaxMv, emgOnMv);
  else
    Serial.printf("angle:%.1f target:%.0f emg:%.0f\n", angleDeg, P.peak_fraction * P.target_deg, emgPct);
}
