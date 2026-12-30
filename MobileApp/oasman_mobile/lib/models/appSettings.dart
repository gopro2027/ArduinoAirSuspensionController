import 'package:shared_preferences/shared_preferences.dart';


class AppSettings {
  String uploadedPicture = '';
  String units = 'Psi';
  String passkeyText = '202777';
  String pairedManifoldId = '';

  /// When true the BLE scan is unfiltered (every advertising device is listed)
  /// instead of only devices advertising the OASMan service UUID. Some Android
  /// devices never report the advertised service UUIDs, so the filtered scan
  /// finds nothing for them.
  bool showAllBluetoothDevices = false;

  /// "Disable control when ebrake off", app-local like the Wireless_Controller's dsblCtrlDrive pref.
  bool disableControlDriving = false;
  static const String disableControlDrivingKey = '_disableControlDriving';

  /// Demo mode is on (BLEManager.startDemo). Saved so Android Auto starts in it too.
  bool demoMode = false;
  static const String demoModeKey = '_demoMode';

  /// Selected colour theme, stored as the `ThemePreset.id` (matches the
  /// Wireless_Controller's `ThemePreset` enum values). See lib/theme/app_theme.dart.
  int themePreset = defaultThemePreset;

  /// SharedPreferences key + default for [themePreset]; 1 is Plump Purple,
  /// the shade the app shipped with.
  static const String themePresetKey = '_themePreset';
  static const int defaultThemePreset = 1;

  AppSettings({
    required this.units,
    required this.passkeyText,
    required this.uploadedPicture,
    required this.pairedManifoldId,
    required this.showAllBluetoothDevices,
    required this.themePreset,
    this.disableControlDriving = false,
    this.demoMode = false,
  });

  factory AppSettings.fromPrefs(SharedPreferences prefs) {
    print("factory app's settings");
    return AppSettings(
      units : prefs.getString('_units') ?? 'Psi',
      passkeyText : prefs.getString('_passkeyText') ?? '202777',
      uploadedPicture: prefs.getString('uploaded_image') ?? '',
      pairedManifoldId: prefs.getString('_pairedManifoldId') ?? '',
      showAllBluetoothDevices:
          prefs.getBool('_showAllBluetoothDevices') ?? false,
      themePreset: prefs.getInt(themePresetKey) ?? defaultThemePreset,
      disableControlDriving: prefs.getBool(disableControlDrivingKey) ?? false,
      demoMode: prefs.getBool(demoModeKey) ?? false,
    );
  }
}

AppSettings? globalSettings;

// Helper to load settings
Future<void> loadGlobalSettings() async {
  final prefs = await SharedPreferences.getInstance();
  print("load app's settings");
  globalSettings = AppSettings(
      units : prefs.getString('_units') ?? 'Psi',
      passkeyText : prefs.getString('_passkeyText') ?? '202777',
      uploadedPicture: prefs.getString('uploaded_image') ?? '',
      pairedManifoldId: prefs.getString('_pairedManifoldId') ?? '',
      showAllBluetoothDevices:
          prefs.getBool('_showAllBluetoothDevices') ?? false,
      themePreset: prefs.getInt(AppSettings.themePresetKey) ??
          AppSettings.defaultThemePreset,
      disableControlDriving:
          prefs.getBool(AppSettings.disableControlDrivingKey) ?? false,
      demoMode: prefs.getBool(AppSettings.demoModeKey) ?? false,
  );
}
