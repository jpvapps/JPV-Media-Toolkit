// Small formatting helpers shared by the services and the interface.

/// "1.5 MB", "820 KB", "3.27 GB" (decimal units, as file managers on Windows
/// and Android show sizes of shared files; MB = 1,000,000 bytes, the unit used
/// by the size targets).
String formatBytes(num? bytes) {
  if (bytes == null || bytes < 0) return '-';
  if (bytes < 1000) return '${bytes.round()} B';
  const units = ['KB', 'MB', 'GB', 'TB'];
  var v = bytes / 1000.0;
  var i = 0;
  while (v >= 1000 && i < units.length - 1) {
    v /= 1000;
    i++;
  }
  return '${v >= 100 ? v.toStringAsFixed(0) : v >= 10 ? v.toStringAsFixed(1) : v.toStringAsFixed(2)} ${units[i]}';
}

/// "1:02:03", "4:05", "0:07.5" (with [fraction] for short clips).
String formatDuration(num? seconds, {bool fraction = false}) {
  if (seconds == null || seconds.isNaN || seconds < 0) return '-';
  final total = seconds.toDouble();
  final h = total ~/ 3600;
  final m = (total % 3600) ~/ 60;
  final s = total % 60;
  final ss = fraction ? s.toStringAsFixed(1).padLeft(4, '0') : s.floor().toString().padLeft(2, '0');
  return h > 0 ? '$h:${m.toString().padLeft(2, '0')}:$ss' : '$m:$ss';
}

/// "12 min 5 s" style for ETA / processing time.
String formatSpan(num? seconds) {
  if (seconds == null || seconds.isNaN || seconds < 0) return '-';
  final s = seconds.round();
  if (s < 60) return '$s s';
  if (s < 3600) return '${s ~/ 60} min ${s % 60} s';
  return '${s ~/ 3600} h ${(s % 3600) ~/ 60} min';
}

String formatBitrate(num? bitsPerSecond) {
  if (bitsPerSecond == null || bitsPerSecond <= 0) return '-';
  if (bitsPerSecond >= 1e6) return '${(bitsPerSecond / 1e6).toStringAsFixed(2)} Mbit/s';
  return '${(bitsPerSecond / 1e3).round()} kbit/s';
}

/// File name without folders (both separators, so Windows paths work on
/// every platform and in tests).
String baseName(String path) {
  final i = path.lastIndexOf(RegExp(r'[\\/]'));
  return i < 0 ? path : path.substring(i + 1);
}

/// Folder part of a path ('' when there is none).
String dirName(String path) {
  final i = path.lastIndexOf(RegExp(r'[\\/]'));
  return i < 0 ? '' : path.substring(0, i);
}

/// Lower-case extension without the dot ('' when there is none).
String extensionOf(String path) {
  final b = baseName(path);
  final i = b.lastIndexOf('.');
  return i <= 0 ? '' : b.substring(i + 1).toLowerCase();
}

String stemOf(String path) {
  final b = baseName(path);
  final i = b.lastIndexOf('.');
  return i <= 0 ? b : b.substring(0, i);
}

String mimeFor(String path) => switch (extensionOf(path)) {
      'mp4' || 'm4v' => 'video/mp4',
      'mov' => 'video/quicktime',
      'mkv' => 'video/x-matroska',
      'webm' => 'video/webm',
      'avi' => 'video/x-msvideo',
      'ts' || 'mts' || 'm2ts' => 'video/mp2t',
      '3gp' => 'video/3gpp',
      'wmv' => 'video/x-ms-wmv',
      'mpg' || 'mpeg' => 'video/mpeg',
      'flv' => 'video/x-flv',
      'm4a' => 'audio/mp4',
      'aac' => 'audio/aac',
      'mp3' => 'audio/mpeg',
      'wav' => 'audio/wav',
      'flac' => 'audio/flac',
      'ogg' || 'oga' || 'opus' => 'audio/ogg',
      'aiff' || 'aif' => 'audio/aiff',
      'wma' => 'audio/x-ms-wma',
      'amr' => 'audio/amr',
      'ac3' => 'audio/ac3',
      'png' => 'image/png',
      'jpg' || 'jpeg' => 'image/jpeg',
      'srt' => 'application/x-subrip',
      'json' => 'application/json',
      'txt' || 'log' => 'text/plain',
      'html' => 'text/html',
      _ => 'application/octet-stream',
    };

const videoExtensions = {'mp4', 'm4v', 'mov', 'mkv', 'webm', 'avi', 'ts', 'mts', 'm2ts', '3gp', 'wmv', 'mpg', 'mpeg', 'vob', 'flv', 'asf', 'insv', 'lrv'};
const audioExtensions = {'mp3', 'm4a', 'aac', 'wav', 'flac', 'ogg', 'oga', 'opus', 'aiff', 'aif', 'wma', 'amr', 'ac3', 'eac3', 'alac', 'mp2'};

bool looksLikeVideo(String path) => videoExtensions.contains(extensionOf(path));
bool looksLikeAudio(String path) => audioExtensions.contains(extensionOf(path));
