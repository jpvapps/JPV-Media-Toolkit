// Platform integration, adapted from JPV Video Editor 1.1.0
// (packages/video_editor/lib/src/platform/platform_bridge.dart).
// Android: file picker for any file type, "Open with" / "Share", MediaStore
// publishing (scoped storage - no all-files permission), Storage Access
// Framework "Save as", share sheet, job foreground service, keep-screen-on,
// free space. Windows: Explorer drag and drop (WM_DROPFILES in the runner),
// reveal in Explorer, free space. The Android side lives in the app's
// MainActivity / JobService (Kotlin).
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import '../core/format.dart' as fmt;

class PlatformBridge {
  PlatformBridge._();
  static const _ch = MethodChannel('jpv.media_toolkit/platform');
  static bool _handlerSet = false;

  /// Files dropped onto the Windows window, or opened / shared into the app
  /// on Android ("Open with", "Share"). Listened to by the toolkit home.
  static final ValueNotifier<List<String>> incomingFiles = ValueNotifier(const []);

  /// Android drag and drop from another app: pointer position while
  /// dragging (logical pixels, null when not dragging), the position of the
  /// last drop (null for "Open with" / "Share"), and the number of dropped
  /// items that could not be read.
  static final ValueNotifier<Offset?> dragHover = ValueNotifier(null);
  static Offset? dropPosition;
  static final ValueNotifier<int> dropFailures = ValueNotifier(0);

  /// Installs the handler for calls from the native side (call once at start).
  static void init() {
    if (_handlerSet) return;
    _handlerSet = true;
    _ch.setMethodCallHandler((call) async {
      switch (call.method) {
        case 'filesDropped' || 'filesOpened':
          final a = call.arguments;
          // Android drops send {files, x, y, failed}; "Open with" / "Share" send a list
          final list = (a is Map ? (a['files'] as List? ?? const []) : (a as List? ?? const [])).cast<String>();
          dropPosition = a is Map && a['x'] is num ? Offset((a['x'] as num).toDouble(), (a['y'] as num).toDouble()) : null;
          dragHover.value = null;
          if (a is Map && (a['failed'] as num? ?? 0) > 0) dropFailures.value = (a['failed'] as num).toInt();
          if (list.isNotEmpty) incomingFiles.value = list;
        case 'dragHover':
          final a = call.arguments as Map;
          dragHover.value = Offset((a['x'] as num).toDouble(), (a['y'] as num).toDouble());
        case 'dragExit':
          dragHover.value = null;
      }
      return null;
    });
  }

  /// Files the app was started with (Android "Open with" / "Share").
  static Future<List<String>> initialFiles() async {
    if (!Platform.isAndroid) return const [];
    try {
      return ((await _ch.invokeMethod<List<Object?>>('initialFiles')) ?? const []).cast<String>();
    } on PlatformException {
      return const [];
    } on MissingPluginException {
      return const [];
    }
  }

  /// Android file picker (system document picker; any file type by default,
  /// so unknown, damaged and protected files can be opened).
  /// Returns real file paths when the file is directly readable, otherwise a
  /// copy in the app's own storage (never the cache, which Android may clear).
  /// Null when not on Android or the channel is unavailable (use file_selector).
  static Future<List<String>?> pickMedia({bool multiple = true, List<String> mimeTypes = const ['*/*']}) async {
    if (!Platform.isAndroid) return null;
    try {
      final r = await _ch.invokeMethod<List<Object?>>('pickMedia', {'multiple': multiple, 'mimeTypes': mimeTypes});
      return (r ?? const []).cast<String>();
    } on PlatformException catch (e) {
      throw Exception(e.message ?? 'The media picker failed');
    } on MissingPluginException {
      return null;
    }
  }

  /// Android: copies a finished, validated output into Movies/`folder` (or
  /// Music/ for audio) through MediaStore so it appears in the gallery.
  /// Returns the content URI, or null elsewhere / on failure.
  static Future<String?> publishToGallery(String path, {required String mime, String folder = 'JPV Media Toolkit'}) async {
    if (!Platform.isAndroid) return null;
    try {
      return await _ch.invokeMethod<String>('publishToGallery', {'path': path, 'mime': mime, 'folder': folder});
    } on PlatformException {
      return null;
    } on MissingPluginException {
      return null;
    }
  }

  static Future<bool> share(String path, {required String mime}) async {
    if (!Platform.isAndroid) return false;
    try {
      return await _ch.invokeMethod<bool>('share', {'path': path, 'mime': mime}) ?? false;
    } on PlatformException {
      return false;
    } on MissingPluginException {
      return false;
    }
  }

  /// Android: Storage Access Framework "Save as" - copies the finished file
  /// to a location the user picks (SD card, USB drive, any folder). Returns
  /// the content URI, or null when cancelled / not on Android.
  static Future<String?> saveAs(String path, {required String mime}) async {
    if (!Platform.isAndroid) return null;
    try {
      return await _ch.invokeMethod<String>('saveAs', {'path': path, 'mime': mime});
    } on PlatformException catch (e) {
      throw Exception(e.message ?? 'Saving failed');
    } on MissingPluginException {
      return null;
    }
  }

  /// Android: keeps a job running with the screen off / app in the
  /// background (foreground service + notification). No-op elsewhere.
  static Future<void> jobServiceStart(String title) => _invoke('jobServiceStart', {'title': title});
  static Future<void> jobServiceUpdate(String text, int percent) => _invoke('jobServiceUpdate', {'text': text, 'percent': percent});
  static Future<void> jobServiceStop() => _invoke('jobServiceStop', const {});
  static Future<void> keepScreenOn(bool on) => _invoke('keepScreenOn', {'on': on});

  static Future<void> _invoke(String m, Map<String, Object?> args) async {
    if (!Platform.isAndroid) return;
    try {
      await _ch.invokeMethod<void>(m, args);
    } on PlatformException {
      // non-fatal
    } on MissingPluginException {
      // running inside a host app that does not register the channel
    }
  }

  /// Free bytes on the volume holding `path` (null when unknown).
  static Future<int?> freeSpace(String path) async {
    try {
      if (Platform.isAndroid) {
        return await _ch.invokeMethod<int>('freeSpace', {'path': path});
      }
      if (Platform.isWindows) {
        final drive = path.length >= 2 && path[1] == ':' ? path.substring(0, 2) : 'C:';
        final r = await Process.run('powershell', ['-NoProfile', '-Command', "(Get-PSDrive -Name '${drive[0]}').Free"]);
        return int.tryParse((r.stdout as String).trim());
      }
      final r = await Process.run('df', ['-Pk', path]);
      final line = (r.stdout as String).trim().split('\n').last.split(RegExp(r'\s+'));
      return line.length > 3 ? (int.tryParse(line[3]) ?? 0) * 1024 : null;
    } catch (_) {
      return null;
    }
  }

  /// Opens a file in its default / a compatible application (Android: app
  /// chooser; Windows: the associated program).
  static Future<bool> openFile(String path) async {
    try {
      if (Platform.isAndroid) {
        return await _ch.invokeMethod<bool>('openWith', {'path': path, 'mime': mimeFor(path)}) ?? false;
      }
      if (Platform.isWindows) {
        // explorer.exe opens the file with its associated program; no shell is
        // involved, so names with & ^ % or spaces are passed safely
        await Process.run('explorer.exe', [path]);
        return true;
      }
      if (Platform.isLinux) {
        await Process.run('xdg-open', [path]);
        return true;
      }
      if (Platform.isMacOS) {
        await Process.run('open', [path]);
        return true;
      }
    } catch (_) {}
    return false;
  }

  /// Opens a web address in the default browser (a separate app - the
  /// toolkit itself has no network access).
  static Future<void> openUrl(String url) async {
    if (!url.startsWith('https://')) return;
    try {
      if (Platform.isAndroid) {
        await _ch.invokeMethod<void>('openUrl', {'url': url});
      } else if (Platform.isWindows) {
        await Process.run('explorer.exe', [url]);
      } else if (Platform.isLinux) {
        await Process.run('xdg-open', [url]);
      } else if (Platform.isMacOS) {
        await Process.run('open', [url]);
      }
    } catch (_) {}
  }

  /// Opens the folder containing a file (Windows Explorer selects it).
  static Future<void> revealInFolder(String path) async {
    try {
      if (Platform.isWindows) {
        await Process.run('explorer.exe', ['/select,', path]);
      } else if (Platform.isLinux) {
        await Process.run('xdg-open', [File(path).parent.path]);
      } else if (Platform.isMacOS) {
        await Process.run('open', ['-R', path]);
      }
    } catch (_) {}
  }

  /// Android 13+: notification permission for job progress (optional).
  static Future<void> requestNotifications() => _invoke('requestNotifications', const {});

  static String mimeFor(String path) => fmt.mimeFor(path);
}
