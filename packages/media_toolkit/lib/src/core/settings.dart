// Application settings with live save: every change is written automatically
// (debounced, atomic, with backup - see storage.dart). There is no "Save"
// button. Import / export / restore defaults are provided.
import 'package:flutter/foundation.dart';

import 'storage.dart';

/// Setting categories (spec 55), in display order.
enum SettingsCategory {
  general('General'),
  interface('Interface'),
  mode('Simple and Advanced Mode'),
  conversion('Conversion'),
  compression('Compression'),
  audio('Audio Processing'),
  video('Video Processing'),
  repair('Repair and Recovery'),
  storage('Storage'),
  temporary('Temporary Files'),
  hardware('Hardware Acceleration'),
  batch('Batch Processing'),
  privacy('Privacy'),
  diagnostics('Diagnostics'),
  shortcuts('Keyboard Shortcuts'),
  about('About');

  const SettingsCategory(this.label);
  final String label;
}

/// Definition of one setting: default, category, label, allowed values / range.
class SettingDef {
  const SettingDef(this.key, this.defaultValue, this.category, this.label,
      {this.help = '', this.choices, this.min, this.max, this.advanced = false});
  final String key;
  final Object defaultValue;
  final SettingsCategory category;
  final String label;
  final String help;

  /// value -> label, for choice settings
  final Map<String, String>? choices;
  final num? min;
  final num? max;

  /// shown only in Advanced Mode
  final bool advanced;

  /// Coerces [v] to the type and range of the default; null when invalid.
  Object? coerce(Object? v) {
    final d = defaultValue;
    if (d is bool) return v is bool ? v : null;
    if (d is int) {
      final n = v is num ? v.round() : (v is String ? int.tryParse(v) : null);
      if (n == null) return null;
      return n.clamp(min?.toInt() ?? n, max?.toInt() ?? n);
    }
    if (d is double) {
      final n = v is num ? v.toDouble() : (v is String ? double.tryParse(v) : null);
      if (n == null || n.isNaN) return null;
      return n.clamp(min?.toDouble() ?? n, max?.toDouble() ?? n);
    }
    if (d is String) {
      if (v is! String) return null;
      if (choices != null && !choices!.containsKey(v)) return null;
      return v;
    }
    return null;
  }
}

abstract final class SettingKeys {
  static const advancedMode = 'mode.advanced';
  static const themeMode = 'interface.theme';
  static const showDescriptions = 'interface.descriptions';
  static const confirmBeforeCancel = 'general.confirmCancel';
  static const outputFolder = 'general.outputFolder';
  static const openFolderAfter = 'general.revealOutput';
  static const videoContainer = 'conversion.container';
  static const videoCodec = 'conversion.videoCodec';
  static const audioCodec = 'conversion.audioCodec';
  static const preferCopy = 'conversion.preferCopy';
  static const keepMetadata = 'conversion.keepMetadata';
  static const keepSubtitles = 'conversion.keepSubtitles';
  static const targetMB = 'compression.targetMB';
  static const strictSize = 'compression.strict';
  static const maxAttempts = 'compression.maxAttempts';
  static const priority = 'compression.priority';
  static const allowFpsReduction = 'compression.allowFpsReduction';
  static const audioBitrate = 'audio.bitrate';
  static const keepCoverArt = 'audio.keepCoverArt';
  static const normalize = 'audio.normalize';
  static const autorotate = 'video.autorotate';
  static const fitMode = 'video.fit';
  static const allowReencodeRepair = 'repair.allowReencode';
  static const workingCopy = 'repair.workingCopy';
  static const publishToGallery = 'storage.publishToGallery';
  static const tempFolder = 'temp.folder';
  static const autoCleanTemp = 'temp.autoClean';
  static const hwMode = 'hardware.mode';
  static const hwDecoding = 'hardware.decoding';
  static const continueOnError = 'batch.continueOnError';
  static const includeSubfolders = 'batch.includeSubfolders';
  static const historyEnabled = 'privacy.history';
  static const redactReports = 'diagnostics.redact';
  static const detailedNotes = 'diagnostics.detailed';
}

const settingDefs = <SettingDef>[
  SettingDef(SettingKeys.outputFolder, '', SettingsCategory.general, 'Output folder',
      help: 'Empty: results are saved next to the original file (with a new name). The original is never replaced.'),
  SettingDef(SettingKeys.openFolderAfter, false, SettingsCategory.general, 'Show the result in its folder when done'),
  SettingDef(SettingKeys.confirmBeforeCancel, true, SettingsCategory.general, 'Ask before cancelling a running job'),
  SettingDef(SettingKeys.themeMode, 'system', SettingsCategory.interface, 'Theme',
      choices: {'system': 'Same as the system', 'light': 'Light', 'dark': 'Dark'}),
  SettingDef(SettingKeys.showDescriptions, true, SettingsCategory.interface, 'Show short descriptions on the dashboard'),
  SettingDef(SettingKeys.advancedMode, false, SettingsCategory.mode, 'Advanced Mode',
      help: 'Shows codecs, bitrates, frame rates, stream mapping, file structures and repair evidence. '
          'Switching keeps your selected files and settings.'),
  SettingDef(SettingKeys.videoContainer, 'mp4', SettingsCategory.conversion, 'Default video format',
      choices: {'mp4': 'MP4', 'mkv': 'MKV', 'mov': 'MOV', 'webm': 'WebM', 'avi': 'AVI'}),
  SettingDef(SettingKeys.videoCodec, 'h264', SettingsCategory.conversion, 'Default video codec',
      choices: {'h264': 'H.264 / AVC (most compatible)', 'hevc': 'H.265 / HEVC', 'vp9': 'VP9', 'av1': 'AV1', 'mpeg4': 'MPEG-4 Part 2'},
      advanced: true),
  SettingDef(SettingKeys.audioCodec, 'aac', SettingsCategory.conversion, 'Default audio codec',
      choices: {'aac': 'AAC', 'mp3': 'MP3', 'opus': 'Opus', 'flac': 'FLAC'}, advanced: true),
  SettingDef(SettingKeys.preferCopy, true, SettingsCategory.conversion, 'Avoid re-encoding when only the format changes (lossless remux)'),
  SettingDef(SettingKeys.keepMetadata, true, SettingsCategory.conversion, 'Keep metadata (title, dates, rotation)'),
  SettingDef(SettingKeys.keepSubtitles, true, SettingsCategory.conversion, 'Keep subtitles when the format supports them'),
  SettingDef(SettingKeys.targetMB, 50.0, SettingsCategory.compression, 'Default target size (MB)', min: 1, max: 100000),
  SettingDef(SettingKeys.strictSize, true, SettingsCategory.compression, 'Strict maximum size',
      help: 'On: the result never exceeds the target (retries with corrected settings). Off: approximately the target.'),
  SettingDef(SettingKeys.maxAttempts, 4, SettingsCategory.compression, 'Maximum attempts for a size target', min: 1, max: 8, advanced: true),
  SettingDef(SettingKeys.priority, 'balanced', SettingsCategory.compression, 'Compression priority',
      choices: {'balanced': 'Balanced', 'size': 'Smallest file', 'video': 'Better picture', 'audio': 'Better sound'}),
  SettingDef(SettingKeys.allowFpsReduction, false, SettingsCategory.compression, 'Allow lowering the frame rate for very small targets',
      advanced: true),
  SettingDef(SettingKeys.audioBitrate, 192, SettingsCategory.audio, 'Default audio bitrate (kbit/s)', min: 32, max: 512),
  SettingDef(SettingKeys.keepCoverArt, true, SettingsCategory.audio, 'Keep album artwork'),
  SettingDef(SettingKeys.normalize, false, SettingsCategory.audio, 'Normalise loudness by default (EBU R128)', advanced: true),
  SettingDef(SettingKeys.autorotate, true, SettingsCategory.video, 'Apply rotation metadata when re-encoding'),
  SettingDef(SettingKeys.fitMode, 'fit', SettingsCategory.video, 'When the aspect ratio changes',
      choices: {'fit': 'Fit (black bars)', 'fill': 'Fill (crop edges)', 'blur': 'Blurred background', 'stretch': 'Stretch'}),
  SettingDef(SettingKeys.allowReencodeRepair, true, SettingsCategory.repair, 'Allow re-encoding when a lossless repair is not possible'),
  SettingDef(SettingKeys.workingCopy, false, SettingsCategory.repair, 'Make a verified working copy before repairing',
      help: 'Repairs never write to the original anyway; the copy is an extra safety step for files on unreliable media.'),
  SettingDef(SettingKeys.publishToGallery, true, SettingsCategory.storage, 'Android: show results in the Gallery / Music app',
      help: 'Results are saved in the app\'s own folder (Android does not allow writing next to your originals without all-files access) and copied to Movies / Music through MediaStore.'),
  SettingDef(SettingKeys.tempFolder, '', SettingsCategory.temporary, 'Location for temporary files',
      help: 'Empty: the app\'s data folder. The app creates its own sub-folder "jpv_media_toolkit_temp" there and only ever '
          'deletes inside that sub-folder. Partial results are always written next to the final file and renamed when complete.',
      advanced: true),
  SettingDef(SettingKeys.autoCleanTemp, true, SettingsCategory.temporary, 'Delete temporary files automatically (at start-up)'),
  SettingDef(SettingKeys.hwMode, 'auto', SettingsCategory.hardware, 'Hardware acceleration',
      choices: {'auto': 'Automatic', 'hardware': 'Hardware preferred', 'software': 'Software only'},
      help: 'Hardware encoders are used only after they were verified on this device; if one fails the job continues in software.'),
  SettingDef(SettingKeys.hwDecoding, true, SettingsCategory.hardware, 'Hardware decoding for previews'),
  SettingDef(SettingKeys.continueOnError, true, SettingsCategory.batch, 'Continue with the next file when one fails'),
  SettingDef(SettingKeys.includeSubfolders, false, SettingsCategory.batch, 'Include subfolders when adding a folder'),
  SettingDef(SettingKeys.historyEnabled, true, SettingsCategory.privacy, 'Keep a local processing history'),
  SettingDef(SettingKeys.redactReports, true, SettingsCategory.diagnostics, 'Redact file names and paths in exported reports'),
  SettingDef(SettingKeys.detailedNotes, false, SettingsCategory.diagnostics, 'Show detailed engine notes', advanced: true),
];

final Map<String, SettingDef> settingDefMap = {for (final d in settingDefs) d.key: d};

/// Live-saved settings. Unknown keys from newer versions are preserved.
class SettingsController extends ChangeNotifier {
  SettingsController({JsonFileStore? store}) : _store = store {
    final stored = store?.read();
    if (stored is Map) _applyMap(stored.cast<String, Object?>(), notify: false);
  }

  final JsonFileStore? _store;
  final Map<String, Object?> _values = {};
  final Map<String, Object?> _unknown = {};

  /// Error of the last save (null when fine).
  Object? get saveError => _store?.lastError;

  T get<T>(String key) {
    final d = settingDefMap[key];
    final v = _values[key] ?? d?.defaultValue;
    if (v is T) return v;
    if (T == double && v is num) return v.toDouble() as T;
    return d!.defaultValue as T;
  }

  bool get advancedMode => get<bool>(SettingKeys.advancedMode);
  String get hwMode => get<String>(SettingKeys.hwMode);

  /// Sets a value (validated); returns false when it was rejected.
  bool set(String key, Object? value) {
    final d = settingDefMap[key];
    if (d == null) return false;
    final v = d.coerce(value);
    if (v == null) return false;
    if (_values[key] == v) return true;
    if (v == d.defaultValue) {
      _values.remove(key);
    } else {
      _values[key] = v;
    }
    _persist();
    notifyListeners();
    return true;
  }

  Map<String, Object?> toJson() => {
        'version': 1,
        ..._unknown,
        for (final d in settingDefs) d.key: _values[d.key] ?? d.defaultValue,
      };

  /// Imports settings exported with [toJson]. Invalid values are ignored.
  /// Returns the number of settings applied.
  int importJson(Map<String, Object?> m) {
    final n = _applyMap(m, notify: true);
    _persist();
    return n;
  }

  void restoreDefaults() {
    _values.clear();
    _persist();
    notifyListeners();
  }

  int _applyMap(Map<String, Object?> m, {required bool notify}) {
    var n = 0;
    m.forEach((k, v) {
      final d = settingDefMap[k];
      if (d == null) {
        if (k != 'version') _unknown[k] = v;
        return;
      }
      final c = d.coerce(v);
      if (c == null) return;
      n++;
      if (c == d.defaultValue) {
        _values.remove(k);
      } else {
        _values[k] = c;
      }
    });
    if (notify) notifyListeners();
    return n;
  }

  void _persist() => _store?.save(toJson());

  Future<void> flush() => _store?.flush() ?? Future<void>.value();
}
