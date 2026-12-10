// The ML tab: what the on-phone model thinks of each rep, next to what the
// sleeve decided. The sleeve's count stays the official one; the model is a
// second opinion, trained on the team's recorded sessions.
//
// MlLiveCard is also shown on the Therapist tab, so a therapist gets the
// latest prediction and a line of feedback without switching tabs.

import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../ml/ml_compare.dart';
import '../ml/ml_scorer.dart';
import '../ml/rep_model.g.dart';
import '../session/rep_log.dart';
import '../session/session_state.dart';
import 'charts/chart_kit.dart';
import 'charts/time_series.dart';
import 'theme.dart';

Color mlLabelColour(String l) => switch (l) {
      'clean' => RehabColors.good,
      'form_flagged' => RehabColors.warn,
      'low_biceps' => RehabColors.muscle,
      'partial_range' => RehabColors.hold,
      _ => RehabColors.inkSoft,
    };

class MlScreen extends StatelessWidget {
  const MlScreen({super.key, required this.state});

  final SessionState state;

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: state,
      builder: (context, _) {
        final s = MlSummary.of(state.repRows, state.mlByAtUs);
        return SafeArea(
          child: ListView(
            padding: const EdgeInsets.only(bottom: 28),
            children: [
              MlLiveCard(summary: s, title: 'Latest rep'),
              _MlSignals(state: state, summary: s),
              _Totals(summary: s),
              _RepList(summary: s),
              const _AboutModel(),
            ],
          ),
        );
      },
    );
  }
}

/// Latest verdict, how sure the model is, agreement with the sleeve, and a
/// line of feedback. Used on the ML tab and the Therapist tab.
class MlLiveCard extends StatelessWidget {
  const MlLiveCard({super.key, required this.summary, this.title = 'ML, live'});

  final MlSummary summary;
  final String title;

  @override
  Widget build(BuildContext context) {
    final p = summary.latest;
    if (p == null) {
      return ChartCard(
        title: title,
        child: const ChartEmpty(
          message: 'Each rep gets a prediction half a second after the sleeve '
              'counts it. Start a set to see them here.',
          icon: Icons.psychology_outlined,
        ),
      );
    }
    final v = p.verdict;
    final colour = mlLabelColour(v.label);
    final agree = summary.agreement;
    final fb = summary.feedback();
    return ChartCard(
      title: title,
      subtitle: 'The model\'s call on the most recent rep, beside the '
          'sleeve\'s. The sleeve\'s count is the official one.',
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.end,
            children: [
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    const Text('ML', style: RehabText.label),
                    const SizedBox(height: 4),
                    Text(mlLabelName(v.label),
                        style: RehabText.big.copyWith(color: colour)),
                    Text('${(v.confidence * 100).toStringAsFixed(0)}% sure',
                        style: RehabText.body
                            .copyWith(color: RehabColors.inkSoft)),
                  ],
                ),
              ),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    const Text('SLEEVE', style: RehabText.label),
                    const SizedBox(height: 4),
                    Text(p.row.outcome.shortLabel,
                        style: RehabText.body.copyWith(fontSize: 16)),
                    Text(
                      switch (p.agrees) {
                        true => '✓ Agrees',
                        false => '≠ Disagrees',
                        null => '',
                      },
                      style: RehabText.body.copyWith(
                          color: p.agrees == false
                              ? RehabColors.warn
                              : RehabColors.actual),
                    ),
                  ],
                ),
              ),
            ],
          ),
          const SizedBox(height: 14),
          for (var j = 0; j < kMlClasses.length; j++)
            _ProbBar(
              label: mlLabelName(kMlClasses[j]),
              value: v.probabilities[kMlClasses[j]] ?? 0,
              colour: mlLabelColour(kMlClasses[j]),
            ),
          const SizedBox(height: 10),
          const Text('WHAT HAPPENED IN THIS REP', style: RehabText.label),
          const SizedBox(height: 5),
          if (v.advice.isEmpty)
            Text(v.reason, style: RehabText.body.copyWith(fontSize: 13))
          else
            for (final a in v.advice)
              Padding(
                padding: const EdgeInsets.only(bottom: 4),
                child: Text('\u2022 ${a.instruction}',
                    style: RehabText.body.copyWith(fontSize: 13)),
              ),
          if (fb != null) ...[
            const SizedBox(height: 12),
            Container(
              width: double.infinity,
              padding: const EdgeInsets.all(11),
              decoration: BoxDecoration(
                color: RehabColors.surfaceHigh,
                borderRadius: BorderRadius.circular(9),
              ),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  const Text('WHAT TO DO NEXT', style: RehabText.label),
                  const SizedBox(height: 5),
                  Text(fb, style: RehabText.body.copyWith(fontSize: 13)),
                ],
              ),
            ),
          ],
          const SizedBox(height: 10),
          Text(
            '${summary.scored} reps scored'
            '${agree == null ? '' : ' · agrees with the sleeve on '
                '${(agree * 100).toStringAsFixed(0)}%'}',
            style: RehabText.body
                .copyWith(fontSize: 12, color: RehabColors.inkFaint),
          ),
        ],
      ),
    );
  }
}

class _ProbBar extends StatelessWidget {
  const _ProbBar(
      {required this.label, required this.value, required this.colour});

  final String label;
  final double value;
  final Color colour;

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 3),
      child: Row(
        children: [
          SizedBox(
            width: 140,
            child: Text(label,
                overflow: TextOverflow.ellipsis,
                style: RehabText.body.copyWith(fontSize: 12.5)),
          ),
          Expanded(
            child: ClipRRect(
              borderRadius: BorderRadius.circular(4),
              child: LinearProgressIndicator(
                value: value.clamp(0.0, 1.0),
                minHeight: 8,
                backgroundColor: RehabColors.surfaceHigh,
                valueColor: AlwaysStoppedAnimation(colour),
              ),
            ),
          ),
          SizedBox(
            width: 44,
            child: Text('${(value * 100).toStringAsFixed(0)}%',
                textAlign: TextAlign.right,
                style: RehabText.body
                    .copyWith(fontSize: 12, color: RehabColors.inkSoft)),
          ),
        ],
      ),
    );
  }
}

class _Totals extends StatelessWidget {
  const _Totals({required this.summary});

  final MlSummary summary;

  @override
  Widget build(BuildContext context) {
    if (summary.scored == 0) return const SizedBox.shrink();
    return ChartCard(
      title: 'This session, by the model',
      subtitle: 'How many reps the model put in each group.',
      child: Column(
        children: [
          for (final l in kMlLabelOrder)
            _ProbBar(
              label: mlLabelName(l),
              value: summary.countMl(l) / summary.scored,
              colour: mlLabelColour(l),
            ),
        ],
      ),
    );
  }
}

class _RepList extends StatelessWidget {
  const _RepList({required this.summary});

  final MlSummary summary;

  @override
  Widget build(BuildContext context) {
    if (summary.scored == 0) return const SizedBox.shrink();
    final rows = summary.pairs.reversed.toList();
    Widget cell(String s, double w) =>
        SizedBox(width: w, child: Text(s, style: RehabText.label));
    return ChartCard(
      title: 'Every rep: sleeve and model',
      subtitle: 'Newest first. ✓ the model agrees with the sleeve, '
          '≠ it does not.',
      child: Column(
        children: [
          Container(
            padding: const EdgeInsets.symmetric(vertical: 7),
            decoration: const BoxDecoration(
              border: Border(bottom: BorderSide(color: RehabColors.divider)),
            ),
            child: Row(
              children: [
                cell('#', 30),
                const Expanded(child: Text('SLEEVE', style: RehabText.label)),
                const Expanded(child: Text('ML', style: RehabText.label)),
                cell('SURE', 44),
                cell('', 22),
              ],
            ),
          ),
          for (final p in rows)
            Container(
              padding: const EdgeInsets.symmetric(vertical: 8),
              decoration: const BoxDecoration(
                border: Border(
                    bottom: BorderSide(color: RehabColors.divider, width: 0.5)),
              ),
              child: Row(
                children: [
                  SizedBox(
                    width: 30,
                    child: Text(p.row.index?.toString() ?? '–',
                        style: RehabText.numeric.copyWith(fontSize: 13.5)),
                  ),
                  Expanded(
                    child: Text(p.row.outcome.shortLabel,
                        overflow: TextOverflow.ellipsis,
                        style: RehabText.body.copyWith(fontSize: 12.5)),
                  ),
                  Expanded(
                    child: Text(p.verdict.tag,
                        overflow: TextOverflow.ellipsis,
                        style: RehabText.body.copyWith(
                            fontSize: 12.5,
                            color: mlLabelColour(p.verdict.label))),
                  ),
                  SizedBox(
                    width: 44,
                    child: Text(
                        '${(p.verdict.confidence * 100).toStringAsFixed(0)}%',
                        style: RehabText.body.copyWith(
                            fontSize: 12, color: RehabColors.inkSoft)),
                  ),
                  SizedBox(
                    width: 22,
                    child: Text(
                      switch (p.agrees) {
                        true => '✓',
                        false => '≠',
                        null => '',
                      },
                      style: RehabText.body.copyWith(
                          color: p.agrees == false
                              ? RehabColors.warn
                              : RehabColors.actual),
                    ),
                  ),
                ],
              ),
            ),
        ],
      ),
    );
  }
}

class _AboutModel extends StatelessWidget {
  const _AboutModel();

  @override
  Widget build(BuildContext context) {
    return ChartCard(
      title: 'About the model',
      child: Text(
        'A random forest ($kMlModelVersion) that runs on this phone. It reads '
        '17 measurements of each rep from the elbow angle and the biceps '
        'signal, and was trained on 185 reps from the team\'s 8 recorded '
        'sessions. On sessions it had not seen, it matched the sleeve\'s '
        'decision on about 4 reps in 5. Treat it as a second opinion, not a '
        'diagnosis.',
        style: RehabText.body.copyWith(fontSize: 12.5, color: RehabColors.inkSoft),
      ),
    );
  }
}


/// Elbow angle and biceps effort on one time axis, with a lane underneath
/// showing each rep's label from the sleeve and from the model, and the
/// disagreements shaded. The live version of the report figure.
class _MlSignals extends StatefulWidget {
  const _MlSignals({required this.state, required this.summary});

  final SessionState state;
  final MlSummary summary;

  @override
  State<_MlSignals> createState() => _MlSignalsState();
}

class _MlSignalsState extends State<_MlSignals> {
  static const double spanS = 30;
  TimeWindow? _window;

  TimeWindow _windowFor(double total) {
    final w = _window;
    if (w == null) {
      final from = math.max(0.0, total - spanS);
      return TimeWindow(from, math.max(from + 1, total));
    }
    if (w.fromS > total) return TimeWindow(math.max(0, total - w.spanS), total);
    return w;
  }

  @override
  Widget build(BuildContext context) {
    final st = widget.state;
    final trace = st.record;
    if (trace.length < 2) return const SizedBox.shrink();
    final total = math.max(1.0, trace.last.tMs / 1000);
    final window = _windowFor(total);
    final t0 = st.recordT0Us;
    void onWindow(TimeWindow w) => setState(() => _window = w);

    return ChartCard(
      title: 'Signals with the sleeve\'s and the model\'s call',
      subtitle: 'The last 30 seconds; drag sideways to look back. Each rep is '
          'labelled by the sleeve (top lane) and the model (bottom lane). '
          'Shaded: they disagree.',
      legend: [
        for (final l in kMlLabelOrder)
          LegendItem(mlLabelName(l), mlLabelColour(l)),
      ],
      child: Column(
        children: [
          TraceChart(
            samples: trace,
            window: window,
            onWindow: onWindow,
            value: (x) => x.angleDeg,
            color: ChartPalette.series[0],
            yMax: math.max(st.effectiveTargetDeg * 1.25, 120),
            yLabel: (x) => '${x.toStringAsFixed(0)}\u00b0',
            tooltipUnit: '\u00b0',
            reps: st.repRows,
            repT0Us: t0,
            thresholds: [
              (st.effectivePeakDeg, RehabColors.good, 'counts above'),
            ],
            showTimeAxis: false,
            height: 150,
          ),
          const SizedBox(height: 6),
          TraceChart(
            samples: trace,
            window: window,
            onWindow: onWindow,
            value: (x) => x.envelopePercent,
            color: ChartPalette.series[1],
            yMax: 150,
            yLabel: (x) => '${x.toStringAsFixed(0)}%',
            tooltipUnit: '%',
            reps: st.repRows,
            repT0Us: t0,
            shadeActivation: true,
            showTimeAxis: false,
            height: 120,
          ),
          const SizedBox(height: 4),
          SizedBox(
            height: 74,
            width: double.infinity,
            child: CustomPaint(
              painter: _LanePainter(
                rows: st.repRows,
                ml: st.mlByAtUs,
                window: window,
                t0Us: t0 ?? (st.repRows.isEmpty ? 0 : st.repRows.first.atUs),
                scored: widget.summary.scored,
              ),
            ),
          ),
        ],
      ),
    );
  }
}

class _LanePainter extends CustomPainter {
  _LanePainter({
    required this.rows,
    required this.ml,
    required this.window,
    required this.t0Us,
    required this.scored,
  });

  final List<RepRow> rows;
  final Map<int, MlVerdict> ml;
  final TimeWindow window;
  final int t0Us;
  final int scored;

  static (String, Color) _sleeve(RepOutcome o) => switch (o) {
        RepOutcome.onTarget => ('Good', RehabColors.good),
        RepOutcome.countedPaceOff => ('Good', RehabColors.good),
        RepOutcome.flagged => ('Form', RehabColors.warn),
        RepOutcome.partial => ('Bend more', RehabColors.hold),
        RepOutcome.passive => ('No biceps', RehabColors.bad),
      };

  static String _short(String l) => switch (l) {
        'clean' => 'Good',
        'form_flagged' => 'Form',
        'low_biceps' => 'Biceps',
        'partial_range' => 'Bend more',
        _ => l,
      };

  @override
  void paint(Canvas canvas, Size size) {
    final frame = ChartFrame.of(size,
        xMin: window.fromS, xMax: window.toS, yMin: 0, yMax: 1, bottom: 4);
    final plot = frame.plot;
    final ySleeve = plot.top + plot.height * 0.28;
    final yMl = plot.top + plot.height * 0.78;
    paintChartLabel(canvas, 'Sleeve', Offset(4, ySleeve - 6), size: 10);
    paintChartLabel(canvas, 'ML', Offset(4, yMl - 6), size: 10);
    final line = Paint()
      ..color = RehabColors.divider
      ..strokeWidth = 0.6;
    canvas.drawLine(Offset(plot.left, ySleeve), Offset(plot.right, ySleeve), line);
    canvas.drawLine(Offset(plot.left, yMl), Offset(plot.right, yMl), line);

    final visible = [
      for (final r in rows)
        if (window.contains((r.atUs - t0Us) / 1e6)) r
    ];
    final roomy = plot.width / math.max(1, visible.length) > 44;
    final spacious = plot.width / math.max(1, visible.length) > 90;
    for (final r in visible) {
      final x = frame.x.px((r.atUs - t0Us) / 1e6);
      final v = ml[r.atUs];
      final (sName, sCol) = _sleeve(r.outcome);
      if (v != null) {
        final ok = mlAgrees(r.outcome, v.label);
        if (ok == false) {
          canvas.drawRect(
              Rect.fromLTRB(x - 16, plot.top, x + 16, plot.bottom),
              Paint()..color = RehabColors.bad.withValues(alpha: 0.12));
        }
      }
      canvas.drawLine(Offset(x, plot.top), Offset(x, plot.bottom),
          Paint()
            ..color = RehabColors.inkFaint.withValues(alpha: 0.35)
            ..strokeWidth = 0.8);
      canvas.drawCircle(Offset(x, ySleeve), 5.5, Paint()..color = RehabColors.surface);
      canvas.drawCircle(Offset(x, ySleeve), 4.5, Paint()..color = sCol);
      if (roomy) {
        paintChartLabel(canvas, sName, Offset(x, ySleeve - 18),
            centre: true, color: RehabColors.inkSoft, size: 9.5);
      }
      if (v != null) {
        final label = v.label;
        final c = mlLabelColour(label);
        final rect = Rect.fromCenter(center: Offset(x, yMl), width: 9, height: 9);
        canvas.drawRect(rect.inflate(1), Paint()..color = RehabColors.surface);
        canvas.drawRect(rect, Paint()..color = c);
        if (roomy) {
          final text = (spacious && label != 'clean') ? v.tag : _short(label);
          paintChartLabel(canvas, text, Offset(x, yMl + 8),
              centre: true, color: RehabColors.inkSoft, size: 9.5);
        }
      }
    }
  }

  @override
  bool shouldRepaint(_LanePainter old) =>
      old.rows.length != rows.length ||
      old.scored != scored ||
      old.window.fromS != window.fromS ||
      old.window.toS != window.toS;
}
