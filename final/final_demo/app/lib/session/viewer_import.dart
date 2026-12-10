/// Reads an export from the HTML Session Viewer ("Export progress (.json)")
/// and turns each of its sessions into a [SessionRecord].
///
/// The viewer and the app keep the same facts in different shapes:
///
/// | Viewer (`packSession`)                | App                                   |
/// | ------------------------------------- | ------------------------------------- |
/// | `ang` "265,272,…" (tenths of a degree)| [TraceSample.angleDeg]                |
/// | `emg` "95,98,…" (% of max, -1 = none) | [TraceSample.envelopePercent]         |
/// | `tm`  "0,5,10,…" (hundredths of a s)  | [TraceSample.tMs]                     |
/// | `reps[]` with `time` in seconds       | counted [RepRow]s, `atUs` from `time` |
/// | `partials[]` (`passive` = FC2 lift)   | partial / passive [RepRow]s           |
/// | `ft1[]` (range, effort, timePct)      | [FatigueSnapshot] on the matching rep |
/// | `ratings[]`, `notes[]`, `faultBands[]`| ratings, messages, [FaultSpan]s       |
/// | `p` (target, peakLine, start, hyst …) | [SessionConfigSnapshot]               |
///
/// Times are seconds from the start of the recording, as in the Serial-log
/// importer, so [SessionRecord.traceT0Us] is 0 and rep markers line up with
/// the trace. Each record's id comes from the viewer's own fingerprint, so
/// importing the same file twice adds nothing the second time.
library;

import 'dart:math' as math;

import '../protocol/commands.dart';
import '../protocol/enums.dart';
import 'rep_log.dart';
import 'session_record.dart';

/// The marker a viewer export carries at its top level.
const String viewerExportMarker = 'saved-sessions';

/// True when [j] is a Session Viewer export rather than an app export.
bool isViewerExport(Map<String, dynamic> j) =>
    j['rehabsense'] == viewerExportMarker && j['sessions'] is List;

/// One converted session, or the reason it could not be read.
class ViewerSession {
  const ViewerSession({this.record, this.error});

  final SessionRecord? record;
  final String? error;
}

/// Converts every session in a viewer export, for [patientId].
///
/// Never throws: a session that cannot be read comes back with an error and
/// the rest still convert.
List<ViewerSession> recordsFromViewerExport(
  Map<String, dynamic> j, {
  required String patientId,
}) {
  final out = <ViewerSession>[];
  final sessions = j['sessions'] as List;
  for (var i = 0; i < sessions.length; i++) {
    try {
      final s = (sessions[i] as Map).cast<String, dynamic>();
      out.add(ViewerSession(
          record: _convert(s, index: i, patientId: patientId)));
    } catch (e) {
      out.add(ViewerSession(error: 'session ${i + 1}: $e'));
    }
  }
  return out;
}

double? _d(Object? v) => (v as num?)?.toDouble();
int? _i(Object? v) => (v as num?)?.round();

List<num> _csv(Object? v) {
  final s = v as String? ?? '';
  if (s.isEmpty) return const [];
  return [for (final x in s.split(',')) num.tryParse(x.trim()) ?? 0];
}

SessionRecord _convert(
  Map<String, dynamic> s, {
  required int index,
  required String patientId,
}) {
  final summary = (s['summary'] as Map?)?.cast<String, dynamic>() ?? const {};
  final t = (s['trace'] as Map?)?.cast<String, dynamic>();
  if (t == null) throw const FormatException('no trace saved with it');
  final p = (t['p'] as Map?)?.cast<String, dynamic>() ?? const {};

  // ── thresholds ─────────────────────────────────────────────────────
  final peakLine = _d(p['peakLine']) ?? 72;
  final target = _d(p['target']) ?? peakLine;
  final startDeg = _d(p['start']) ?? 15;
  final hyst = _d(p['hyst']) ?? 5;
  final muscleOn = _d(p['muscle']);

  // ── trace ──────────────────────────────────────────────────────────
  final ang = _csv(t['ang']);
  final emg = _csv(t['emg']);
  final tm = _csv(t['tm']);
  final n = math.min(ang.length, math.min(emg.length, tm.length));
  final trace = <TraceSample>[
    for (var k = 0; k < n; k++)
      TraceSample(
        tMs: (tm[k] * 10).round(),
        angleDeg: ang[k] / 10,
        envelopePercent: emg[k] < 0 ? 0 : emg[k].toDouble(),
        activationOn: muscleOn != null && emg[k] >= muscleOn,
      ),
  ];

  // ── reps ───────────────────────────────────────────────────────────
  final ft1 = [
    for (final f in (t['ft1'] as List? ?? const []))
      (f as Map).cast<String, dynamic>(),
  ];
  final reps = <RepRow>[];
  final inSet = <int, int>{};
  for (final raw in (t['reps'] as List? ?? const [])) {
    final r = (raw as Map).cast<String, dynamic>();
    final setNo = _i(r['set']);
    // The viewer numbers reps across the session; the app numbers them
    // within their set, as the sleeve's own Set lines do.
    final setKey = setNo ?? 1;
    final idx = (inSet[setKey] ?? 0) + 1;
    inSet[setKey] = idx;

    final flags = (r['shoulder'] == true ? compShoulder : 0) |
        (r['momentum'] == true ? compSwing : 0) |
        (r['drop'] == true ? compDrop : 0);
    var tempo = r['tempo'] as String?;
    if (tempo == 'too slow') tempo = 'slow';
    final peak = _d(r['peak']) ?? 0;
    // The same rule as the Serial-log importer, so both imports agree.
    final outcome = (r['flagged'] == true || flags != 0)
        ? RepOutcome.flagged
        : (tempo != null && tempo != 'ok')
            ? RepOutcome.countedPaceOff
            : peak >= target
                ? RepOutcome.onTarget
                : RepOutcome.countedPaceOff;

    final lift = _d(r['lift']), hold = _d(r['hold']), lower = _d(r['lower']);
    final phases = (lift == null || hold == null || lower == null)
        ? null
        : RepPhases(liftS: lift, holdS: hold, lowerS: lower);

    // The viewer keeps [FT1] readings beside the reps, keyed by rep number.
    FatigueSnapshot? fatigue;
    for (final f in ft1) {
      if (_i(f['n']) == _i(r['n'])) {
        final range = _d(f['range']) ?? 100;
        final effort = _d(f['effort']) ?? 100;
        final time = _d(f['timePct']) ?? 100;
        fatigue = FatigueSnapshot(
          rangePercent: range,
          effortPercent: effort,
          timePercent: time,
          range: range < FatigueThresholds.range,
          effort: effort > FatigueThresholds.effort,
          slow: time > FatigueThresholds.time,
        );
      }
    }

    reps.add(RepRow(
      atUs: ((_d(r['time']) ?? 0) * 1e6).round(),
      outcome: outcome,
      index: idx,
      score: _i(r['score']),
      romPercent: _i(r['rom']),
      peakAngleDeg: peak,
      durationS: _d(r['dur']) ?? 0,
      compFlags: flags,
      tempoText: tempo,
      bicepsPercent: _d(r['biceps']),
      phases: phases,
      setNumber: setNo,
      fatigue: fatigue,
    ));
  }
  for (final raw in (t['partials'] as List? ?? const [])) {
    final x = (raw as Map).cast<String, dynamic>();
    reps.add(RepRow(
      atUs: ((_d(x['time']) ?? 0) * 1e6).round(),
      outcome: x['passive'] == true ? RepOutcome.passive : RepOutcome.partial,
      peakAngleDeg: _d(x['peak']) ?? 0,
      durationS: 0,
      neededDeg: _d(x['needed']),
    ));
  }
  reps.sort((a, b) => a.atUs.compareTo(b.atUs));

  // ── the rest ───────────────────────────────────────────────────────
  final ratings = <SetRating>[];
  for (final raw in (t['ratings'] as List? ?? const [])) {
    final x = (raw as Map).cast<String, dynamic>();
    ratings.add(SetRating(
      setNumber: _i(x['set']) ?? 1,
      pain: _i(x['pain']),
      effort: _i(x['effort']),
    ));
  }
  final messages = <String>[];
  for (final raw in (t['notes'] as List? ?? const [])) {
    final line = (raw as Map)['line'];
    if (line is String) messages.add(line);
  }
  final fatigueStops = messages
      .where((m) => m.contains('[FT3]') || m.contains('[FT4]'))
      .length;
  // A band with start == end is one failed read: show it a second wide, as
  // the Serial-log importer does.
  final faults = <FaultSpan>[];
  for (final raw in (t['faultBands'] as List? ?? const [])) {
    final band = (raw as Map).cast<String, dynamic>();
    final from = ((_d(band['start']) ?? 0) * 1000).round();
    final to = ((_d(band['end']) ?? 0) * 1000).round();
    faults.add(FaultSpan(fromMs: from, toMs: math.max(to, from + 1000)));
  }
  final setCount = reps
      .map((r) => r.setNumber ?? 1)
      .fold<int>(1, (a, b) => math.max(a, b));

  // ── when, and what to call it ─────────────────────────────────────
  // The viewer stores the session's date only. Noon plus a minute per
  // position in the file keeps several sessions from one day in order.
  final day = DateTime.tryParse(summary['date'] as String? ?? '');
  final saved = DateTime.tryParse(summary['savedAt'] as String? ?? '');
  final startedAt = (day == null
          ? (saved?.toLocal() ?? DateTime.now())
          : DateTime(day.year, day.month, day.day, 12))
      .add(Duration(minutes: index));
  final durationS = _d(t['duration']) ??
      (trace.isEmpty ? 0 : trace.last.tMs / 1000);
  final name = (summary['name'] as String?)?.trim() ?? '';
  final label = (summary['label'] as String?)?.trim() ?? '';
  final fp = summary['fp'] as String? ??
      '${summary['date']}-$index-${ang.length}';

  return SessionRecord(
    id: 'viewer-$fp',
    patientId: patientId,
    startedAt: startedAt,
    endedAt: startedAt.add(Duration(milliseconds: (durationS * 1000).round())),
    note: [
      'From the session viewer',
      if (name.isNotEmpty) name else if (label.isNotEmpty) label,
    ].join(': '),
    source: SessionSource.replay,
    fatigueStops: fatigueStops,
    traceT0Us: 0,
    config: SessionConfigSnapshot(
      targetAngleDeg: target,
      peakAngleDeg: peakLine,
      startAngleDeg: startDeg,
      finishAngleDeg: startDeg - hyst,
      tempoMinS: _d(p['tempoMin']) ?? 3,
      tempoMaxS: _d(p['tempoMax']) ?? 8,
      repTarget: 10,
      setCount: setCount,
      restSeconds: 60,
      muscleOnPercent: muscleOn,
    ),
    reps: reps,
    trace: trace,
    ratings: ratings,
    faults: faults,
    messages: messages,
  );
}
