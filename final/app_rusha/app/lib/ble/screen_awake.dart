import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:flutter/services.dart';

/// Keeps the phone's screen on while a sleeve (or demo) is connected.
///
/// Without this, an iPhone auto-locks after its idle timeout in the middle of
/// a set. iOS then suspends the app, the Bluetooth link drops, and the
/// Exercise screen stops updating. UIBackgroundModes / bluetooth-central is
/// deliberately not used (see platform/ios-Info.plist.patch.md), so keeping
/// the screen awake is the fix.
///
/// The native halves are a few lines each: ios/Runner/AppDelegate.swift sets
/// UIApplication.isIdleTimerDisabled, and android/.../MainActivity.kt sets
/// FLAG_KEEP_SCREEN_ON. In a browser or a test there is no native half, and
/// the call does nothing.
class ScreenAwake {
  ScreenAwake._();

  static const MethodChannel _channel = MethodChannel('rehabsense/screen_awake');
  static bool? _last;

  /// Turns keep-awake on or off. Repeated calls with the same value are free.
  static Future<void> set(bool on) async {
    if (kIsWeb || _last == on) return;
    _last = on;
    try {
      await _channel.invokeMethod<void>('set', on);
    } on MissingPluginException {
      // No native handler (desktop or a test): nothing to keep awake.
    } on PlatformException {
      // The platform refused. The app still works; the screen may lock.
    }
  }
}
