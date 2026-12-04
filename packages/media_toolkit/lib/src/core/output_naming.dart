// Collision-safe output names: original_converted.mp4, original_converted_01.mp4, ...
// The original file is never a valid output and an existing file is never
// overwritten (the engine checks this again before writing).
import 'dart:io';

import 'format.dart';

/// Suffixes used for each operation (Original File Protection, spec 36).
abstract final class OutputSuffix {
  static const converted = 'converted';
  static const compressed = 'compressed';
  static const audio = 'audio';
  static const audioFixed = 'audio_fixed';
  static const repaired = 'repaired';
  static const recovered = 'recovered';
  static const reconstructed = 'reconstructed';
  static const decrypted = 'decrypted';
  static const deobfuscated = 'deobfuscated';
  static const metadata = 'metadata';
  static const clean = 'clean';
  static const frames = 'frames';
}

/// Joins a folder and a file name with the separator the folder already uses.
String joinPath(String dir, String name) {
  if (dir.isEmpty) return name;
  final sep = dir.contains('\\') && !dir.contains('/') ? '\\' : '/';
  return dir.endsWith('/') || dir.endsWith('\\') ? '$dir$name' : '$dir$sep$name';
}

/// Replaces characters that Windows or Android refuse in file names.
String sanitizeFileName(String name) {
  var s = name.replaceAll(RegExp(r'[<>:"/\\|?*\x00-\x1F]'), '_').trim();
  while (s.endsWith('.') || s.endsWith(' ')) {
    s = s.substring(0, s.length - 1);
  }
  const reserved = {'CON', 'PRN', 'AUX', 'NUL', 'COM1', 'COM2', 'COM3', 'COM4', 'LPT1', 'LPT2', 'LPT3'};
  if (reserved.contains(s.toUpperCase())) s = '_$s';
  return s.isEmpty ? 'output' : s;
}

/// First free name of the form `<stem>_<suffix>.<ext>`, `<stem>_<suffix>_01.<ext>`, ...
/// [exists] is injectable for tests; [reserved] holds names already planned
/// in the same batch (so two queued jobs never get the same output).
String uniqueOutputPath(
  String input,
  String suffix,
  String ext, {
  String? folder,
  bool Function(String path)? exists,
  Set<String> reserved = const {},
}) {
  final dir = folder ?? dirName(input);
  final stem = sanitizeFileName(suffix.isEmpty ? stemOf(input) : '${stemOf(input)}_$suffix');
  final e = ext.startsWith('.') ? ext.substring(1) : ext;
  final ex = exists ?? (String p) => File(p).existsSync() || File('$p.part').existsSync();
  bool taken(String p) => ex(p) || reserved.contains(p) || _samePath(p, input);
  var p = joinPath(dir, '$stem.$e');
  for (var i = 1; taken(p) && i < 10000; i++) {
    p = joinPath(dir, '${stem}_${i.toString().padLeft(2, '0')}.$e');
  }
  return p;
}

bool _samePath(String a, String b) {
  String n(String s) => s.replaceAll('\\', '/').toLowerCase();
  return Platform.isWindows || Platform.isAndroid ? n(a) == n(b) : a == b;
}
