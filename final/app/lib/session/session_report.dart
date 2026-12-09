/// The one-page session report from the viewer's Therapist tab: totals,
/// prescription and performance, flags, charts, every rep with its score, the
/// alerts, the suggested next prescription and the therapist's notes, ready
/// to print or save as PDF from any browser.
///
/// A port of the viewer's buildReport(). The viewer drew its charts on a
/// canvas and embedded PNGs; a phone has no canvas outside a widget tree, so
/// the charts here are inline SVG, which prints just as sharply and keeps the
/// report a single self-contained HTML file.
library;

import 'dart:math' as math;

import '../protocol/enums.dart';
import 'rep_log.dart';
import 'session_record.dart';
import 'therapist_tools.dart';

String _esc(String s) => s
    .replaceAll('&', '&amp;')
    .replaceAll('<', '&lt;')
    .replaceAll('>', '&gt;')
    .replaceAll('"', '&quot;');

String _two(int v) => v.toString().padLeft(2, '0');

String _date(DateTime d) => '${d.year}-${_two(d.month)}-${_two(d.day)}';

String _dateTime(DateTime d) =>
    '${_date(d)} ${_two(d.hour)}:${_two(d.minute)}';

String _mmss(double s) {
  final t = s.isFinite && s > 0 ? s.round() : 0;
  return '${t ~/ 60}:${_two(t % 60)}';
}

/// A time series as an SVG polyline, with optional dashed reference lines.
String _svgSeries(
  List<(double, double)> pts, {
  required double xMax,
  required double yMax,
  required String colour,
  List<(double, String)> refs = const [],
  String yUnit = '',
  String xLabel = '',
}) {
  const w = 1000.0, h = 200.0, l = 48.0, r = 10.0, t = 10.0, b = 26.0;
  final pw = w - l - r, ph = h - t - b;
  double x(double v) => l + (xMax <= 0 ? 0 : v / xMax) * pw;
  double y(double v) => t + ph - (v.clamp(0, yMax) / yMax) * ph;
  final out = StringBuffer(
      '<svg viewBox="0 0 $w $h" xmlns="http://www.w3.org/2000/svg" '
      'font-family="sans-serif" font-size="12">'
      '<rect width="$w" height="$h" fill="#fff"/>');
  for (var k = 0; k <= 3; k++) {
    final v = yMax * k / 3;
    out.write('<line x1="$l" x2="${w - r}" y1="${y(v).toStringAsFixed(1)}" '
        'y2="${y(v).toStringAsFixed(1)}" stroke="#E9EDF2"/>'
        '<text x="${l - 6}" y="${(y(v) + 4).toStringAsFixed(1)}" '
        'text-anchor="end" fill="#5A6577">${v.round()}$yUnit</text>');
  }
  for (final (v, c) in refs) {
    out.write('<line x1="$l" x2="${w - r}" y1="${y(v).toStringAsFixed(1)}" '
        'y2="${y(v).toStringAsFixed(1)}" stroke="$c" stroke-dasharray="6 5"/>');
  }
  if (pts.length > 1) {
    // Thinned to at most ~1,500 points: more is invisible at print size.
    final step = math.max(1, pts.length ~/ 1500);
    final buf = StringBuffer();
    for (var i = 0; i < pts.length; i += step) {
      final p = pts[i];
      buf.write('${x(p.$1).toStringAsFixed(1)},${y(p.$2).toStringAsFixed(1)} ');
    }
    out.write('<polyline fill="none" stroke="$colour" stroke-width="1.6" '
        'points="${buf.toString().trim()}"/>');
  }
  if (xLabel.isNotEmpty) {
    out.write('<text x="${w - r}" y="${h - 6}" text-anchor="end" '
        'fill="#5A6577">$xLabel</text>');
  }
  out.write('</svg>');
  return out.toString();
}

/// The fatigue comparison against the session's first reps, one point per
/// counted rep that carried an [FT1] line.
String _svgFatigue(List<FatigueSnapshot> f) {
  const w = 1000.0, h = 200.0, l = 48.0, r = 10.0, t = 10.0, b = 26.0;
  final pw = w - l - r, ph = h - t - b;
  const yMax = 250.0;
  double x(int i) => l + (f.length <= 1 ? 0 : i / (f.length - 1)) * pw;
  double y(double v) => t + ph - (v.clamp(0, yMax) / yMax) * ph;
  String line(double Function(FatigueSnapshot) pick, String c) {
    final pts = [
      for (var i = 0; i < f.length; i++)
        '${x(i).toStringAsFixed(1)},${y(pick(f[i])).toStringAsFixed(1)}'
    ].join(' ');
    return '<polyline fill="none" stroke="$c" stroke-width="1.8" points="$pts"/>';
  }

  String ref(double v, String c) =>
      '<line x1="$l" x2="${w - r}" y1="${y(v).toStringAsFixed(1)}" '
      'y2="${y(v).toStringAsFixed(1)}" stroke="$c" stroke-dasharray="6 5"/>';
  return '<svg viewBox="0 0 $w $h" xmlns="http://www.w3.org/2000/svg" '
      'font-family="sans-serif" font-size="12"><rect width="$w" height="$h" fill="#fff"/>'
      '${ref(100.0, '#9AA4B2')}'
      '${ref(FatigueSnapshot.rangeThresholdPercent, '#2C58CF')}'
      '${ref(FatigueSnapshot.effortThresholdPercent, '#0F7F8C')}'
      '${ref(FatigueSnapshot.timeThresholdPercent, '#B8860B')}'
      '${line((s) => s.rangePercent, '#2C58CF')}'
      '${line((s) => s.effortPercent, '#0F7F8C')}'
      '${line((s) => s.timePercent, '#B8860B')}'
      '<text x="${l - 6}" y="${(y(100) + 4).toStringAsFixed(1)}" text-anchor="end" '
      'fill="#5A6577">100%</text></svg>';
}

/// Build the report.
///
/// [prescription] is what the sleeve is running now (or ran); it defaults to
/// the settings recorded with the session. [alerts] are the Therapist tab's
/// live alerts and only make sense for the live session.
String buildSessionReport(
  SessionRecord r, {
  required String patientName,
  String patientNote = '',
  List<String> alerts = const [],
  Prescription? prescription,
  DateTime? generatedAt,
}) {
  final st = SessionStats.of(r);
  final p = prescription ?? Prescription.fromConfig(r.config);
  final perf = performanceRows(r, p);
  final flags = flagTiles(r);
  final suggestion = suggestNextPrescription(r, p);
  final now = generatedAt ?? DateTime.now();
  final e = _esc;

  final seconds = r.trace.isEmpty ? 0.0 : r.trace.last.tMs / 1000;
  final angle = [for (final s in r.trace) (s.tMs / 1000, s.angleDeg)];
  final effort = [for (final s in r.trace) (s.tMs / 1000, s.envelopePercent)];
  final fatigue = [
    for (final row in r.reps)
      if (row.counted && row.fatigue != null) row.fatigue!
  ];
  final anyMl = r.reps.any((x) => x.ml != null);
  // Rep times from the start of the recording, as on the app's charts.
  final t0 = r.traceT0Us ?? (r.reps.isEmpty ? 0 : r.reps.first.atUs);

  final repRows = StringBuffer();
  for (final row in r.reps) {
    final time = _mmss((row.atUs - t0) / 1e6);
    if (row.counted) {
      repRows.write('<tr><td>${row.setNumber ?? ''}</td><td>${row.index ?? ''}</td>'
          '<td>$time</td><td>${row.peakAngleDeg.round()}°</td>'
          '<td>${row.durationS.toStringAsFixed(1)} s</td>'
          '<td>${row.romPercent ?? ''}</td><td>${e(row.tempoText ?? '')}</td>'
          '<td>${e(compNames(row.compFlags).join(', '))}</td>'
          '<td><b>${row.score ?? '–'}</b></td><td>${e(row.outcome.label)}</td>'
          '${anyMl ? '<td>${e(row.ml == null ? '' : '${row.ml!.displayLabel} ${row.ml!.confidencePercent.round()}%${row.ml!.agree ? '' : ' (differs)'}')}</td>' : ''}'
          '</tr>');
    } else {
      final why = row.outcome == RepOutcome.passive
          ? 'Not counted: biceps ${row.bicepsPercent?.round() ?? '–'}%'
          : 'Partial';
      repRows.write('<tr class="p"><td>${row.setNumber ?? ''}</td><td>–</td>'
          '<td>$time</td><td>${row.peakAngleDeg.round()}°</td>'
          '<td colspan="5"></td><td>${e(why)}</td>${anyMl ? '<td></td>' : ''}</tr>');
    }
  }

  String sugRow(String label, String key, String nowV, String nextV) {
    final changed = nowV != nextV;
    return '<tr><td>$label</td><td>$nowV</td>'
        '<td${changed ? ' class="ch"' : ''}>$nextV</td>'
        '<td>${e(suggestion.why[key] ?? '')}</td></tr>';
  }

  final n = suggestion.next;
  final source = switch (r.source) {
    SessionSource.live => 'recorded from the sleeve',
    SessionSource.replay => 'imported Serial Monitor log',
    SessionSource.demo => 'DEMO: synthetic data, not a patient',
  };

  return '''<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>RehabSense session report</title><style>
@page{size:letter;margin:14mm} body{font:12px/1.45 -apple-system,"Segoe UI",Helvetica,Arial,sans-serif;color:#16202B;margin:0 auto;max-width:190mm;padding:12px}
h1{font-size:20px;margin:0 0 2px} h2{font-size:13px;margin:14px 0 6px;text-transform:uppercase;letter-spacing:.06em;color:#5A6577}
.meta{color:#5A6577} table{width:100%;border-collapse:collapse} th,td{text-align:left;padding:3px 6px;border-bottom:1px solid #E9EDF2;vertical-align:top}
th{font-size:10px;text-transform:uppercase;letter-spacing:.06em;color:#5A6577} .tiles td{text-align:center;border:1px solid #E9EDF2} .tiles b{font-size:16px}
svg{width:100%;height:auto;border:1px solid #E9EDF2} tr.p td{color:#B23A2E} td.ch{font-weight:700;color:#2C58CF}
.notes{white-space:pre-wrap;border:1px solid #E9EDF2;padding:8px;border-radius:4px;min-height:40px}
.sig{margin-top:18px;display:flex;gap:40px} .sig div{flex:1;border-top:1px solid #16202B;padding-top:4px;color:#5A6577} .noprint{margin-bottom:10px}
.legend span{margin-right:14px} @media print{.noprint{display:none}}</style></head><body>
<div class="noprint"><button onclick="print()">Print or save as PDF</button></div>
<h1>RehabSense session report</h1>
<div class="meta">Patient: ${e(patientName)}</div>
<div class="meta">${e(_dateTime(r.startedAt))}${r.note.isNotEmpty ? ' · ${e(r.note)}' : ''} · ${e(source)} · length ${_mmss(seconds > 0 ? seconds : r.duration.inSeconds.toDouble())} · generated ${e(_dateTime(now))}</div>
${patientNote.isNotEmpty ? '<div class="meta">Note to the patient: ${e(patientNote)}</div>' : ''}
<h2>Summary</h2><table class="tiles"><tr><td><b>${st.counted}</b><br>reps counted</td><td><b>${st.notCounted}</b><br>partial / not counted</td><td><b>${st.meanPeakDeg == null ? '–' : '${st.meanPeakDeg!.round()}°'}</b><br>average highest angle</td><td><b>${st.meanScore ?? '–'}</b><br>average score</td><td><b>${st.onPacePercent == null ? '–' : '${st.onPacePercent}%'}</b><br>reps on pace</td><td><b>${st.flagged}</b><br>flagged reps</td></tr></table>
<h2>Prescription and performance</h2><table><tr><th>Measure</th><th>Prescribed</th><th>This session</th><th></th></tr>${perf.map((x) => '<tr><td>${e(x.measure)}</td><td>${e(x.prescribed)}</td><td>${e(x.achieved)}</td><td>${e(x.verdict)}</td></tr>').join()}</table>
<h2>Form and safety flags</h2><table class="tiles"><tr>${flags.map((f) => '<td><b>${f.$2}</b><br>${e(f.$1)}</td>').join()}</tr></table>
${angle.length > 1 ? '<h2>Elbow angle (dashed: the angle a rep must pass, ${r.config.peakAngleDeg.round()}°)</h2>${_svgSeries(angle, xMax: seconds, yMax: 150, colour: '#2C58CF', refs: [(r.config.peakAngleDeg, '#2C58CF')], yUnit: '°', xLabel: '${_mmss(seconds)} total')}' : ''}
${effort.length > 1 ? '<h2>Biceps effort, % of the calibration squeeze</h2>${_svgSeries(effort, xMax: seconds, yMax: 150, colour: '#0F7F8C', refs: [(100.0, '#9AA4B2')], yUnit: '%')}' : ''}
${fatigue.length > 1 ? '<h2>Fatigue trend against the first reps</h2><div class="legend meta"><span style="color:#2C58CF">Range</span><span style="color:#0F7F8C">Effort per degree</span><span style="color:#B8860B">Rep time</span>dashed: where the sleeve counts a sign</div>${_svgFatigue(fatigue)}' : ''}
${r.ratings.isNotEmpty ? '<h2>Pain and effort reported by the patient (0–10)</h2><table><tr><th>Set</th><th>Pain</th><th>Effort</th></tr>${r.ratings.map((x) => '<tr><td>${x.setNumber}</td><td>${x.pain ?? '–'}</td><td>${x.effort ?? '–'}</td></tr>').join()}</table>' : ''}
${alerts.isNotEmpty ? '<h2>Alerts</h2><ul>${alerts.map((a) => '<li>${e(a)}</li>').join()}</ul>' : ''}
<h2>Suggested next prescription</h2><table><tr><th>Setting</th><th>Now</th><th>Suggested</th><th>Why</th></tr>
${sugRow('Reps per set', 'reps', '${p.repTarget}', '${n.repTarget}')}
${sugRow('Sets', 'sets', '${p.setCount}', '${n.setCount}')}
${sugRow('Rest between sets', 'rest', '${p.restSeconds} s', '${n.restSeconds} s')}
${sugRow('Full-bend target', 'target', '${p.targetDeg}°', '${n.targetDeg}°')}
${sugRow('Ideal rep time', 'tempo', p.tempoLabel, n.tempoLabel)}</table>
<h2>Every rep</h2><table><tr><th>Set</th><th>Rep</th><th>Time</th><th>Highest</th><th>Duration</th><th>Range</th><th>Tempo</th><th>Flags</th><th>Score</th><th>Result</th>${anyMl ? '<th>ML (shadow)</th>' : ''}</tr>${repRows.isEmpty ? '<tr><td colspan="10">No reps.</td></tr>' : repRows}</table>
<h2>Therapist notes</h2><div class="notes">${e(r.therapistNotes)}</div>
<div class="sig"><div>Therapist</div><div>Date</div></div>
</body></html>''';
}

/// A file name for the report, e.g. `rehabsense-report-2026-12-08.html`.
String reportFileName(SessionRecord r) =>
    'rehabsense-report-${_date(r.startedAt)}.html';
