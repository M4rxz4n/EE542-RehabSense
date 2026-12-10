/// The Therapist tab's logic: the prescription, the suggested next one, the
/// patient-message suggestion, the history CSV and the session report.
///
/// The suggestion is the one a therapist may accept with one tap and send to
/// the sleeve, so each of its rules gets a test: a rule that silently stops
/// firing would keep recommending the same prescription forever, and one that
/// fires wrongly would push a patient in pain to do more.
library;

import 'package:flutter_test/flutter_test.dart';
import 'package:rehabsense/protocol/enums.dart';
import 'package:rehabsense/session/rep_log.dart';
import 'package:rehabsense/session/session_record.dart';
import 'package:rehabsense/session/session_report.dart';
import 'package:rehabsense/session/session_store.dart';
import 'package:rehabsense/session/therapist_tools.dart';

const _config = SessionConfigSnapshot(
  targetAngleDeg: 100,
  peakAngleDeg: 80,
  startAngleDeg: 15,
  finishAngleDeg: 10,
  tempoMinS: 3,
  tempoMaxS: 8,
  repTarget: 5,
  setCount: 2,
  restSeconds: 60,
  muscleOnPercent: 10,
);

const _now = Prescription(
  repTarget: 5,
  setCount: 2,
  restSeconds: 60,
  targetDeg: 100,
  tempoMinS: 3,
  tempoMaxS: 8,
);

RepRow _rep(int i,
        {double peak = 102,
        double duration = 5,
        int score = 92,
        int flags = 0,
        int set = 1,
        RepOutcome outcome = RepOutcome.onTarget}) =>
    RepRow(
      atUs: 1000000 + i * 6000000,
      outcome: flags != 0 ? RepOutcome.flagged : outcome,
      index: i,
      score: score,
      peakAngleDeg: peak,
      durationS: duration,
      compFlags: flags,
      tempoText: 'ok',
      setNumber: set,
    );

SessionRecord _record({
  List<RepRow>? reps,
  List<SetRating>? ratings,
  List<String>? messages,
  int fatigueStops = 0,
  String therapistNotes = '',
}) =>
    SessionRecord(
      id: 's1',
      patientId: 'p1',
      startedAt: DateTime(2026, 12, 8, 10, 30),
      config: _config,
      reps: reps,
      ratings: ratings,
      messages: messages,
      fatigueStops: fatigueStops,
      therapistNotes: therapistNotes,
      traceT0Us: 0,
      trace: [
        for (var i = 0; i < 100; i++)
          TraceSample(
            tMs: i * 50,
            angleDeg: (i % 40) * 2.5,
            envelopePercent: (i % 40) * 1.5,
            activationOn: i % 40 > 10,
          ),
      ],
    );

/// Ten good reps over the prescribed two sets of five.
List<RepRow> _allDone() => [
      for (var i = 1; i <= 10; i++) _rep(i, set: i <= 5 ? 1 : 2),
    ];

void main() {
  group('Prescription', () {
    test('clamped() pulls every field into what the firmware accepts', () {
      const wild = Prescription(
        repTarget: 99,
        setCount: 0,
        restSeconds: 1,
        targetDeg: 200,
        tempoMinS: 0.1,
        tempoMaxS: 99,
      );
      final c = wild.clamped();
      expect(c.repTarget, Prescription.repMax);
      expect(c.setCount, Prescription.setsMin);
      expect(c.restSeconds, Prescription.restMin);
      expect(c.targetDeg, Prescription.targetMax);
      expect(c.tempoMinS, Prescription.tempoMinLimit);
      expect(c.tempoMaxS, Prescription.tempoMaxLimit);
    });

    test('a tempo window that runs backwards is refused', () {
      expect(_now.problem, isNull);
      expect(_now.copyWith(tempoMinS: 9).problem, isNotNull);
    });

    test('equality is by value, so "nothing to change" can be detected', () {
      expect(_now, _now.copyWith());
      expect(_now == _now.copyWith(repTarget: 6), isFalse);
      expect(Prescription.fromConfig(_config), _now);
    });

    test('labels', () {
      expect(_now.totalReps, 10);
      expect(_now.tempoLabel, '3–8 s');
      expect(_now.copyWith(tempoMinS: 2.5).tempoLabel, '2.5–8 s');
    });
  });

  group('suggestNextPrescription', () {
    test('everything done, well and easily: two more reps per set', () {
      final s = suggestNextPrescription(
        _record(
          reps: _allDone(),
          ratings: const [
            SetRating(setNumber: 1, pain: 1, effort: 4),
            SetRating(setNumber: 2, pain: 2, effort: 5),
          ],
        ),
        _now,
      );
      expect(s.next.repTarget, 7);
      expect(s.next.setCount, 2);
      expect(s.next.restSeconds, 60);
      expect(s.changesAnything, isTrue);
      expect(s.why['reps'], contains('2 more'));
    });

    test('a fatigue stop: fewer reps and more rest', () {
      final s = suggestNextPrescription(
          _record(reps: _allDone(), fatigueStops: 1), _now);
      expect(s.next.repTarget, 3);
      expect(s.next.restSeconds, 90);
      expect(s.why['reps'], contains('fatigue stop'));
    });

    test('pain 7 or more drops a set as well as reps', () {
      final s = suggestNextPrescription(
        _record(
          reps: _allDone(),
          ratings: const [SetRating(setNumber: 1, pain: 7, effort: 5)],
        ),
        _now,
      );
      expect(s.next.setCount, 1);
      expect(s.next.repTarget, 3);
      expect(s.why['sets'], contains('Pain 7/10'));
    });

    test('never fewer than three reps per set', () {
      final s = suggestNextPrescription(
          _record(reps: _allDone(), fatigueStops: 2),
          _now.copyWith(repTarget: 4));
      expect(s.next.repTarget, 3);
    });

    test('sessions not finished keep the same volume', () {
      final s = suggestNextPrescription(
          _record(reps: [for (var i = 1; i <= 4; i++) _rep(i)]), _now);
      expect(s.next.repTarget, 5);
      expect(s.why['reps'], contains('4 of 10'));
    });

    test("the sleeve's own adaptive target wins over the rep count", () {
      final s = suggestNextPrescription(
        _record(reps: _allDone(), messages: const [
          '[AT2] 9 of 10 reps reached the full target of 100 deg (90%).',
          "[AT2] Great progress! Next session's target: 105 deg (+5).",
        ]),
        _now,
      );
      expect(s.next.targetDeg, 105);
      expect(s.why['target'], contains('[AT2]'));
      expect(s.why['target'], contains('9 of 10'));
    });

    test('without [AT2], most reps short of the target lowers it by 5', () {
      final s = suggestNextPrescription(
          _record(reps: [for (var i = 1; i <= 6; i++) _rep(i, peak: 85)]),
          _now);
      expect(s.next.targetDeg, 95);
    });

    test('without [AT2], comfortably past the target raises it by 5', () {
      final s = suggestNextPrescription(
          _record(reps: [for (var i = 1; i <= 6; i++) _rep(i, peak: 110)]),
          _now);
      expect(s.next.targetDeg, 105);
    });

    test('a slow pace is coached before anything else changes', () {
      final s = suggestNextPrescription(
        _record(reps: [
          for (var i = 1; i <= 10; i++) _rep(i, duration: 1.5, set: i <= 5 ? 1 : 2),
        ]),
        _now,
      );
      expect(s.next.tempoMinS, _now.tempoMinS);
      expect(s.why['tempo'], contains('coach the tempo'));
    });
  });

  group('AdaptiveTargetResult', () {
    test('reads every way the sleeve phrases the next target', () {
      for (final (line, next) in [
        ("[AT2] Great progress! Next session's target: 105 deg (+5).", 105),
        ("[AT2] Next session's target eases to 95 deg. That's fine.", 95),
        ("[AT2] Next session's target stays at 100 deg.", 100),
        ('[AT2] Target stays at 90 deg (locked by your therapist).', 90),
      ]) {
        expect(AdaptiveTargetResult.fromLines([line])?.nextTargetDeg, next,
            reason: line);
      }
      expect(AdaptiveTargetResult.fromLines(['# REP 1 peak=90.0 deg']), isNull);
    });
  });

  group('suggestPatientMessage', () {
    test('live flags come first, then fatigue, then the last rep', () {
      expect(suggestPatientMessage(liveCompFlags: compShoulder),
          quickPatientMessages[0].$2);
      expect(suggestPatientMessage(tired: true, lastRow: _rep(1)),
          quickPatientMessages[6].$2);
      expect(suggestPatientMessage(lastRow: _rep(1, flags: compDrop)),
          quickPatientMessages[2].$2);
      expect(suggestPatientMessage(lastRow: _rep(1)),
          quickPatientMessages[5].$2);
      expect(suggestPatientMessage(), isNull);
    });
  });

  group('SessionStats and flags', () {
    test('counts the flags the tiles show', () {
      final r = _record(
        reps: [
          _rep(1, flags: compShoulder),
          _rep(2, flags: compSwing | compDrop),
          RepRow(
            atUs: 30000000,
            outcome: RepOutcome.partial,
            peakAngleDeg: 60,
            durationS: 0,
          ),
          RepRow(
            atUs: 36000000,
            outcome: RepOutcome.passive,
            peakAngleDeg: 95,
            durationS: 0,
            bicepsPercent: 12,
          ),
        ],
        messages: const ['# [AP1] Paused: no movement for 30 s.'],
      );
      final st = SessionStats.of(r);
      expect(st.counted, 2);
      expect(st.shoulder, 1);
      expect(st.swing, 1);
      expect(st.drop, 1);
      expect(st.partials, 1);
      expect(st.passive, 1);
      expect(st.notCounted, 2);
      expect(st.autoPauses, 1);
      final tiles = {for (final t in flagTiles(r)) t.$1: t.$2};
      expect(tiles['Not counted'], 1);
      expect(tiles['Auto-pauses'], 1);
    });
  });

  group('historyCsv', () {
    test('one row per session with the notes quoted safely', () {
      final r = _record(
          reps: _allDone(), therapistNotes: 'Good, "steady".\nRaise next time');
      final csv = historyCsv([SessionSummary.of(r)]);
      final lines = csv.trim().split('\n');
      expect(lines.first, startsWith('date,note,reps,'));
      expect(lines.first, endsWith('therapist_notes'));
      expect(csv, contains('"Good, ""steady"".\nRaise next time"'));
      expect(csv, contains(',10,'));
    });
  });

  group('session report', () {
    test('a self-contained page with every section and the notes escaped', () {
      final html = buildSessionReport(
        _record(reps: _allDone(), therapistNotes: 'Watch the <shoulder> & lean'),
        patientName: 'A. Patient',
        patientNote: 'Sit tall',
        generatedAt: DateTime(2026, 12, 8, 11),
      );
      expect(html, startsWith('<!doctype html>'));
      for (final section in [
        'Prescription and performance',
        'Form and safety flags',
        'Elbow angle',
        'Suggested next prescription',
        'Every rep',
        'Therapist notes',
      ]) {
        expect(html, contains(section));
      }
      expect(html, contains('A. Patient'));
      expect(html, contains('Watch the &lt;shoulder&gt; &amp; lean'));
      expect(html, isNot(contains('<shoulder>')));
      expect(html, contains('<svg'));
      // Nothing fetched from anywhere: it must print offline.
      expect(html, isNot(contains('src="http')));
      expect(reportFileName(_record()), 'rehabsense-report-2026-12-08.html');
    });

    test('an ML column only when the sleeve sent verdicts', () {
      expect(buildSessionReport(_record(reps: _allDone()), patientName: 'x'),
          isNot(contains('ML (shadow)')));
      final withMl = _allDone()
        ..[0] = _allDone()[0].withPrintedExtras(
            ml: const MlVerdict(
                label: 'clean', confidencePercent: 94, rules: 'clean', agree: true));
      expect(buildSessionReport(_record(reps: withMl), patientName: 'x'),
          contains('ML (shadow)'));
    });
  });
}
