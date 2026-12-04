// Video Compressor (spec 14, 15) and Audio Compressor (spec 16).
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../core/operations.dart';
import '../../core/presets.dart';
import '../../platform/files.dart';
import '../media_info.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../widgets/job_panel.dart';
import '../workspace.dart';
import 'convert_screen.dart' show audioCodecForContainer;
import 'player_screen.dart';

enum SizeMode { quality, target }

class CompressState {
  SizeMode mode = SizeMode.target;
  VideoQuality quality = VideoQuality.balanced;
  double targetMB = 50;
  bool strict = true;
  CompressionPriority priority = CompressionPriority.balanced;
  bool dance = false;
  bool lowLight = true;
  bool allowFps = false;
  String audioPreset = 'ac_general';
  int? audioBitrate;
  Map<String, dynamic>? info;
  String? infoFor;
  Map<String, dynamic>? plan;
  final List<QueueItem> jobs = [];
}

class CompressScreen extends StatefulWidget {
  const CompressScreen({super.key, required this.ws, required this.audio});
  final Workspace ws;
  final bool audio;

  @override
  State<CompressScreen> createState() => _CompressScreenState();
}

class _CompressScreenState extends State<CompressScreen> {
  Workspace get ws => widget.ws;
  ToolModule get module => widget.audio ? ToolModule.audioCompressor : ToolModule.videoCompressor;
  late final CompressState st = ws.state('compress-${widget.audio}', () {
    final s = CompressState();
    s.targetMB = ws.toolkit.settings.get<double>('compression.targetMB');
    s.strict = ws.toolkit.settings.get<bool>('compression.strict');
    return s;
  });

  @override
  void initState() {
    super.initState();
    _loadInfo();
  }

  Future<void> _loadInfo() async {
    final f = ws.filesFor(module);
    if (f.isEmpty || st.infoFor == f.first) return;
    st.infoFor = f.first;
    try {
      final i = await ws.toolkit.inspect(f.first);
      if (!mounted || st.infoFor != f.first) return;
      setState(() => st.info = i);
      _updatePlan();
    } catch (_) {}
  }

  double? get _duration => (st.info?['duration'] as num?)?.toDouble();

  /// Feasibility / expected quality of the size target (engine planner).
  void _updatePlan() {
    final v = firstStream(st.info, 'video');
    final d = _duration;
    if (widget.audio || v == null || d == null || d <= 0 || st.mode != SizeMode.target) {
      setState(() => st.plan = null);
      return;
    }
    try {
      final p = ws.toolkit.engine.plan({
              'duration': d,
              'srcWidth': v['width'],
              'srcHeight': v['height'],
              'fps': fpsOf(v) ?? 30,
              'videoCodec': 'h264',
              'motion': st.dance ? 0.75 : 0.5,
              'audio': firstStream(st.info, 'audio') != null,
              'video': true,
              'autoResolution': true,
              'targetMB': st.targetMB,
              'priority': (st.dance ? st.priority : CompressionPriority.balanced).id,
              'allowFrameRateReduction': st.allowFps,
            });
      setState(() => st.plan = p);
    } catch (_) {
      setState(() => st.plan = null);
    }
  }

  void _start() {
    final files = ws.filesFor(module);
    if (files.isEmpty) {
      toast(context, 'Choose a file first.');
      return;
    }
    final tk = ws.toolkit;
    final added = <QueueItem>[];
    for (final f in files) {
      if (widget.audio) {
        final p = tk.preset(audioCompressPresets.firstWhere((p) => p.id == st.audioPreset));
        final o = ConvertOptions.fromPreset(p, hwMode: tk.settings.hwMode);
        if (st.audioBitrate != null) o.audio['bitrateKbps'] = st.audioBitrate;
        final c = audioCodecForContainer(o.container);
        if (c != null) o.audio['codec'] = c;
        if (st.mode == SizeMode.target) {
          o
            ..targetMB = st.targetMB
            ..strict = st.strict;
        }
        added.add(tk.enqueueConvert(Operation.compressAudio, f, o));
        continue;
      }
      final o = tk.defaultOptions()
        ..container = 'mp4'
        ..video = {'codec': 'h264', 'autorotate': true}
        ..audio = {'codec': 'aac'};
      if (st.mode == SizeMode.quality) {
        o.video['quality'] = st.quality.id;
        o.targetMB = null;
      } else {
        o
          ..targetMB = st.targetMB
          ..strict = st.strict
          ..priority = (st.dance ? st.priority : CompressionPriority.balanced).id
          ..allowFpsReduction = st.allowFps;
        if (st.dance && st.lowLight) o.video['denoise'] = true;
      }
      added.add(tk.enqueueConvert(Operation.compressVideo, f, o));
    }
    setState(() => st.jobs.addAll(added));
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        return Scaffold(
          appBar: AppBar(title: Text(module.title)),
          body: ListView(padding: const EdgeInsets.all(12), children: [
            FilesPanel(ws: ws, module: module, kind: widget.audio ? PickKind.audio : PickKind.video, onChanged: _loadInfo),
            if (st.info != null)
              Section(title: 'Selected file', children: [
                KeyValueTable([
                  ('Size', formatBytes(st.info!['fileSize'] as num?)),
                  ('Duration', formatDuration(_duration)),
                  if (firstStream(st.info, 'video') != null) ('Video', videoLine(firstStream(st.info, 'video')!)),
                  if (firstStream(st.info, 'audio') != null) ('Audio', audioLine(firstStream(st.info, 'audio')!)),
                ]),
              ]),
            if (widget.audio) _audioPresetCard(adv),
            _sizeCard(context, adv),
            if (!widget.audio && st.mode == SizeMode.target) _danceCard(context, adv),
            if (st.plan != null) _planCard(context, adv),
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 8),
              child: Align(
                alignment: Alignment.centerRight,
                child: FilledButton.icon(
                  key: const Key('start'),
                  onPressed: _start,
                  icon: const Icon(Icons.compress),
                  label: Text(ws.filesFor(module).length > 1 ? 'Compress ${ws.filesFor(module).length} files' : 'Compress'),
                ),
              ),
            ),
            JobsPanel(toolkit: ws.toolkit, items: st.jobs, onPreview: (p) => openPlayer(context, ws, p)),
          ]),
        );
      },
    );
  }

  Widget _audioPresetCard(bool adv) {
    final p = audioCompressPresets.firstWhere((p) => p.id == st.audioPreset);
    return Section(title: 'Use', children: [
      ChoiceRow<String>(
        label: 'Preset',
        value: st.audioPreset,
        choices: {for (final p in audioCompressPresets) p.id: p.label},
        onChanged: (v) => setState(() {
          st.audioPreset = v;
          st.audioBitrate = null;
        }),
      ),
      Text(p.description, style: Theme.of(context).textTheme.bodySmall),
      if (adv && p.container != 'flac')
        SliderNumField(
          label: 'Bitrate',
          value: (st.audioBitrate ?? (p.audio['bitrateKbps'] as num?)?.toInt() ?? 128).toDouble(),
          min: 24,
          max: 320,
          step: 8,
          suffix: 'kbit/s',
          onChanged: (v) => setState(() => st.audioBitrate = v.round()),
        ),
      const Text('This makes the file smaller. It does not change loudness - for that, use "Dynamic range compression" in the Audio Converter (Advanced Mode).'),
    ]);
  }

  Widget _sizeCard(BuildContext context, bool adv) {
    return Section(title: widget.audio ? 'Size' : 'How small?', children: [
      SegmentedButton<SizeMode>(
        segments: const [
          ButtonSegment(value: SizeMode.target, label: Text('Target size'), icon: Icon(Icons.straighten)),
          ButtonSegment(value: SizeMode.quality, label: Text('Quality level'), icon: Icon(Icons.high_quality_outlined)),
        ],
        selected: {st.mode},
        onSelectionChanged: (s) {
          setState(() => st.mode = s.first);
          _updatePlan();
        },
      ),
      const SizedBox(height: 8),
      if (st.mode == SizeMode.quality && !widget.audio)
        for (final q in VideoQuality.values)
          RadioGroup<VideoQuality>(
            groupValue: st.quality,
            onChanged: (v) => setState(() => st.quality = v ?? st.quality),
            child: RadioListTile<VideoQuality>(value: q, title: Text(q.label), subtitle: Text(q.description), dense: true),
          ),
      if (st.mode == SizeMode.quality && widget.audio) const Text('The preset\'s bitrate decides the size.'),
      if (st.mode == SizeMode.target) ...[
        Wrap(spacing: 6, runSpacing: 6, children: [
          for (final mb in sizeTargetsMB)
            ChoiceChip(
              label: Text('${mb.toStringAsFixed(0)} MB'),
              selected: st.targetMB == mb,
              onSelected: (_) {
                setState(() => st.targetMB = mb);
                _updatePlan();
              },
            ),
        ]),
        const SizedBox(height: 8),
        Row(children: [
          const SizedBox(width: 150, child: Text('Custom size')),
          NumField(
            key: const Key('target-mb'),
            value: st.targetMB,
            min: 0.1,
            max: 100000,
            step: 1,
            decimals: 1,
            suffix: 'MB',
            width: 140,
            onChanged: (v) {
              setState(() => st.targetMB = v);
              _updatePlan();
            },
          ),
        ]),
        SwitchListTile(
          value: st.strict,
          title: const Text('Never larger than the target'),
          subtitle: Text(st.strict
              ? 'Strict: the file is checked after encoding and re-made with corrected settings if it is too big.'
              : 'Approximate: the result may be slightly above or below the target.'),
          onChanged: (v) => setState(() => st.strict = v),
        ),
        if (_duration != null && st.targetMB > 0)
          Text('That is about ${(st.targetMB * 8000 / _duration!).round()} kbit/s for picture and sound together.', style: Theme.of(context).textTheme.bodySmall),
      ],
    ]);
  }

  Widget _danceCard(BuildContext context, bool adv) {
    return Section(title: 'Dance and fast-movement videos', children: [
      SwitchListTile(
        value: st.dance,
        title: const Text('Optimise for dance classes'),
        subtitle: const Text('Measures the movement, keeps the full length and the music timing.'),
        onChanged: (v) {
          setState(() {
            st.dance = v;
            if (v && st.targetMB == ws.toolkit.settings.get<double>('compression.targetMB')) st.targetMB = DancePreset.defaultTargetMB;
          });
          _updatePlan();
        },
      ),
      if (st.dance) ...[
        for (final p in CompressionPriority.values)
          RadioGroup<CompressionPriority>(
            groupValue: st.priority,
            onChanged: (v) {
              setState(() => st.priority = v ?? st.priority);
              _updatePlan();
            },
            child: RadioListTile<CompressionPriority>(value: p, title: Text(p.label), subtitle: Text(p.description), dense: true),
          ),
        SwitchListTile(
          value: st.lowLight,
          title: const Text('Dim venue (reduce sensor noise)'),
          subtitle: const Text('Noise from dark rooms wastes many bits; a light temporal filter removes it.'),
          onChanged: (v) => setState(() => st.lowLight = v),
        ),
        MessageBox(DancePreset.explanation),
      ],
      if (adv || st.dance)
        SwitchListTile(
          value: st.allowFps,
          title: const Text('Allow a lower frame rate for very small targets'),
          subtitle: const Text('Off: the original frame rate is kept as long as possible. On: smoother than skipped frames when the size is very small.'),
          onChanged: (v) {
            setState(() => st.allowFps = v);
            _updatePlan();
          },
        ),
    ]);
  }

  Widget _planCard(BuildContext context, bool adv) {
    final p = st.plan!;
    final feasible = p['feasible'] != false;
    final warnings = (p['warnings'] as List? ?? const []).cast<Object?>();
    return Section(title: 'What to expect', children: [
      if (!feasible)
        MessageBox('This size is too small for this video: ${warnings.isNotEmpty ? warnings.first : 'choose a larger size or a shorter part.'}', tone: Tone.error)
      else
        KeyValueTable([
          ('Resolution', '${p['width']} x ${p['height']}'),
          ('Video', '${p['videoKbps']} kbit/s'),
          ('Audio', '${p['audioKbps']} kbit/s'),
          ('Expected quality', '${p['expectedQuality'] ?? '-'}'),
          if (adv && p['fps'] != null) ('Frame rate', '${p['fps']}'),
        ]),
      for (final w in warnings) if (feasible) Text('- $w'),
      const Text('These are estimates before encoding. The real size is measured afterwards; extreme compression cannot keep the original quality.',
          style: TextStyle(fontStyle: FontStyle.italic)),
    ]);
  }
}
