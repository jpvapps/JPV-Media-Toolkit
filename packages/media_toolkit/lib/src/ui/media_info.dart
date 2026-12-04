// Helpers to read the engine's inspection JSON (jmt_inspect).
List<Map<String, dynamic>> streamsOf(Map<String, dynamic>? info) => [for (final s in (info?['streams'] as List? ?? const [])) if (s is Map) s.cast<String, dynamic>()];

bool isCoverArt(Map<String, dynamic> s) => (s['disposition'] as List? ?? const []).contains('cover art');

Map<String, dynamic>? firstStream(Map<String, dynamic>? info, String type) {
  for (final s in streamsOf(info)) {
    if (s['type'] == type && !isCoverArt(s)) return s;
  }
  return null;
}

double? fpsOf(Map<String, dynamic> s) {
  final a = (s['avgFrameRate'] as Map?)?['value'] as num?;
  final r = (s['frameRate'] as Map?)?['value'] as num?;
  final v = (a != null && a > 0) ? a : r;
  return v?.toDouble();
}

String videoLine(Map<String, dynamic> v) {
  final fps = fpsOf(v);
  return '${v['codecLong'] ?? v['codec']}, ${v['width']} x ${v['height']}'
      '${fps != null && fps > 0 ? ', ${fps.toStringAsFixed(fps == fps.roundToDouble() ? 0 : 3)} fps' : ''}'
      '${v['variableFrameRate'] == true ? ' (variable)' : ''}'
      '${(v['rotation'] as num? ?? 0) != 0 ? ', rotated ${v['rotation']}°' : ''}';
}

String audioLine(Map<String, dynamic> a) {
  final br = a['bitRate'] as num?;
  return '${a['codecLong'] ?? a['codec']}, ${a['sampleRate'] ?? '?'} Hz, ${a['channelLayout'] ?? '${a['channels']} ch'}'
      '${br != null && br > 0 ? ', ${(br / 1000).round()} kbit/s' : ''}';
}
