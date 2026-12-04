// Personalised About page (spec 57).
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../../core/app_info.dart';
import '../../platform/platform_bridge.dart';
import '../widgets/common.dart';
import '../workspace.dart';
import 'capability_screen.dart';

class AboutScreen extends StatelessWidget {
  const AboutScreen({super.key, required this.ws});
  final Workspace ws;

  static const applicationLicense =
      'JPV Media Toolkit is proprietary software by Jose Prince Varghese / JPV Apps. It is provided free of charge, without ads, '
      'subscriptions, accounts or online activation. The bundled open-source components keep their own licences (below); '
      'in particular FFmpeg is used under the GNU LGPL 2.1 or later as separate shared libraries, which you may replace with '
      'your own compatible build.';

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context).textTheme;
    String engine;
    try {
      engine = ws.toolkit.engine.version();
    } catch (_) {
      engine = 'not loaded';
    }
    return Scaffold(
      appBar: AppBar(title: const Text('About')),
      body: ListView(padding: const EdgeInsets.all(20), children: [
        Center(child: Icon(Icons.perm_media_outlined, size: 72, color: Theme.of(context).colorScheme.primary)),
        const SizedBox(height: 8),
        Center(child: Text(AppInfo.name, style: t.headlineMedium)),
        Center(child: Text('Version ${AppInfo.version}', style: t.titleMedium)),
        const SizedBox(height: 12),
        Center(child: Text('Developed by ${AppInfo.developer}', style: t.titleSmall)),
        Center(child: Text(AppInfo.company, style: t.titleSmall)),
        Center(
          child: TextButton(
            onPressed: () => PlatformBridge.openUrl(AppInfo.website),
            onLongPress: () => Clipboard.setData(const ClipboardData(text: AppInfo.website)),
            child: const Text(AppInfo.website),
          ),
        ),
        const SizedBox(height: 8),
        Center(child: Text(AppInfo.purpose, textAlign: TextAlign.center, style: t.bodyLarge)),
        const SizedBox(height: 16),
        const Section(title: 'Application information', children: [Text(AppInfo.description)]),
        const Section(title: 'Application licence', children: [Text(applicationLicense)]),
        Section(title: 'Open-source licences and third-party acknowledgements', children: [
          const Text('FFmpeg (LGPL 2.1+), OpenH264 (BSD, Cisco), dav1d (BSD), libvpx (BSD), LAME (LGPL), Opus (BSD), miniaudio (public domain / MIT-0), '
              'nlohmann/json (MIT), Flutter and Dart (BSD 3-Clause) and the Dart packages used by the app. '
              'Components from JPV Video Editor 1.1.0 are reused by the same owner. Full texts: THIRD_PARTY_LICENSES.md next to the app.'),
          Align(
            alignment: Alignment.centerLeft,
            child: TextButton(
              onPressed: () => showLicensePage(context: context, applicationName: AppInfo.name, applicationVersion: AppInfo.version, applicationLegalese: AppInfo.copyright),
              child: const Text('Show all licences'),
            ),
          ),
        ]),
        const Section(title: 'Privacy', children: [Text(AppInfo.privacyStatement)]),
        Section(title: 'Multimedia engine', children: [
          Text(engine),
          const Text('FFmpeg 8.0 (LGPL build, no GPL components). Decoding and encoding capabilities depend on the platform build and the device.'),
          Align(
            alignment: Alignment.centerLeft,
            child: TextButton(
              onPressed: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => CapabilityScreen(ws: ws))),
              child: const Text('Supported codecs on this device'),
            ),
          ),
        ]),
        const SizedBox(height: 12),
        Center(child: Text(AppInfo.copyright, textAlign: TextAlign.center, style: t.bodySmall)),
        Center(child: Text('Third-party copyright and licence notices are preserved in THIRD_PARTY_LICENSES.md.', textAlign: TextAlign.center, style: t.bodySmall)),
      ]),
    );
  }
}
