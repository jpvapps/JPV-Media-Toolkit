// Media Repair (spec 22-31, 36-40): analyse first, recommend the least
// invasive strategy with its evidence, repair into a new validated file,
// preview the result next to the original. The original is never modified.
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../core/settings.dart';
import '../../platform/files.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../widgets/frame_strip.dart';
import '../widgets/job_panel.dart';
import '../workspace.dart';
import 'player_screen.dart';

/// Health verdicts (spec 22) - wording for beginners. No percentages.
const verdictLabels = {
  'healthy': ('Healthy', Tone.success),
  'playable-with-warnings': ('Playable with warnings', Tone.info),
  'repair-possible': ('Repair may be possible', Tone.warning),
  'partial-recovery-possible': ('Partial recovery may be possible', Tone.warning),
  'unsupported-format': ('Unsupported format', Tone.error),
  'possibly-encrypted': ('Possibly encrypted', Tone.error),
  'insufficient-data': ('Insufficient recoverable data', Tone.error),
};

const strategyLabels = {
  'auto': 'Automatic (recommended)',
  'remux': 'Rebuild the container (copy streams, fix timestamps)',
  'header': 'Rebuild the MP4 / MOV header',
  'reference': 'Reconstruct with a reference video (missing index)',
  'rawstream': 'Wrap a raw video stream',
  'wav': 'Fix WAV header',
  'mp3': 'Re-sync MP3 frames',
  'deobfuscate': 'Undo simple XOR obfuscation',
  'reencode': 'Re-encode everything that decodes',
};

class RepairState {
  String? file;
  Map<String, dynamic>? health;
  Map<String, dynamic>? recommendation;
  String strategy = 'auto';
  String? reference;
  Map<String, dynamic>? refCheck;
  bool analysing = false;
  double progress = 0;
  String stage = '';
  final List<QueueItem> jobs = [];
}

class RepairScreen extends StatefulWidget {
  const RepairScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<RepairScreen> createState() => _RepairScreenState();
}

class _RepairScreenState extends State<RepairScreen> {
  Workspace get ws => widget.ws;
  late final RepairState st = ws.state('repair', RepairState.new);

  Future<void> _analyse() async {
    final f = ws.filesFor(ToolModule.repair);
    if (f.isEmpty) return;
    final path = f.first;
    setState(() {
      st
        ..file = path
        ..analysing = true
        ..health = null
        ..recommendation = null
        ..strategy = 'auto';
    });
    final rec = ws.toolkit.engine.recommendRepair(path).catchError((Object e) => <String, dynamic>{'error': '$e'});
    final h = await ws.toolkit.runDirect('health', {'input': path}, onProgress: (p, s) {
      if (mounted) {
        setState(() {
          st.progress = p;
          st.stage = s;
        });
      }
    });
    final r = await rec;
    if (!mounted || st.file != path) return;
    setState(() {
      st
        ..analysing = false
        ..health = h
        ..recommendation = r;
    });
  }

  Future<void> _pickReference() async {
    final f = await pickFiles(kind: PickKind.video, multiple: false);
    if (f.isEmpty || st.file == null) return;
    setState(() {
      st
        ..reference = f.first
        ..refCheck = null;
    });
    final c = await ws.toolkit.engine.compareReference(st.file!, f.first);
    if (mounted) setState(() => st.refCheck = c);
  }

  void _repair() {
    final f = st.file;
    if (f == null) return;
    final it = ws.toolkit.repair(f, strategy: st.strategy, reference: st.reference);
    setState(() => st.jobs.add(it));
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        final h = st.health;
        final rec = st.recommendation;
        final needsRef = rec?['needsReference'] == true || st.strategy == 'reference';
        return Scaffold(
          appBar: AppBar(title: Text(ToolModule.repair.title)),
          body: ListView(padding: const EdgeInsets.all(12), children: [
            FilesPanel(ws: ws, module: ToolModule.repair, multiple: false, kind: PickKind.any, onChanged: () {
              setState(() {
                st
                  ..health = null
                  ..recommendation = null
                  ..reference = null
                  ..refCheck = null;
              });
              _analyse();
            }),
            if (st.file == null && ws.filesFor(ToolModule.repair).isNotEmpty)
              Align(alignment: Alignment.centerRight, child: FilledButton(onPressed: _analyse, child: const Text('Check the file'))),
            if (st.analysing) Padding(padding: const EdgeInsets.all(8), child: JobProgressView(fraction: st.progress, stage: st.stage.isEmpty ? 'Checking the file' : st.stage)),
            if (h != null) _healthCard(context, h, adv),
            if (rec != null && h != null) _strategyCard(context, rec, adv, needsRef),
            JobsPanel(
              toolkit: ws.toolkit,
              items: st.jobs,
              onPreview: (p) => openPlayer(context, ws, p),
              extra: (it) => _resultExtra(context, it),
            ),
          ]),
        );
      },
    );
  }

  Widget _healthCard(BuildContext context, Map<String, dynamic> h, bool adv) {
    final v = verdictLabels[h['verdict']] ?? ('${h['verdict'] ?? 'Unknown'}', Tone.info);
    final segs = (h['readableSegments'] as List? ?? const []).cast<Map>();
    return Section(title: 'Health check', children: [
      MessageBox('${h['verdictText'] ?? ''}', title: v.$1, tone: v.$2),
      if (h['recommendation'] != null) Text('${h['recommendation']}'),
      if (segs.isNotEmpty)
        Text('Readable parts: ${segs.map((s) => '${formatDuration(s['from'] as num?)}-${formatDuration(s['to'] as num?)}').join(', ')}'),
      if (h['declaredDuration'] != null || h['measuredDuration'] != null)
        Text('Duration: declared ${formatDuration(h['declaredDuration'] as num?)}, decodable ${formatDuration(h['measuredDuration'] as num?)}'),
      for (final c in (h['checks'] as List? ?? const []).cast<Map>())
        if (adv || c['status'] != 'ok')
          ListTile(
            dense: true,
            leading: Icon(c['status'] == 'ok' ? Icons.check : (c['status'] == 'warning' ? Icons.warning_amber : Icons.error_outline)),
            title: Text('${c['check']}'),
            subtitle: Text('${c['detail']}'),
          ),
    ]);
  }

  Widget _strategyCard(BuildContext context, Map<String, dynamic> rec, bool adv, bool needsRef) {
    final recommended = '${rec['strategy'] ?? 'none'}';
    final nothing = recommended == 'none' && st.strategy == 'auto';
    final ident = rec['identification'] as Map?;
    return Section(title: 'Repair', children: [
      MessageBox(
        nothing ? '${rec['reason'] ?? 'No repair strategy applies to this file.'}' : 'Recommended: ${strategyLabels[recommended] ?? recommended}. ${rec['reason'] ?? ''}',
        tone: nothing ? Tone.warning : Tone.info,
        title: 'What the analysis suggests',
      ),
      if (adv && ident != null) ...[
        Text('Evidence', style: Theme.of(context).textTheme.titleSmall),
        for (final e in (ident['evidence'] as List? ?? const []).take(12)) Text('- $e'),
      ],
      if (adv)
        ChoiceRow<String>(
          label: 'Strategy',
          value: st.strategy,
          choices: strategyLabels,
          help: 'Automatic picks the least invasive method that fits the evidence.',
          onChanged: (v) => setState(() => st.strategy = v),
        ),
      if (needsRef) ...[
        const SizedBox(height: 8),
        const Text('This recording has no index (for example the camera stopped or the battery ran out). A short, healthy video recorded '
            'with the same device and the same settings lets the app rebuild it.'),
        Row(children: [
          Expanded(child: Text(st.reference == null ? 'No reference video chosen' : 'Reference: ${baseName(st.reference!)}')),
          OutlinedButton.icon(onPressed: _pickReference, icon: const Icon(Icons.video_file_outlined), label: const Text('Choose reference video')),
        ]),
        if (st.refCheck != null)
          MessageBox(
            st.refCheck!['compatible'] == true
                ? 'The reference matches (${st.refCheck!['videoCodec'] ?? ''} ${st.refCheck!['width'] ?? ''}x${st.refCheck!['height'] ?? ''}).'
                : 'The reference does not match: ${(st.refCheck!['notes'] as List? ?? [st.refCheck!['error'] ?? 'different settings']).join(' ')}',
            tone: st.refCheck!['compatible'] == true ? Tone.success : Tone.error,
          ),
      ],
      SwitchListTile(
        value: ws.toolkit.settings.get<bool>(SettingKeys.allowReencodeRepair),
        title: const Text('Allow re-encoding if a lossless repair is not possible'),
        onChanged: (v) => ws.toolkit.settings.set(SettingKeys.allowReencodeRepair, v),
      ),
      Align(
        alignment: Alignment.centerRight,
        child: FilledButton.icon(
          key: const Key('repair'),
          onPressed: nothing || (needsRef && st.reference == null) ? null : _repair,
          icon: const Icon(Icons.healing),
          label: const Text('Repair into a new file'),
        ),
      ),
      const Text('The original file is only read. The result is saved under a new name and kept only if it decodes.', style: TextStyle(fontStyle: FontStyle.italic)),
    ]);
  }

  Widget _resultExtra(BuildContext context, QueueItem it) {
    final r = it.result ?? const {};
    final v = r['validation'] as Map?;
    final dur = (v?['duration'] as num?)?.toDouble() ?? (r['expectedDuration'] as num?)?.toDouble() ?? 0;
    final steps = (r['steps'] as List? ?? const []);
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      if (r['strategy'] != null) Text('Method: ${strategyLabels[r['strategy']] ?? r['strategy']}'),
      if (dur > 0) Text('Recovered duration: ${formatDuration(dur)}${r['expectedDuration'] != null ? ' (expected ${formatDuration(r['expectedDuration'] as num?)})' : ''}'),
      for (final s in steps) Text('- $s'),
      const SizedBox(height: 8),
      FrameStrip(engine: ws.toolkit.engine, path: it.output, duration: dur, tolerant: false, label: 'Repaired file'),
      const SizedBox(height: 8),
      FrameStrip(engine: ws.toolkit.engine, path: it.input, duration: dur, tolerant: true, label: 'Original (as far as it decodes)'),
    ]);
  }
}
