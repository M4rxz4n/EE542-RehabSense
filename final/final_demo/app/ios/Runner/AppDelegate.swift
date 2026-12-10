import Flutter
import UIKit

@main
@objc class AppDelegate: FlutterAppDelegate, FlutterImplicitEngineDelegate {
  /// Keeps the screen on while a sleeve is connected (lib/ble/screen_awake.dart).
  /// Without it the iPhone auto-locks mid-set, iOS suspends the app and the
  /// Bluetooth link drops.
  private var screenAwakeChannel: FlutterMethodChannel?

  override func application(
    _ application: UIApplication,
    didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]?
  ) -> Bool {
    return super.application(application, didFinishLaunchingWithOptions: launchOptions)
  }

  func didInitializeImplicitFlutterEngine(_ engineBridge: FlutterImplicitEngineBridge) {
    GeneratedPluginRegistrant.register(with: engineBridge.pluginRegistry)

    guard let registrar = engineBridge.pluginRegistry.registrar(forPlugin: "RehabSenseScreenAwake")
    else { return }
    let channel = FlutterMethodChannel(
      name: "rehabsense/screen_awake", binaryMessenger: registrar.messenger())
    channel.setMethodCallHandler { call, result in
      if call.method == "set", let on = call.arguments as? Bool {
        UIApplication.shared.isIdleTimerDisabled = on
        result(nil)
      } else {
        result(FlutterMethodNotImplemented)
      }
    }
    screenAwakeChannel = channel
  }
}
