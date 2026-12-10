// The per-rep window and the 17 features the phone-app ML model reads.
//
// This is a line-by-line port of final/ml/rsml/mobile.py. Keep the two in
// step: `python -m rsml.mobile export` regenerates test/ml_parity_test.dart
// with real reps, and that test fails if the port drifts.
//
// Units: time in seconds, angle in degrees, envelope as a fraction of MVC
// (0..1+, same as FeatureFrame.envelope).

import 'dart:math' as math;

const double kMlFs = 50.0;
const double kMlStartAngle = 15.0;
const double kMlPreRollS = 0.6;
const double kMlPostRollS = 0.5;
const double kMlActThr = 0.08;
const int kMlMaHalf = 4; // centred 9-point moving average

class MlWindow {
  const MlWindow(this.angle, this.envelope);
  final List<double> angle;
  final List<double> envelope;
}

/// np.interp for one point (xs ascending).
double mlInterp(double x, List<double> xs, List<double> ys) {
  final n = xs.length;
  if (x <= xs[0]) return ys[0];
  if (x >= xs[n - 1]) return ys[n - 1];
  var lo = 0, hi = n - 1;
  while (hi - lo > 1) {
    final mid = (lo + hi) ~/ 2;
    if (xs[mid] <= x) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  if (xs[hi] == xs[lo]) return ys[hi];
  final f = (x - xs[lo]) / (xs[hi] - xs[lo]);
  return ys[lo] + f * (ys[hi] - ys[lo]);
}

/// Frames since the previous rep ended (t > lastEnd), up to tEnd, resampled
/// to 50 Hz. Start = last frame below 15 deg before the peak, minus 0.6 s.
MlWindow? buildWindow(List<double> ts, List<double> angles,
    List<double> envs, double tEnd, double lastEnd) {
  final t = <double>[], a = <double>[], e = <double>[];
  for (var i = 0; i < ts.length; i++) {
    if (lastEnd < ts[i] && ts[i] <= tEnd) {
      t.add(ts[i]);
      a.add(angles[i]);
      e.add(envs[i]);
    }
  }
  if (t.length < 10) return null;
  var iPk = 0;
  for (var i = 1; i < a.length; i++) {
    if (a[i] > a[iPk]) iPk = i;
  }
  var startI = 0;
  for (var i = iPk; i >= 0; i--) {
    if (a[i] < kMlStartAngle) {
      startI = i;
      break;
    }
  }
  final tStart = math.max(t[startI] - kMlPreRollS, t[0]);
  final n = ((tEnd - tStart) * kMlFs + 1e-9).floor();
  if (n < 25) return null;
  final ang = List<double>.filled(n, 0), env = List<double>.filled(n, 0);
  for (var k = 0; k < n; k++) {
    final x = tStart + k / kMlFs;
    ang[k] = mlInterp(x, t, a);
    env[k] = mlInterp(x, t, e);
  }
  return MlWindow(ang, env);
}

List<double> _gradient(List<double> x) {
  final n = x.length;
  if (n < 2) return List<double>.filled(n, 0);
  final g = List<double>.filled(n, 0);
  g[0] = x[1] - x[0];
  g[n - 1] = x[n - 1] - x[n - 2];
  for (var i = 1; i < n - 1; i++) {
    g[i] = (x[i + 1] - x[i - 1]) / 2.0;
  }
  return g;
}

List<double> _movingAverage(List<double> x) {
  final n = x.length;
  final out = List<double>.filled(n, 0);
  for (var i = 0; i < n; i++) {
    final lo = math.max(0, i - kMlMaHalf);
    final hi = math.min(n, i + kMlMaHalf + 1);
    var s = 0.0;
    for (var j = lo; j < hi; j++) {
      s += x[j];
    }
    out[i] = s / (hi - lo);
  }
  return out;
}

int _countPeaks(List<double> x, double thr) {
  var c = 0;
  for (var i = 1; i < x.length - 1; i++) {
    if (x[i] > x[i - 1] && x[i] >= x[i + 1] && x[i] > thr) c++;
  }
  return c;
}

double _total(Iterable<double> x) {
  var s = 0.0;
  for (final v in x) {
    s += v;
  }
  return s;
}

double _median(List<double> x) {
  final s = [...x]..sort();
  final n = s.length;
  return n.isOdd ? s[n ~/ 2] : (s[n ~/ 2 - 1] + s[n ~/ 2]) / 2.0;
}

double _pearson(List<double> x, List<double> y) {
  final n = x.length;
  if (n <= 3) return 0.0;
  final mx = _total(x) / n, my = _total(y) / n;
  final sxx = _total(x.map((v) => (v - mx) * (v - mx)));
  final syy = _total(y.map((v) => (v - my) * (v - my)));
  if (sxx <= 0 || syy <= 0) return 0.0;
  var sxy = 0.0;
  for (var i = 0; i < n; i++) {
    sxy += (x[i] - mx) * (y[i] - my);
  }
  return sxy / math.sqrt(sxx * syy);
}

/// The 17 features, in kMlFeatures order.
List<double> repFeatures(List<double> ang, List<double> env, double target) {
  final n = ang.length;
  const fs = kMlFs;
  final vel = _movingAverage([for (final g in _gradient(ang)) g * fs]);
  var iPk = 0;
  for (var i = 1; i < n; i++) {
    if (ang[i] > ang[iPk]) iPk = i;
  }
  final peak = ang[iPk];
  final pre = math.max(3, (0.3 * fs).toInt());
  final rest = _median(ang.sublist(0, math.min(pre, n)));

  var vmax = 0.0;
  for (final v in vel) {
    if (v.abs() > vmax) vmax = v.abs();
  }
  final vthr = 0.10 * math.max(vmax, 1e-6);
  var iOn = -1, iOff = -1;
  for (var i = 0; i < n; i++) {
    if (vel[i].abs() > vthr) {
      if (iOn < 0) iOn = i;
      iOff = i;
    }
  }
  if (iOn < 0) {
    iOn = 0;
    iOff = n - 1;
  }
  iPk = math.min(math.max(iPk, iOn), iOff);

  final tempo = (iOff - iOn) / fs;
  final conc = (iPk - iOn) / fs;
  final ecc = (iOff - iPk) / fs;
  final up = [for (var i = iOn; i <= iPk; i++) math.max(vel[i], 0.0)];
  final down = [for (var i = iPk; i <= iOff; i++) math.max(-vel[i], 0.0)];
  final nPushes = (math.max(1, _countPeaks(up, vthr)) +
          math.max(1, _countPeaks(down, vthr)))
      .toDouble();

  final acc = [for (final g in _gradient(vel)) g * fs];
  final jerk = [for (final g in _gradient(acc)) g * fs];
  final d = math.max(tempo, 0.2);
  final a = math.max(peak - rest, 1.0);
  var jsum = 0.0;
  for (var i = iOn; i <= iOff; i++) {
    jsum += jerk[i] * jerk[i];
  }
  final logJerk = math.log(jsum / fs * (d * d * d * d * d) / (a * a) + 1e-9);

  final moveEnv = env.sublist(iOn, iOff + 1);
  var envPeak = env[0];
  for (final v in env) {
    if (v > envPeak) envPeak = v;
  }
  var iAct = n - 1;
  for (var i = 0; i < n; i++) {
    if (env[i] > kMlActThr) {
      iAct = i;
      break;
    }
  }
  final tot = _total(moveEnv) + 1e-9;
  final concEnv = env.sublist(iOn, iPk + 1);
  var act = 0;
  for (final v in moveEnv) {
    if (v > kMlActThr) act++;
  }

  return [
    peak, // peak_angle
    peak / target, // rom_ratio
    rest, // rest_angle
    tempo, // tempo_s
    conc, // conc_s
    ecc, // ecc_s
    conc / math.max(ecc, 1 / fs), // conc_ecc_ratio
    nPushes, // n_pushes
    vmax, // peak_vel
    logJerk, // log_jerk
    envPeak, // env_peak
    _total(moveEnv) / moveEnv.length, // env_mean_move
    _total(moveEnv) / fs / a * 100.0, // effort_per_deg
    (iOn - iAct) / fs, // env_lead_s
    _total(concEnv) / tot, // env_conc_frac
    _pearson(up, concEnv), // env_vel_corr
    act / moveEnv.length, // act_frac
  ];
}
