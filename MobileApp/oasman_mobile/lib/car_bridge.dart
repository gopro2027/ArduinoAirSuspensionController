import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'ble_manager.dart';
import 'models/appSettings.dart';
import 'provider/unit_provider.dart' show barPerPsi;

/// Feeds the Android Auto screen (OasCarAppService.kt) and runs its preset taps through [BLEManager].
class CarBridge {
  CarBridge(this._ble) {
    _channel.setMethodCallHandler(_onCall);
    _ble.addListener(_push);
    _push();
  }

  static const _channel = MethodChannel('dev.oasman.oasman_mobile/car');
  final BLEManager _ble;

  /// Whether Android Auto lists the app (on by default). Android only.
  static Future<bool> isEnabled() async =>
      await _channel.invokeMethod<bool>('isEnabled') ?? true;

  static Future<void> setEnabled(bool on) =>
      _channel.invokeMethod('setEnabled', on);
  Map<String, Object>? _lastState;

  String get _unit => globalSettings?.units == 'Bar' ? 'bar' : 'psi';

  String _pressure(String key) {
    final raw = int.tryParse(_ble.pressureValues[key] ?? '');
    if (raw == null) return '-';
    if (_ble.heightSensorMode && key != 'tankPressure') return '$raw%'; // height %, same as header.dart
    return _unit == 'bar' ? (raw * barPerPsi).toStringAsFixed(1) : '$raw';
  }

  void _push() {
    final connected = _ble.isConnected();
    final paired = (globalSettings?.pairedManifoldId ?? '').isNotEmpty;
    final demo = _ble.demoMode ? ' (demo)' : '';
    final state = <String, Object>{
      'connected': connected,
      'paired': paired,
      'status': !connected
          ? (paired ? 'Not connected' : 'No manifold paired')
          : _ble.adjustmentInProgress
              ? 'Adjusting$demo'
              : 'Connected$demo',
      if (connected)
        'pressures': 'FL ${_pressure('frontLeft')}  FR ${_pressure('frontRight')}  '
            'RL ${_pressure('rearLeft')}  RR ${_pressure('rearRight')}',
      if (connected) 'tank': 'Tank ${_pressure('tankPressure')} $_unit',
    };
    if (mapEquals(state, _lastState)) return;
    _lastState = state;
    _channel.invokeMethod('state', state).ignore();
  }

  /// Returns an error message for the car to toast, or null on success.
  Future<String?> _onCall(MethodCall call) async {
    switch (call.method) {
      case 'loadPreset':
        final preset = call.arguments as int;
        if (!_ble.isConnected()) return 'Not connected';
        if (_ble.isDriveLockActive) return 'Disabled, driving';
        await _ble.sendRestCommand(_ble.buildRestPacket(
            BTOasIdentifier.AIRUPQUICK, [BLEInt(preset - 1)]));
        return null;
      case 'reconnect':
        if (_ble.isConnected()) return 'Already connected';
        _ble.startScan(); // connects when the paired manifold shows up; no-op if a scan is running
        return null;
      default:
        throw MissingPluginException();
    }
  }
}
