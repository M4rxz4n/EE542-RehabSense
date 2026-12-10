// Live ML verdicts in the app.
//
// Feed every FeatureFrame with onFrame() and every rep event (counted,
// abandoned, passive) with onRepEvent(). Half a second after each event,
// once a frame at or past that point has arrived, the rep is scored and a
// verdict is queued; collect them with takeVerdicts().
//
// This mirrors how the model was trained (rsml/mobile.py session_windows):
// the window for a rep starts after the previous rep's window ended, and
// ends 0.5 s after the sleeve's event.

import 'dart:math' as math;

import 'ml_advice.dart';
import 'rep_features.dart';
import 'rep_model.dart';
import 'rep_model.g.dart';

class MlVerdict {
  const MlVerdict({
    required this.atUs,
    required this.label,
    required this.confidence,
    required this.probabilities,
    this.features = const [],
  });

  /// The rep event's timestamp: matches RepRow.atUs.
  final int atUs;
  final String label;
  final double confidence;
  final Map<String, double> probabilities;

  /// The rep's 17 measurements, in kMlFeatures order.
  final List<double> features;

  /// What exactly was off about this rep, clearest first. Empty for a rep
  /// the model calls good unless something stands out strongly.
  List<MlAdvice> get advice =>
      mlAdvice(features, minSeverity: label == 'clean' ? 0.5 : 0.0);

  /// The single most useful thing to tell the patient about this rep.
  String get instruction {
    final a = advice;
    if (a.isNotEmpty) return a.first.instruction;
    return reason;
  }

  /// Two or three words for charts and tables: the specific problem when
  /// there is one, otherwise the group name.
  String get tag {
    final a = advice;
    if (label != 'clean' && a.isNotEmpty) return a.first.tag;
    return shortLabel;
  }

  String get shortLabel => switch (label) {
        'clean' => 'Good rep',
        'form_flagged' => 'Check your form',
        'low_biceps' => 'Use your biceps more',
        'partial_range' => 'Bend further',
        _ => label,
      };

  /// What to do next, in words a patient can follow (used when no single
  /// measurement stands out).
  String get reason => switch (label) {
        'clean' => 'Good rep. Keep doing it just like that.',
        'form_flagged' => 'Keep your elbow tucked at your side. Lift slowly '
            'and lower slowly. Don\'t swing your arm, lift your shoulder, or '
            'let your arm drop.',
        'low_biceps' => 'Squeeze the muscle at the front of your upper arm '
            'as you lift. Your arm moved, but that muscle did little of the '
            'work.',
        'partial_range' => 'Bend your elbow further. Bring your hand up '
            'toward your shoulder before lowering.',
        _ => '',
      };
}

class _Pending {
  _Pending(this.atUs, this.tEnd, this.lastEnd, this.target, this.score);
  final int atUs;
  final double tEnd, lastEnd, target;
  final bool score;
}

class MlScorer {
  /// Frames kept at most (20 Hz -> 90 s), so an idle session can't grow forever.
  static const int maxFrames = 1800;

  final List<double> _t = [], _a = [], _e = [];
  final List<_Pending> _pending = [];
  final List<MlVerdict> _ready = [];
  double _lastEnd = -1e18;

  void reset() {
    _t.clear();
    _a.clear();
    _e.clear();
    _pending.clear();
    _ready.clear();
    _lastEnd = -1e18;
  }

  void onFrame(int tUs, double angleDeg, double envelope) {
    final t = tUs / 1e6;
    _t.add(t);
    _a.add(angleDeg);
    _e.add(envelope);
    while (_pending.isNotEmpty && t >= _pending.first.tEnd) {
      _resolve(_pending.removeAt(0));
    }
    if (_t.length > maxFrames) _drop(_t.length - maxFrames);
  }

  /// [score] false still advances the window (as in training) but gives no
  /// verdict: used for passive swings, which the model never learned.
  void onRepEvent(int tUs, double targetDeg, {bool score = true}) {
    final tEnd = tUs / 1e6 + kMlPostRollS;
    _pending.add(_Pending(tUs, tEnd, _lastEnd, targetDeg, score));
    _lastEnd = tEnd;
  }

  List<MlVerdict> takeVerdicts() {
    if (_ready.isEmpty) return const [];
    final out = List<MlVerdict>.of(_ready);
    _ready.clear();
    return out;
  }

  void _resolve(_Pending p) {
    if (p.score && p.target > 0) {
      final w = buildWindow(_t, _a, _e, p.tEnd, p.lastEnd);
      if (w != null) {
        final fx = repFeatures(w.angle, w.envelope, p.target);
        final proba = mlPredictProba(fx);
        var best = 0;
        for (var j = 1; j < proba.length; j++) {
          if (proba[j] > proba[best]) best = j;
        }
        _ready.add(MlVerdict(
          atUs: p.atUs,
          label: kMlClasses[best],
          confidence: proba[best],
          probabilities: {
            for (var j = 0; j < proba.length; j++) kMlClasses[j]: proba[j]
          },
          features: fx,
        ));
      }
    }
    // Frames up to this window's end are never needed again.
    var k = 0;
    while (k < _t.length && _t[k] <= p.tEnd) {
      k++;
    }
    _drop(math.max(0, k - 1));
  }

  void _drop(int k) {
    if (k <= 0) return;
    _t.removeRange(0, k);
    _a.removeRange(0, k);
    _e.removeRange(0, k);
  }
}
