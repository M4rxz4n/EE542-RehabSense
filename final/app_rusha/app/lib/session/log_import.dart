/// A Serial Monitor log from the sleeve, turned into a session.
///
/// The session viewer's first job was reading these: copy the Serial Monitor
/// output (or a `screen -L` file), load it, and see the angle, effort and
/// every rep on one timeline. This brings that to the phone. A pasted log
/// becomes an ordinary [SessionRecord] with source [SessionSource.replay], so
/// the Session tab draws it, Progress can save it, and the Therapist tab can
/// write its report — the same as a session recorded over Bluetooth.
///
/// What a log can and cannot give:
///
/// - The trace comes from the plotter lines, `angle:… target:… emg:…`. With
///   detailed logging (`l`) each carries `t:` (device milliseconds), the rep
///   state and the biceps flag, which also lets the lift / hold / lower split
///   be reconstructed. Without it the lines are assumed 50 ms apart (the
///   firmware prints them at 20 Hz) and there is no split.
/// - Reps come from the `REP` lines, in every format since v2 (`rom_score=`,
///   `tempo=too slow`) through v9 (`rom=`, `tempo=100 (ok)`, `score=`,
///   `flags=`, `biceps=`), and partial and passive reps from theirs.
/// - Pain and effort ratings are not in a log; the app records those itself.
library;

import 'dart:math' as math;

import '../protocol/enums.dart';
import '../protocol/sleeve_messages.dart';
import 'rep_log.dart';
import 'session_record.dart';

class LogImportResult {
  const LogImportResult({this.record, this.error, this.lineCount = 0});

  final SessionRecord? record;
  final String? error;
  final int lineCount;

  bool get ok => record != null;

  /// One line for a snackbar.
  String get summary {
    final r = record;
    if (r == null) return error ?? 'Nothing imported.';
    final secs = r.trace.isEmpty ? 0 : r.trace.last.tMs ~/ 1000;
    return '${r.countedCount} reps, ${r.partialCount} partial or not counted, '
        '${secs ~/ 60}:${(secs % 60).toString().padLeft(2, '0')} of trace '
        'from $lineCount lines.';
  }
}

// Every version's REP line. Groups: 1 number, 2 peak, 3 duration.
final _repLine = RegExp(
    r'^#?\s*REP\s+(\d+)\s+peak=(-?\d+(?:\.\d+)?)\s*deg\s+duration=(\d+(?:\.\d+)?)\s*s');
final _repRom = RegExp(r'\brom(?:_score)?=(\d+)');
final _repTempoNew = RegExp(r'\btempo=(\d+)\s*\(([^)]*)\)');
final _repTempoOld = RegExp(r'\btempo=([a-z][a-z ]*?)(?:\s{2,}|$)');
final _repScore = RegExp(r'\bscore=(\d+)');
final _repFlags = RegExp(r'\bflags=(\S+)');
final _repBiceps = RegExp(r'\bbiceps=(\d+(?:\.\d+)?)%');

final _partialLine = RegExp(
    r'^#?\s*Partial rep\s*\(peak\s*(-?\d+(?:\.\d+)?)\s*deg,\s*needed\s*(-?\d+(?:\.\d+)?)');
final _passiveLine = RegExp(
    r'^#?\s*NOT COUNTED\s*\[FC2\]:\s*peak\s*(-?\d+(?:\.\d+)?)\s*deg,.*?only\s*(\d+(?:\.\d+)?)%');

// Plotter lines: "angle:12.3 target:63 emg:4", optionally with "t:1234 " in
// front and more key:value pairs after (detailed logging).
final _plot = RegExp(
    r'^(?:t:(\d+)\s+)?angle:(-?\d+(?:\.\d+)?)\s+target:(-?\d+(?:\.\d+)?)\s+emg:(-?\d+(?:\.\d+)?)(.*)$');
final _plotState = RegExp(r'\bstate:(\d)');
final _plotOn = RegExp(r'\bon:(\d)');

final _setStart = RegExp(r'Rep start!\s*Set\s+(\d+)');
final _fault = RegExp(r'FAULT: IMU read failed');

int _flagsFrom(String text) {
  final t = text.toUpperCase();
  return (t.contains('SHOULDER') ? compShoulder : 0) |
      (t.contains('SWING') ? compSwing : 0) |
      (t.contains('DROP') ? compDrop : 0);
}

/// Parse [text]. Never throws: a log that is not a RehabSense log comes back
/// with an [LogImportResult.error] saying so.
LogImportResult importSerialLog(
  String text, {
  required String patientId,
  String note = '',
  DateTime? startedAt,
}) {
  final lines = text.replaceAll('\r\n', '\n').replaceAll('\r', '\n').split('\n');
  final start = startedAt ?? DateTime.now();

  final trace = <TraceSample>[];
  final reps = <RepRow>[];
  final messages = <String>[];
  final faults = <FaultSpan>[];

  // Thresholds in force, from the latest PARAMS line or plotter target.
  double? targetDeg, peakDeg, startDeg, finishDeg, muscleOn;
  var tempoMin = 3.0, tempoMax = 8.0;
  var repTarget = 10, setCount = 3, restSeconds = 60;

  var tMs = 0;
  int? deviceT0;
  var setNo = 1;
  var repsInSet = 0;
  var fatigueStops = 0;
  int? faultFrom, faultTo;

  // Lift / hold / lower, timed from the rep state in detailed plotter lines.
  var lastState = 0;
  var lift = 0.0, hold = 0.0, lower = 0.0;
  int? lastStateMs;
  RepPhases? takePhases() {
    if (lift == 0 && hold == 0 && lower == 0) return null;
    final p = RepPhases(liftS: lift, holdS: hold, lowerS: lower);
    lift = hold = lower = 0;
    return p;
  }

  void replaceLast(RepRow Function(RepRow) f, {bool countedOnly = false}) {
    for (var i = reps.length - 1; i >= 0; i--) {
      if (countedOnly && !reps[i].counted) continue;
      reps[i] = f(reps[i]);
      return;
    }
  }

  for (final raw in lines) {
    final s = raw.trimRight();
    if (s.trim().isEmpty) continue;

    // ---- the trace --------------------------------------------------------
    final plot = _plot.firstMatch(s.trim());
    if (plot != null) {
      final t = plot.group(1);
      if (t != null) {
        final dev = int.parse(t);
        final t0 = deviceT0 ??= dev;
        tMs = math.max(tMs, dev - t0);
      } else {
        tMs += 50;
      }
      final rest = plot.group(5) ?? '';
      final st = _plotState.firstMatch(rest);
      final on = _plotOn.firstMatch(rest);
      final state = st == null ? 0 : int.parse(st.group(1)!);
      if (st != null) {
        final prev = lastStateMs;
        if (prev != null && tMs > prev && tMs - prev < 1000) {
          final dt = (tMs - prev) / 1000;
          if (lastState == RepState.concentric.wire) lift += dt;
          if (lastState == RepState.peak.wire) hold += dt;
          if (lastState == RepState.eccentric.wire) lower += dt;
        }
        if (lastState == 0 && state == RepState.concentric.wire) {
          lift = hold = lower = 0;
        }
        lastState = state;
        lastStateMs = tMs;
      }
      peakDeg ??= double.tryParse(plot.group(3)!);
      trace.add(TraceSample(
        tMs: tMs,
        angleDeg: double.parse(plot.group(2)!),
        envelopePercent: double.parse(plot.group(4)!),
        activationOn: on != null && on.group(1) == '1',
        repState: state,
      ));
      continue;
    }

    messages.add(s);
    final atUs = tMs * 1000;

    // ---- reps, in any firmware's format -------------------------------------
    final rep = _repLine.firstMatch(s);
    if (rep != null) {
      repsInSet++;
      final peak = double.parse(rep.group(2)!);
      final dur = double.parse(rep.group(3)!);
      final tn = _repTempoNew.firstMatch(s);
      final to = tn == null ? _repTempoOld.firstMatch(s) : null;
      var tempoText = tn?.group(2)?.trim() ?? to?.group(1)?.trim();
      if (tempoText == 'too slow') tempoText = 'slow';
      final flagsMatch = _repFlags.firstMatch(s);
      final flags = flagsMatch == null ? 0 : _flagsFrom(flagsMatch.group(1)!);
      final flagged = s.contains('FLAGGED') || flags != 0;
      final target = targetDeg ?? peakDeg;
      final rom = int.tryParse(_repRom.firstMatch(s)?.group(1) ?? '');
      final outcome = flagged
          ? RepOutcome.flagged
          : (tempoText != null && tempoText != 'ok')
              ? RepOutcome.countedPaceOff
              : (target == null || peak >= target)
                  ? RepOutcome.onTarget
                  : RepOutcome.countedPaceOff;
      reps.add(RepRow(
        atUs: atUs,
        outcome: outcome,
        index: repsInSet,
        score: int.tryParse(_repScore.firstMatch(s)?.group(1) ?? ''),
        romPercent: rom,
        peakAngleDeg: peak,
        durationS: dur,
        compFlags: flags,
        tempoText: tempoText,
        bicepsPercent: double.tryParse(_repBiceps.firstMatch(s)?.group(1) ?? ''),
        phases: takePhases(),
        setNumber: setNo,
      ));
      continue;
    }

    final partial = _partialLine.firstMatch(s);
    if (partial != null) {
      reps.add(RepRow(
        atUs: atUs,
        outcome: RepOutcome.partial,
        peakAngleDeg: double.parse(partial.group(1)!),
        durationS: 0,
        neededDeg: double.tryParse(partial.group(2)!),
        setNumber: setNo,
        phases: takePhases(),
      ));
      continue;
    }

    final passive = _passiveLine.firstMatch(s);
    if (passive != null) {
      reps.add(RepRow(
        atUs: atUs,
        outcome: RepOutcome.passive,
        peakAngleDeg: double.parse(passive.group(1)!),
        durationS: 0,
        bicepsPercent: double.tryParse(passive.group(2)!),
        setNumber: setNo,
        phases: takePhases(),
      ));
      continue;
    }

    // ---- sets, faults, fatigue stops -----------------------------------
    final set = _setStart.firstMatch(s);
    if (set != null) {
      setNo = int.parse(set.group(1)!);
      repsInSet = 0;
    }
    if (s.contains('[FT3]') || s.contains('[FT4]')) fatigueStops++;
    if (_fault.hasMatch(s)) {
      if (faultFrom != null && faultTo != null && tMs - faultTo <= 2500) {
        faultTo = tMs;
      } else {
        if (faultFrom != null && faultTo != null) {
          faults.add(FaultSpan(fromMs: faultFrom, toMs: math.max(faultTo, faultFrom + 1000)));
        }
        faultFrom = tMs;
        faultTo = tMs;
      }
    }

    // ---- everything the live parser already reads -----------------------
    final m = parseSleeveLine(s);
    switch (m.kind) {
      case SleeveMessageKind.params:
        targetDeg = m.num_('targetDeg');
        peakDeg = m.num_('peakDeg');
        startDeg = m.num_('startDeg');
        final hyst = m.num_('hystDeg');
        if (startDeg != null && hyst != null) finishDeg = startDeg - hyst;
        tempoMin = m.num_('tempoMinS') ?? tempoMin;
        tempoMax = m.num_('tempoMaxS') ?? tempoMax;
        muscleOn = m.num_('muscleOnPct');
        repTarget = m.int_('repsPerSet') ?? repTarget;
        setCount = m.int_('sets') ?? setCount;
        restSeconds = m.int_('restS') ?? restSeconds;
      case SleeveMessageKind.setProgress:
        final k = m.int_('set');
        if (k != null) {
          setNo = k;
          replaceLast((r) => r.withPrintedExtras(setNumber: k), countedOnly: true);
        }
      case SleeveMessageKind.fatigueTrend:
        final snap = FatigueSnapshot(
          rangePercent: m.num_('rangePct') ?? 100,
          effortPercent: m.num_('effortPct') ?? 100,
          timePercent: m.num_('timePct') ?? 100,
          range: m.flag('range'),
          effort: m.flag('effort'),
          slow: m.flag('slow'),
        );
        replaceLast((r) => r.withPrintedExtras(fatigue: snap), countedOnly: true);
      case SleeveMessageKind.ml:
        if (m.str('part') == 'verdict') {
          final v = MlVerdict(
            label: m.str('label') ?? '?',
            confidencePercent: m.num_('confidencePct') ?? 0,
            rules: m.str('rules') ?? '',
            agree: m.flag('agree'),
            micros: m.int_('micros'),
          );
          replaceLast((r) => r.withPrintedExtras(ml: v));
        }
      default:
        break;
    }
  }
  if (faultFrom != null && faultTo != null) {
    faults.add(FaultSpan(fromMs: faultFrom, toMs: math.max(faultTo, faultFrom + 1000)));
  }

  if (reps.isEmpty && trace.length < 20) {
    return LogImportResult(
      error: "That doesn't look like a RehabSense Serial Monitor log: no REP "
          'or Partial lines, and no angle readings.',
      lineCount: lines.length,
    );
  }

  final peak = peakDeg ?? (targetDeg == null ? 72.0 : targetDeg * 0.8);
  final sd = startDeg ?? 15.0;
  final record = SessionRecord(
    id: 'log${start.microsecondsSinceEpoch}',
    patientId: patientId,
    startedAt: start,
    endedAt: start.add(Duration(milliseconds: tMs)),
    note: note,
    source: SessionSource.replay,
    fatigueStops: fatigueStops,
    traceT0Us: 0,
    config: SessionConfigSnapshot(
      // A log without a PARAMS line names only the counting angle.
      targetAngleDeg: targetDeg ?? peak,
      peakAngleDeg: peak,
      startAngleDeg: sd,
      finishAngleDeg: finishDeg ?? sd - 5,
      tempoMinS: tempoMin,
      tempoMaxS: tempoMax,
      repTarget: repTarget,
      setCount: setCount,
      restSeconds: restSeconds,
      muscleOnPercent: muscleOn,
    ),
    reps: reps,
    trace: trace,
    faults: faults,
    messages: messages,
  );
  return LogImportResult(record: record, lineCount: lines.length);
}
