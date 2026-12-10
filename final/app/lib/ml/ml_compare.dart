// Comparing the on-phone ML with the sleeve, and turning recent verdicts into
// a short line of feedback for the therapist. Plain Dart, no widgets.

import '../session/rep_log.dart';
import 'ml_scorer.dart';

/// Does the model reach the same verdict as the sleeve? Null when there is
/// nothing to compare (passive swings are not scored).
bool? mlAgrees(RepOutcome o, String label) => switch (o) {
      RepOutcome.onTarget => label == 'clean',
      RepOutcome.countedPaceOff => label == 'clean' || label == 'form_flagged',
      RepOutcome.flagged => label == 'form_flagged' || label == 'low_biceps',
      RepOutcome.partial => label == 'partial_range',
      RepOutcome.passive => null,
    };

const List<String> kMlLabelOrder = [
  'clean',
  'form_flagged',
  'low_biceps',
  'partial_range',
];

String mlLabelName(String l) => switch (l) {
      'clean' => 'Good rep',
      'form_flagged' => 'Check your form',
      'low_biceps' => 'Use your biceps more',
      'partial_range' => 'Bend further',
      _ => l,
    };

/// One rep, with the sleeve's outcome and the model's verdict.
class MlPair {
  const MlPair(this.row, this.verdict);
  final RepRow row;
  final MlVerdict verdict;
  bool? get agrees => mlAgrees(row.outcome, verdict.label);
}

class MlSummary {
  MlSummary._(this.pairs);

  factory MlSummary.of(List<RepRow> rows, Map<int, MlVerdict> ml) => MlSummary._([
        for (final r in rows)
          if (ml[r.atUs] != null) MlPair(r, ml[r.atUs]!),
      ]);

  /// Scored reps, oldest first.
  final List<MlPair> pairs;

  int get scored => pairs.length;
  MlPair? get latest => pairs.isEmpty ? null : pairs.last;

  List<MlPair> get comparable =>
      pairs.where((p) => p.agrees != null).toList();

  double? get agreement {
    final c = comparable;
    if (c.isEmpty) return null;
    return c.where((p) => p.agrees!).length / c.length;
  }

  int countMl(String label) =>
      pairs.where((p) => p.verdict.label == label).length;

  List<MlPair> recent([int n = 5]) =>
      pairs.length <= n ? pairs : pairs.sublist(pairs.length - n);

  /// A plain-language note for the therapist from the last five scored reps,
  /// or null when there isn't enough to say anything.
  String? feedback() {
    final r = recent();
    if (r.length < 3) return null;
    final last = 'of your last ${r.length} reps';

    // The same specific problem on most recent reps: say exactly what it is.
    final counts = <String, int>{};
    final say = <String, String>{};
    for (final p in r) {
      if (p.verdict.label == 'clean') continue;
      final a = p.verdict.advice;
      if (a.isEmpty) continue;
      counts[a.first.tag] = (counts[a.first.tag] ?? 0) + 1;
      say[a.first.tag] = a.first.instruction;
    }
    if (counts.isNotEmpty) {
      final top = counts.entries.reduce((a, b) => b.value > a.value ? b : a);
      if (top.value >= 3) {
        return '${top.key} on ${top.value} $last. ${say[top.key]}';
      }
    }

    int n(String l) => r.where((p) => p.verdict.label == l).length;
    if (n('low_biceps') >= 3) {
      return '${n('low_biceps')} $last had low biceps effort. Squeeze the '
          'muscle at the front of your upper arm as you lift.';
    }
    if (n('partial_range') >= 3) {
      return '${n('partial_range')} $last stopped short. Bring your hand all '
          'the way up toward your shoulder each time.';
    }
    if (n('form_flagged') >= 3) {
      return '${n('form_flagged')} $last need better form. Keep your elbow '
          'tucked at your side, lift slowly and lower slowly. Don\'t swing '
          'your arm or lift your shoulder.';
    }
    final dis = r.where((p) => p.agrees == false).length;
    if (dis >= 2) {
      return 'The sleeve and the model disagreed on $dis $last. Keep going '
          'slowly and steadily; your therapist can review these reps.';
    }
    if (n('clean') >= r.length - 1) {
      return 'Your last reps look good. Keep going just like that.';
    }
    return 'Mixed results on your last ${r.length} reps. Lift slowly with '
        'your elbow at your side, and squeeze your biceps all the way up.';
  }
}
