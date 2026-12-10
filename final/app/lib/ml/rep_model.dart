// Runs the random forest exported in rep_model.g.dart.
//
// scikit-learn compares features as float32 against float64 thresholds and
// averages each tree's leaf class fractions. This does exactly the same, so
// the phone gives the same probabilities as Python (checked by
// test/ml_parity_test.dart).

import 'dart:typed_data';

import 'rep_model.g.dart';

List<double> mlPredictProba(List<double> features) {
  final x = Float32List.fromList(features);
  final nc = kMlClasses.length;
  final p = List<double>.filled(nc, 0);
  for (final t in kMlTrees) {
    var node = 0;
    while (t.feature[node] != -1) {
      node = x[t.feature[node]] <= t.threshold[node]
          ? t.left[node]
          : t.right[node];
    }
    for (var j = 0; j < nc; j++) {
      p[j] += t.value[node * nc + j];
    }
  }
  for (var j = 0; j < nc; j++) {
    p[j] /= kMlTrees.length;
  }
  return p;
}
