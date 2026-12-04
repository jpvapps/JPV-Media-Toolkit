// JPV Media Toolkit 1.0.0 - Windows and Android app shell.
// Developed by Jose Prince Varghese, JPV Apps (https://jpvapps.com).
import 'dart:async';
import 'dart:io';

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';
import 'package:jmt_engine/jmt_engine.dart';
import 'package:media_toolkit/media_toolkit.dart';
import 'package:path_provider/path_provider.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  String? problem;
  MediaToolkit? toolkit;
  try {
    // the native engine must match the Dart bindings (versioned C API)
    final api = JmtEngine.apiVersion();
    if (api != JmtEngine.expectedApiVersion) {
      problem = 'The multimedia engine has API version $api, but this app needs version ${JmtEngine.expectedApiVersion}. Please reinstall the app.';
    }
  } catch (e) {
    problem = 'The multimedia engine (${jmtLibraryName()}) could not be loaded: $e\n\n'
        '${Platform.isWindows ? 'Reinstall the app, or check that the FFmpeg DLLs are next to the program file.' : 'Please reinstall the app.'}';
  }
  if (problem == null) {
    final dir = await getApplicationSupportDirectory();
    // Android: results go to the app's own folder (no all-files access is
    // requested), then to the Gallery / Music app or wherever the user saves them
    String? outDir;
    if (Platform.isAndroid) {
      final ext = await getExternalStorageDirectory();
      outDir = '${(ext ?? await getApplicationDocumentsDirectory()).path}/Output';
    }
    toolkit = MediaToolkit.create(dataDir: '${dir.path}${Platform.pathSeparator}toolkit', defaultOutputDir: outDir);
    JmtEngine.setHardwareDecoding(toolkit.settings.get<bool>(SettingKeys.hwDecoding));
    toolkit.settings.addListener(() => JmtEngine.setHardwareDecoding(toolkit!.settings.get<bool>(SettingKeys.hwDecoding)));
  }
  runApp(toolkit != null ? MediaToolkitApp(toolkit: toolkit) : _EngineMissingApp(problem!));
}

class _EngineMissingApp extends StatelessWidget {
  const _EngineMissingApp(this.message);
  final String message;

  @override
  Widget build(BuildContext context) => MaterialApp(
        title: AppInfo.name,
        home: Scaffold(
          appBar: AppBar(title: const Text(AppInfo.name)),
          body: Padding(padding: const EdgeInsets.all(24), child: SelectableText(message)),
        ),
      );
}
