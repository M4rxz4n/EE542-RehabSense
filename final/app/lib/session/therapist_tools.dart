/// The therapist's tools from the session viewer's Therapist tab, as logic
/// with no widgets: messages to the patient, the prescription, the suggested
/// next prescription, session statistics and the history CSV.
///
/// Ported from `RehabSense Session Viewer.html` (sendMsg, suggestion,
/// sessionStats, perfRows, suggestNext, histCsv) so the app and the viewer
/// reach the same suggestion from the same session. Everything here works on
/// a [SessionRecord], which is what a live session becomes through
/// `SessionState.buildRecord`, so the same code serves the live session, a
/// saved one and an imported log.
library;

import 'dart:math' as math;

import '../protocol/enums.dart';
import 'rep_log.dart';
import 'session_record.dart';
import 'session_store.dart';

// ── Messages to the patient ──────────────────────────────────────────────

/// One message from the therapist, shown in big type on the Exercise screen
/// until the patient taps Got it.
class PatientMessage {
  PatientMessage({
    required this.id,
    required this.text,
    required this.sentAt,
    this.acknowledgedAt,
  });

  final String id;
  final String text;
  final DateTime sentAt;
  DateTime? acknowledgedAt;

  bool get acknowledged => acknowledgedAt != null;

  Map<String, dynamic> toJson() => {
        'id': id,
        'text': text,
        'sent_at': sentAt.toIso8601String(),
        if (acknowledgedAt != null)
          'acknowledged_at': acknowledgedAt!.toIso8601String(),
      };
}

/// The longest message the patient screen is laid out for.
const int patientMessageMaxChars = 140;

/// The viewer's quick messages: a button label and the text the patient sees.
const List<(String, String)> quickPatientMessages = [
  ('Elbow by your side', 'Keep your elbow by your side and sit tall.'),
  ('No swinging', 'Lift slowly with your biceps. No swinging.'),
  ('Lower slowly', "Lower slowly. Don't let it drop."),
  ('Bend further', "Try to bend a little further if it's comfortable."),
  ('Slow down', 'Slow down a little: about 2 s up, 2 to 3 s down.'),
  ('Good work', 'Good work, keep going!'),
  ('Take a rest', 'Take a short rest.'),
  ('Relax your arm', 'Relax your arm and let it hang straight.'),
];

/// The message worth sending right now, from what the sleeve last reported:
/// the live compensation flags first, then fatigue, then the latest rep.
/// Null when there is nothing to go on.
String? suggestPatientMessage({
  RepRow? lastRow,
  int liveCompFlags = 0,
  bool tired = false,
}) {
  String q(int i) => quickPatientMessages[i].$2;
  if (liveCompFlags & compShoulder != 0) return q(0);
  if (liveCompFlags & compSwing != 0) return q(1);
  if (tired) return q(6);
  final r = lastRow;
  if (r == null) return null;
  if (r.compFlags & compShoulder != 0) return q(0);
  if (r.compFlags & compSwing != 0) return q(1);
  if (r.compFlags & compDrop != 0) return q(2);
  if (r.outcome == RepOutcome.partial) return q(3);
  if (r.flagged) return q(4);
  return q(5);
}

// ── The prescription ─────────────────────────────────────────────────────

/// The six settings the viewer's Prescription form sends: volume, rest, the
/// full-bend target and the ideal rep time.
class Prescription {
  const Prescription({
    required this.repTarget,
    required this.setCount,
    required this.restSeconds,
    required this.targetDeg,
    required this.tempoMinS,
    required this.tempoMaxS,
  });

  final int repTarget;
  final int setCount;
  final int restSeconds;
  final int targetDeg;
  final double tempoMinS;
  final double tempoMaxS;

  /// The limits the firmware applies (ble.cpp applyConfig) and the viewer's
  /// form enforces.
  static const int repMin = 1;
  static const int repMax = 50;
  static const int setsMin = 1;
  static const int setsMax = 10;
  static const int restMin = 5;
  static const int restMax = 600;
  static const int targetMin = 40;
  static const int targetMax = 140;
  static const double tempoMinLimit = 0.5;
  static const double tempoMaxLimit = 30;

  /// The prescription the sleeve is running, from what it last reported.
  factory Prescription.fromConfig(SessionConfigSnapshot c) => Prescription(
        repTarget: c.repTarget,
        setCount: c.setCount,
        restSeconds: c.restSeconds,
        targetDeg: c.targetAngleDeg.round(),
        tempoMinS: c.tempoMinS,
        tempoMaxS: c.tempoMaxS,
      );

  Prescription copyWith({
    int? repTarget,
    int? setCount,
    int? restSeconds,
    int? targetDeg,
    double? tempoMinS,
    double? tempoMaxS,
  }) =>
      Prescription(
        repTarget: repTarget ?? this.repTarget,
        setCount: setCount ?? this.setCount,
        restSeconds: restSeconds ?? this.restSeconds,
        targetDeg: targetDeg ?? this.targetDeg,
        tempoMinS: tempoMinS ?? this.tempoMinS,
        tempoMaxS: tempoMaxS ?? this.tempoMaxS,
      );

  /// Every value pulled into the range the sleeve accepts.
  Prescription clamped() => Prescription(
        repTarget: repTarget.clamp(repMin, repMax).toInt(),
        setCount: setCount.clamp(setsMin, setsMax).toInt(),
        restSeconds: restSeconds.clamp(restMin, restMax).toInt(),
        targetDeg: targetDeg.clamp(targetMin, targetMax).toInt(),
        tempoMinS: tempoMinS.clamp(tempoMinLimit, tempoMaxLimit).toDouble(),
        tempoMaxS: tempoMaxS.clamp(tempoMinLimit, tempoMaxLimit).toDouble(),
      );

  /// Null if the sleeve can use it; otherwise what to fix, in the viewer's
  /// words.
  String? get problem => tempoMinS >= tempoMaxS
      ? "The ideal rep time needs a lower 'from' than 'to'."
      : null;

  int get totalReps => repTarget * setCount;

  static String formatSeconds(double v) =>
      v % 1 == 0 ? v.toStringAsFixed(0) : v.toStringAsFixed(1);

  String get tempoLabel =>
      '${formatSeconds(tempoMinS)}–${formatSeconds(tempoMaxS)} s';

  @override
  bool operator ==(Object other) =>
      other is Prescription &&
      other.repTarget == repTarget &&
      other.setCount == setCount &&
      other.restSeconds == restSeconds &&
      other.targetDeg == targetDeg &&
      other.tempoMinS == tempoMinS &&
      other.tempoMaxS == tempoMaxS;

  @override
  int get hashCode => Object.hash(
      repTarget, setCount, restSeconds, targetDeg, tempoMinS, tempoMaxS);
}

// ── What a session achieved ──────────────────────────────────────────────

/// What the sleeve's adaptive target [AT2] decided at the end of a session,
/// read from its printed lines.
class AdaptiveTargetResult {
  const AdaptiveTargetResult({this.nextTargetDeg, this.hit, this.of, this.targetDeg});

  final int? nextTargetDeg;
  final int? hit;
  final int? of;
  final int? targetDeg;

  static final _rate =
      RegExp(r'\[AT2\]\s*(\d+) of (\d+) reps reached the full target of (\d+)');
  static final _next = RegExp(
      r"\[AT2\].*?(?:Next session's target(?::| eases to| stays at)|Target stays at)\s*(\d+)");

  /// Null if the session never reached its end, so the sleeve said nothing.
  static AdaptiveTargetResult? fromLines(Iterable<String> lines) {
    int? next, hit, of, target;
    for (final l in lines) {
      final r = _rate.firstMatch(l);
      if (r != null) {
        hit = int.tryParse(r.group(1)!);
        of = int.tryParse(r.group(2)!);
        target = int.tryParse(r.group(3)!);
      }
      final n = _next.firstMatch(l);
      if (n != null) next = int.tryParse(n.group(1)!);
    }
    if (next == null && hit == null) return null;
    return AdaptiveTargetResult(
        nextTargetDeg: next, hit: hit, of: of, targetDeg: target);
  }
}

/// The numbers the Therapist tab, the suggestion and the report all use.
/// The viewer's sessionStats(), on a [SessionRecord].
class SessionStats {
  const SessionStats({
    required this.counted,
    required this.partials,
    required this.passive,
    required this.sets,
    required this.flagged,
    required this.shoulder,
    required this.swing,
    required this.drop,
    required this.tooFast,
    required this.slow,
    required this.fatigueStops,
    required this.autoPauses,
    required this.faults,
    this.meanPeakDeg,
    this.atTargetPercent,
    this.onPacePercent,
    this.typicalDurationS,
    this.meanScore,
    this.maxPain,
    this.meanEffort,
    this.adaptive,
  });

  final int counted;
  final int partials;
  final int passive;
  final int sets;
  final int flagged;
  final int shoulder;
  final int swing;
  final int drop;
  final int tooFast;
  final int slow;
  final int fatigueStops;
  final int autoPauses;
  final int faults;
  final double? meanPeakDeg;

  /// Counted reps that reached the full target, not just the counting angle.
  final int? atTargetPercent;

  /// Counted reps at a controlled pace: the lift, hold and lower together in
  /// 4–9 s where the split is known, otherwise inside the tempo window.
  final int? onPacePercent;
  final double? typicalDurationS;
  final int? meanScore;
  final int? maxPain;
  final double? meanEffort;
  final AdaptiveTargetResult? adaptive;

  factory SessionStats.of(SessionRecord r) {
    final counted = r.counted.toList();
    int count(bool Function(RepRow) f) => counted.where(f).length;
    int? pct(int n, int of) => of == 0 ? null : (100 * n / of).round();

    final durations = counted.map((x) => x.durationS).where((d) => d > 0).toList()
      ..sort();
    int? onPace;
    final controlled = r.controlledPaceFraction;
    if (controlled != null) {
      onPace = (controlled * 100).round();
    } else if (counted.isNotEmpty) {
      onPace = pct(
          count((x) =>
              x.durationS >= r.config.tempoMinS &&
              x.durationS <= r.config.tempoMaxS),
          counted.length);
    }
    final scores = [for (final x in counted) if (x.score != null) x.score!];
    final pains = [for (final x in r.ratings) if (x.pain != null) x.pain!];
    final efforts = [for (final x in r.ratings) if (x.effort != null) x.effort!];

    return SessionStats(
      counted: counted.length,
      partials: r.reps.where((x) => x.outcome == RepOutcome.partial).length,
      passive: r.passiveCount,
      sets: r.reps.fold<int>(0, (m, x) => math.max(m, x.setNumber ?? 0)),
      flagged: r.flaggedCount,
      shoulder: count((x) => x.compFlags & compShoulder != 0),
      swing: count((x) => x.compFlags & compSwing != 0),
      drop: count((x) => x.compFlags & compDrop != 0),
      tooFast: count((x) => (x.tempoText ?? '').contains('fast')),
      slow: count((x) => (x.tempoText ?? '').contains('slow')),
      fatigueStops: r.fatigueStops,
      autoPauses: r.messages.where((m) => m.contains('[AP1] Paused')).length,
      faults: r.faults.length,
      meanPeakDeg: r.meanPeakDeg,
      atTargetPercent: pct(r.atTargetCount, counted.length),
      onPacePercent: onPace,
      typicalDurationS:
          durations.isEmpty ? null : durations[durations.length ~/ 2],
      meanScore: scores.isEmpty
          ? null
          : (scores.reduce((a, b) => a + b) / scores.length).round(),
      maxPain: pains.isEmpty ? null : pains.reduce(math.max),
      meanEffort: efforts.isEmpty
          ? null
          : efforts.reduce((a, b) => a + b) / efforts.length,
      adaptive: AdaptiveTargetResult.fromLines(r.messages),
    );
  }

  int get notCounted => partials + passive;
}

/// One row of "Prescription and performance": measure, what was prescribed,
/// what happened, and whether that is on track (null: nothing to judge).
class PerformanceRow {
  const PerformanceRow(this.measure, this.prescribed, this.achieved, this.onTrack,
      [this.offTrackLabel = 'Below']);
  final String measure;
  final String prescribed;
  final String achieved;
  final bool? onTrack;
  final String offTrackLabel;

  String get verdict => onTrack == null ? '' : (onTrack! ? 'On track' : offTrackLabel);
}

/// The viewer's perfRows(), for the report.
List<PerformanceRow> performanceRows(SessionRecord r, Prescription p) {
  final st = SessionStats.of(r);
  final total = p.totalReps;
  final notCounted = [
    if (st.partials > 0) '${st.partials} partial',
    if (st.passive > 0) '${st.passive} not counted',
  ];
  return [
    PerformanceRow(
        'Reps',
        '${p.repTarget} × ${p.setCount} sets = $total',
        '${st.counted} counted${notCounted.isEmpty ? '' : ', ${notCounted.join(', ')}'}',
        st.counted >= total,
        '${total - st.counted} to go'),
    PerformanceRow('Sets', '${p.setCount}', st.sets == 0 ? '–' : '${st.sets}',
        st.sets >= p.setCount, 'In progress'),
    PerformanceRow(
        'Highest angle',
        '${p.targetDeg}° (counts from ${r.config.peakAngleDeg.round()}°)',
        st.meanPeakDeg == null
            ? '–'
            : 'average ${st.meanPeakDeg!.round()}°, ${st.atTargetPercent}% '
                'of reps at the full target',
        st.meanPeakDeg == null ? null : st.meanPeakDeg! >= r.config.peakAngleDeg),
    PerformanceRow(
        'Rep time',
        p.tempoLabel,
        st.typicalDurationS == null
            ? '–'
            : 'typical ${st.typicalDurationS!.toStringAsFixed(1)} s, '
                '${st.onPacePercent ?? '–'}% at a controlled pace',
        st.onPacePercent == null ? null : st.onPacePercent! >= 50,
        'Off pace'),
    PerformanceRow('Average score', '–', st.meanScore?.toString() ?? '–',
        st.meanScore == null ? null : st.meanScore! >= 80, 'Below 80'),
    PerformanceRow(
        'Form flags',
        'none',
        st.flagged == 0
            ? 'none'
            : '${st.flagged} flagged rep${st.flagged == 1 ? '' : 's'}',
        st.flagged == 0,
        'Review'),
  ];
}

/// The viewer's flagTiles(): label, count, what it means, and whether a
/// non-zero count is serious (true) or just worth a look (false).
List<(String, int, String, bool)> flagTiles(SessionRecord r) {
  final st = SessionStats.of(r);
  return [
    ('Upper arm moved', st.shoulder, 'FC4: shoulder hike or lean', false),
    ('Swinging', st.swing, 'FC3: momentum, upper arm turning', false),
    ('Arm dropped', st.drop, 'FC5: lowered too fast', false),
    ('Too fast', st.tooFast, 'faster than the ideal rep time', false),
    ('Partial reps', st.partials, 'stopped short or too slow (FC6)', false),
    ('Not counted', st.passive, 'FC2: lifted without the biceps', true),
    ('Fatigue stops', st.fatigueStops, 'FT2–FT4 from the sleeve', false),
    ('Auto-pauses', st.autoPauses, 'AP1: no movement for a while', false),
    ('Sensor faults', st.faults, 'motion sensor stopped answering', true),
  ];
}

// ── The suggested next prescription ──────────────────────────────────────

class PrescriptionSuggestion {
  const PrescriptionSuggestion({
    required this.now,
    required this.next,
    required this.why,
  });

  final Prescription now;
  final Prescription next;

  /// Keyed by setting: reps, sets, rest, target, tempo.
  final Map<String, String> why;

  bool get changesAnything => now != next;
}

/// The viewer's suggestNext(): from the sleeve's own target adjustment
/// [AT2], the reps completed, scores, fatigue and the patient's pain and
/// effort ratings. Nothing changes until the therapist accepts it.
PrescriptionSuggestion suggestNextPrescription(
    SessionRecord r, Prescription now) {
  final st = SessionStats.of(r);
  final pain = st.maxPain ?? -1;
  final eff = st.meanEffort;
  final fat = st.fatigueStops;
  final why = <String, String>{};

  // Target: the sleeve's own adaptive target when the session ended;
  // otherwise from how many reps reached it.
  var target = now.targetDeg;
  final at = st.adaptive;
  if (at?.nextTargetDeg != null) {
    target = at!.nextTargetDeg!;
    why['target'] = "The sleeve's adaptive target after this session [AT2]"
        '${at.hit != null ? ': ${at.hit} of ${at.of} reps reached ${at.targetDeg}°' : ''}.';
  } else if (st.counted >= 3) {
    final hit = st.atTargetPercent ?? 0;
    final peak = st.meanPeakDeg ?? 0;
    if (hit >= 80 && peak >= now.targetDeg) {
      target = math.min(Prescription.targetMax, now.targetDeg + 5);
      why['target'] = 'Average highest angle ${peak.round()}° is at or above '
          'the target.';
    } else if (hit < 50) {
      target = math.max(Prescription.targetMin, now.targetDeg - 5);
      why['target'] = 'Only $hit% of reps reached the full target.';
    } else {
      why['target'] = 'Most reps reached the target: keep it.';
    }
  } else {
    why['target'] = 'Not enough reps yet to judge.';
  }

  // Volume
  final notCounted = st.notCounted;
  final struggling = fat > 0 ||
      pain >= 5 ||
      (eff != null && eff >= 8) ||
      notCounted >= math.max(3, st.counted * 0.3);
  final easy = st.counted >= now.totalReps &&
      (st.meanScore == null || st.meanScore! >= 80) &&
      pain <= 3 &&
      (eff == null || eff <= 6) &&
      st.flagged <= (st.counted * 0.2).ceil();
  var reps = now.repTarget;
  if (struggling) {
    reps = math.max(3, now.repTarget - 2);
    final reasons = [
      if (fat > 0) '$fat fatigue stop${fat > 1 ? 's' : ''}',
      if (pain >= 5) 'pain $pain/10',
      if (eff != null && eff >= 8) 'effort ${eff.round()}/10',
      if (notCounted >= 3) '$notCounted reps not counted or partial',
    ];
    why['reps'] = '${reasons.join(', ')}: 2 fewer reps per set.';
  } else if (easy) {
    reps = math.min(15, now.repTarget + 2);
    why['reps'] = 'All ${now.setCount} sets done'
        '${st.meanScore != null ? ', average score ${st.meanScore}' : ''}'
        '${eff != null ? ', effort ${eff.round()}/10' : ''}: 2 more reps per set.';
  } else {
    why['reps'] = st.counted < now.totalReps
        ? '${st.counted} of ${now.totalReps} reps done: keep the same until '
            'all sets are completed.'
        : 'Keep: some reps were flagged.';
  }

  var sets = now.setCount;
  if (pain >= 7) {
    sets = math.max(1, now.setCount - 1);
    why['sets'] = 'Pain $pain/10: one set fewer.';
  } else {
    why['sets'] = 'Keep.';
  }

  var rest = now.restSeconds;
  if (fat > 0) {
    rest = math.min(180, now.restSeconds + 30);
    why['rest'] = 'Fatigue signs: 30 s more rest between sets.';
  } else {
    why['rest'] = 'Keep.';
  }

  why['tempo'] = 'Keep.'
      '${st.onPacePercent != null && st.onPacePercent! < 50 ? ' Only ${st.onPacePercent}% of reps were at a controlled pace: coach the tempo first.' : ''}';

  return PrescriptionSuggestion(
    now: now,
    next: now.copyWith(
        repTarget: reps, setCount: sets, restSeconds: rest, targetDeg: target),
    why: why,
  );
}

// ── Session history ──────────────────────────────────────────────────────

String _csvCell(String v) =>
    v.contains(RegExp('[",\n]')) ? '"${v.replaceAll('"', '""')}"' : v;

String _num(double? v, [int places = 0]) =>
    v == null ? '' : v.toStringAsFixed(places);

/// The viewer's histCsv(): one row per saved session, with the therapist's
/// notes. Oldest first.
String historyCsv(List<SessionSummary> sessions) {
  final rows = <List<String>>[
    [
      'date',
      'note',
      'reps',
      'partials',
      'flagged',
      'avg_highest_angle_deg',
      'mean_score',
      'lift_s',
      'hold_s',
      'lower_s',
      'on_pace_pct',
      'biceps_rest_pct',
      'biceps_curl_pct',
      'mean_pain',
      'mean_effort',
      'faults',
      'therapist_notes',
    ],
    for (final s in sessions)
      [
        '${s.dateLabel} ${s.timeLabel}',
        s.note,
        '${s.countedCount}',
        '${s.partialCount}',
        '${s.flaggedCount}',
        _num(s.meanPeakDeg),
        _num(s.meanScore),
        _num(s.medianLiftS, 1),
        _num(s.medianHoldS, 1),
        _num(s.medianLowerS, 1),
        s.controlledPaceFraction == null
            ? ''
            : (s.controlledPaceFraction! * 100).round().toString(),
        _num(s.restEnvelopePercent),
        _num(s.curlEnvelopePercent),
        _num(s.meanPain, 1),
        _num(s.meanEffort, 1),
        '${s.faultCount}',
        s.therapistNotes,
      ],
  ];
  return '${rows.map((r) => r.map(_csvCell).join(',')).join('\n')}\n';
}
