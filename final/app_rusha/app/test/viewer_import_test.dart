/// Importing an export from the HTML Session Viewer ("Export progress").
///
/// The fixture has the shape of the viewer's packSession(): the trace as
/// comma-separated strings (tenths of a degree, % of max, hundredths of a
/// second), reps with lift / hold / lower, partials, [FT1] readings, ratings,
/// notes and fault bands.
library;

import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:rehabsense/protocol/enums.dart';
import 'package:rehabsense/session/rep_log.dart';
import 'package:rehabsense/session/session_record.dart';
import 'package:rehabsense/session/viewer_import.dart';

Map<String, dynamic> _export() => {
      'rehabsense': 'saved-sessions',
      'v': 1,
      'exported': '2026-12-04T00:29:07.247Z',
      'sessions': [
        {
          'summary': {
            'date': '2026-11-24',
            'fp': 'abc123-6',
            'label': 'Session 1',
            'name': 'bench test',
            'savedAt': '2026-11-25T01:00:00.000Z',
            'v': 1,
            'm': {'reps': 2, 'partials': 1},
          },
          'trace': {
            'v': 1,
            'label': 'Session 1',
            'calibrated': true,
            'duration': 0.25,
            'p': {
              'target': 90,
              'peakLine': 72,
              'start': 15,
              'hyst': 5,
              'muscle': 10,
              'tempoMin': 3,
              'tempoMax': 8,
              'fromLog': true,
            },
            'cal': {'restMv': 300, 'maxMv': 3000},
            'faults': 1,
            'faultBands': [
              {'start': 0.1, 'end': 0.1, 'count': 1},
            ],
            'ang': '100,455,980,951,120,-1',
            'emg': '2,40,85,-1,5,0',
            'tm': '0,5,10,15,20,25',
            'reps': [
              {
                'n': 1, 'peak': 98.0, 'dur': 4.1, 'rom': 100, 'tempo': 'ok',
                'score': 100, 'flagged': false, 'shoulder': false,
                'momentum': false, 'drop': false, 'biceps': 84, 'time': 0.12,
                'lift': 1.2, 'hold': 0.6, 'lower': 1.9, 'move': 3.7, 'set': 1,
              },
              {
                'n': 2, 'peak': 95.5, 'dur': 2.0, 'rom': 100,
                'tempo': 'too fast', 'score': 65, 'flagged': true,
                'shoulder': true, 'momentum': true, 'drop': false,
                'biceps': null, 'time': 0.22, 'lift': null, 'hold': 0.2,
                'lower': 0.8, 'move': null, 'set': 2,
              },
            ],
            'partials': [
              {'peak': 50, 'needed': 72, 'timeout': null, 'passive': null,
               'time': 0.05},
            ],
            'ft1': [
              {'range': 80, 'effort': 130, 'timePct': 100, 'set': 2, 'n': 2,
               'time': 0.22},
            ],
            'ratings': [
              {'set': 1, 'pain': 2, 'effort': 5, 'time': 0.2},
            ],
            'notes': [
              {'kind': 'warn', 'msg': 'Stop', 'time': 0.24,
               'line': "[FT4] Your muscles are tired. Let's stop for today."},
            ],
          },
        },
        // A session saved without its trace: reported, not fatal.
        {'summary': {'date': '2026-11-25', 'fp': 'x-1', 'm': {}}, 'trace': null},
      ],
    };

void main() {
  test('recognises a viewer export and not an app export', () {
    expect(isViewerExport(_export()), isTrue);
    expect(isViewerExport({'format': 'rehabsense-progress', 'sessions': []}),
        isFalse);
  });

  group('a converted session', () {
    final converted = recordsFromViewerExport(_export(), patientId: 'p1');
    final r = converted.first.record!;

    test('one session converts, the trace-less one reports an error', () {
      expect(converted, hasLength(2));
      expect(converted[1].record, isNull);
      expect(converted[1].error, isNotNull);
    });

    test('identity, patient and timing', () {
      expect(r.id, 'viewer-abc123-6');
      expect(r.patientId, 'p1');
      expect(r.source, SessionSource.replay);
      expect(r.traceT0Us, 0);
      expect(r.startedAt, DateTime(2026, 11, 24, 12));
      expect(r.endedAt!.difference(r.startedAt).inMilliseconds, 250);
      expect(r.note, contains('bench test'));
    });

    test('thresholds', () {
      expect(r.config.targetAngleDeg, 90);
      expect(r.config.peakAngleDeg, 72);
      expect(r.config.startAngleDeg, 15);
      expect(r.config.finishAngleDeg, 10);
      expect(r.config.muscleOnPercent, 10);
      expect(r.config.setCount, 2);
    });

    test('trace: tenths of a degree, % of max, hundredths of a second', () {
      expect(r.trace, hasLength(6));
      expect(r.trace[2].tMs, 100);
      expect(r.trace[2].angleDeg, closeTo(98.0, 1e-9));
      expect(r.trace[2].envelopePercent, 85);
      expect(r.trace[2].activationOn, isTrue);
      expect(r.trace[0].activationOn, isFalse);
      // -1 means "no EMG reading" in the viewer.
      expect(r.trace[3].envelopePercent, 0);
    });

    test('reps, partials and flags, in time order', () {
      expect(r.reps.map((x) => x.outcome), [
        RepOutcome.partial,
        RepOutcome.onTarget,
        RepOutcome.flagged,
      ]);
      expect(r.countedCount, 2);
      expect(r.partialCount, 1);

      final first = r.reps[1];
      expect(first.atUs, 120000);
      expect(first.index, 1);
      expect(first.setNumber, 1);
      expect(first.score, 100);
      expect(first.bicepsPercent, 84);
      expect(first.phases!.liftS, 1.2);
      expect(first.phases!.lowerS, 1.9);

      final second = r.reps[2];
      expect(second.index, 1, reason: 'first rep of set 2');
      expect(second.compFlags, compShoulder | compSwing);
      expect(second.tempoText, 'too fast');
      expect(second.phases, isNull, reason: 'lift was not measured');
      expect(second.fatigue!.range, isTrue);
      expect(second.fatigue!.effort, isTrue);
      expect(second.fatigue!.slow, isFalse);

      expect(r.reps[0].neededDeg, 72);
    });

    test('ratings, messages, fatigue stops and faults', () {
      expect(r.ratings.single.pain, 2);
      expect(r.messages.single, contains('[FT4]'));
      expect(r.fatigueStops, 1);
      expect(r.faults.single.fromMs, 100);
      expect(r.faults.single.toMs, 1100);
    });

    test('survives the app\'s own save format', () {
      final back = SessionRecord.fromJson(
          (jsonDecode(jsonEncode(r.toJson())) as Map).cast<String, dynamic>());
      expect(back.id, r.id);
      expect(back.countedCount, 2);
      expect(back.trace, hasLength(6));
      expect(back.reps[2].compFlags, compShoulder | compSwing);
    });
  });
}
