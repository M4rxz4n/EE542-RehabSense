// sim.cpp - scripted sessions for the v8 / v9 equivalence test.
//
// Builds a 100 Hz timeline of sensor values (elbow angle, EMG, upper-arm tilt
// and turn rate) from a list of curls, rests and typed commands, then plays it
// through one firmware's real session code: rep counting, scoring, fatigue,
// auto-pause, guided pace, adaptive target, the command parser and, for v9,
// the ML shadow mode. Everything the firmware does in response is recorded by
// stubs.cpp. run.sh compiles this once against v8 and once against v9 and
// diffs the two transcripts.
//
// Usage: sim <scenario> [--ml-off]      (sim --list prints the scenarios)
#include <Arduino.h>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "harness.h"

#if defined(RS_V8)
  #include "rs_log.h"
  #include "params.h"
  #include "rep.h"
  #include "autopause.h"
  #include "pace.h"
  #include "progress.h"
  #include "comms.h"
  #include "calib.h"
  #include "imu.h"
  #include "emg.h"
  #include "haptic.h"
  #include "ble.h"
#else
  #include "core/rs_log.h"
  #include "config/params.h"
  #include "session/rep.h"
  #include "session/autopause.h"
  #include "feedback/pace.h"
  #include "session/progress.h"
  #include "link/console.h"
  #include "session/calib.h"
  #include "sensors/imu.h"
  #include "sensors/emg.h"
  #include "feedback/haptic.h"
  #include "link/ble.h"
  #include "ml/ml.h"
  #include "app/app.h"
#endif

// ---- the firmware's control step -------------------------------------------------------

#if defined(RS_V8)
// rehabsense_v8.ino loop(), from after ble_poll(false) to the end, verbatim
// except that the button state comes in as an argument and led() is dropped.
static bool paceActive = false;
static void step(bool btn) {
  if (btn && !ap_paused()) { haptic_play(HP_TICK); calibrate(); return; }

  if (!calibrated) {
    static uint32_t lastNote = 0;
    if (millis() - lastNote > 4000) {
      Log.println("# Waiting to calibrate. Put the sleeve on, sit comfortably, then type c (or press BOOT).");
      lastNote = millis();
    }
    return;
  }

  static bool faultShown = false;
  if (!imuOk != faultShown) { faultShown = !imuOk; ble_fault(faultShown); }
  if (!imuOk) {
    static uint32_t lastWarn = 0, lastCue = 0;
    if (millis() - lastWarn > 1000) { Log.println("# FAULT: IMU read failed"); lastWarn = millis(); }
    if (millis() - lastCue > 5000)  { haptic_play(HP_FAULT); lastCue = millis(); }
    return;
  }
  if (ap_update(btn)) { paceActive = false; return; }
  rep_update();

  static bool wasDone = false;
  if (sessionDone && !wasDone) prog_session_end(reps, repsAtTarget, partials, fatigueStopCount > 0);
  wasDone = sessionDone;

  bool active = !resting && !sessionDone;
  if (active && !paceActive) pace_reset();
  paceActive = active;
  if (active) pace_update();

  comms_print_live();
}
static void poll() { comms_poll(); }
#else
static void step(bool btn) { app_session_step(btn); }
static void poll() { console_poll(); }
#endif

// ---- timeline --------------------------------------------------------------------------

struct Sample {
  float angle = 12, emgPct = 3, tilt = 3, ugyro = 2;
  bool  emgOn = false, imuOk = true, button = false;
  std::string type;                 // a typed command for this tick
  std::string call;                 // a Bluetooth action for this tick (stop / skiprest)
};

struct Curl {
  float peak = 95, up = 2.0f, hold = 1.0f, down = 2.5f;
  float emgFrac = 0.9f, emgLevel = 45;   // share of the lift with the biceps on, and its level
  float tilt = 8;                        // upper-arm tilt at the top
  float swingDps = 0, swingMs = 0;       // upper-arm turn rate bump during the lift
  float end = -1;                        // where the lowering stops (-1 = the straight arm)
};

struct Builder {
  std::vector<Sample> s;
  uint32_t rng = 1;
  float base = 12;                       // the straight arm's reading
  int   repsPerSet = 10;                 // P.reps_per_set for this scenario

  float noise(float amp) { rng = rng * 1664525u + 1013904223u; return amp * (((rng >> 9) & 0xFFFF) / 32768.0f - 1.0f); }
  Sample idle(float angle) {
    Sample x;
    x.angle = angle + noise(0.05f);
    x.emgPct = 3 + noise(1.5f);
    x.tilt = 3 + noise(1);
    x.ugyro = 2 + noise(1.5f);
    return x;
  }
  void rest(float secs) { for (int i = 0; i < (int)(secs * 100); i++) s.push_back(idle(base)); }
  void hang(float secs, float angle) { for (int i = 0; i < (int)(secs * 100); i++) s.push_back(idle(angle)); }
  void curl(const Curl &c) {
    int nUp = (int)(c.up * 100), nHold = (int)(c.hold * 100), nDown = (int)(c.down * 100);
    int onFrom = (int)(nUp * (1 - c.emgFrac));
    int swingFrom = nUp / 4, swingTo = swingFrom + (int)(c.swingMs / 10);
    float endA = c.end >= 0 ? c.end : base;
    for (int i = 0; i < nUp + nHold + nDown; i++) {
      float a;
      if (i < nUp)              a = base + (c.peak - base) * (1 - cosf(PI * (i + 1) / nUp)) / 2;
      else if (i < nUp + nHold) a = c.peak;
      else                      a = c.peak - (c.peak - endA) * (1 - cosf(PI * (i - nUp - nHold + 1) / nDown)) / 2;
      Sample x = idle(a);
      float frac = (a - base) / fmaxf(c.peak - base, 1);
      x.tilt += c.tilt * frac;
      if (i >= swingFrom && i < swingTo) x.ugyro += c.swingDps;
      bool on = i >= onFrom && i < nUp + nHold;
      x.emgOn = on;
      x.emgPct = on ? c.emgLevel + noise(5) : 4 + noise(1.5f);
      s.push_back(x);
    }
  }
  void type(const char *cmd) { if (s.empty()) rest(0.01f); s.back().type += std::string(cmd) + "\n"; }
  void press() { s.push_back(idle(base)); s.back().button = true; }
  void call(const char *what) { s.push_back(idle(base)); s.back().call = what; }
  void imuFail(float secs) { for (int i = 0; i < (int)(secs * 100); i++) { s.push_back(idle(base)); s.back().imuOk = false; } }
};

// ---- the scenarios -----------------------------------------------------------------------

static Curl clean() { return Curl(); }
static Curl swing()    { Curl c; c.swingDps = 90; c.swingMs = 500; return c; }
static Curl shoulder() { Curl c; c.tilt = 45; return c; }
static Curl dropArm()  { Curl c; c.down = 0.25f; return c; }
static Curl passive()  { Curl c; c.emgFrac = 0.15f; return c; }
static Curl partial()  { Curl c; c.peak = 55; return c; }
static Curl momentum() { Curl c; c.up = 0.15f; c.peak = 80; return c; }
static Curl rushed()   { Curl c; c.up = 0.6f; c.hold = 0.2f; c.down = 0.6f; return c; }
static Curl slow()     { Curl c; c.up = 4.5f; c.hold = 2; c.down = 4; return c; }

static void sets(Builder &b, int n, std::function<Curl(int)> pick, float between = 1.5f) {
  for (int i = 0; i < n; i++) {
    b.curl(pick(i));
    b.rest(between);
    if ((i + 1) % 10 == 0) b.rest(66);   // the 60 s rest between sets, and a bit
  }
}

static void scenario(const std::string &name, Builder &b) {
  b.rest(2);
  if (name == "clean_session") {
    b.type("i");
    sets(b, 30, [](int) { return clean(); });
    b.rest(5);
    b.type("i");
    b.rest(1);
  } else if (name == "form_faults") {
    b.repsPerSet = 50;                                 // no set rest in the middle of the faults
    Curl kinds[] = {clean(), swing(), shoulder(), dropArm(), passive(), partial(), momentum(), rushed(),
                    slow(), clean(), swing(), shoulder()};
    for (const Curl &c : kinds) { b.curl(c); b.rest(2); }
    // Near the v8 thresholds, where an off-by-one would show: swing time (300 ms)
    // and rate (60 deg/s), shoulder tilt (35 deg), the target (63 deg), passive (40%)
    float swingMs[] = {200, 280, 300, 320, 400};
    for (float ms : swingMs) { Curl c = swing(); c.swingMs = ms; b.curl(c); b.rest(2); }
    float swingRate[] = {56, 58, 59, 61};
    for (float d : swingRate) { Curl c = swing(); c.swingDps = d; b.curl(c); b.rest(2); }
    float tilts[] = {30, 31.5f, 32.5f, 33.5f};
    for (float t : tilts) { Curl c; c.tilt = t; b.curl(c); b.rest(2); }
    float peaks[] = {44, 46, 62, 63.5f, 65, 89, 91};
    for (float pk : peaks) { Curl c; c.peak = pk; b.curl(c); b.rest(2); }
    float onFrac[] = {0.30f, 0.38f, 0.42f, 0.5f};
    for (float f : onFrac) { Curl c; c.emgFrac = f; b.curl(c); b.rest(2); }
    float lift[] = {0.25f, 0.32f, 0.4f};
    for (float u : lift) { Curl c; c.up = u; c.peak = 75; b.curl(c); b.rest(2); }
    // [FC6] timeout: rise to the top very slowly and stay there
    Curl t; t.up = 6; t.hold = 11; t.down = 2; b.curl(t); b.rest(2);
    // stall low down, then a real curl
    b.hang(3.5f, 32); b.rest(1); b.curl(clean()); b.rest(2);
    // stuck return: comes down but never below the finish angle for 9 s
    Curl stuck; stuck.end = 24; b.curl(stuck); b.hang(9, 24); b.rest(2);
  } else if (name == "fatigue") {
    sets(b, 30, [](int i) {
      Curl c;
      if (i >= 3) { c.peak = 95 - 3.0f * (i - 3); c.up = 2 + 0.25f * (i - 3); c.emgLevel = 45 + 6.0f * (i - 3); }
      if (c.peak < 50) c.peak = 50;
      return c;
    });
  } else if (name == "partial_streak") {
    for (int i = 0; i < 3; i++) { b.curl(clean()); b.rest(1.5f); }
    for (int k = 0; k < 2; k++) {
      for (int i = 0; i < 3; i++) { b.curl(partial()); b.rest(1.5f); }
      b.rest(95);
      for (int i = 0; i < 2; i++) { b.curl(clean()); b.rest(1.5f); }
    }
  } else if (name == "autopause") {
    b.curl(clean()); b.rest(2); b.curl(clean());
    b.rest(130);                                       // [AP1], then a reminder a minute later
    b.curl(clean()); b.rest(2);                        // [AP2] by lifting
    b.rest(65); b.press(); b.rest(1);                  // [AP1], [AP2] by the button
    b.curl(clean()); b.rest(2);
    b.press(); b.rest(1);                              // button while running = calibrate
    b.imuFail(2.5f); b.rest(1); b.curl(clean()); b.rest(2);
  } else if (name == "bluetooth_actions") {
    for (int i = 0; i < 10; i++) { b.curl(clean()); b.rest(1.5f); }   // into the rest between sets
    b.rest(5); b.call("skiprest"); b.rest(3);
    b.curl(clean()); b.rest(2); b.curl(swing()); b.rest(2);
    b.call("stop"); b.rest(2); b.curl(clean()); b.rest(12);
    b.type("r"); b.rest(1); b.curl(clean()); b.rest(2);
  } else if (name == "commands") {
    const char *cmds[] = {"?", "i", "b", "b", "t?", "t100", "tl", "tl", "t?", "tr", "t5", "t200", "t", "p", "p",
                          "hm", "h1", "h3", "h1u", "h2f", "h4b", "h12", "h13", "h99", "h1x", "h0", "hx", "h?",
                          "ec?", "ec1", "ec2", "ec3", "tx?", "tx", "tx-6", "tx99", "er5", "erb3", "er",
                          "z", "e", "c", "zz", "xyz", "help", "ha", "ir1", "i"};
    for (const char *c : cmds) { b.type(c); b.rest(0.3f); }
    b.type("l"); b.curl(clean()); b.rest(1); b.type("l");
    b.type("b"); sets(b, 4, [](int) { return clean(); }); b.type("b");
    b.type("r"); b.rest(1); b.type("t80"); b.curl(clean()); b.rest(2); b.type("i");
  } else if (name.rfind("random_", 0) == 0) {
    b.rng = 7919u * (uint32_t)atoi(name.c_str() + 7) + 17;
    std::function<Curl()> kinds[] = {clean, clean, clean, swing, shoulder, dropArm, passive, partial, momentum,
                                     rushed, slow};
    for (int i = 0; i < 60; i++) {
      Curl c = kinds[(uint32_t)(b.noise(1) * 1000 + 1000) % 11]();
      c.peak += b.noise(12);
      c.up *= 1 + b.noise(0.4f);
      c.emgLevel += b.noise(15);
      b.curl(c);
      float r = b.noise(1);
      b.rest(1 + 2 * (r + 1));
      if (r > 0.93f) b.rest(70);
      if (r < -0.97f) b.type("r");
      if (r > 0.85f && r < 0.87f) b.type("b");
      if (r > 0.80f && r < 0.81f) b.call("stop");
      if (r > 0.70f && r < 0.71f) { b.type("r"); }
    }
  } else {
    fprintf(stderr, "unknown scenario %s\n", name.c_str());
    exit(2);
  }
  b.rest(3);
}

static const char *SCENARIOS[] = {"clean_session", "form_faults", "fatigue", "partial_streak", "autopause",
                                  "bluetooth_actions", "commands"};

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: sim <scenario> [--ml-off] | --list\n"); return 2; }
  std::string name = argv[1];
  if (name == "--list") {
    for (const char *s : SCENARIOS) printf("%s\n", s);
    for (int i = 1; i <= 20; i++) printf("random_%d\n", i);
    return 0;
  }
  bool mlOff = argc > 2 && !strcmp(argv[2], "--ml-off");

  Builder b;
  scenario(name, b);

  // Start of a session, as calibration leaves it (calib.cpp: rep_clear, ap_reset, pace_reset).
  g_simUs = 1000000;
#if !defined(RS_V8)
  ml_begin();
  if (mlOff) ml_set_enabled(false);
#else
  (void)mlOff;
#endif
  prog_begin();
  P.reps_per_set = b.repsPerSet;
  rep_clear();
  ap_reset();
  pace_reset();
  tr_event("=== %s, %zu ticks", name.c_str(), b.s.size());

  float prevAngle = b.s.front().angle;
  const float rc = 1.0f / (2.0f * PI * VEL_CUTOFF_HZ);
  for (size_t i = 0; i < b.s.size(); i++) {
    const Sample &x = b.s[i];
    // What imu_update() and emg_update() would have produced this tick
    angleDeg = x.angle;
    float rawVel = (angleDeg - prevAngle) / DT;
    prevAngle = angleDeg;
    velDeg += (DT / (rc + DT)) * (rawVel - velDeg);
    upperTiltDeg = x.tilt;
    upperGyroDeg = x.ugyro;
    gyroMagDeg = fmaxf(fabsf(velDeg), x.ugyro);
    emgPct = x.emgPct;
    emgOn = x.emgOn;
    emgMv = emgRestMv + emgPct * 20;
    imuOk = x.imuOk;
#if !defined(RS_V8)
    trunkDeg = 0.3f * x.tilt;
#endif
    if (!x.type.empty()) {
      for (size_t k = 0, j; k < x.type.size(); k = j + 1) {
        j = x.type.find('\n', k);
        sim_type(x.type.substr(k, j - k).c_str());
      }
    }
    if (x.call == "stop") rep_stop();
    if (x.call == "skiprest") rep_skip_rest();
    poll();
    g_button = x.button;
    step(x.button);
    g_button = false;
    g_simUs += 10000;
  }
  tr_flush_serial();
  fwrite(tr_text().data(), 1, tr_text().size(), stdout);
  return 0;
}
