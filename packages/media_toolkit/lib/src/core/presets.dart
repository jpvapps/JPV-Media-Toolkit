// Presets for conversion and compression. A preset is only a starting point:
// every value can be changed in Advanced Mode, and each preset keeps its own
// customised values (PresetOverrides) - changing the WhatsApp preset never
// touches the YouTube preset.
//
// Platform limits change over time, so the social presets carry editable
// defaults and a note instead of hard-coded "rules".

/// Video quality levels (engine names) for conversion / compression.
enum VideoQuality {
  original('original', 'Original Quality', 'Visually lossless; large files.'),
  maximum('maximum', 'Maximum Quality', 'Very high quality.'),
  high('high', 'High Quality', 'Excellent quality, sensible size.'),
  balanced('balanced', 'Balanced', 'Good quality, noticeably smaller.'),
  small('small', 'Small File', 'Smaller; some detail is lost.'),
  maxCompression('maxCompression', 'Maximum Compression', 'Smallest; clearly lower quality.');

  const VideoQuality(this.id, this.label, this.description);
  final String id;
  final String label;
  final String description;
}

/// Common size targets (MB = 1,000,000 bytes).
const sizeTargetsMB = <double>[10, 20, 40, 50, 100, 200, 500];

/// Priorities of target-size compression (engine names).
enum CompressionPriority {
  balanced('balanced', 'Balanced', 'Balanced picture and sound.'),
  size('size', 'Maximum file-size reduction', 'Smallest file; longer keyframe interval and lower resolution when needed.'),
  video('video', 'Better visual quality', 'More bits for the picture, less for the sound.'),
  audio('audio', 'Better audio quality', 'Keeps the music clear (128 kbit/s when the size allows).');

  const CompressionPriority(this.id, this.label, this.description);
  final String id;
  final String label;
  final String description;
}

/// A conversion / compression preset: a partial engine request.
class MediaPreset {
  const MediaPreset({
    required this.id,
    required this.label,
    required this.description,
    this.container = 'mp4',
    this.video = const {},
    this.audio = const {},
    this.targetMB,
    this.priority,
    this.note,
    this.audioOnly = false,
  });

  final String id;
  final String label;
  final String description;
  final String container;
  final Map<String, Object?> video;
  final Map<String, Object?> audio;
  final double? targetMB;
  final String? priority;

  /// Shown under the preset (e.g. "check the current limits of the app").
  final String? note;
  final bool audioOnly;

  MediaPreset copyWith({String? container, Map<String, Object?>? video, Map<String, Object?>? audio, double? targetMB, bool clearTarget = false, String? priority}) =>
      MediaPreset(
        id: id,
        label: label,
        description: description,
        container: container ?? this.container,
        video: video ?? this.video,
        audio: audio ?? this.audio,
        targetMB: clearTarget ? null : (targetMB ?? this.targetMB),
        priority: priority ?? this.priority,
        note: note,
        audioOnly: audioOnly,
      );

  Map<String, Object?> toJson() => {
        'container': container,
        'video': video,
        'audio': audio,
        if (targetMB != null) 'targetMB': targetMB,
        if (priority != null) 'priority': priority,
      };

  /// Applies stored customisations (only known fields, type-checked).
  MediaPreset withOverrides(Map<String, Object?>? o) {
    if (o == null) return this;
    return copyWith(
      container: o['container'] is String ? o['container'] as String : null,
      video: o['video'] is Map ? {...video, ...(o['video'] as Map).cast<String, Object?>()} : null,
      audio: o['audio'] is Map ? {...audio, ...(o['audio'] as Map).cast<String, Object?>()} : null,
      targetMB: o['targetMB'] is num ? (o['targetMB'] as num).toDouble() : null,
      clearTarget: o.containsKey('targetMB') && o['targetMB'] == null,
      priority: o['priority'] is String ? o['priority'] as String : null,
    );
  }
}

const _h264 = {'codec': 'h264'};
const _aac = {'codec': 'aac'};

/// Social media and general presets (spec 44).
const socialPresets = <MediaPreset>[
  MediaPreset(
      id: 'youtube',
      label: 'YouTube',
      description: 'High quality MP4 (H.264 / AAC), original resolution and frame rate.',
      video: {..._h264, 'quality': 'high'},
      audio: {..._aac, 'bitrateKbps': 192}),
  MediaPreset(
      id: 'youtube_shorts',
      label: 'YouTube Shorts',
      description: 'Vertical 1080 x 1920, high quality.',
      video: {..._h264, 'quality': 'high', 'width': 1080, 'height': 1920, 'fit': 'blur'},
      audio: {..._aac, 'bitrateKbps': 192},
      note: 'Check the current maximum length of Shorts in the YouTube app.'),
  MediaPreset(
      id: 'instagram_reels',
      label: 'Instagram Reels',
      description: 'Vertical 1080 x 1920, balanced quality.',
      video: {..._h264, 'quality': 'balanced', 'width': 1080, 'height': 1920, 'fit': 'blur', 'fps': 30},
      audio: {..._aac, 'bitrateKbps': 128},
      note: 'Instagram re-compresses uploads; its current limits may change.'),
  MediaPreset(
      id: 'instagram_post',
      label: 'Instagram Post',
      description: 'Portrait 1080 x 1350 (4:5).',
      video: {..._h264, 'quality': 'balanced', 'width': 1080, 'height': 1350, 'fit': 'blur', 'fps': 30},
      audio: {..._aac, 'bitrateKbps': 128}),
  MediaPreset(
      id: 'facebook',
      label: 'Facebook',
      description: 'MP4 up to 1080p, balanced quality.',
      video: {..._h264, 'quality': 'balanced', 'height': 1080},
      audio: {..._aac, 'bitrateKbps': 128}),
  MediaPreset(
      id: 'tiktok',
      label: 'TikTok',
      description: 'Vertical 1080 x 1920, balanced quality.',
      video: {..._h264, 'quality': 'balanced', 'width': 1080, 'height': 1920, 'fit': 'blur'},
      audio: {..._aac, 'bitrateKbps': 128}),
  MediaPreset(
      id: 'whatsapp',
      label: 'WhatsApp',
      description: 'Small MP4 that WhatsApp sends without re-compressing it much.',
      video: {..._h264, 'quality': 'balanced'},
      audio: {..._aac},
      targetMB: 16,
      priority: 'balanced',
      note: 'WhatsApp\'s size limits change over time and differ for documents; adjust the target if needed.'),
  MediaPreset(
      id: 'whatsapp_status',
      label: 'WhatsApp Status',
      description: 'Vertical, small, quick to upload.',
      video: {..._h264, 'quality': 'balanced', 'width': 720, 'height': 1280, 'fit': 'blur'},
      audio: {..._aac},
      targetMB: 16,
      note: 'Status videos have a length limit set by WhatsApp; trim longer videos first.'),
  MediaPreset(
      id: 'email',
      label: 'Email',
      description: 'Fits typical attachment limits.',
      video: {..._h264, 'quality': 'small'},
      audio: {..._aac},
      targetMB: 20,
      note: 'Many mail services allow about 20-25 MB per message including all attachments.'),
  MediaPreset(
      id: 'compatible',
      label: 'General compatibility',
      description: 'MP4 with H.264 video and AAC audio: plays almost everywhere.',
      video: {..._h264, 'quality': 'high', 'pixelFormat': 'yuv420p'},
      audio: {..._aac, 'bitrateKbps': 192}),
  MediaPreset(
      id: 'archival',
      label: 'Archival storage',
      description: 'Highest quality H.264 in MKV with lossless FLAC audio.',
      container: 'mkv',
      video: {..._h264, 'quality': 'original'},
      audio: {'codec': 'flac'}),
  MediaPreset(id: 'custom', label: 'Custom', description: 'Your own settings.', video: _h264, audio: _aac),
];

/// Audio converter presets (spec 12).
const audioConvertPresets = <MediaPreset>[
  MediaPreset(
      id: 'audio_original',
      label: 'Original Quality',
      description: 'Copies the audio without re-encoding when the format allows it.',
      container: 'm4a',
      audio: {'mode': 'copy'},
      audioOnly: true),
  MediaPreset(
      id: 'audio_lossless',
      label: 'Lossless (FLAC)',
      description: 'Exact copy of the decoded sound. Note: converting a lossy file to lossless does not restore lost quality.',
      container: 'flac',
      audio: {'codec': 'flac'},
      audioOnly: true),
  MediaPreset(
      id: 'audio_hq',
      label: 'High Quality Music',
      description: 'MP3 320 kbit/s.',
      container: 'mp3',
      audio: {'codec': 'mp3', 'bitrateKbps': 320},
      audioOnly: true),
  MediaPreset(
      id: 'audio_standard',
      label: 'Standard Music',
      description: 'MP3 192 kbit/s.',
      container: 'mp3',
      audio: {'codec': 'mp3', 'bitrateKbps': 192},
      audioOnly: true),
  MediaPreset(
      id: 'audio_small',
      label: 'Small File',
      description: 'AAC 96 kbit/s (M4A).',
      container: 'm4a',
      audio: {'codec': 'aac', 'bitrateKbps': 96},
      audioOnly: true),
  MediaPreset(
      id: 'audio_voice',
      label: 'Voice Recording',
      description: 'Mono AAC 64 kbit/s - clear speech, small file.',
      container: 'm4a',
      audio: {'codec': 'aac', 'bitrateKbps': 64, 'channels': 1},
      audioOnly: true),
  MediaPreset(id: 'audio_custom', label: 'Custom', description: 'Your own settings.', container: 'mp3', audio: {'codec': 'mp3'}, audioOnly: true),
];

/// Audio file-size compression presets (spec 16). These reduce the file size;
/// they do not change loudness (dynamic range compression is a separate
/// processing option).
const audioCompressPresets = <MediaPreset>[
  MediaPreset(
      id: 'ac_dance',
      label: 'Dance music',
      description: 'AAC 160 kbit/s stereo - keeps beats and timing crisp.',
      container: 'm4a',
      audio: {'codec': 'aac', 'bitrateKbps': 160, 'channels': 2},
      audioOnly: true),
  MediaPreset(
      id: 'ac_voice',
      label: 'Voice recordings',
      description: 'Mono AAC 48 kbit/s.',
      container: 'm4a',
      audio: {'codec': 'aac', 'bitrateKbps': 48, 'channels': 1},
      audioOnly: true),
  MediaPreset(
      id: 'ac_podcast',
      label: 'Podcasts',
      description: 'Mono MP3 64 kbit/s - plays in every podcast app.',
      container: 'mp3',
      audio: {'codec': 'mp3', 'bitrateKbps': 64, 'channels': 1},
      audioOnly: true),
  MediaPreset(
      id: 'ac_whatsapp',
      label: 'WhatsApp sharing',
      description: 'AAC 96 kbit/s (M4A).',
      container: 'm4a',
      audio: {'codec': 'aac', 'bitrateKbps': 96},
      audioOnly: true),
  MediaPreset(
      id: 'ac_general',
      label: 'General listening',
      description: 'MP3 160 kbit/s.',
      container: 'mp3',
      audio: {'codec': 'mp3', 'bitrateKbps': 160},
      audioOnly: true),
  MediaPreset(
      id: 'ac_archival',
      label: 'Archival storage',
      description: 'FLAC - lossless, smaller than WAV.',
      container: 'flac',
      audio: {'codec': 'flac'},
      audioOnly: true),
];

/// Dance-class compression (spec 15): about 30-minute recordings to 40-50 MB.
class DancePreset {
  static const defaultTargetMB = 45.0;

  /// Builds the request part for a dance video. [lowLight] adds a light
  /// temporal denoiser (sensor noise in dim venues costs many bits).
  static Map<String, Object?> request({required double targetMB, required CompressionPriority priority, bool lowLight = true, bool allowFpsReduction = false}) => {
        'container': 'mp4',
        'video': {'codec': 'h264', 'denoise': lowLight},
        'audio': {'codec': 'aac'},
        'target': {
          'megabytes': targetMB,
          'strict': true,
          'autoResolution': true,
          'priority': priority.id,
          'allowFrameRateReduction': allowFpsReduction,
        },
      };

  static const explanation =
      'A 30-minute class at 40-50 MB leaves roughly 150-200 kbit/s for the picture. The app measures how much movement '
      'the video has and chooses the resolution (usually 360p-480p for fast dancing) so movement stays smooth instead '
      'of blocky. Music is kept at a bitrate that preserves timing and clarity. Fine details (faces at the back of the '
      'room, text on walls) will be softer than in the original - that is the unavoidable cost of such a small file.';
}

/// Customised values per preset id (live-saved with the settings folder).
class PresetOverrides {
  PresetOverrides([Map<String, Map<String, Object?>>? initial]) : _m = {...?initial};
  final Map<String, Map<String, Object?>> _m;

  Map<String, Object?>? operator [](String id) => _m[id];
  void set(String id, Map<String, Object?> values) => _m[id] = Map.of(values);
  void reset(String id) => _m.remove(id);
  Map<String, Object?> toJson() => {for (final e in _m.entries) e.key: e.value};

  static PresetOverrides fromJson(Object? j) {
    if (j is! Map) return PresetOverrides();
    final out = <String, Map<String, Object?>>{};
    j.forEach((k, v) {
      if (k is String && v is Map) out[k] = v.cast<String, Object?>();
    });
    return PresetOverrides(out);
  }
}
