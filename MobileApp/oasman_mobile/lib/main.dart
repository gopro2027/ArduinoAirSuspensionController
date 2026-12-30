import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:image_picker_android/image_picker_android.dart';
import 'package:image_picker_platform_interface/image_picker_platform_interface.dart';
import 'package:provider/provider.dart';
import 'models/appSettings.dart';
import 'package:oasman_mobile/ble_manager.dart';
import 'package:oasman_mobile/car_bridge.dart';
import 'package:oasman_mobile/provider/unit_provider.dart'; // Import UnitProvider
import 'package:oasman_mobile/pages/menu.dart';
import 'package:oasman_mobile/pages/buttons.dart';
import 'package:oasman_mobile/pages/setup.dart';
import 'package:oasman_mobile/pages/header.dart'; // Import your header
import 'package:oasman_mobile/theme/app_theme.dart';

void main() async {
  WidgetsFlutterBinding.ensureInitialized();

  if (defaultTargetPlatform == TargetPlatform.android) {
    // Not awaited: it never completes when Android Auto starts the app without its activity.
    SystemChrome.setEnabledSystemUIMode(SystemUiMode.edgeToEdge).ignore();
    final impl = ImagePickerPlatform.instance;
    if (impl is ImagePickerAndroid) {
      impl.useAndroidPhotoPicker = true;
    }
  }

  // Outside the widget tree so BLE also runs when Android Auto starts the app headless.
  await loadGlobalSettings();
  final bleManager = BLEManager()..enableAutoReconnect();
  if (globalSettings!.demoMode) bleManager.startDemo();
  CarBridge(bleManager);

  runApp(
    MultiProvider(
      providers: [
        ChangeNotifierProvider.value(
            value: bleManager), // BLEManager globally available
        ChangeNotifierProvider(
            create: (_) => UnitProvider()), // UnitProvider globally available
        ChangeNotifierProvider(
            create: (_) => ThemeProvider()), // ThemeProvider globally available
      ],
      child: MyApp(),
    ),
  );
}

class MyApp extends StatelessWidget {
  const MyApp({super.key});

  @override
  Widget build(BuildContext context) {
    // The Consumer rebuilds MaterialApp when the theme changes; everything that
    // reads a colour through Theme.of() then repaints in the new theme.
    return Consumer<ThemeProvider>(
      builder: (context, themeProvider, _) => MaterialApp(
        title: 'OASMan',
        theme: AppTheme.themeData(themeProvider.preset),
        home: const MainPage(), // Main page
        routes: {
          '/buttons': (context) => const ButtonsPage(),
          '/setup': (context) => const SettingsPage(),
        },
      ),
    );
  }
}

class MainPage extends StatefulWidget {
  const MainPage({super.key});

  @override
  State<MainPage> createState() => _MainPageState();
}

class _MainPageState extends State<MainPage> {
  int _selectedIndex = 0;

  final GlobalKey<SettingsPageState> _settingsKey =
      GlobalKey<SettingsPageState>();
  // List of pages
  List<Widget> get _pages => <Widget>[
        const ButtonsPage(),
        SettingsPage(key: _settingsKey),
      ];

  void _onItemTapped(int index) {
    if (_selectedIndex == 1 && index != 1) {
      _settingsKey.currentState?.onLeavePage();
    }
    setState(() {
      _selectedIndex = index;
      print("Navigated to page index: $_selectedIndex");
    });
  }

  @override
  Widget build(BuildContext context) {
    final size = MediaQuery.of(context).size;
    final orientation = MediaQuery.of(context).orientation;

    return Scaffold(
      backgroundColor: const Color(0xFF121212),
      body: SafeArea(
        bottom: false,
        child: orientation == Orientation.portrait
            ? Column(
                children: [
                  if (_selectedIndex == 0) const Header(),
                  Expanded(child: _pages[_selectedIndex]),
                ],
              )
            : Row(
                children: [
                  SizedBox(
                    width: size.width * 0.40,
                    child: const Header(),
                  ),
                  Expanded(child: _pages[_selectedIndex]),
                ],
              ),
      ),
      bottomNavigationBar: SafeArea(
        top: false,
        maintainBottomViewPadding: true,
        child: CustomBottomNavigationBar(
          selectedIndex: _selectedIndex,
          onItemTapped: _onItemTapped,
          itemCount: _pages.length,
        ),
      ),
    );
  }
}
