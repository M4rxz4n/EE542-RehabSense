// What exactly was different about a rep, in words a patient can act on.
//
// The model says WHICH group a rep looks like (good, form, biceps, range).
// This says WHY: it compares the rep's 17 measurements with the typical range
// of the reps the sleeve called clean in the team's recordings
// (clean_ranges.g.dart) and turns the ones furthest outside that range into
// instructions: "You lowered your arm too fast. Take about 3 seconds..."

import 'clean_ranges.g.dart';

class MlAdvice {
  const MlAdvice(this.tag, this.instruction, this.severity);

  /// Two or three words, for the chart lanes and the rep table.
  final String tag;

  /// One or two short sentences: what happened and what to do.
  final String instruction;

  /// How far outside the typical range, in range widths. Bigger = clearer.
  final double severity;
}

enum _Side { low, high }

class _Rule {
  const _Rule(this.feature, this.side, this.tag, this.instruction);
  final int feature; // index into kMlFeatures
  final _Side side;
  final String tag;
  final String instruction;
}

// Feature indices (kMlFeatures order): 1 rom_ratio, 2 rest_angle, 3 tempo_s,
// 4 conc_s, 5 ecc_s, 8 peak_vel, 11 env_mean_move, 13 env_lead_s, 16 act_frac.
const List<_Rule> _rules = [
  _Rule(4, _Side.low, 'Lifted too fast',
      'You lifted too fast. Take about 3 seconds to curl your arm up.'),
  _Rule(5, _Side.low, 'Lowered too fast',
      'You lowered your arm too fast. Take about 3 seconds to lower it.'),
  _Rule(8, _Side.high, 'Swung the arm',
      'You swung your arm. Lift with your biceps, not with momentum.'),
  _Rule(1, _Side.high, 'Went past target',
      'Your arm went well past the target. Stop when your hand reaches the '
          'top and hold it steady.'),
  _Rule(1, _Side.low, 'Stopped short',
      'You stopped short. Bring your hand up toward your shoulder.'),
  _Rule(2, _Side.high, 'Arm not straight',
      'Your arm did not straighten between reps. Lower it all the way down '
          'before the next curl.'),
  _Rule(3, _Side.high, 'Too slow',
      'That rep was slower than usual. Aim for about 3 seconds up and 3 '
          'seconds down.'),
  _Rule(11, _Side.low, 'Low biceps',
      'Your biceps did little of the work. Squeeze the front of your upper '
          'arm as you lift.'),
  _Rule(16, _Side.low, 'Biceps let go',
      'Your biceps relaxed partway through. Keep it squeezed the whole way '
          'up and down.'),
  _Rule(13, _Side.low, 'Late squeeze',
      'Your biceps switched on late. Tighten the muscle just before you start '
          'to lift.'),
];

/// The clearest problems with this rep, most obvious first (at most [max]).
/// [minSeverity] filters out reps that are only slightly unusual: pass a
/// higher value for reps the model already calls good.
List<MlAdvice> mlAdvice(List<double> features,
    {int max = 2, double minSeverity = 0.0}) {
  if (features.length != kMlCleanLo.length) return const [];
  final found = <MlAdvice>[];
  for (final r in _rules) {
    final lo = kMlCleanLo[r.feature], hi = kMlCleanHi[r.feature];
    final width = (hi - lo).abs() < 1e-9 ? 1.0 : hi - lo;
    final x = features[r.feature];
    final d = r.side == _Side.low ? (lo - x) / width : (x - hi) / width;
    if (d > minSeverity) found.add(MlAdvice(r.tag, r.instruction, d));
  }
  found.sort((a, b) => b.severity.compareTo(a.severity));
  final out = <MlAdvice>[];
  for (final a in found) {
    if (out.any((o) => o.tag == a.tag)) continue;
    out.add(a);
    if (out.length == max) break;
  }
  return out;
}
