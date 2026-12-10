/// Which set the sleeve is on, whether it is resting, and whether the session
/// is over — as one immutable value, replaced whole.
///
/// Before this the app took the set number from the sleeve's `# LIVE` line,
/// which the sleeve prints only when asked (`i`), and the app asked once, on
/// connect. So the number was "1 of 3" for the whole session, the rest state
/// never turned on, the Exercise screen offered **Start set** during the rest
/// (which wiped the recording), and every pain/effort rating was filed under
/// set 1, overwriting the last.
///
/// Now every signal the sleeve gives about sets moves the position, and the
/// rules are:
///
/// - **The sleeve's own snapshot wins.** A `# LIVE` line is its state at that
///   moment and replaces everything.
/// - **Otherwise the set only moves forward** within a session. Nothing but a
///   `# LIVE` line, a `New session` line, or the app starting a new session
///   after the last one ended can take it back to set 1. A late, duplicated
///   or reordered line cannot.
/// - **Several independent signals** mark the same transition, so missing one
///   (the phone asleep, a dropped notification, the user on another tab)
///   does not leave the app behind: the set-complete event and its printed
///   line both start the rest; `Rep start! Set N`, `Set N: k of R`, the
///   auto-pause's `Carry on with set N`, and a counted rep arriving well
///   after the rest began all end it.
/// - **Done is sticky** until a new session starts.
///
/// Pure functions with no Flutter in them, so the tests drive them directly.
library;

/// Where the sleeve is in its sets.
class SetPosition {
  const SetPosition({
    this.set = 1,
    this.sets = 3,
    this.repsInSet = 0,
    this.resting = false,
    this.done = false,
    this.restSeconds,
    this.restStartedAt,
    this.confirmed = false,
  });

  /// 1-based, never above [sets] unless the sleeve says so.
  final int set;
  final int sets;

  /// Counted reps in this set, as far as the app has seen.
  final int repsInSet;
  final bool resting;
  final bool done;

  /// The rest the sleeve announced, and when the app saw it begin.
  final int? restSeconds;
  final DateTime? restStartedAt;

  /// True once the sleeve itself has reported its set (a `# LIVE` line or a
  /// printed set number), rather than this being the starting default.
  final bool confirmed;

  bool get isLastSet => set >= sets;

  /// When the rest should be over, if one is running and its length is known.
  DateTime? get restEndsAt {
    final start = restStartedAt;
    final secs = restSeconds;
    if (!resting || start == null || secs == null) return null;
    // The sleeve's countdown starts after a 1.5 s buzz.
    return start.add(Duration(milliseconds: secs * 1000 + 1500));
  }

  String get label => 'Set $set of $sets';

  SetPosition copyWith({
    int? set,
    int? sets,
    int? repsInSet,
    bool? resting,
    bool? done,
    int? restSeconds,
    DateTime? restStartedAt,
    bool clearRest = false,
    bool? confirmed,
  }) =>
      SetPosition(
        set: set ?? this.set,
        sets: sets ?? this.sets,
        repsInSet: repsInSet ?? this.repsInSet,
        resting: resting ?? this.resting,
        done: done ?? this.done,
        restSeconds: clearRest ? null : (restSeconds ?? this.restSeconds),
        restStartedAt: clearRest ? null : (restStartedAt ?? this.restStartedAt),
        confirmed: confirmed ?? this.confirmed,
      );

  @override
  bool operator ==(Object other) =>
      other is SetPosition &&
      other.set == set &&
      other.sets == sets &&
      other.repsInSet == repsInSet &&
      other.resting == resting &&
      other.done == done &&
      other.restSeconds == restSeconds &&
      other.restStartedAt == restStartedAt &&
      other.confirmed == confirmed;

  @override
  int get hashCode => Object.hash(set, sets, repsInSet, resting, done,
      restSeconds, restStartedAt, confirmed);

  @override
  String toString() => '$label${resting ? ' (resting)' : ''}'
      '${done ? ' (done)' : ''}, $repsInSet in set';
}

// The firmware's own printf formats (rehabsense_v9 rep.cpp, console.cpp,
// autopause.cpp); matched anywhere in the line so a prefix cannot hide them.
final _live = RegExp(r'#\s*LIVE\s+calibrated=\d+\s+set=(\d+)/(\d+)\s+'
    r'reps=\d+\s+partials=\d+\s+resting=(\d)\s+done=(\d)');
final _setComplete =
    RegExp(r'Set\s+(\d+)\s+of\s+(\d+)\s+complete\b(?:.*?Rest for\s+(\d+)\s*s)?');
final _repStart = RegExp(r'Rep start!\s*Set\s+(\d+)\s+of\s+(\d+)');
final _newSession = RegExp(r'New session:\s*set\s+1\s+of\s+(\d+)');
final _setProgress = RegExp(r'^#\s*Set\s+(\d+):\s*(\d+)\s+of\s+(\d+)');
final _carryOn = RegExp(r'Carry on with set\s+(\d+):\s*(\d+)\s+of\s+(\d+)');
final _params = RegExp(r'#\s*PARAMS\b.*?\bsets=(\d+)x(\d+)');

/// The rest countdown: bare seconds, one a second, and "Ready! 10". Nothing
/// else the sleeve prints is a bare number (calibration counts down inline,
/// "in 5... 4..."), so one of these means a rest is running whatever else was
/// missed.
final _restCountdown = RegExp(r'^(?:Ready!\s*)?(\d{1,3})$');

/// A counted rep this long after the rest began belongs to the next set. The
/// rest is at least 5 s plus a 1.5 s buzz, and a rep event that merely raced
/// its own set-complete line arrives within a few hundred milliseconds.
const Duration repAfterRestMeansNextSet = Duration(seconds: 4);

/// Start a new session: set 1, nothing done, keeping the set count.
SetPosition newSessionPosition(SetPosition p, {int? sets}) =>
    SetPosition(sets: sets ?? p.sets, confirmed: p.confirmed);

/// Move to [set] if that is forward; never backward.
SetPosition _forwardTo(SetPosition p, int set, {int? sets, int? repsInSet}) {
  final total = sets ?? p.sets;
  if (set > p.set) {
    return p.copyWith(
      set: set,
      sets: total,
      repsInSet: repsInSet ?? 0,
      resting: false,
      clearRest: true,
      confirmed: true,
    );
  }
  if (set == p.set) {
    return p.copyWith(
      sets: total,
      repsInSet: repsInSet != null && repsInSet > p.repsInSet
          ? repsInSet
          : p.repsInSet,
      confirmed: true,
    );
  }
  return p.copyWith(sets: total); // stale: ignore the number
}

/// Apply one printed line from the sleeve. Lines that say nothing about sets
/// return [p] itself.
SetPosition applySleeveLine(SetPosition p, String line, DateTime now) {
  final s = line.trim();
  if (s.isEmpty) return p;

  final live = _live.firstMatch(s);
  if (live != null) {
    final set = int.parse(live.group(1)!);
    final resting = live.group(3) == '1';
    final done = live.group(4) == '1';
    return SetPosition(
      set: set,
      sets: int.parse(live.group(2)!),
      repsInSet: set == p.set ? p.repsInSet : 0,
      resting: resting && !done,
      done: done,
      // Keep the rest timing if this is the same rest the app already saw.
      restSeconds: resting && p.resting && set == p.set ? p.restSeconds : null,
      restStartedAt:
          resting && p.resting && set == p.set ? p.restStartedAt : null,
      confirmed: true,
    );
  }

  final fresh = _newSession.firstMatch(s);
  if (fresh != null) {
    return newSessionPosition(p, sets: int.parse(fresh.group(1)!))
        .copyWith(confirmed: true);
  }

  if (s.contains('SESSION COMPLETE') ||
      s.contains('SESSION STOPPED') ||
      s.contains('[FT4]')) {
    if (p.done) return p;
    return p.copyWith(done: true, resting: false, clearRest: true);
  }

  final params = _params.firstMatch(s);
  if (params != null) {
    final sets = int.parse(params.group(1)!);
    return sets == p.sets ? p : p.copyWith(sets: sets);
  }

  if (p.done) return p; // nothing below can reopen a finished session

  final complete = _setComplete.firstMatch(s);
  if (complete != null) {
    final set = int.parse(complete.group(1)!);
    if (set < p.set) return p; // a stale echo of an earlier set
    final secs = int.tryParse(complete.group(3) ?? '');
    final alreadyThisRest = p.resting && p.set == set;
    return p.copyWith(
      set: set,
      sets: int.parse(complete.group(2)!),
      resting: true,
      restSeconds: secs ?? p.restSeconds,
      restStartedAt: alreadyThisRest ? p.restStartedAt ?? now : now,
      confirmed: true,
    );
  }

  final tick = _restCountdown.firstMatch(s);
  if (tick != null) {
    final left = int.parse(tick.group(1)!);
    if (left < 1 || left > 900) return p;
    // Re-anchor the rest so its end is known to the second, even when the
    // set-complete event and line were both missed.
    final started = now.subtract(Duration(
        milliseconds: ((p.restSeconds ?? left) - left) * 1000 + 1500));
    return p.copyWith(
      resting: true,
      restSeconds: p.restSeconds ?? left,
      restStartedAt: p.resting ? p.restStartedAt ?? started : started,
    );
  }

  final start = _repStart.firstMatch(s);
  if (start != null) {
    final set = int.parse(start.group(1)!);
    final sets = int.parse(start.group(2)!);
    final moved = _forwardTo(p, set, sets: sets);
    // "Rep start!" for the set already showing ends a rest that was running.
    return set >= p.set
        ? moved.copyWith(resting: false, clearRest: true)
        : moved;
  }

  final progress = _setProgress.firstMatch(s);
  if (progress != null) {
    final set = int.parse(progress.group(1)!);
    final done = int.parse(progress.group(2)!);
    // "Set N: k of R" is printed right after a counted rep, *before* the
    // sleeve decides whether that rep finished the set — it never ends a
    // rest by itself unless it names a later set.
    return _forwardTo(p, set, repsInSet: done);
  }

  final carry = _carryOn.firstMatch(s);
  if (carry != null) {
    return _forwardTo(p, int.parse(carry.group(1)!),
        repsInSet: int.parse(carry.group(2)!));
  }

  return p;
}

/// The sleeve's SET_COMPLETE event. [stopped] is the empty payload the
/// firmware sends when the app stopped the session.
SetPosition applySetComplete(SetPosition p,
    {required bool stopped, required DateTime now}) {
  if (p.done) return p;
  if (stopped || p.isLastSet) {
    return p.copyWith(done: true, resting: false, clearRest: true);
  }
  if (p.resting) return p; // the printed line got here first
  return p.copyWith(resting: true, restStartedAt: now);
}

/// A counted rep arrived. Normally it adds to this set; if a rest has been
/// running for a while, the rest must have ended without the app hearing
/// about it, and the rep is the first of the next set.
SetPosition applyCountedRep(SetPosition p, DateTime now) {
  if (p.done) return p;
  if (p.resting) {
    final started = p.restStartedAt;
    final overdue = started == null ||
        now.difference(started) >= repAfterRestMeansNextSet;
    if (!overdue) return p; // the set's own last rep, racing its set-complete
    return p.copyWith(
      set: p.isLastSet ? p.set : p.set + 1,
      repsInSet: 1,
      resting: false,
      clearRest: true,
    );
  }
  return p.copyWith(repsInSet: p.repsInSet + 1);
}
