// Operations the toolkit can run, and the request builders used by every
// screen, the batch queue and the integration API (one place builds engine
// requests, so a conversion started from Super Media Player behaves exactly
// like one started in the toolkit).
import 'format.dart';
import 'output_naming.dart';
import 'presets.dart';

enum Operation {
  convertVideo('convert', 'Video conversion', OutputSuffix.converted),
  convertAudio('convert', 'Audio conversion', OutputSuffix.converted),
  compressVideo('convert', 'Video compression', OutputSuffix.compressed),
  compressAudio('convert', 'Audio compression', OutputSuffix.compressed),
  extractAudio('convert', 'Audio extraction', OutputSuffix.audio),
  fixAudio('convert', 'Audio compatibility repair', OutputSuffix.audioFixed),
  metadata('convert', 'Metadata update', OutputSuffix.metadata),
  removePrivateMetadata('convert', 'Private metadata removal', OutputSuffix.clean),
  inspect('inspect', 'Media inspection', ''),
  health('health', 'Health check', ''),
  repair('repair', 'Media repair', OutputSuffix.repaired),
  recover('recover', 'Media recovery', OutputSuffix.recovered),
  decoder('decoder', 'Decoder report', ''),
  frames('frames', 'Frame export', OutputSuffix.frames),
  decrypt('decrypt', 'Authorised decryption', OutputSuffix.decrypted);

  const Operation(this.jobKind, this.label, this.suffix);

  /// Native job kind ('inspect' is a synchronous analysis, not a job).
  final String jobKind;
  final String label;
  final String suffix;

  /// Writes a media file (needs an output path).
  bool get producesFile => suffix.isNotEmpty && this != Operation.frames && this != Operation.recover;

  /// Writes into a folder (several files).
  bool get producesFolder => this == Operation.frames || this == Operation.recover;

  /// Can be stored in the persistent queue. Decryption is never queued: the
  /// key or password must not be written to disk.
  bool get queueable => this != Operation.decrypt;

  static Operation? byName(String n) {
    for (final o in Operation.values) {
      if (o.name == n) return o;
    }
    return null;
  }
}

/// Options shared by the request builders (from the screens / settings).
class ConvertOptions {
  ConvertOptions({
    this.container = 'mp4',
    Map<String, Object?>? video,
    Map<String, Object?>? audio,
    this.targetMB,
    this.strict = true,
    this.maxAttempts = 4,
    this.priority = 'balanced',
    this.allowFpsReduction = false,
    this.from,
    this.to,
    this.hwMode = 'auto',
    this.keepMetadata = true,
    this.keepSubtitles = true,
    this.keepCoverArt = true,
    this.metadataSet,
    this.metadataRemove,
    this.removePrivate = false,
    this.coverImage,
  })  : video = video ?? {},
        audio = audio ?? {};

  String container;
  Map<String, Object?> video;
  Map<String, Object?> audio;
  double? targetMB;
  bool strict;
  int maxAttempts;
  String priority;
  bool allowFpsReduction;
  double? from;
  double? to;
  String hwMode;
  bool keepMetadata;
  bool keepSubtitles;
  bool keepCoverArt;
  Map<String, String>? metadataSet;
  List<String>? metadataRemove;
  bool removePrivate;
  String? coverImage;

  factory ConvertOptions.fromPreset(MediaPreset p, {String hwMode = 'auto'}) => ConvertOptions(
        container: p.container,
        video: Map.of(p.video),
        audio: Map.of(p.audio),
        targetMB: p.targetMB,
        priority: p.priority ?? 'balanced',
        hwMode: hwMode,
      );

  Map<String, Object?> toJson() => {
        'container': container,
        'video': video,
        'audio': audio,
        'targetMB': targetMB,
        'strict': strict,
        'maxAttempts': maxAttempts,
        'priority': priority,
        'allowFpsReduction': allowFpsReduction,
        'from': from,
        'to': to,
        'hwMode': hwMode,
        'keepMetadata': keepMetadata,
        'keepSubtitles': keepSubtitles,
        'keepCoverArt': keepCoverArt,
        'metadataSet': metadataSet,
        'metadataRemove': metadataRemove,
        'removePrivate': removePrivate,
        'coverImage': coverImage,
      };

  factory ConvertOptions.fromJson(Map<String, Object?> j) => ConvertOptions(
        container: j['container'] as String? ?? 'mp4',
        video: (j['video'] as Map?)?.cast<String, Object?>(),
        audio: (j['audio'] as Map?)?.cast<String, Object?>(),
        targetMB: (j['targetMB'] as num?)?.toDouble(),
        strict: j['strict'] as bool? ?? true,
        maxAttempts: (j['maxAttempts'] as num?)?.toInt() ?? 4,
        priority: j['priority'] as String? ?? 'balanced',
        allowFpsReduction: j['allowFpsReduction'] as bool? ?? false,
        from: (j['from'] as num?)?.toDouble(),
        to: (j['to'] as num?)?.toDouble(),
        hwMode: j['hwMode'] as String? ?? 'auto',
        keepMetadata: j['keepMetadata'] as bool? ?? true,
        keepSubtitles: j['keepSubtitles'] as bool? ?? true,
        keepCoverArt: j['keepCoverArt'] as bool? ?? true,
        metadataSet: (j['metadataSet'] as Map?)?.map((k, v) => MapEntry('$k', '$v')),
        metadataRemove: (j['metadataRemove'] as List?)?.map((e) => '$e').toList(),
        removePrivate: j['removePrivate'] as bool? ?? false,
        coverImage: j['coverImage'] as String?,
      );
}

/// Builds the native request for a conversion-type operation.
Map<String, Object?> buildConvertRequest(Operation op, String input, String output, ConvertOptions o) {
  final video = <String, Object?>{...o.video, 'hardware': o.hwMode};
  final audio = <String, Object?>{...o.audio};
  switch (op) {
    case Operation.convertAudio || Operation.compressAudio || Operation.extractAudio:
      video
        ..clear()
        ..['mode'] = 'drop';
    case Operation.fixAudio:
      // keep the picture untouched, make the sound compatible
      video
        ..clear()
        ..['mode'] = 'copy';
      if (audio['codec'] == null || audio['mode'] == 'copy') {
        audio
          ..remove('mode')
          ..['codec'] = 'aac';
      }
      audio['mode'] = 'encode';
    case Operation.metadata || Operation.removePrivateMetadata:
      // metadata changes never re-encode (rotation is metadata too)
      final rot = video['rotationMetadata'];
      video
        ..clear()
        ..['mode'] = 'copy';
      if (rot is int && op == Operation.metadata) video['rotationMetadata'] = rot;
      audio
        ..clear()
        ..['mode'] = 'copy';
    default:
      break;
  }
  return {
    'input': input,
    'output': output,
    'container': o.container,
    'video': video,
    'audio': audio,
    'subtitles': o.keepSubtitles ? 'auto' : 'drop',
    'keepCoverArt': o.keepCoverArt,
    'metadata': {
      'copy': o.keepMetadata,
      if (o.metadataSet != null && o.metadataSet!.isNotEmpty) 'set': o.metadataSet,
      if (o.metadataRemove != null && o.metadataRemove!.isNotEmpty) 'remove': o.metadataRemove,
      'removePrivate': o.removePrivate || op == Operation.removePrivateMetadata,
      if (o.coverImage != null && o.coverImage!.isNotEmpty) 'coverImage': o.coverImage,
    },
    if ((o.from ?? 0) > 0 || (o.to ?? 0) > 0) 'range': {'from': o.from ?? 0, 'to': o.to ?? 0},
    if (o.targetMB != null && o.targetMB! > 0 && (op == Operation.compressVideo || op == Operation.compressAudio || op == Operation.convertVideo))
      'target': {
        'megabytes': o.targetMB,
        'strict': o.strict,
        'maxAttempts': o.maxAttempts,
        'autoResolution': true,
        'priority': o.priority,
        'allowFrameRateReduction': o.allowFpsReduction,
      },
  };
}

/// Output extension for a conversion-type operation.
String outputExtension(Operation op, ConvertOptions o, String input) {
  if (op == Operation.metadata || op == Operation.removePrivateMetadata || op == Operation.fixAudio) {
    final e = extensionOf(input);
    // keep the container; unknown / raw inputs become MKV (accepts every codec)
    return op == Operation.fixAudio && !{'mp4', 'mov', 'mkv', 'm4v'}.contains(e) ? 'mkv' : (e.isEmpty ? 'mkv' : e);
  }
  return o.container;
}

/// Explains, for beginners, what a conversion will do (lossless remux,
/// video re-encoding, audio-only re-encoding, full conversion).
String describeConversion({required String? srcVideoCodec, required String? srcAudioCodec, required ConvertOptions o}) {
  final vMode = o.video['mode'] as String?;
  final aMode = o.audio['mode'] as String?;
  final vCodec = o.video['codec'] as String?;
  final aCodec = o.audio['codec'] as String?;
  final transform = o.video['width'] != null || o.video['height'] != null || o.video['fps'] != null || o.targetMB != null;
  final videoCopy = vMode == 'copy' || (!transform && vMode != 'encode' && (vCodec == null || vCodec == srcVideoCodec));
  final audioCopy = aMode == 'copy' || (aMode != 'encode' && o.audio['bitrateKbps'] == null && (aCodec == null || aCodec == srcAudioCodec));
  if (srcVideoCodec == null) return audioCopy ? 'Lossless: the audio is copied without re-encoding.' : 'The audio is re-encoded.';
  if (videoCopy && audioCopy) return 'Lossless container conversion: video and audio are copied unchanged (fast, no quality loss).';
  if (videoCopy) return 'Audio-only re-encoding: the video is copied unchanged, only the sound is converted.';
  if (audioCopy) return 'Video re-encoding: the picture is encoded again, the sound is copied unchanged.';
  return 'Full conversion: picture and sound are both encoded again.';
}
