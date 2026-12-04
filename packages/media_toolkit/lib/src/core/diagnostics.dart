// Local diagnostic reports (spec 54). Reports are created on the device and
// only leave it when the user exports and shares them. Passwords and keys
// are never included; file names, paths and private metadata can be
// redacted (on by default).
import 'dart:convert';
import 'dart:io';

import 'app_info.dart';
import 'format.dart';
import 'history.dart';

/// Metadata keys that can identify a person, place or device.
const privateMetadataKeys = {
  'location',
  'location-eng',
  'com.apple.quicktime.location.iso6709',
  'com.apple.quicktime.make',
  'com.apple.quicktime.model',
  'com.apple.quicktime.software',
  'com.android.capture.fps',
  'com.android.manufacturer',
  'com.android.model',
  'com.android.version',
  'gps',
  'gpscoordinates',
  'artist',
  'author',
  'copyright',
  'make',
  'model',
  'serial',
  'serialnumber',
  'device',
  'owner',
  'user',
  'comment',
  'description',
  'xmp',
};

bool isPrivateMetadataKey(String k) {
  final l = k.toLowerCase();
  return privateMetadataKeys.contains(l) || l.contains('location') || l.contains('gps') || l.contains('serial') || l.contains('owner');
}

/// Consistent redaction: the same path always becomes the same token
/// ("file-3.mp4"), so a report stays readable.
class Redactor {
  Redactor({this.paths = true, this.privateMetadata = true});
  final bool paths;
  final bool privateMetadata;
  final Map<String, String> _tokens = {};

  String path(String p) {
    if (!paths || p.isEmpty) return p;
    return _tokens.putIfAbsent(p, () {
      final e = extensionOf(p);
      return 'file-${_tokens.length + 1}${e.isEmpty ? '' : '.$e'}';
    });
  }

  /// Replaces every known path inside free text (error messages, notes).
  String text(String s) {
    if (!paths) return s;
    var out = s;
    final known = _tokens.keys.toList()..sort((a, b) => b.length.compareTo(a.length));
    for (final k in known) {
      out = out.replaceAll(k, _tokens[k]!);
    }
    // any other absolute path (Windows or Unix style)
    out = out.replaceAllMapped(RegExp(r'([A-Za-z]:\\|/(?:storage|home|Users|data|sdcard|mnt|tmp)/)[^\s"\x27<>|]*'), (m) => path(m.group(0)!));
    return out;
  }

  /// Deep copy of a JSON value with secrets removed and paths / private
  /// metadata redacted.
  Object? json(Object? v, {String? key}) {
    if (key != null && secretKeys.contains(key)) return '<removed>';
    if (v is Map) {
      return {
        for (final e in v.entries)
          '${e.key}': (privateMetadata && isPrivateMetadataKey('${e.key}') && e.value is String) ? '<private metadata removed>' : json(e.value, key: '${e.key}'),
      };
    }
    if (v is List) return [for (final x in v) json(x)];
    if (v is String) {
      final k = key ?? '';
      if (paths && (k == 'input' || k == 'output' || k == 'path' || k == 'reference' || k == 'outputDir' || k.endsWith('Path') || k.endsWith('File'))) return path(v);
      return text(v);
    }
    return v;
  }
}

class DiagnosticReport {
  DiagnosticReport({required this.engineVersion, this.capabilities, this.history = const [], this.queueFailures = const [], this.extra = const {}});

  final String engineVersion;
  final Map<String, dynamic>? capabilities;
  final List<HistoryEntry> history;
  final List<Map<String, Object?>> queueFailures;
  final Map<String, Object?> extra;

  Map<String, Object?> build({required Redactor redactor}) {
    final caps = capabilities;
    List<String> enc(String kind) => [
          for (final c in (caps?[kind] as List? ?? const []).cast<Map>())
            if (c['encode'] == true) '${c['label']}'
        ];
    List<String> dec(String kind) => [
          for (final c in (caps?[kind] as List? ?? const []).cast<Map>())
            if (c['decode'] == true) '${c['label']}'
        ];
    final hw = [
      for (final c in (caps?['video'] as List? ?? const []).cast<Map>())
        for (final e in (c['encoders'] as List? ?? const []).cast<Map>())
          if (e['hardware'] == true) {'encoder': e['name'], 'available': e['available'], 'tested': e['tested'], if (e['error'] != null) 'error': e['error']}
    ];
    return {
      'report': 'JPV Media Toolkit diagnostic report',
      'created': DateTime.now().toIso8601String(),
      'application': {'name': AppInfo.name, 'version': AppInfo.version},
      'operatingSystem': {'name': Platform.operatingSystem, 'version': Platform.operatingSystemVersion, 'processors': Platform.numberOfProcessors},
      'engine': {'version': engineVersion, if (caps != null) 'build': caps['engine']},
      if (caps != null)
        'codecs': {
          'videoDecode': dec('video'),
          'videoEncode': enc('video'),
          'audioDecode': dec('audio'),
          'audioEncode': enc('audio'),
        },
      if (caps != null) 'hardwareAcceleration': {'encoders': hw, 'decoding': caps['hardwareDecoding'], 'tested': caps['probedHardware']},
      'recentFailures': [
        for (final h in history.where((h) => !h.ok).take(30))
          {
            'date': h.date.toIso8601String(),
            'operation': h.operation,
            'input': redactor.path(h.input),
            'inputFormat': h.inputFormat,
            'error': redactor.text(h.error ?? ''),
          }
      ],
      'recentResults': [
        for (final h in history.take(30))
          {'date': h.date.toIso8601String(), 'operation': h.operation, 'ok': h.ok, 'inputFormat': h.inputFormat, 'outputFormat': h.outputFormat, 'seconds': h.seconds}
      ],
      'queueFailures': [for (final q in queueFailures) redactor.json(q)],
      for (final e in extra.entries) e.key: redactor.json(e.value, key: e.key),
      'privacy': 'Created locally. Contains no passwords or keys.${redactor.paths ? ' File names and paths are redacted.' : ''}'
          '${redactor.privateMetadata ? ' Private metadata is removed.' : ''}',
    };
  }

  String toJsonString({required Redactor redactor}) => const JsonEncoder.withIndent('  ').convert(build(redactor: redactor));
}
