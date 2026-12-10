/// The set position: the app must never fall back to "Set 1 of 3" while the
/// sleeve is on a later set, whatever the patient taps or wherever they go.
///
/// The lines are the firmware's own printf output (rehabsense_v9 rep.cpp,
/// console.cpp, autopause.cpp), in the order the sleeve prints them.
library;

import 'package:flutter_test/flutter_test.dart';
import 'package:rehabsense/session/set_tracker.dart';

final _t0 = DateTime(2026, 12, 8, 10);
DateTime _at(int seconds) => _t0.add(Duration(seconds: seconds));

SetPosition _lines(SetPosition p, List<String> lines, [int at = 0]) {
  for (final l in lines) {
    p = applySleeveLine(p, l, _at(at));
  }
  return p;
}

/// One full set of [reps] as the sleeve reports it, ending in its rest.
SetPosition _finishSet(SetPosition p, int set, int reps, int at,
    {bool viaLine = true, bool viaEvent = true}) {
  for (var k = 1; k <= reps; k++) {
    p = applyCountedRep(p, _at(at));
    p = applySleeveLine(p, '#   Set $set: $k of $reps', _at(at));
  }
  if (viaEvent) {
    p = applySetComplete(p, stopped: false, now: _at(at));
  }
  if (viaLine) {
    p = applySleeveLine(
        p,
        'Set $set of ${p.sets} complete. Well done! Rest for 60 s: let your '
        'arm relax.',
        _at(at));
  }
  return p;
}

void main() {
  const start = SetPosition(sets: 3);

  test('the normal path: set, rest, next set, done', () {
    var p = _lines(start, ['Rep start! Set 1 of 3']);
    expect(p.set, 1);

    p = _finishSet(p, 1, 5, 30);
    expect(p.set, 1, reason: 'the sleeve numbers the next set after the rest');
    expect(p.resting, isTrue);
    expect(p.restSeconds, 60);
    expect(p.restEndsAt, _at(30).add(const Duration(milliseconds: 61500)));

    p = _lines(p, ['Ready! 10', '9', 'Rep start! Set 2 of 3'], 92);
    expect(p.set, 2);
    expect(p.resting, isFalse);
    expect(p.repsInSet, 0);

    p = _finishSet(p, 2, 5, 130);
    p = _lines(p, ['Rep start! Set 3 of 3'], 200);
    expect(p.set, 3);

    for (var k = 1; k <= 5; k++) {
      p = applyCountedRep(p, _at(230));
    }
    p = applySetComplete(p, stopped: false, now: _at(230));
    expect(p.done, isTrue);
    p = _lines(p, ['# SESSION COMPLETE: 15 reps in 3 sets. Excellent work.']);
    expect(p.done, isTrue);
    expect(p.set, 3);
  });

  test('a missed "Rep start!" is recovered from the next counted rep', () {
    var p = _finishSet(_lines(start, ['Rep start! Set 1 of 3']), 1, 5, 30);
    expect(p.resting, isTrue);
    // The phone was on another tab or asleep; the rest ended unseen.
    p = applyCountedRep(p, _at(100));
    expect(p.set, 2);
    expect(p.resting, isFalse);
    expect(p.repsInSet, 1);
    // The late line changes nothing.
    p = _lines(p, ['Rep start! Set 2 of 3'], 101);
    expect(p.set, 2);
  });

  test("the set's own last rep, racing its set-complete, stays in that set",
      () {
    var p = _lines(start, ['Rep start! Set 1 of 3']);
    for (var k = 1; k <= 4; k++) {
      p = applyCountedRep(p, _at(20));
    }
    // The set-complete line beats the fifth rep's event over the air.
    p = _lines(p, ['Set 1 of 3 complete. Well done! Rest for 60 s: relax.'], 30);
    p = applyCountedRep(p, _at(30).add(const Duration(milliseconds: 300)));
    expect(p.set, 1);
    expect(p.resting, isTrue);
  });

  test('either the event or the line alone starts the rest', () {
    final base = _lines(start, ['Rep start! Set 1 of 3']);
    expect(_finishSet(base, 1, 5, 30, viaLine: false).resting, isTrue);
    expect(_finishSet(base, 1, 5, 30, viaEvent: false).resting, isTrue);
    // And both together are one rest, not two.
    final both = _finishSet(base, 1, 5, 30);
    expect(both.set, 1);
    expect(both.restStartedAt, _at(30));
  });

  test('never backwards: stale and repeated lines are ignored', () {
    var p = _lines(start, ['Rep start! Set 1 of 3']);
    p = _finishSet(p, 1, 5, 30);
    p = _lines(p, ['Rep start! Set 2 of 3'], 92);
    p = _lines(p, [
      'Rep start! Set 1 of 3',
      '#   Set 1: 5 of 5',
      'Set 1 of 3 complete. Well done! Rest for 60 s: relax.',
      '[AP2] Welcome back! (paused 40 s) Carry on with set 1: 2 of 5 done.',
    ], 95);
    expect(p.set, 2);
    expect(p.resting, isFalse);
  });

  test('skipping the rating or the rest does not touch the set', () {
    // The rating is app-side only; skipping the rest is the sleeve ending it
    // early, which it confirms with the usual lines.
    var p = _finishSet(_lines(start, ['Rep start! Set 1 of 3']), 1, 5, 30);
    p = _lines(p, ['# Rest ended early from the app.'], 35);
    expect(p.set, 1);
    expect(p.resting, isTrue, reason: 'still resting until Rep start!');
    p = _lines(p, ['Rep start! Set 2 of 3'], 35);
    expect(p.set, 2);
    expect(p.resting, isFalse);
  });

  test("the sleeve's # LIVE snapshot is authoritative", () {
    var p = _lines(start, [
      '# LIVE calibrated=1 set=2/3 reps=7 partials=0 resting=1 done=0 '
          'paused=0 pace=0',
    ]);
    expect(p.set, 2);
    expect(p.resting, isTrue);
    expect(p.confirmed, isTrue);
    p = _lines(p, [
      '# LIVE calibrated=1 set=3/3 reps=10 partials=0 resting=0 done=0 '
          'paused=0 pace=0',
    ]);
    expect(p.set, 3);
    expect(p.resting, isFalse);
    p = _lines(p, [
      '# LIVE calibrated=1 set=3/3 reps=15 partials=0 resting=0 done=1 '
          'paused=0 pace=0',
    ]);
    expect(p.done, isTrue);
  });

  test('done is sticky until a new session', () {
    var p = applySetComplete(_lines(start, ['Rep start! Set 2 of 3']),
        stopped: true, now: _at(10));
    expect(p.done, isTrue);
    p = applyCountedRep(p, _at(20));
    p = _lines(p, [
      'Rep start! Set 3 of 3',
      'Set 2 of 3 complete. Well done! Rest for 60 s: relax.',
    ], 30);
    expect(p.done, isTrue);
    expect(p.set, 2);

    p = _lines(p, ['# New session: set 1 of 4'], 40);
    expect(p.done, isFalse);
    expect(p.set, 1);
    expect(p.sets, 4);
    expect(newSessionPosition(p.copyWith(set: 3, done: true)).set, 1);
  });

  test('the rest countdown alone is enough to see the rest', () {
    // Both the set-complete event and its line were missed: the phone was on
    // the survey, or the notification was dropped.
    var p = _lines(start, ['Rep start! Set 1 of 3']);
    p = _lines(p, ['47'], 40);
    expect(p.resting, isTrue);
    expect(p.set, 1);
    expect(p.restEndsAt, isNotNull);
    p = _lines(p, ['Ready! 10', '9'], 77);
    expect(p.resting, isTrue);
    p = _lines(p, ['Rep start! Set 2 of 3'], 87);
    expect(p.set, 2);
    expect(p.resting, isFalse);
    // A countdown number after the session ended is ignored.
    final done = applySetComplete(p, stopped: true, now: _at(90));
    expect(_lines(done, ['12'], 91).resting, isFalse);
  });

  test('# PARAMS updates the set count only', () {
    final p = _lines(start.copyWith(set: 2), [
      '# PARAMS target=95 peak=0.80 start=15 hyst=5 tempo=3.0-8.0 muscle=10 '
          'sets=4x10 rest=60',
    ]);
    expect(p.sets, 4);
    expect(p.set, 2);
  });

  test('a fatigue stop on the last set, or [FT4], ends the session', () {
    final p = _lines(_lines(start, ['Rep start! Set 2 of 3']), [
      "# [FT4] Your muscles are tired. Let's stop for today: 12 reps, great "
          'work.',
    ]);
    expect(p.done, isTrue);
    // [FT3] ends the set early but goes to a (longer) rest, not the end.
    final ft3 = _lines(_lines(start, ['Rep start! Set 1 of 3']), [
      "#   [FT3] Signs of muscle fatigue. Let's end this set early and rest a "
          'bit longer.',
      'Set 1 of 3 complete. Well done! Rest for 90 s: let your arm relax.',
    ]);
    expect(ft3.done, isFalse);
    expect(ft3.resting, isTrue);
    expect(ft3.restSeconds, 90);
  });

  test('lines that say nothing about sets return the same value', () {
    final p = _lines(start, ['Rep start! Set 1 of 3']);
    for (final l in [
      '# REP 3  peak=98.0 deg  duration=6.0 s  rom=100  tempo=100 (ok)  '
          'score=96  biceps=84%',
      '#   [FT1] vs your first reps: range 100%, effort 100%, time 100%',
      '>> Step 1 of 3: rest your arm in 5... 4... 3...',
      '',
    ]) {
      expect(identical(applySleeveLine(p, l, _at(5)), p), isTrue, reason: l);
    }
  });
}
