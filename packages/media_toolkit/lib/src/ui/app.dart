// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../core/app_info.dart';
import '../core/settings.dart';
import '../core/toolkit.dart';
import '../platform/platform_bridge.dart';
import 'home.dart';
import 'theme.dart';
import 'workspace.dart';

/// The complete JPV Media Toolkit interface. Host applications can also
/// embed [ToolkitHome] (or a single screen via [openModule]) in their own
/// MaterialApp with a shared [Workspace].
class MediaToolkitApp extends StatefulWidget {
  const MediaToolkitApp({super.key, required this.toolkit});
  final MediaToolkit toolkit;

  @override
  State<MediaToolkitApp> createState() => _MediaToolkitAppState();
}

class _MediaToolkitAppState extends State<MediaToolkitApp> {
  late final Workspace ws = Workspace(widget.toolkit);

  @override
  void initState() {
    super.initState();
    // drag and drop (Windows) / "Open with" and "Share" (Android)
    PlatformBridge.init();
    PlatformBridge.incomingFiles.addListener(_forward);
    PlatformBridge.initialFiles().then((f) {
      if (f.isNotEmpty) widget.toolkit.incomingFiles.value = f;
    });
  }

  void _forward() {
    final f = PlatformBridge.incomingFiles.value;
    if (f.isEmpty) return;
    PlatformBridge.incomingFiles.value = const [];
    widget.toolkit.incomingFiles.value = f;
  }

  @override
  void dispose() {
    PlatformBridge.incomingFiles.removeListener(_forward);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: widget.toolkit.settings,
      builder: (context, _) => MaterialApp(
        title: AppInfo.name,
        debugShowCheckedModeBanner: false,
        theme: toolkitTheme(Brightness.light),
        darkTheme: toolkitTheme(Brightness.dark),
        themeMode: themeModeFrom(widget.toolkit.settings.get<String>(SettingKeys.themeMode)),
        home: ToolkitHome(ws: ws),
      ),
    );
  }
}
