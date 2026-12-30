import 'dart:async';
import 'dart:math' as math;

import 'ble_manager.dart';
import 'pages/buttons.dart' show SOLENOID_INDEX;

/// Pretend manifold behind [BLEManager.startDemo]: takes the app's packets and answers with the real ones.
class DemoManifold {
  DemoManifold({required this.onStatus, required this.onRest}) {
    _timer = Timer.periodic(const Duration(milliseconds: 250), (_) => _tick());
    _sendStatus();
  }

  final void Function(List<int> packet) onStatus;
  final void Function(List<int> packet) onRest;
  late final Timer _timer;

  /// Mirrors the VALVECONTROL characteristic.
  int valves = 0;

  // Corner order FP, RP, FD, RD.
  final List<int> _wheels = [60, 45, 60, 45];
  List<int>? _goal;
  final List<List<int>> _presets = [
    [5, 5, 5, 5],
    [40, 30, 40, 30],
    [60, 45, 60, 45],
    [75, 60, 75, 60],
    [90, 75, 90, 75],
  ];
  double _tank = 150;
  bool _compressorOn = false;

  /// ConfigValuesPacket args, same layout as BLEManager.saveConfigToManifold().
  List<int> _config = List<int>.filled(btoasArgsSize, 0)
    ..[0] = 15 // systemShutoffTimeM
    ..[4] = (1 << ConfigFlagsBit.CONFIG_MAINTAIN_PRESSURE) |
        (1 << ConfigFlagsBit.CONFIG_EBRAKE_CONNECTED)
    ..[8] = 232 // pressureSensorMax 1000, little endian
    ..[9] = 3
    ..[12] = 120 // bagMaxPressure
    ..[13] = 120 // compressorOnPSI
    ..[14] = 150 // compressorOffPSI
    ..[17] = 1 // RF buttons A-D
    ..[18] = 2
    ..[19] = 3
    ..[22] = 5 // compressorCrankOffset
    ..[26] = 1; // auxPulseDuration

  void dispose() => _timer.cancel();

  void handleRest(List<int> packet) {
    switch (packet[0] | (packet[1] << 8)) {
      case BTOasIdentifier.GETCONFIGVALUES:
        if (packet[4 + 15] != 0) {
          _config = packet.sublist(4, btoasPacketSize)..[15] = 0;
        }
        onRest(_packet(BTOasIdentifier.GETCONFIGVALUES, _config));
      case BTOasIdentifier.PRESETREPORT:
        final index = packet[12];
        onRest(_packet(BTOasIdentifier.PRESETREPORT,
            [for (final v in [..._presets[index], index]) ..._u16(v)]));
      case BTOasIdentifier.AIRUPQUICK:
        _goal = [for (final v in _presets[packet[4]]) math.min(v, _config[12])];
      case BTOasIdentifier.SAVECURRENTPRESSURESTOPROFILE:
        _presets[packet[4]] = List.of(_wheels);
      case BTOasIdentifier.COMPRESSORSTATUS:
        _compressorOn = packet[4] != 0;
      case BTOasIdentifier.UPDATESTATUSREQUEST:
        onRest(_packet(BTOasIdentifier.UPDATESTATUSREQUEST, 'Demo'.codeUnits));
    }
  }

  void _tick() {
    const inBits = [
      SOLENOID_INDEX.FRONT_PASSENGER_IN,
      SOLENOID_INDEX.REAR_PASSENGER_IN,
      SOLENOID_INDEX.FRONT_DRIVER_IN,
      SOLENOID_INDEX.REAR_DRIVER_IN,
    ];
    const outBits = [
      SOLENOID_INDEX.FRONT_PASSENGER_OUT,
      SOLENOID_INDEX.REAR_PASSENGER_OUT,
      SOLENOID_INDEX.FRONT_DRIVER_OUT,
      SOLENOID_INDEX.REAR_DRIVER_OUT,
    ];
    if (valves != 0) _goal = null;
    for (var i = 0; i < 4; i++) {
      var step = 0;
      if (_goal != null) step = (_goal![i] - _wheels[i]).clamp(-3, 3);
      if (valves & (1 << inBits[i].index) != 0) step += 3;
      if (valves & (1 << outBits[i].index) != 0) step -= 3;
      final before = _wheels[i];
      _wheels[i] = (before + step).clamp(0, math.min(_config[12], _tank.toInt()));
      _tank -= math.max(0, _wheels[i] - before) / 8;
    }
    if (_goal != null && [0, 1, 2, 3].every((i) => _wheels[i] == _goal![i])) {
      _goal = null;
    }

    if (_tank < _config[13]) _compressorOn = true;
    if (_tank >= _config[14]) _compressorOn = false;
    if (_compressorOn) _tank += 0.5;
    _sendStatus();
  }

  void _sendStatus() {
    final bits = (_compressorOn ? 1 << StatusPacketBittset.COMPRESSOR_STATUS_ON : 0) |
        (_goal != null ? 1 << StatusPacketBittset.ADJUSTMENT_IN_PROGRESS : 0) |
        (1 << StatusPacketBittset.ACC_STATUS_ON) |
        (1 << StatusPacketBittset.EBRAKE_STATUS_ON) |
        (1 << StatusPacketBittset.VEHICLE_STABLE) |
        (1 << StatusPacketBittset.VEHICLE_PARKED);
    // Same order as StatusPacketLayout.
    onStatus(_packet(BTOasIdentifier.STATUSREPORT, [
      for (final v in [..._wheels, _tank.toInt()]) ..._u16(v),
      100, 0, // AI percentage, reserved
      ..._u16(bits), 0, 0,
      ..._u16(12600), // battery mV
    ]));
  }

  static List<int> _u16(int v) => [v & 0xFF, v >> 8];

  static List<int> _packet(int cmd, List<int> args) =>
      List<int>.filled(btoasPacketSize, 0)
        ..[0] = cmd
        ..setAll(4, args);
}
