/// The rest of the session viewer's Therapist tab: the patient bar, this
/// session's reps, the session history with notes, messages to the patient,
/// the suggested next prescription and the prescription form, the note for
/// the patient, the therapist's session notes, and the one-page report.
///
/// The logic lives in `session/therapist_tools.dart` and
/// `session/session_report.dart`; these are the widgets.
library;

import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:path_provider/path_provider.dart';

import '../bridge/clinician_server.dart';
import '../session/session_record.dart';
import '../session/session_report.dart';
import '../session/session_state.dart';
import '../session/session_store.dart';
import '../session/therapist_tools.dart';
import 'charts/chart_kit.dart';
import 'theme.dart';

/// The record the therapist's tools work on: the saved session being viewed,
/// or the live one. [withTrace] false skips copying the trace, which only
/// the report's charts need.
SessionRecord therapistRecord(
  SessionState state,
  SessionStore store, {
  SessionRecord? loaded,
  bool withTrace = true,
}) {
  if (loaded != null) return loaded;
  final r = state.buildRecord(
    patientId: store.currentPatientId,
    therapistNotes: store.currentSessionDraft,
  );
  if (!withTrace) r.trace.clear();
  return r;
}

TextStyle get _small => RehabText.body.copyWith(fontSize: 12.5);

// ── Patient bar ──────────────────────────────────────────────────────────

/// Whose session this is, and a way to switch. The viewer showed the same bar
/// on its Patient and Therapist tabs.
class TherapistPatientBar extends StatelessWidget {
  const TherapistPatientBar({super.key, required this.store});

  final SessionStore store;

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 10, 16, 2),
      child: Row(
        children: [
          const Icon(Icons.person_outline, size: 17, color: RehabColors.inkSoft),
          const SizedBox(width: 6),
          Expanded(
            child: Text('Patient: ${store.currentPatient.name}',
                style: RehabText.body.copyWith(color: RehabColors.ink)),
          ),
          PopupMenuButton<String>(
            tooltip: 'Switch patient',
            color: RehabColors.surfaceHigh,
            onSelected: store.selectPatient,
            itemBuilder: (context) => [
              for (final p in store.patients)
                PopupMenuItem(value: p.id, child: Text(p.name)),
            ],
            child: const Padding(
              padding: EdgeInsets.all(6),
              child: Text('Switch', style: TextStyle(color: RehabColors.actual)),
            ),
          ),
        ],
      ),
    );
  }
}

// ── This session's reps ──────────────────────────────────────────────────

/// Newest first, with the "why" one tap away — the viewer's compact rep list
/// on the Therapist tab. The full table and charts are on the Session tab.
class TherapistRepsCard extends StatefulWidget {
  const TherapistRepsCard({super.key, required this.state});

  final SessionState state;

  @override
  State<TherapistRepsCard> createState() => _TherapistRepsCardState();
}

class _TherapistRepsCardState extends State<TherapistRepsCard> {
  int? _openAtUs;

  @override
  Widget build(BuildContext context) {
    final rows = widget.state.repRows.reversed.take(20).toList();
    // Times from the start of the recording, as on the Session tab's charts.
    final t0 = widget.state.recordT0Us ??
        (widget.state.repRows.isEmpty ? 0 : widget.state.repRows.first.atUs);
    return ChartCard(
      title: "This session's reps",
      subtitle: 'Newest first. Tap a rep to see why it got its result.',
      child: rows.isEmpty
          ? Text('No reps yet.', style: _small)
          : Column(
              children: [
                for (final r in rows)
                  InkWell(
                    onTap: () => setState(
                        () => _openAtUs = _openAtUs == r.atUs ? null : r.atUs),
                    child: Padding(
                      padding: const EdgeInsets.symmetric(vertical: 6),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Row(
                            children: [
                              SizedBox(
                                  width: 28,
                                  child: Text(r.index?.toString() ?? '–',
                                      style: RehabText.numeric
                                          .copyWith(fontSize: 13))),
                              SizedBox(
                                  width: 46,
                                  child: Text(mmss((r.atUs - t0) / 1e6),
                                      style: _small)),
                              SizedBox(
                                  width: 44,
                                  child: Text('${r.peakAngleDeg.round()}°',
                                      style: _small)),
                              SizedBox(
                                  width: 50,
                                  child: Text(
                                      r.durationS > 0
                                          ? '${r.durationS.toStringAsFixed(1)} s'
                                          : '–',
                                      style: _small)),
                              SizedBox(
                                  width: 34,
                                  child: Text(r.score?.toString() ?? '–',
                                      style: RehabText.numeric
                                          .copyWith(fontSize: 13))),
                              Expanded(
                                child: Text(r.outcome.shortLabel,
                                    overflow: TextOverflow.ellipsis,
                                    style: _small.copyWith(
                                        color: r.counted && !r.flagged
                                            ? RehabColors.good
                                            : r.counted
                                                ? RehabColors.warn
                                                : RehabColors.bad)),
                              ),
                            ],
                          ),
                          if (_openAtUs == r.atUs)
                            Padding(
                              padding: const EdgeInsets.only(top: 6, left: 28),
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  for (final line in r.why)
                                    Text('· $line', style: _small),
                                  if (r.bicepsPercent != null)
                                    Text(
                                        '· Biceps working for '
                                        '${r.bicepsPercent!.round()}% of the lift.',
                                        style: _small.copyWith(
                                            color: RehabColors.muscle)),
                                ],
                              ),
                            ),
                        ],
                      ),
                    ),
                  ),
              ],
            ),
    );
  }
}

// ── Session history ──────────────────────────────────────────────────────

class TherapistHistoryCard extends StatefulWidget {
  const TherapistHistoryCard({super.key, required this.store});

  final SessionStore store;

  @override
  State<TherapistHistoryCard> createState() => _TherapistHistoryCardState();
}

class _TherapistHistoryCardState extends State<TherapistHistoryCard> {
  String? _message;

  Future<void> _copy() async {
    final series = widget.store.series;
    await Clipboard.setData(ClipboardData(text: historyCsv(series)));
    if (!mounted) return;
    setState(() => _message =
        'History copied as CSV: ${series.length} session${series.length == 1 ? '' : 's'}.');
  }

  @override
  Widget build(BuildContext context) {
    final sessions = widget.store.series.reversed.toList();
    return ChartCard(
      title: 'Session history',
      subtitle: 'Saved sessions for ${widget.store.currentPatient.name}, newest '
          'first, with your notes. Charts and comparisons are on Progress.',
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (sessions.isEmpty)
            Text('No saved sessions yet. Save one from the Session tab.',
                style: _small),
          for (final s in sessions.take(30))
            Container(
              width: double.infinity,
              padding: const EdgeInsets.symmetric(vertical: 7),
              decoration: const BoxDecoration(
                border: Border(
                    bottom: BorderSide(color: RehabColors.divider, width: 0.5)),
              ),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    '${s.dateLabel} ${s.timeLabel}'
                    '${s.note.isEmpty ? '' : ' · ${s.note}'}',
                    style: RehabText.body
                        .copyWith(fontSize: 13, color: RehabColors.ink),
                  ),
                  Text(
                    '${s.countedCount} reps · ${s.partialCount} partial · '
                    '${s.meanPeakDeg == null ? '–' : '${s.meanPeakDeg!.round()}°'} avg highest · '
                    '${s.controlledPaceFraction == null ? '–' : '${(s.controlledPaceFraction! * 100).round()}%'} on pace',
                    style: _small,
                  ),
                  if (s.therapistNotes.isNotEmpty)
                    Padding(
                      padding: const EdgeInsets.only(top: 3),
                      child: Text(s.therapistNotes,
                          style: _small.copyWith(color: RehabColors.inkFaint)),
                    ),
                ],
              ),
            ),
          const SizedBox(height: 10),
          Wrap(
            spacing: 10,
            crossAxisAlignment: WrapCrossAlignment.center,
            children: [
              OutlinedButton(
                onPressed: sessions.isEmpty ? null : _copy,
                child: const Text('Copy history (CSV)'),
              ),
              if (_message != null)
                Text(_message!, style: _small.copyWith(color: RehabColors.good)),
            ],
          ),
        ],
      ),
    );
  }
}

// ── Messages to the patient ──────────────────────────────────────────────

class PatientMessagesCard extends StatefulWidget {
  const PatientMessagesCard({super.key, required this.state});

  final SessionState state;

  @override
  State<PatientMessagesCard> createState() => _PatientMessagesCardState();
}

class _PatientMessagesCardState extends State<PatientMessagesCard> {
  final TextEditingController _text = TextEditingController();
  bool _buzz = true;

  @override
  void dispose() {
    _text.dispose();
    super.dispose();
  }

  void _send(String text) {
    unawaited(widget.state.sendPatientMessage(text, buzz: _buzz));
  }

  String _time(DateTime t) =>
      '${t.hour.toString().padLeft(2, '0')}:${t.minute.toString().padLeft(2, '0')}:'
      '${t.second.toString().padLeft(2, '0')}';

  @override
  Widget build(BuildContext context) {
    final state = widget.state;
    final suggestion = state.suggestedPatientMessage;
    final sent = state.patientMessages.reversed.take(10).toList();

    return ChartCard(
      title: 'Messages to the patient',
      subtitle: 'Shown in big type on the Exercise screen until the patient '
          'taps Got it.',
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (suggestion != null) ...[
            FilledButton.tonal(
              onPressed: () => _send(suggestion),
              child: Text('Suggested: $suggestion', textAlign: TextAlign.center),
            ),
            const SizedBox(height: 10),
          ],
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              for (final (label, text) in quickPatientMessages)
                ActionChip(
                  label: Text(label),
                  tooltip: text,
                  onPressed: () => _send(text),
                ),
            ],
          ),
          const SizedBox(height: 10),
          Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _text,
                  maxLength: patientMessageMaxChars,
                  textInputAction: TextInputAction.send,
                  decoration: const InputDecoration(
                    hintText: 'Type a message',
                    counterText: '',
                    isDense: true,
                  ),
                  onSubmitted: (v) {
                    _send(v);
                    _text.clear();
                  },
                ),
              ),
              const SizedBox(width: 8),
              FilledButton(
                onPressed: () {
                  _send(_text.text);
                  _text.clear();
                },
                child: const Text('Send'),
              ),
            ],
          ),
          SwitchListTile(
            contentPadding: EdgeInsets.zero,
            dense: true,
            value: _buzz,
            onChanged: (v) => setState(() => _buzz = v),
            title: Text("Tick the sleeve's motor too, so the patient looks up",
                style: _small),
          ),
          if (sent.isEmpty)
            Text('No messages yet.', style: _small)
          else
            for (final m in sent)
              Padding(
                padding: const EdgeInsets.only(bottom: 3),
                child: Text(
                  '${_time(m.sentAt)}  ${m.text} · '
                  '${m.acknowledged ? 'seen by the patient' : 'sent'}',
                  style: _small.copyWith(
                      color: m.acknowledged
                          ? RehabColors.good
                          : RehabColors.inkSoft),
                ),
              ),
        ],
      ),
    );
  }
}

// ── Suggested next prescription, and the prescription form ───────────────

/// One card in the viewer was two: the suggestion fills the form below it.
/// Kept in one widget here so "Accept" can reach the form's fields.
class PrescriptionPlanCard extends StatefulWidget {
  const PrescriptionPlanCard({
    super.key,
    required this.state,
    required this.store,
    this.loaded,
  });

  final SessionState state;
  final SessionStore store;
  final SessionRecord? loaded;

  @override
  State<PrescriptionPlanCard> createState() => _PrescriptionPlanCardState();
}

class _PrescriptionPlanCardState extends State<PrescriptionPlanCard> {
  late final Map<String, TextEditingController> _f = {
    for (final k in _keys) k: TextEditingController(),
  };
  final Set<String> _dirty = {};
  bool _lockTarget = false;
  String? _message;
  bool _sending = false;

  PrescriptionSuggestion? _cached;
  String _cacheKey = '';

  static const _keys = ['reps', 'sets', 'rest', 'target', 'tmin', 'tmax'];
  static const _labels = {
    'reps': 'Reps per set',
    'sets': 'Sets',
    'rest': 'Rest between sets (s)',
    'target': 'Full-bend target (°)',
    'tmin': 'Ideal rep time, from (s)',
    'tmax': 'Ideal rep time, to (s)',
  };

  @override
  void initState() {
    super.initState();
    _fill(widget.state.currentPrescription, markDirty: false);
  }

  @override
  void didUpdateWidget(PrescriptionPlanCard old) {
    super.didUpdateWidget(old);
    // Follow what the sleeve reports, except in fields being edited.
    final p = widget.state.currentPrescription;
    final values = _values(p);
    for (final k in _keys) {
      if (!_dirty.contains(k) && _f[k]!.text != values[k]) _f[k]!.text = values[k]!;
    }
  }

  @override
  void dispose() {
    for (final c in _f.values) {
      c.dispose();
    }
    super.dispose();
  }

  Map<String, String> _values(Prescription p) => {
        'reps': '${p.repTarget}',
        'sets': '${p.setCount}',
        'rest': '${p.restSeconds}',
        'target': '${p.targetDeg}',
        'tmin': Prescription.formatSeconds(p.tempoMinS),
        'tmax': Prescription.formatSeconds(p.tempoMaxS),
      };

  void _fill(Prescription p, {required bool markDirty}) {
    final v = _values(p);
    for (final k in _keys) {
      _f[k]!.text = v[k]!;
      if (markDirty) _dirty.add(k);
    }
  }

  /// The form as a prescription, or null with [_message] saying which field.
  Prescription? _read() {
    final now = widget.state.currentPrescription;
    int? i(String k) => int.tryParse(_f[k]!.text.trim());
    double? d(String k) => double.tryParse(_f[k]!.text.trim());
    for (final k in _keys) {
      if (d(k) == null) {
        setState(() => _message = '"${_labels[k]}" needs a number.');
        return null;
      }
    }
    final p = now
        .copyWith(
          repTarget: i('reps') ?? d('reps')!.round(),
          setCount: i('sets') ?? d('sets')!.round(),
          restSeconds: i('rest') ?? d('rest')!.round(),
          targetDeg: i('target') ?? d('target')!.round(),
          tempoMinS: d('tmin'),
          tempoMaxS: d('tmax'),
        )
        .clamped();
    final problem = p.problem;
    if (problem != null) {
      setState(() => _message = problem);
      return null;
    }
    return p;
  }

  Future<void> _send() async {
    final p = _read();
    if (p == null) return;
    if (!widget.state.linkState.isLive) {
      setState(() => _message = 'Connect the sleeve first.');
      return;
    }
    setState(() => _sending = true);
    final ok = await widget.state.sendPrescription(p, lockTarget: _lockTarget);
    if (!mounted) return;
    setState(() {
      _sending = false;
      if (ok) {
        _dirty.clear();
        _fill(p, markDirty: false);
      }
      _message = ok
          ? 'Sent. Applies from the next rep; the sleeve confirms in a moment.'
              '${_lockTarget ? ' Target locked through calibration.' : ''}'
          : 'Could not send. Is the sleeve still connected?';
    });
  }

  void _accept(PrescriptionSuggestion s, {required bool send}) {
    setState(() {
      _fill(s.next, markDirty: true);
      _message = send
          ? null
          : 'Filled in the prescription below (highlighted). Press Send to '
              'sleeve when ready.';
    });
    if (send) unawaited(_send());
  }

  PrescriptionSuggestion _suggestion() {
    final s = widget.state;
    final key = widget.loaded != null
        ? 'saved:${widget.loaded!.id}'
        : '${s.repRows.length}|${s.ratings.length}|${s.fatigueStops}|'
            '${s.messages.length}|${s.currentPrescription.hashCode}';
    if (key != _cacheKey || _cached == null) {
      final r = therapistRecord(s, widget.store,
          loaded: widget.loaded, withTrace: false);
      _cached = suggestNextPrescription(
          r,
          widget.loaded != null
              ? Prescription.fromConfig(widget.loaded!.config)
              : s.currentPrescription);
      _cacheKey = key;
    }
    return _cached!;
  }

  Widget _sugRow(String label, String now, String next, String why) {
    final changed = now != next;
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 5),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Expanded(
                  flex: 4,
                  child: Text(label,
                      style: RehabText.body.copyWith(fontSize: 13))),
              Expanded(flex: 3, child: Text(now, style: _small)),
              Expanded(
                flex: 3,
                child: Text(
                  changed ? '$next ${_arrow(now, next)}' : next,
                  style: _small.copyWith(
                    color: changed ? RehabColors.actual : RehabColors.inkSoft,
                    fontWeight: changed ? FontWeight.w700 : FontWeight.w400,
                  ),
                ),
              ),
            ],
          ),
          Text(why, style: _small.copyWith(color: RehabColors.inkFaint)),
        ],
      ),
    );
  }

  String _arrow(String now, String next) {
    final a = double.tryParse(now.replaceAll(RegExp(r'[^0-9.]'), ''));
    final b = double.tryParse(next.replaceAll(RegExp(r'[^0-9.]'), ''));
    if (a == null || b == null) return '';
    return b > a ? '▲' : '▼';
  }

  @override
  Widget build(BuildContext context) {
    final s = _suggestion();
    final n = s.next, p = s.now;
    final live = widget.state.linkState.isLive;

    return Column(
      children: [
        ChartCard(
          title: 'Suggested next prescription',
          subtitle: widget.loaded != null
              ? 'Worked out from the saved session being viewed.'
              : "Worked out from this session: the sleeve's own target "
                  'adjustment [AT2], reps completed, scores, fatigue and the '
                  "patient's pain and effort. Nothing changes until you accept it.",
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              _sugRow('Reps per set', '${p.repTarget}', '${n.repTarget}',
                  s.why['reps'] ?? ''),
              _sugRow('Sets', '${p.setCount}', '${n.setCount}', s.why['sets'] ?? ''),
              _sugRow('Rest between sets', '${p.restSeconds} s',
                  '${n.restSeconds} s', s.why['rest'] ?? ''),
              _sugRow('Full-bend target', '${p.targetDeg}°', '${n.targetDeg}°',
                  s.why['target'] ?? ''),
              _sugRow('Ideal rep time', p.tempoLabel, n.tempoLabel,
                  s.why['tempo'] ?? ''),
              const SizedBox(height: 8),
              Wrap(
                spacing: 8,
                runSpacing: 8,
                children: [
                  OutlinedButton(
                    onPressed: () => _accept(s, send: false),
                    child: const Text('Accept: fill in the prescription'),
                  ),
                  FilledButton(
                    onPressed: live && !_sending ? () => _accept(s, send: true) : null,
                    child: const Text('Accept and send to the sleeve'),
                  ),
                ],
              ),
            ],
          ),
        ),
        ChartCard(
          title: 'Prescription',
          subtitle: 'Sent to the sleeve; applies from the next rep. More '
              'settings are under Settings in the menu.',
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              for (final k in _keys)
                Padding(
                  padding: const EdgeInsets.only(bottom: 8),
                  child: Row(
                    children: [
                      Expanded(
                          flex: 3,
                          child: Text(_labels[k]!,
                              style: RehabText.body.copyWith(fontSize: 13))),
                      Expanded(
                        flex: 2,
                        child: TextField(
                          controller: _f[k],
                          keyboardType: const TextInputType.numberWithOptions(
                              decimal: true),
                          textAlign: TextAlign.end,
                          style: TextStyle(
                              color: _dirty.contains(k)
                                  ? RehabColors.warn
                                  : RehabColors.ink),
                          decoration: const InputDecoration(isDense: true),
                          onChanged: (_) => setState(() => _dirty.add(k)),
                        ),
                      ),
                    ],
                  ),
                ),
              CheckboxListTile(
                contentPadding: EdgeInsets.zero,
                dense: true,
                controlAffinity: ListTileControlAffinity.leading,
                value: _lockTarget,
                onChanged: (v) => setState(() => _lockTarget = v ?? false),
                title: Text(
                    'Keep this target after calibration (same as typing t<deg>)',
                    style: _small),
              ),
              Wrap(
                spacing: 8,
                runSpacing: 8,
                children: [
                  FilledButton(
                    onPressed: live && !_sending ? _send : null,
                    child: const Text('Send to sleeve'),
                  ),
                  OutlinedButton(
                    onPressed: () => setState(() {
                      _dirty.clear();
                      _fill(widget.state.currentPrescription, markDirty: false);
                      _message = null;
                    }),
                    child: const Text('Reset to what the sleeve has'),
                  ),
                ],
              ),
              const SizedBox(height: 6),
              Text(
                _message ??
                    (live
                        ? 'The sleeve has: ${p.repTarget} reps × ${p.setCount} sets, '
                            'rest ${p.restSeconds} s, target ${p.targetDeg}°, '
                            'ideal ${p.tempoLabel}.'
                        : 'Connect the sleeve to send a prescription.'),
                style: _small,
              ),
            ],
          ),
        ),
      ],
    );
  }
}

// ── Note for the patient, and the therapist's session notes ──────────────

class PatientNoteCard extends StatefulWidget {
  const PatientNoteCard({super.key, required this.state, required this.store});

  final SessionState state;
  final SessionStore store;

  @override
  State<PatientNoteCard> createState() => _PatientNoteCardState();
}

class _PatientNoteCardState extends State<PatientNoteCard> {
  late final TextEditingController _c =
      TextEditingController(text: widget.store.currentPatientNote);
  late String _patientId = widget.store.currentPatientId;

  @override
  void didUpdateWidget(PatientNoteCard old) {
    super.didUpdateWidget(old);
    final note = widget.store.currentPatientNote;
    if (widget.store.currentPatientId != _patientId) {
      _patientId = widget.store.currentPatientId;
      _c.text = note;
    } else if (_c.text.isEmpty && note.isNotEmpty) {
      // The notes file finished loading after this card was built.
      _c.text = note;
    }
  }

  @override
  void dispose() {
    _c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return ChartCard(
      title: 'Note for the patient',
      subtitle: 'Shown at the top of the Exercise screen. Kept on this phone '
          'for ${widget.store.currentPatient.name}.',
      child: TextField(
        controller: _c,
        maxLength: 300,
        minLines: 2,
        maxLines: 4,
        decoration: const InputDecoration(
          hintText: 'e.g. Sit tall today and take your time.',
        ),
        onChanged: (v) {
          widget.store.setPatientNote(_patientId, v);
          widget.state.setPatientNote(v.trim());
        },
      ),
    );
  }
}

class SessionNotesCard extends StatefulWidget {
  const SessionNotesCard({super.key, required this.store});

  final SessionStore store;

  @override
  State<SessionNotesCard> createState() => _SessionNotesCardState();
}

class _SessionNotesCardState extends State<SessionNotesCard> {
  late final TextEditingController _c =
      TextEditingController(text: widget.store.currentSessionDraft);
  late String _patientId = widget.store.currentPatientId;
  String? _message;

  @override
  void didUpdateWidget(SessionNotesCard old) {
    super.didUpdateWidget(old);
    final draft = widget.store.currentSessionDraft;
    if (widget.store.currentPatientId != _patientId) {
      _patientId = widget.store.currentPatientId;
      _c.text = draft;
    } else if (_c.text.isEmpty && draft.isNotEmpty) {
      // The notes file finished loading after this card was built.
      _c.text = draft;
    } else if (draft.isEmpty && _c.text.trim().isNotEmpty) {
      // Saved with the session and cleared for the next one.
      _c.clear();
      _message = 'Saved with the session. Cleared for the next one.';
    }
  }

  @override
  void dispose() {
    _c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return ChartCard(
      title: 'Session notes (therapist)',
      subtitle: 'Your clinical notes for this session. Saved with the session '
          'when you save it to progress, shown in the history and the report. '
          'Not shown to the patient.',
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          TextField(
            controller: _c,
            maxLength: 2000,
            minLines: 3,
            maxLines: 8,
            decoration: const InputDecoration(
              hintText: 'e.g. Shoulder hiking on the last 3 reps of set 2. '
                  'Reduce target to 85° next time.',
            ),
            onChanged: (v) {
              widget.store.setSessionDraft(_patientId, v);
              if (_message != null) setState(() => _message = null);
            },
          ),
          Text(
            _message ??
                'Draft kept on this phone until the session is saved.',
            style: _small,
          ),
        ],
      ),
    );
  }
}

// ── The report ───────────────────────────────────────────────────────────

class SessionReportCard extends StatefulWidget {
  const SessionReportCard({
    super.key,
    required this.state,
    required this.store,
    required this.server,
    this.loaded,
  });

  final SessionState state;
  final SessionStore store;
  final ClinicianServer server;
  final SessionRecord? loaded;

  @override
  State<SessionReportCard> createState() => _SessionReportCardState();
}

class _SessionReportCardState extends State<SessionReportCard> {
  String? _message;
  List<String> _urls = const [];
  bool _busy = false;

  SessionRecord _record() =>
      therapistRecord(widget.state, widget.store, loaded: widget.loaded);

  String _build() {
    final r = _record();
    final html = buildSessionReport(
      r,
      patientName: widget.store.patients
          .firstWhere((p) => p.id == r.patientId,
              orElse: () => widget.store.currentPatient)
          .name,
      patientNote: widget.store.patientNoteFor(r.patientId),
      alerts: widget.loaded == null ? widget.state.alerts : const [],
      prescription:
          widget.loaded == null ? widget.state.currentPrescription : null,
    );
    widget.state.reportHtml = html;
    return html;
  }

  bool get _empty =>
      widget.loaded == null && widget.state.repRows.isEmpty &&
      widget.state.record.isEmpty;

  Future<void> _laptop() async {
    if (_empty) {
      _nothing();
      return;
    }
    setState(() => _busy = true);
    _build();
    final ok = await widget.server.start();
    if (!mounted) return;
    setState(() {
      _busy = false;
      _urls = ok
          ? [for (final a in widget.server.addresses) '$a/report']
          : const [];
      _message = _urls.isEmpty
          ? 'Could not start the page server. Is the phone on Wi-Fi?'
          : 'On a laptop on the same Wi-Fi, open '
              '${_urls.length == 1 ? 'this address' : 'one of these addresses (the Wi-Fi one)'}'
              ', then Print or save as PDF.';
    });
  }

  Future<void> _save() async {
    if (_empty) {
      _nothing();
      return;
    }
    setState(() => _busy = true);
    try {
      final html = _build();
      final docs = await getApplicationDocumentsDirectory();
      final dir = Directory('${docs.path}/rehabsense/reports');
      if (!await dir.exists()) await dir.create(recursive: true);
      final f = File('${dir.path}/${reportFileName(_record())}');
      await f.writeAsString(html, flush: true);
      if (!mounted) return;
      final name = f.uri.pathSegments.last;
      setState(() => _message = Platform.isIOS
          ? 'Saved $name. Open it in the Files app: On My iPhone → '
              'RehabSense → rehabsense → reports. From there it can be '
              'shared, AirDropped or printed.'
          : 'Saved as ${f.path}');
    } catch (e) {
      if (!mounted) return;
      setState(() => _message = 'Could not save the report: $e');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _copy() async {
    if (_empty) {
      _nothing();
      return;
    }
    await Clipboard.setData(ClipboardData(text: _build()));
    if (!mounted) return;
    setState(() => _message =
        'Report copied as HTML. Paste it into a file ending .html and open it '
        'in any browser to print.');
  }

  void _nothing() =>
      setState(() => _message = 'Record a session, or open a saved one, first.');

  @override
  Widget build(BuildContext context) {
    return ChartCard(
      title: 'Session report',
      subtitle: 'One page for the patient\'s file: totals, prescription and '
          'performance, flags, charts, every rep with its score, the '
          'suggested next prescription and your notes.'
          '${widget.loaded != null ? ' For the saved session being viewed.' : ''}',
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              FilledButton.icon(
                onPressed: _busy ? null : _laptop,
                icon: const Icon(Icons.laptop, size: 17),
                label: const Text('Print from a laptop'),
              ),
              OutlinedButton(
                onPressed: _busy ? null : _save,
                child: const Text('Save on this phone'),
              ),
              OutlinedButton(
                onPressed: _busy ? null : _copy,
                child: const Text('Copy as HTML'),
              ),
            ],
          ),
          if (_urls.isNotEmpty) const SizedBox(height: 8),
          for (final u in _urls)
            SelectableText(u,
                style: RehabText.numeric
                    .copyWith(fontSize: 15, color: RehabColors.actual)),
          if (_message != null) ...[
            const SizedBox(height: 6),
            Text(_message!, style: _small),
          ],
        ],
      ),
    );
  }
}

/// The dashboard's "How to read this page": a plain-language glossary for
/// whoever is looking over the therapist's shoulder. Folded by default; the
/// numbers in it are the thresholds of the session on screen, so they match
/// the dashed lines on the charts.
class HowToReadCard extends StatelessWidget {
  const HowToReadCard({super.key, required this.config});

  final SessionConfigSnapshot config;

  @override
  Widget build(BuildContext context) {
    String deg(double v) => '${v.round()}°';
    final relaxed = config.muscleOnPercent;
    final entries = <(String, String)>[
      (
        'Elbow angle',
        'How far the elbow is bent, from two motion sensors on the upper arm '
            'and forearm. 0° is a straight arm; about 90° is the forearm at a '
            'right angle.'
      ),
      (
        'Biceps effort',
        'Muscle activity from the EMG electrodes, as a percentage of the '
            'hardest squeeze recorded during calibration. 100% is that '
            'squeeze${relaxed == null ? '' : '; under ${relaxed.round()}% the '
                'muscle counts as relaxed'}.'
      ),
      (
        'Rep',
        'One curl. It starts when the elbow rises past '
            '${deg(config.startAngleDeg)}, counts only if it reaches '
            '${deg(config.peakAngleDeg)} (80% of the '
            '${deg(config.targetAngleDeg)} target), and ends when the arm '
            'drops back below ${deg(config.finishAngleDeg)}.'
      ),
      (
        'Partial rep',
        'A curl that started but stopped short of '
            '${deg(config.peakAngleDeg)}. It is shown but not counted.'
      ),
      (
        'Lift, hold, lower',
        'The three parts of a rep. A controlled curl takes about 2 s to lift, '
            '1 s held near the top and 3 s to lower. The pace band for this '
            'session is ${Prescription.formatSeconds(config.tempoMinS)}–'
            '${Prescription.formatSeconds(config.tempoMaxS)} s per rep; a '
            'therapist may '
            'set a different one.'
      ),
      (
        'Flagged rep',
        'Counted, but with something worth a look: too fast, the upper arm '
            'moving, swinging, or the arm dropped on the way down. A lift '
            'made without the biceps working is not counted at all.'
      ),
      (
        'Fatigue',
        'From the EMG: as a muscle tires its signal shifts to lower '
            'frequencies. The sleeve stops the set early when that trend '
            'crosses its limit.'
      ),
      (
        'Fault',
        'A moment where a motion sensor failed to answer. Readings during a '
            'fault are unreliable.'
      ),
      (
        'ML verdict',
        'A second opinion on each rep from the on-sleeve classifier. It runs '
            'in shadow mode: shown for comparison, never used to count.'
      ),
      (
        'Colours',
        'Green is on target, orange needs attention, red is a problem.'
      ),
    ];

    return Card(
      margin: const EdgeInsets.fromLTRB(16, 6, 16, 6),
      color: RehabColors.surface,
      clipBehavior: Clip.antiAlias,
      child: ExpansionTile(
        leading: const Icon(Icons.help_outline, size: 20),
        title: const Text('How to read this page'),
        subtitle: Text(
          'What the sleeve measures and when a movement counts as a rep.',
          style: RehabText.body.copyWith(fontSize: 12),
        ),
        childrenPadding: const EdgeInsets.fromLTRB(16, 0, 16, 14),
        expandedCrossAxisAlignment: CrossAxisAlignment.start,
        children: [
          for (final (term, meaning) in entries)
            Padding(
              padding: const EdgeInsets.only(top: 8),
              child: Text.rich(
                TextSpan(children: [
                  TextSpan(
                    text: '$term  ',
                    style: const TextStyle(
                      fontWeight: FontWeight.w600,
                      color: RehabColors.ink,
                    ),
                  ),
                  TextSpan(text: meaning, style: RehabText.body),
                ]),
              ),
            ),
        ],
      ),
    );
  }
}
