// File and folder selection on Windows (file_selector) and Android (system
// document picker through PlatformBridge). Only paths are returned; nothing
// is copied unless Android cannot give direct read access (then the bridge
// copies the file into the app's own storage - the original stays untouched).
import 'dart:io';

import 'package:file_selector/file_selector.dart';

import '../core/format.dart';
import 'platform_bridge.dart';

enum PickKind { media, video, audio, any, image }

List<XTypeGroup> _groups(PickKind k) => switch (k) {
      PickKind.video => [XTypeGroup(label: 'Video', extensions: videoExtensions.toList()), const XTypeGroup(label: 'All files')],
      PickKind.audio => [XTypeGroup(label: 'Audio', extensions: audioExtensions.toList()), const XTypeGroup(label: 'All files')],
      PickKind.media => [XTypeGroup(label: 'Video and audio', extensions: [...videoExtensions, ...audioExtensions]), const XTypeGroup(label: 'All files')],
      PickKind.image => [const XTypeGroup(label: 'Images', extensions: ['jpg', 'jpeg', 'png'])],
      PickKind.any => [const XTypeGroup(label: 'All files')],
    };

List<String> _mimes(PickKind k) => switch (k) {
      PickKind.video => const ['video/*', 'application/octet-stream'],
      PickKind.audio => const ['audio/*', 'application/octet-stream'],
      PickKind.media => const ['video/*', 'audio/*', 'application/octet-stream'],
      PickKind.image => const ['image/*'],
      PickKind.any => const ['*/*'],
    };

/// Lets the user choose files. Empty when cancelled.
Future<List<String>> pickFiles({PickKind kind = PickKind.media, bool multiple = true}) async {
  if (Platform.isAndroid) {
    final r = await PlatformBridge.pickMedia(multiple: multiple, mimeTypes: _mimes(kind));
    if (r != null) return r;
  }
  if (multiple) {
    final fs = await openFiles(acceptedTypeGroups: _groups(kind));
    return [for (final f in fs) f.path];
  }
  final f = await openFile(acceptedTypeGroups: _groups(kind));
  return f == null ? const [] : [f.path];
}

/// Folder selection (Windows / desktop). Null on Android (use multi-select).
Future<String?> pickFolder({String? initial}) async {
  if (Platform.isAndroid) return null;
  return getDirectoryPath(initialDirectory: initial);
}

bool get canPickFolders => !Platform.isAndroid;

/// All media files in [dir] (optionally recursive), sorted by name. Errors
/// on unreadable sub-folders are skipped.
List<String> mediaFilesIn(String dir, {bool recursive = false, bool includeUnknown = false}) {
  final out = <String>[];
  try {
    for (final e in Directory(dir).listSync(recursive: recursive, followLinks: false)) {
      if (e is! File) continue;
      if (includeUnknown || looksLikeVideo(e.path) || looksLikeAudio(e.path)) out.add(e.path);
    }
  } catch (_) {}
  out.sort((a, b) => a.toLowerCase().compareTo(b.toLowerCase()));
  return out;
}

/// Expands dropped paths: folders become the media files inside them.
List<String> expandDropped(List<String> paths, {bool recursive = false}) {
  final out = <String>[];
  for (final p in paths) {
    if (FileSystemEntity.isDirectorySync(p)) {
      out.addAll(mediaFilesIn(p, recursive: recursive));
    } else {
      out.add(p);
    }
  }
  return out;
}
