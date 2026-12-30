import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:provider/provider.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'package:oasman_mobile/ble_manager.dart';
import 'package:oasman_mobile/car_bridge.dart';
import 'package:oasman_mobile/models/appSettings.dart';
import 'package:oasman_mobile/pages/buttons.dart';

/// Demo mode is how Google's Play reviewers use the app without a manifold, on the phone and in Android Auto.
void main() {
  const carChannel = MethodChannel('dev.oasman.oasman_mobile/car');
  late BLEManager ble;

  setUp(() async {
    TestWidgetsFlutterBinding.ensureInitialized();
    SharedPreferences.setMockInitialValues({});
    await loadGlobalSettings();
    ble = BLEManager();
  });

  List<int> wheels() => ['frontRight', 'rearRight', 'frontLeft', 'rearLeft']
      .map((k) => int.parse(ble.pressureValues[k]!))
      .toList();

  testWidgets('presets, valves and settings respond', (tester) async {
    ble.startDemo();
    expect(ble.isConnected(), isTrue);
    expect(globalSettings!.demoMode, isTrue);
    expect(ble.configRevision, 1);
    expect(ble.bagMaxPressure, 120);
    expect(ble.pressureSensorMax, 1000);
    await tester.pump(); // the update status reply comes after an await
    expect(ble.updateStatus, 'Demo');

    ble.sendRestCommand(
        ble.buildRestPacket(BTOasIdentifier.AIRUPQUICK, [BLEInt(4)]));
    await tester.pump(const Duration(milliseconds: 500));
    expect(ble.adjustmentInProgress, isTrue);
    await tester.pump(const Duration(seconds: 5));
    expect(wheels(), [90, 75, 90, 75]);
    expect(ble.adjustmentInProgress, isFalse);

    ble.setValveBit(SOLENOID_INDEX.FRONT_DRIVER_OUT.index);
    await tester.pump(const Duration(seconds: 1));
    ble.closeValves();
    final fl = wheels()[2];
    expect(fl, lessThan(90));
    await tester.pump(const Duration(seconds: 1));
    expect(wheels(), [90, 75, fl, 75]);

    ble.bagMaxPressure = 70;
    ble.riseOnStart = true;
    ble.saveConfigToManifold();
    expect(ble.configRevision, 2);
    expect(ble.bagMaxPressure, 70);
    expect(ble.riseOnStart, isTrue);

    ble.stopDemo();
  });

  testWidgets('nothing carries over when the demo stops', (tester) async {
    ble.startDemo();
    ble.setValveBit(0);
    ble.stopDemo();
    expect(ble.isConnected(), isFalse);
    expect(globalSettings!.demoMode, isFalse);
    expect(ble.configRevision, 0); // blocks saving settings until a real manifold sends its own
    expect(ble.valveControlValue, 0);
    expect(ble.pressureValues['frontLeft'], '-');
  });

  testWidgets('car screen states', (tester) async {
    final messenger =
        TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
    Map? state;
    messenger.setMockMethodCallHandler(carChannel, (call) async {
      if (call.method == 'state') state = call.arguments as Map;
      return null;
    });
    CarBridge(ble);
    await tester.pump();
    expect(state!['status'], 'No manifold paired');
    expect(state!['paired'], isFalse);

    ble.startDemo();
    await tester.pump();
    expect(state!['status'], 'Connected (demo)');
    expect(state!['pressures'], 'FL 60  FR 60  RL 45  RR 45');

    Object? reply = 'none';
    messenger.handlePlatformMessage(
        carChannel.name,
        carChannel.codec.encodeMethodCall(const MethodCall('loadPreset', 5)),
        (data) => reply = carChannel.codec.decodeEnvelope(data!));
    await tester.pump(const Duration(milliseconds: 500));
    expect(reply, isNull); // null = success, so the car toasts "Loading preset 5"
    expect(state!['status'], 'Adjusting (demo)');

    ble.stopDemo();
    globalSettings!.pairedManifoldId = 'AA:BB';
    ble.refreshFromUi();
    await tester.pump();
    expect(state!['status'], 'Not connected');
    expect(state!['paired'], isTrue);
  });

  testWidgets('controller page shows the demo banner and fits', (tester) async {
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.reset);
    ble.startDemo();
    for (final size in const [Size(360, 640), Size(800, 300)]) {
      tester.view.physicalSize = size;
      await tester.pumpWidget(ChangeNotifierProvider.value(
        value: ble,
        child: const MaterialApp(home: Scaffold(body: ButtonsPage())),
      ));
      await tester.pump();
      expect(tester.takeException(), isNull);
      expect(find.text('Demo mode, no manifold connected'), findsOneWidget);
    }
    await tester.tap(find.text('Exit demo'));
    await tester.pump();
    expect(find.text('Connect a manifold to control'), findsOneWidget);
  });
}
