// Video Converter, Audio Converter and Extract Audio (spec 9-13).
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../core/operations.dart';
import '../../core/output_naming.dart';
import '../../core/presets.dart';
import '../../core/settings.dart';
import '../../platform/files.dart';
import '../media_info.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../widgets/job_panel.dart';
import '../workspace.dart';
import 'player_screen.dart';

enum ConvertMode { video, audio, extract }

class ConvertState {
  ConvertState(this.presetId, this.options);
  String presetId;
  ConvertOptions options;
  Map<String, dynamic>? sourceInfo;
  String? sourceFor;
  final List<QueueItem> jobs = [];

  /// Extract Audio: keep the original stream (true) or convert.
  bool extractCopy = true;
  bool allTracks = false;
}

class ConvertScreen extends StatefulWidget {
  const ConvertScreen({super.key, required this.ws, required this.mode, this.initialPreset});
  final Workspace ws;
  final ConvertMode mode;
  final String? initialPreset;

  @override
  State<ConvertScreen> createState() => _ConvertScreenState();
}

const videoContainers = {'mp4': 'MP4', 'mkv': 'MKV', 'mov': 'MOV', 'webm': 'WebM', 'avi': 'AVI', 'ts': 'MPEG-TS', '3gp': '3GP', 'mpg': 'MPEG-PS', 'flv': 'FLV', 'wmv': 'WMV'};
const videoCodecs = {'h264': 'H.264 / AVC', 'hevc': 'H.265 / HEVC', 'vp9': 'VP9', 'vp8': 'VP8', 'av1': 'AV1', 'mpeg4': 'MPEG-4 Part 2', 'mpeg2': 'MPEG-2', 'mjpeg': 'Motion JPEG', 'wmv2': 'WMV2'};
const audioContainers = {'mp3': 'MP3', 'm4a': 'M4A (AAC)', 'aac': 'AAC (ADTS)', 'wav': 'WAV', 'flac': 'FLAC', 'ogg': 'OGG (Vorbis)', 'opus': 'Opus', 'aiff': 'AIFF', 'wma': 'WMA', 'ac3': 'AC3', 'mka': 'MKA (all tracks)'};
const audioCodecs = {'aac': 'AAC', 'mp3': 'MP3', 'opus': 'Opus', 'vorbis': 'Vorbis', 'flac': 'FLAC', 'alac': 'ALAC', 'pcm_s16le': 'PCM 16-bit', 'pcm_s24le': 'PCM 24-bit', 'ac3': 'AC3', 'wmav2': 'WMA'};

/// Audio codec that a container needs (audio-only outputs).
String? audioCodecForContainer(String c) => switch (c) {
      'mp3' => 'mp3',
      'm4a' || 'aac' => 'aac',
      'wav' => 'pcm_s16le',
      'flac' => 'flac',
      'ogg' => 'vorbis',
      'opus' => 'opus',
      'aiff' => 'pcm_s16be',
      'wma' => 'wmav2',
      'ac3' => 'ac3',
      _ => null,
    };

class _ConvertScreenState extends State<ConvertScreen> {
  Workspace get ws => widget.ws;
  ToolModule get module => switch (widget.mode) {
        ConvertMode.video => ToolModule.videoConverter,
        ConvertMode.audio => ToolModule.audioConverter,
        ConvertMode.extract => ToolModule.extractAudio,
      };
  List<MediaPreset> get presets => widget.mode == ConvertMode.video ? socialPresets : audioConvertPresets;
  late ConvertState st;

  @override
  void initState() {
    super.initState();
    st = ws.state('convert-${widget.mode.name}', () {
      final id = widget.initialPreset ?? (widget.mode == ConvertMode.video ? 'compatible' : 'audio_standard');
      return ConvertState(id, _optionsFor(id));
    });
    if (widget.initialPreset != null && widget.initialPreset != st.presetId) _selectPreset(widget.initialPreset!);
    _loadSource();
  }

  ConvertOptions _optionsFor(String id) {
    final tk = ws.toolkit;
    if (widget.mode == ConvertMode.extract) {
      return tk.defaultOptions()
        ..container = 'm4a'
        ..audio = {'mode': 'copy'};
    }
    final p = tk.preset(presets.firstWhere((p) => p.id == id, orElse: () => presets.first));
    final o = ConvertOptions.fromPreset(p, hwMode: tk.settings.hwMode);
    final d = tk.defaultOptions();
    o
      ..keepMetadata = d.keepMetadata
      ..keepSubtitles = d.keepSubtitles
      ..keepCoverArt = d.keepCoverArt;
    return o;
  }

  void _selectPreset(String id) {
    setState(() {
      st.presetId = id;
      st.options = _optionsFor(id);
    });
  }

  Future<void> _loadSource() async {
    final files = ws.filesFor(module);
    if (files.isEmpty || st.sourceFor == files.first) return;
    final f = files.first;
    st.sourceFor = f;
    try {
      final info = await ws.toolkit.inspect(f);
      if (mounted && st.sourceFor == f) setState(() => st.sourceInfo = info);
    } catch (_) {}
  }

  Map<String, dynamic>? _stream(String type) => firstStream(st.sourceInfo, type);

  Operation get _op => switch (widget.mode) {
        ConvertMode.video => Operation.convertVideo,
        ConvertMode.audio => Operation.convertAudio,
        ConvertMode.extract => Operation.extractAudio,
      };

  void _start({bool sample = false}) {
    final files = ws.filesFor(module);
    if (files.isEmpty) {
      toast(context, 'Choose a file first.');
      return;
    }
    final o = ConvertOptions.fromJson(st.options.toJson());
    if (widget.mode != ConvertMode.video) {
      if (widget.mode == ConvertMode.extract && st.extractCopy) {
        o.audio = {'mode': 'copy', if (st.allTracks) 'streams': 'all'};
        if (st.allTracks) o.container = 'mka';
      } else {
        final c = audioCodecForContainer(o.container);
        if (c != null) o.audio['codec'] = c;
        o.audio.remove('mode');
        if (st.allTracks && widget.mode == ConvertMode.extract) {
          o.audio['streams'] = 'all';
          o.container = 'mka';
        }
      }
    }
    final added = <QueueItem>[];
    for (final f in sample ? files.take(1) : files) {
      if (sample) {
        final from = o.from ?? 0;
        o
          ..from = from
          ..to = from + 10;
        final out = uniqueOutputPath(f, 'sample', o.container, folder: ws.toolkit.outputFolderFor(f), reserved: ws.toolkit.queue.reservedOutputs());
        added.add(ws.toolkit.enqueueConvert(_op, f, o, output: out));
      } else {
        added.add(ws.toolkit.enqueueConvert(_op, f, ConvertOptions.fromJson(o.toJson())));
      }
    }
    setState(() => st.jobs.addAll(added));
    if (ws.toolkit.queue.paused) toast(context, 'Added to the queue. The queue is paused - resume it in Batch Processing.');
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        final o = st.options;
        final title = module.title;
        return Scaffold(
          appBar: AppBar(title: Text(title)),
          body: ListView(padding: const EdgeInsets.all(12), children: [
            FilesPanel(ws: ws, module: module, kind: widget.mode == ConvertMode.audio ? PickKind.audio : (widget.mode == ConvertMode.video ? PickKind.video : PickKind.media), onChanged: _loadSource),
            if (st.sourceInfo != null) _sourceCard(context, adv),
            if (widget.mode == ConvertMode.extract) _extractCard(context, adv) else _presetCard(context),
            if (widget.mode == ConvertMode.video) _videoCard(context, o, adv),
            if (widget.mode != ConvertMode.extract || !st.extractCopy) _audioCard(context, o, adv),
            _rangeCard(context, o, adv),
            if (adv) _streamsCard(context, o),
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 8),
              child: Wrap(spacing: 8, runSpacing: 8, alignment: WrapAlignment.end, children: [
                OutlinedButton.icon(
                  onPressed: () => _start(sample: true),
                  icon: const Icon(Icons.preview_outlined),
                  label: const Text('Try a 10-second sample'),
                ),
                FilledButton.icon(
                  key: const Key('start'),
                  onPressed: _start,
                  icon: const Icon(Icons.play_arrow),
                  label: Text(ws.filesFor(module).length > 1 ? 'Convert ${ws.filesFor(module).length} files' : 'Convert'),
                ),
              ]),
            ),
            JobsPanel(toolkit: ws.toolkit, items: st.jobs, onPreview: (p) => openPlayer(context, ws, p)),
          ]),
        );
      },
    );
  }

  Widget _sourceCard(BuildContext context, bool adv) {
    final v = _stream('video');
    final a = _stream('audio');
    final info = st.sourceInfo!;
    final rows = <(String, String)>[
      ('Format', '${info['containerLong'] ?? info['container'] ?? '?'}'),
      ('Duration', formatDuration((info['duration'] as num?)?.toDouble())),
      if (v != null) ('Video', videoLine(v)),
      if (a != null) ('Audio', audioLine(a)),
    ];
    final desc = widget.mode == ConvertMode.video
        ? describeConversion(srcVideoCodec: v?['codec'] as String?, srcAudioCodec: a?['codec'] as String?, o: st.options)
        : widget.mode == ConvertMode.extract && st.extractCopy
            ? 'The original sound is copied bit for bit (no quality change).'
            : 'The sound is converted to ${audioContainers[st.options.container] ?? st.options.container}.';
    return Section(title: 'Selected file', subtitle: ws.filesFor(module).isEmpty ? null : baseName(ws.filesFor(module).first), children: [
      KeyValueTable(rows),
      const SizedBox(height: 6),
      MessageBox(desc),
      if (_estimate() != null) Text('Estimated size: ${_estimate()}', style: Theme.of(context).textTheme.bodySmall),
    ]);
  }

  String? _estimate() {
    final d = (st.sourceInfo?['duration'] as num?)?.toDouble();
    if (d == null || d <= 0) return null;
    final o = st.options;
    final span = (o.to ?? 0) > (o.from ?? 0) ? o.to! - (o.from ?? 0) : d - (o.from ?? 0);
    if (o.targetMB != null && o.targetMB! > 0) return 'at most ${formatBytes(o.targetMB! * 1e6)} (size target)';
    final vk = (o.video['bitrateKbps'] as num?)?.toDouble();
    final ak = (o.audio['bitrateKbps'] as num?)?.toDouble();
    if (widget.mode == ConvertMode.video) {
      if (vk == null) return null;
      return 'about ${formatBytes((vk + (ak ?? 128)) * 1000 / 8 * span * 1.02)}';
    }
    if (ak == null) return null;
    return 'about ${formatBytes(ak * 1000 / 8 * span * 1.01)}';
  }

  Widget _presetCard(BuildContext context) {
    final p = presets.firstWhere((p) => p.id == st.presetId, orElse: () => presets.first);
    return Section(title: 'Preset', children: [
      ChoiceRow<String>(
        label: 'Use',
        value: st.presetId,
        choices: {for (final p in presets) p.id: p.label},
        onChanged: _selectPreset,
      ),
      Text(p.description, style: Theme.of(context).textTheme.bodySmall),
      if (p.note != null) Text(p.note!, style: Theme.of(context).textTheme.bodySmall?.copyWith(fontStyle: FontStyle.italic)),
      Align(
        alignment: Alignment.centerRight,
        child: Wrap(spacing: 8, children: [
          TextButton(
            onPressed: () {
              ws.toolkit.savePresetOverride(st.presetId, {
                'container': st.options.container,
                'video': st.options.video,
                'audio': st.options.audio,
                'targetMB': st.options.targetMB,
              });
              toast(context, 'Settings remembered for "${p.label}"');
            },
            child: const Text('Remember for this preset'),
          ),
          TextButton(
            onPressed: () {
              ws.toolkit.resetPreset(st.presetId);
              _selectPreset(st.presetId);
            },
            child: const Text('Reset preset'),
          ),
        ]),
      ),
    ]);
  }

  Widget _extractCard(BuildContext context, bool adv) {
    return Section(title: 'How to extract', children: [
      RadioGroup<bool>(
        groupValue: st.extractCopy,
        onChanged: (v) => setState(() {
          st.extractCopy = v ?? true;
          st.options.container = st.extractCopy ? 'm4a' : 'mp3';
          st.options.audio = st.extractCopy ? {'mode': 'copy'} : {'codec': 'mp3', 'bitrateKbps': 192};
        }),
        child: const Column(children: [
          RadioListTile<bool>(value: true, title: Text('Keep the original sound (no re-encoding)'), subtitle: Text('Exact quality; the format follows the original codec (AAC -> M4A, MP3 -> MP3, others -> MKA).')),
          RadioListTile<bool>(value: false, title: Text('Convert to another format'), subtitle: Text('For example MP3 for DJ Mix or older players.')),
        ]),
      ),
      if (st.extractCopy)
        ChoiceRow<String>(
          label: 'Save as',
          value: st.options.container,
          choices: const {'m4a': 'M4A (for AAC sound)', 'mp3': 'MP3 (for MP3 sound)', 'mka': 'MKA (any sound)', 'flac': 'FLAC (for FLAC sound)', 'opus': 'Opus (for Opus sound)', 'wav': 'WAV (for PCM sound)'},
          help: 'If the original sound cannot be stored in this format, the job explains why and nothing is saved.',
          onChanged: (v) => setState(() => st.options.container = v),
        ),
      SwitchListTile(
        value: st.allTracks,
        title: const Text('All audio tracks (e.g. several languages)'),
        subtitle: const Text('Saved together in one MKA file.'),
        onChanged: (v) => setState(() => st.allTracks = v),
      ),
    ]);
  }

  Widget _videoCard(BuildContext context, ConvertOptions o, bool adv) {
    final quality = (o.video['quality'] as String?) ?? 'high';
    return Section(title: 'Video', children: [
      ChoiceRow<String>(label: 'Format', value: o.container, choices: videoContainers, onChanged: (v) => setState(() => o.container = v)),
      ChoiceRow<String>(
        label: 'Quality',
        value: quality,
        choices: {for (final q in VideoQuality.values) q.id: '${q.label} - ${q.description}'},
        onChanged: (v) => setState(() => o.video['quality'] = v),
      ),
      if (adv) ...[
        ChoiceRow<String>(
          label: 'Video',
          value: (o.video['mode'] as String?) == 'copy' ? 'copy' : (o.video['codec'] as String? ?? 'h264'),
          choices: {'copy': 'Copy unchanged (no re-encoding)', ...videoCodecs},
          help: 'Codecs this build cannot encode are refused with an explanation (see Settings > Codec capabilities).',
          onChanged: (v) => setState(() {
            if (v == 'copy') {
              o.video['mode'] = 'copy';
            } else {
              o.video
                ..remove('mode')
                ..['codec'] = v;
            }
          }),
        ),
        ChoiceRow<String>(
          label: 'Hardware',
          value: o.hwMode,
          choices: settingDefMap[SettingKeys.hwMode]!.choices!,
          onChanged: (v) => setState(() => o.hwMode = v),
        ),
        Row(children: [
          const SizedBox(width: 150, child: Text('Resolution')),
          NumField(value: (o.video['width'] as num?)?.toDouble() ?? 0, min: 0, max: 7680, decimals: 0, step: 2, label: 'Width', width: 110, onChanged: (v) => setState(() => v <= 0 ? o.video.remove('width') : o.video['width'] = v.round())),
          const Padding(padding: EdgeInsets.symmetric(horizontal: 6), child: Text('x')),
          NumField(value: (o.video['height'] as num?)?.toDouble() ?? 0, min: 0, max: 4320, decimals: 0, step: 2, label: 'Height', width: 110, onChanged: (v) => setState(() => v <= 0 ? o.video.remove('height') : o.video['height'] = v.round())),
          const SizedBox(width: 8),
          const Flexible(child: Text('0 = original', overflow: TextOverflow.ellipsis)),
        ]),
        ChoiceRow<String>(
          label: 'Aspect',
          value: (o.video['aspect'] as String?) ?? 'original',
          choices: const {'original': 'Original', '16:9': '16:9', '9:16': '9:16 (vertical)', '4:3': '4:3', '1:1': '1:1', '4:5': '4:5', '21:9': '21:9'},
          onChanged: (v) => setState(() => o.video['aspect'] = v),
        ),
        ChoiceRow<String>(label: 'Fit', value: (o.video['fit'] as String?) ?? 'fit', choices: settingDefMap[SettingKeys.fitMode]!.choices!, onChanged: (v) => setState(() => o.video['fit'] = v)),
        ChoiceRow<String>(
          label: 'Frame rate',
          value: _fpsKey(o.video['fps']),
          choices: const {'original': 'Original (variable stays variable)', '23.976': '23.976', '24': '24', '25': '25', '29.97': '29.97', '30': '30', '50': '50', '59.94': '59.94', '60': '60'},
          help: 'A fixed rate converts variable-frame-rate phone videos to constant frame rate (exact NTSC rates are used).',
          onChanged: (v) => setState(() => v == 'original' ? o.video.remove('fps') : o.video['fps'] = double.parse(v)),
        ),
        SliderNumField(
          label: 'Video bitrate',
          value: (o.video['bitrateKbps'] as num?)?.toDouble() ?? 0,
          min: 0,
          max: 20000,
          fieldMax: 200000,
          step: 100,
          suffix: 'kbit/s',
          help: '0 = automatic (quality level decides)',
          onChanged: (v) => setState(() => v <= 0 ? o.video.remove('bitrateKbps') : o.video['bitrateKbps'] = v),
        ),
        ChoiceRow<String>(
          label: 'Pixel format',
          value: (o.video['pixelFormat'] as String?) ?? '',
          choices: const {'': 'Automatic', 'yuv420p': 'yuv420p (most compatible)', 'yuv420p10le': 'yuv420p10le (10-bit)', 'yuv422p': 'yuv422p', 'yuv444p': 'yuv444p'},
          onChanged: (v) => setState(() => v.isEmpty ? o.video.remove('pixelFormat') : o.video['pixelFormat'] = v),
        ),
        SliderNumField(
          label: 'Keyframe every',
          value: (o.video['keyframeSeconds'] as num?)?.toDouble() ?? 2,
          min: 0.5,
          max: 10,
          step: 0.5,
          decimals: 1,
          suffix: 's',
          onChanged: (v) => setState(() => o.video['keyframeSeconds'] = v),
        ),
        SwitchListTile(
          value: o.video['denoise'] == true,
          title: const Text('Reduce noise (dim scenes)'),
          onChanged: (v) => setState(() => o.video['denoise'] = v),
        ),
      ],
    ]);
  }

  static String _fpsKey(Object? v) {
    if (v is! num) return 'original';
    return v == v.roundToDouble() ? '${v.toInt()}' : '$v';
  }

  Widget _audioCard(BuildContext context, ConvertOptions o, bool adv) {
    final isAudioOut = widget.mode != ConvertMode.video;
    return Section(title: 'Audio', children: [
      if (isAudioOut)
        ChoiceRow<String>(
          label: 'Format',
          value: o.container,
          choices: {...audioContainers}..remove('mka'),
          onChanged: (v) => setState(() {
            o.container = v;
            final c = audioCodecForContainer(v);
            if (c != null) {
              o.audio
                ..remove('mode')
                ..['codec'] = c;
            }
          }),
        ),
      if (!isAudioOut && adv)
        ChoiceRow<String>(
          label: 'Audio',
          value: (o.audio['mode'] as String?) == 'copy' ? 'copy' : (o.audio['codec'] as String? ?? 'aac'),
          choices: {'copy': 'Copy unchanged', ...audioCodecs},
          onChanged: (v) => setState(() {
            if (v == 'copy') {
              o.audio['mode'] = 'copy';
            } else {
              o.audio
                ..remove('mode')
                ..['codec'] = v;
            }
          }),
        ),
      if ((o.audio['mode'] as String?) != 'copy' && !{'flac', 'wav', 'aiff', 'alac'}.contains(o.container))
        SliderNumField(
          label: 'Bitrate',
          value: (o.audio['bitrateKbps'] as num?)?.toDouble() ?? 0,
          min: 0,
          max: 320,
          fieldMax: 512,
          step: 16,
          suffix: 'kbit/s',
          help: '0 = automatic',
          onChanged: (v) => setState(() => v <= 0 ? o.audio.remove('bitrateKbps') : o.audio['bitrateKbps'] = v.round()),
        ),
      if (adv) ...[
        ChoiceRow<int>(
          label: 'Sample rate',
          value: (o.audio['sampleRate'] as num?)?.toInt() ?? 0,
          choices: const {0: 'Original (no resampling)', 22050: '22 050 Hz', 32000: '32 000 Hz', 44100: '44 100 Hz', 48000: '48 000 Hz', 96000: '96 000 Hz'},
          onChanged: (v) => setState(() => v == 0 ? o.audio.remove('sampleRate') : o.audio['sampleRate'] = v),
        ),
        ChoiceRow<int>(
          label: 'Channels',
          value: (o.audio['channels'] as num?)?.toInt() ?? 0,
          choices: const {0: 'Original', 1: 'Mono', 2: 'Stereo', 6: '5.1 (where supported)'},
          onChanged: (v) => setState(() => v == 0 ? o.audio.remove('channels') : o.audio['channels'] = v),
        ),
        SwitchListTile(
          value: o.audio['vbr'] == true,
          title: const Text('Variable bitrate (VBR)'),
          subtitle: const Text('Better quality per byte for MP3 / AAC / Opus; the bitrate becomes an average.'),
          onChanged: (v) => setState(() => o.audio['vbr'] = v),
        ),
        SwitchListTile(
          value: o.audio['normalize'] == true,
          title: const Text('Normalise loudness (EBU R128)'),
          onChanged: (v) => setState(() => o.audio['normalize'] = v),
        ),
        SwitchListTile(
          value: o.audio['dynamicRangeCompression'] == true,
          title: const Text('Dynamic range compression'),
          subtitle: const Text('Makes quiet parts louder and loud parts quieter. This changes the sound - it does not make the file smaller.'),
          onChanged: (v) => setState(() => o.audio['dynamicRangeCompression'] = v),
        ),
      ],
      if (isAudioOut && widget.mode == ConvertMode.audio && o.container == 'flac')
        const MessageBox('Converting an MP3 or AAC file to FLAC keeps it exactly as it sounds now; it cannot bring back detail that the lossy format removed.', tone: Tone.warning),
    ]);
  }

  Widget _rangeCard(BuildContext context, ConvertOptions o, bool adv) {
    return Section(title: 'Part of the file', collapsible: true, initiallyExpanded: (o.from ?? 0) > 0 || (o.to ?? 0) > 0, subtitle: 'Leave both at 0 for the whole file', children: [
      Row(children: [
        NumField(value: o.from ?? 0, min: 0, max: 1e7, decimals: 2, step: 1, label: 'From (s)', width: 130, onChanged: (v) => setState(() => o.from = v <= 0 ? null : v)),
        const SizedBox(width: 12),
        NumField(value: o.to ?? 0, min: 0, max: 1e7, decimals: 2, step: 1, label: 'To (s)', width: 130, onChanged: (v) => setState(() => o.to = v <= 0 ? null : v)),
      ]),
      if (o.video['mode'] == 'copy' && ((o.from ?? 0) > 0))
        const Text('With "copy unchanged" the cut starts at the nearest keyframe before the chosen time.'),
    ]);
  }

  Widget _streamsCard(BuildContext context, ConvertOptions o) {
    return Section(title: 'Streams and metadata', collapsible: true, initiallyExpanded: false, children: [
      SwitchListTile(value: o.keepMetadata, title: const Text('Keep metadata'), onChanged: (v) => setState(() => o.keepMetadata = v)),
      SwitchListTile(value: o.keepSubtitles, title: const Text('Keep subtitles (if the format supports them)'), onChanged: (v) => setState(() => o.keepSubtitles = v)),
      SwitchListTile(value: o.keepCoverArt, title: const Text('Keep cover art'), onChanged: (v) => setState(() => o.keepCoverArt = v)),
      SwitchListTile(
        value: o.audio['streams'] == 'all',
        title: const Text('All audio tracks'),
        onChanged: (v) => setState(() => v ? o.audio['streams'] = 'all' : o.audio.remove('streams')),
      ),
    ]);
  }
}
