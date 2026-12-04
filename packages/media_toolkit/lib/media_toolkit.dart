/// JPV Media Toolkit module: services (conversion, compression, inspection,
/// repair, recovery, authorised decryption, metadata, queue, history,
/// diagnostics, settings) and the Flutter interface.
///
/// Host applications (Super Media Player Pro) create a [MediaToolkit] with
/// their own data folder and either embed [MediaToolkitApp] / [ToolkitHome]
/// or call the services directly. See INTEGRATION_GUIDE.md.
library;

export 'core.dart';
export 'src/platform/files.dart';
export 'src/platform/platform_bridge.dart';
export 'src/ui/app.dart';
export 'src/ui/home.dart' show ToolkitHome, Dashboard, openModule, screenFor;
export 'src/ui/modules.dart';
export 'src/ui/workspace.dart';
