/// Pasting a Serial Monitor log into Progress: the viewer's first feature.
///
/// The lines below are the firmware's own printf formats (rep.cpp,
/// console.cpp, progress.cpp, ml.cpp in rehabsense_v9), plus a v2-era REP
/// line, because old captures from the bench are exactly what gets pasted.
library;

import 'package:flutter_test/flutter_test.dart';
import 'package:rehabsense/protocol/enums.dart';
import 'package:rehabsense/session/log_import.dart';
import 'package:rehabsense/session/rep_log.dart';
import 'package:rehabsense/session/session_record.dart';

String _plot(int t, double angle, {int state = 0, int on = 0}) =>
    't:$t angle:${angle.toStringAsFixed(1)} target:76 emg:${(angle / 2).toStringAsFixed(0)} '
    'vel:0 state:$state reps:0 a3:0.0 on:$on ug:0 tilt:0 pace:off '
    'emv:0 tmv:0 rest:0 max:0 onmv:0';

/// One curl in detailed plotter lines: lift 2 s, hold 1 s, lower 3 s.
List<String> _curl(int t0) => [
      for (var i = 0; i < 40; i++) _plot(t0 + i * 50, 10 + i * 2.2, state: 1, on: 1),
      for (var i = 0; i < 20; i++) _plot(t0 + 2000 + i * 50, 98, state: 2, on: 1),
      for (var i = 0; i < 60; i++) _plot(t0 + 3000 + i * 50, 98 - i * 1.5, state: 3),
      _plot(t0 + 6000, 8),
    ];

final _v9Log = [
  'RehabSense v9 ready',
  '# PARAMS target=95 peak=0.80 start=15 hyst=5 tempo=3.0-8.0 muscle=10 '
      'sets=3x10 rest=60',
  'Rep start! Set 1 of 3',
  ..._curl(10000),
  '# REP 1  peak=98.0 deg  duration=6.0 s  rom=100  tempo=100 (ok)  score=96  biceps=84%',
  '#   Set 1: 1 of 10',
  '#   [FT1] vs your first reps: range 100%, effort 100%, time 100%',
  '# ML rep 1: clean 94%  rules=clean  agree  410 us',
  ..._curl(17000),
  '# REP 2  peak=97.5 deg  duration=6.0 s  rom=100  tempo=60 (too fast)  '
      'score=70  FLAGGED  flags=SWING+SHOULDER  biceps=80%',
  '#   [FC3] Swinging: lift slowly, using your biceps rather than momentum (-15).',
  '#   Set 1: 2 of 10',
  ..._curl(24000),
  '# Partial rep (peak 60 deg, needed 76)',
  ..._curl(31000),
  '# NOT COUNTED [FC2]: peak 90 deg, but the biceps was working for only 12% '
      'of the lift (needs 30%).',
  '# FAULT: IMU read failed',
  '[AT2] 1 of 2 reps reached the full target of 95 deg (50%).',
  "[AT2] Next session's target stays at 95 deg.",
].join('\r\n');

void main() {
  test('a v9 detailed log becomes a full session', () {
    final res = importSerialLog(_v9Log,
        patientId: 'p1', note: 'Bench', startedAt: DateTime(2026, 12, 3, 14));
    expect(res.ok, isTrue, reason: res.error);
    final r = res.record!;

    expect(r.source, SessionSource.replay);
    expect(r.patientId, 'p1');
    expect(r.note, 'Bench');
    expect(r.traceT0Us, 0);

    // Thresholds from # PARAMS, not guessed.
    expect(r.config.targetAngleDeg, 95);
    expect(r.config.peakAngleDeg, closeTo(76, 0.01));
    expect(r.config.startAngleDeg, 15);
    expect(r.config.finishAngleDeg, 10);
    expect(r.config.repTarget, 10);
    expect(r.config.setCount, 3);

    // Trace timed from the device's t: field, starting at zero.
    expect(r.trace.first.tMs, 0);
    expect(r.trace.last.tMs, greaterThan(26000));
    expect(r.trace.any((s) => s.activationOn), isTrue);

    expect(r.countedCount, 2);
    expect(r.partialCount, greaterThanOrEqualTo(1));
    final passive =
        r.reps.where((x) => x.outcome == RepOutcome.passive).toList();
    expect(passive, hasLength(1));
    expect(passive.single.bicepsPercent, 12);

    final first = r.counted.first;
    expect(first.score, 96);
    expect(first.romPercent, 100);
    expect(first.tempoText, 'ok');
    expect(first.bicepsPercent, 84);
    expect(first.setNumber, 1);
    expect(first.fatigue?.rangePercent, 100);
    expect(first.ml?.label, 'clean');
    expect(first.ml?.agree, isTrue);
    // Lift / hold / lower from the state field: about 2 / 1 / 3 s.
    expect(first.phases, isNotNull);
    expect(first.phases!.liftS, closeTo(2, 0.2));
    expect(first.phases!.holdS, closeTo(1, 0.2));
    expect(first.phases!.lowerS, closeTo(3, 0.2));

    final second = r.counted.last;
    expect(second.flagged, isTrue);
    expect(second.compFlags & compSwing, isNot(0));
    expect(second.compFlags & compShoulder, isNot(0));
    expect(second.tempoText, 'too fast');

    // Rep times line up with the trace: rep 1 printed just after the first
    // curl ended, about 6 s into the recording.
    expect(first.atUs / 1e6, closeTo(6, 0.2));

    expect(r.faults, hasLength(1));
    expect(r.messages, contains("[AT2] Next session's target stays at 95 deg."));
    expect(res.summary, contains('2 reps'));
  });

  test('plain plotter lines without t: are taken as 20 Hz', () {
    final log = [
      for (var i = 0; i < 200; i++)
        'angle:${(i % 100).toDouble()} target:72 emg:${i % 50}',
      '# REP 1  peak=99.0 deg  duration=4.0 s  rom_score=100  tempo=too slow',
    ].join('\n');
    final res = importSerialLog(log, patientId: 'p1');
    expect(res.ok, isTrue);
    final r = res.record!;
    expect(r.trace.last.tMs, 200 * 50);
    // No PARAMS line: the plotter's target is the counting angle.
    expect(r.config.peakAngleDeg, 72);
    expect(r.countedCount, 1);
    // v2 wording, normalised to the current one.
    expect(r.counted.single.tempoText, 'slow');
    expect(r.counted.single.romPercent, 100);
    expect(r.counted.single.phases, isNull);
  });

  test('text that is not a sleeve log is refused, not imported empty', () {
    final res = importSerialLog('hello\nworld\n', patientId: 'p1');
    expect(res.ok, isFalse);
    expect(res.error, contains("doesn't look like"));
    expect(res.summary, res.error);
  });
}
