// Batch Processing (spec 17): one persistent queue for every operation.
import 'dart:io';

import 'package:file_selector/file_selector.dart';
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/diagnostics.dart';
import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../core/operations.dart';
import '../../core/presets.dart';
import '../../core/settings.dart';
import '../../platform/platform_bridge.dart';
import '../../platform/files.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../workspace.dart';

class BatchState {
  Operation op = Operation.convertVideo;
  String preset = 'compatible';
  double targetMB = 50;
  String audioFormat = 'mp3';
}

const batchOperations = {
  Operation.convertVideo: 'Convert video (preset)',
  Operation.compressVideo: 'Compress video to a size',
  Operation.convertAudio: 'Convert audio',
  Operation.compressAudio: 'Compress audio (preset)',
  Operation.extractAudio: 'Extract audio (original stream)',
  Operation.fixAudio: 'Fix audio compatibility',
  Operation.removePrivateMetadata: 'Remove private metadata',
  Operation.inspect: 'Inspect',
  Operation.health: 'Health check',
  Operation.repair: 'Repair (automatic strategy)',
  Operation.recover: 'Recover readable parts',
};

class BatchScreen extends StatefulWidget {
  const BatchScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<BatchScreen> createState() => _BatchScreenState();
}

class _BatchScreenState extends State<BatchScreen> {
  Workspace get ws => widget.ws;
  late final BatchState st = ws.state('batch', BatchState.new);

  void _addToQueue() {
    final files = ws.filesFor(ToolModule.batch);
    if (files.isEmpty) {
      toast(context, 'Add files first.');
      return;
    }
    final tk = ws.toolkit;
    var n = 0;
    for (final f in files) {
      switch (st.op) {
        case Operation.convertVideo:
          tk.enqueueConvert(Operation.convertVideo, f, ConvertOptions.fromPreset(tk.preset(socialPresets.firstWhere((p) => p.id == st.preset)), hwMode: tk.settings.hwMode));
        case Operation.compressVideo:
          tk.compressToSize(f, st.targetMB, priority: CompressionPriority.values.firstWhere((p) => p.id == tk.settings.get<String>(SettingKeys.priority)));
        case Operation.convertAudio:
          final p = tk.preset(audioConvertPresets.firstWhere((p) => p.container == st.audioFormat && p.id != 'audio_custom', orElse: () => audioConvertPresets[3]));
          tk.enqueueConvert(Operation.convertAudio, f, ConvertOptions.fromPreset(p));
        case Operation.compressAudio:
          tk.enqueueConvert(Operation.compressAudio, f, ConvertOptions.fromPreset(tk.preset(audioCompressPresets.firstWhere((p) => p.id == st.preset, orElse: () => audioCompressPresets[4]))));
        case Operation.extractAudio:
          tk.extractAudio(f, container: 'mka');
        case Operation.fixAudio:
          tk.fixAudioCompatibility(f);
        case Operation.removePrivateMetadata:
          tk.enqueueConvert(Operation.removePrivateMetadata, f, tk.defaultOptions());
        case Operation.inspect:
          tk.queue.add(Operation.inspect, {'input': f});
        case Operation.health:
          tk.healthCheck(f);
        case Operation.repair:
          tk.repair(f);
        case Operation.recover:
          tk.recover(f);
        default:
          continue;
      }
      n++;
    }
    ws.setFiles(ToolModule.batch, const []);
    toast(context, '$n job(s) added to the queue');
  }

  Future<void> _exportReport() async {
    final redact = ws.toolkit.settings.get<bool>(SettingKeys.redactReports);
    final r = Redactor(paths: redact);
    final json = ws.toolkit.queue.reportJson(redactPath: r.path);
    final csv = ws.toolkit.queue.reportCsv(redactPath: r.path);
    await saveTextReport(context, 'processing_report', {'json': json, 'csv': csv}, tempDir: ws.toolkit.tempDir);
  }

  @override
  Widget build(BuildContext context) {
    final q = ws.toolkit.queue;
    return Scaffold(
      appBar: AppBar(title: Text(ToolModule.batch.title), actions: [
        IconButton(tooltip: 'Export processing report', onPressed: _exportReport, icon: const Icon(Icons.summarize_outlined)),
      ]),
      body: ListenableBuilder(
        listenable: q,
        builder: (context, _) => ListView(padding: const EdgeInsets.all(12), children: [
          FilesPanel(ws: ws, module: ToolModule.batch, kind: st.op == Operation.inspect || st.op == Operation.repair ? PickKind.any : PickKind.media),
          Section(title: 'What to do with these files', children: [
            ChoiceRow<Operation>(label: 'Operation', value: st.op, choices: batchOperations, onChanged: (v) => setState(() => st.op = v)),
            if (st.op == Operation.convertVideo)
              ChoiceRow<String>(label: 'Preset', value: st.preset, choices: {for (final p in socialPresets) p.id: p.label}, onChanged: (v) => setState(() => st.preset = v)),
            if (st.op == Operation.compressAudio)
              ChoiceRow<String>(
                  label: 'Preset',
                  value: audioCompressPresets.any((p) => p.id == st.preset) ? st.preset : 'ac_general',
                  choices: {for (final p in audioCompressPresets) p.id: p.label},
                  onChanged: (v) => setState(() => st.preset = v)),
            if (st.op == Operation.convertAudio)
              ChoiceRow<String>(label: 'Format', value: st.audioFormat, choices: const {'mp3': 'MP3', 'm4a': 'M4A (AAC)', 'flac': 'FLAC'}, onChanged: (v) => setState(() => st.audioFormat = v)),
            if (st.op == Operation.compressVideo)
              Row(children: [
                const SizedBox(width: 150, child: Text('Target size')),
                NumField(value: st.targetMB, min: 0.1, max: 100000, decimals: 1, suffix: 'MB', width: 140, onChanged: (v) => setState(() => st.targetMB = v)),
              ]),
            Align(
              alignment: Alignment.centerRight,
              child: FilledButton.icon(onPressed: _addToQueue, icon: const Icon(Icons.playlist_add), label: const Text('Add to queue')),
            ),
          ]),
          Section(
            title: 'Queue',
            subtitle: q.items.isEmpty
                ? 'Empty'
                : '${q.items.where((i) => i.status == JobStatus.done).length} done, ${q.pendingCount} waiting, '
                    '${q.items.where((i) => i.status == JobStatus.failed || i.status == JobStatus.interrupted).length} failed',
            trailing: Wrap(spacing: 4, children: [
              if (q.paused)
                FilledButton.icon(key: const Key('resume'), onPressed: q.resume, icon: const Icon(Icons.play_arrow), label: const Text('Resume'))
              else
                OutlinedButton.icon(key: const Key('pause'), onPressed: q.pause, icon: const Icon(Icons.pause), label: const Text('Pause')),
              IconButton(tooltip: 'Retry all failed', onPressed: q.retryAllFailed, icon: const Icon(Icons.replay)),
              IconButton(tooltip: 'Remove finished jobs from the list', onPressed: q.clearFinished, icon: const Icon(Icons.cleaning_services_outlined)),
            ]),
            children: [
              if (q.items.isNotEmpty) ...[
                LinearProgressIndicator(value: q.overallProgress),
                const SizedBox(height: 4),
                Text('Overall ${(q.overallProgress * 100).toStringAsFixed(0)} %'
                    '${q.overallEta != null ? ' - about ${formatSpan(q.overallEta)} left' : ''}'
                    '${q.paused ? ' - paused (the running job finishes; nothing new starts)' : ''}'),
              ],
              if (q.interruptedAtStart > 0)
                MessageBox(
                  '${q.interruptedAtStart} job(s) were interrupted when the app closed. Their incomplete files were removed. '
                  'A conversion cannot continue from the middle, so use Retry to process them again.',
                  tone: Tone.warning,
                ),
              ReorderableListView(
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                buildDefaultDragHandles: false,
                // onReorderItem gives the final index; JobQueue.move expects the
                // index before removal (ReorderableListView.onReorder semantics)
                onReorderItem: (from, to) => q.move(from, to > from ? to + 1 : to),
                children: [for (var i = 0; i < q.items.length; i++) _row(context, q.items[i], i)],
              ),
            ],
          ),
        ]),
      ),
    );
  }

  Widget _row(BuildContext context, QueueItem it, int index) {
    final q = ws.toolkit.queue;
    final (icon, color) = switch (it.status) {
      JobStatus.pending => (Icons.schedule, null),
      JobStatus.running => (Icons.autorenew, Theme.of(context).colorScheme.primary),
      JobStatus.done => (Icons.check_circle, Colors.green),
      JobStatus.failed => (Icons.error, Theme.of(context).colorScheme.error),
      JobStatus.interrupted => (Icons.warning_amber, Colors.orange),
      JobStatus.cancelled => (Icons.cancel_outlined, null),
      JobStatus.skipped => (Icons.skip_next, null),
    };
    return ListTile(
      key: ValueKey(it.id),
      leading: Icon(icon, color: color),
      title: Text('${it.op.label}: ${baseName(it.input)}', overflow: TextOverflow.ellipsis),
      subtitle: it.status == JobStatus.running
          ? Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
              Text('${it.stage} ${(it.progress * 100).toStringAsFixed(0)} %${it.eta != null ? ' - ${formatSpan(it.eta)} left' : ''}'),
              LinearProgressIndicator(value: it.progress <= 0 ? null : it.progress),
            ])
          : Text(it.status == JobStatus.done
              ? (it.op.producesFile ? '-> ${baseName(it.output)} (${formatBytes(it.result?['bytes'] as num?)})' : 'Done')
              : (it.error ?? it.status.name), maxLines: 2, overflow: TextOverflow.ellipsis),
      trailing: Wrap(children: [
        if (it.status == JobStatus.done && it.op.producesFile)
          IconButton(tooltip: 'Open', onPressed: () => PlatformBridge.openFile(it.output), icon: const Icon(Icons.open_in_new)),
        if (it.status == JobStatus.pending || it.status == JobStatus.interrupted)
          IconButton(tooltip: 'Skip', onPressed: () => q.skip(it.id), icon: const Icon(Icons.skip_next)),
        if (it.status == JobStatus.failed || it.status == JobStatus.cancelled || it.status == JobStatus.skipped || it.status == JobStatus.interrupted)
          IconButton(tooltip: 'Retry', onPressed: () => q.retry(it.id), icon: const Icon(Icons.replay)),
        if (it.status == JobStatus.running || it.status == JobStatus.pending)
          IconButton(tooltip: 'Cancel', onPressed: () => q.cancel(it.id), icon: const Icon(Icons.close)),
        if (it.status != JobStatus.running)
          IconButton(tooltip: 'Remove from the list (files are kept)', onPressed: () => q.remove(it.id), icon: const Icon(Icons.delete_outline)),
        ReorderableDragStartListener(index: index, child: const Padding(padding: EdgeInsets.all(8), child: Icon(Icons.drag_handle))),
      ]),
    );
  }
}

/// Asks where to save a text report (Windows: save dialog; Android: system
/// "Save as") and writes it. [variants] maps extension -> content.
Future<void> saveTextReport(BuildContext context, String baseNameNoExt, Map<String, String> variants, {required String tempDir}) async {
  final ext = variants.keys.length == 1
      ? variants.keys.first
      : await showDialog<String>(
          context: context,
          builder: (c) => SimpleDialog(title: const Text('Report format'), children: [
            for (final e in variants.keys) SimpleDialogOption(onPressed: () => Navigator.pop(c, e), child: Text(e.toUpperCase())),
          ]),
        );
  if (ext == null) return;
  final name = '${baseNameNoExt}_${DateTime.now().toIso8601String().substring(0, 19).replaceAll(':', '-')}.$ext';
  try {
    if (Platform.isAndroid) {
      final tmp = File('$tempDir/$name')..writeAsStringSync(variants[ext]!);
      final u = await PlatformBridge.saveAs(tmp.path, mime: mimeFor(name));
      tmp.deleteSync();
      if (u != null && context.mounted) toast(context, 'Report saved');
      return;
    }
    final loc = await getSaveLocation(suggestedName: name, acceptedTypeGroups: [XTypeGroup(label: ext.toUpperCase(), extensions: [ext])]);
    if (loc == null) return;
    final f = File(loc.path);
    if (f.existsSync() && context.mounted && !await confirm(context, 'Replace the report?', '${baseName(loc.path)} already exists.', ok: 'Replace')) return;
    f.writeAsStringSync(variants[ext]!);
    if (context.mounted) toast(context, 'Report saved');
  } catch (e) {
    if (context.mounted) toast(context, 'The report could not be saved: $e', error: true);
  }
}
