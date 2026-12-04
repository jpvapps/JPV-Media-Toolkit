// Processing History (spec 53). Removing entries never deletes media files.
import 'dart:io';

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/diagnostics.dart';
import '../../core/format.dart';
import '../../core/history.dart';
import '../../core/operations.dart';
import '../../core/settings.dart';
import '../../platform/platform_bridge.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../workspace.dart';
import 'batch_screen.dart' show saveTextReport;

class HistoryScreen extends StatefulWidget {
  const HistoryScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<HistoryScreen> createState() => _HistoryScreenState();
}

class _HistoryScreenState extends State<HistoryScreen> {
  Workspace get ws => widget.ws;
  String _query = '';
  bool? _ok;

  String _opLabel(String name) => Operation.byName(name)?.label ?? name;

  /// Queues the same operation again (new output name; never for decryption,
  /// whose key is intentionally not stored).
  void _repeat(HistoryEntry e) {
    final op = Operation.byName(e.operation);
    final req = e.request;
    if (op == null || !op.queueable || req == null) {
      toast(context, 'This operation cannot be repeated automatically (for decryption the key is never stored).');
      return;
    }
    if (!File(e.input).existsSync()) {
      toast(context, 'The original file is no longer at ${e.input}.', error: true);
      return;
    }
    final r = Map<String, Object?>.of(req);
    if (op.producesFile) {
      r['output'] = ws.toolkit.planOutput(e.input, op, extensionOf('${req['output'] ?? 'x.mp4'}'));
    }
    ws.toolkit.queue.add(op, r);
    toast(context, 'Added to the queue (Batch Processing).');
  }

  @override
  Widget build(BuildContext context) {
    final h = ws.toolkit.history;
    return Scaffold(
      appBar: AppBar(title: Text(ToolModule.history.title), actions: [
        IconButton(
          tooltip: 'Export history report',
          onPressed: () {
            final red = Redactor(paths: ws.toolkit.settings.get<bool>(SettingKeys.redactReports));
            saveTextReport(context, 'history', {'json': h.exportJson(h.search(_query, ok: _ok), redactPath: red.path)}, tempDir: ws.toolkit.tempDir);
          },
          icon: const Icon(Icons.save_alt),
        ),
        IconButton(
          tooltip: 'Clear history (files are kept)',
          onPressed: () async {
            if (await confirm(context, 'Clear the history?', 'Only the list is cleared. No media file is deleted.', ok: 'Clear', destructive: true)) h.clear();
          },
          icon: const Icon(Icons.delete_sweep_outlined),
        ),
      ]),
      body: ListenableBuilder(
        listenable: h,
        builder: (context, _) {
          final list = h.search(_query, ok: _ok);
          return Column(children: [
            Padding(
              padding: const EdgeInsets.all(12),
              child: Row(children: [
                Expanded(child: StableTextField(value: _query, label: 'Search (file name, operation, format, error)', onChanged: (v) => setState(() => _query = v))),
                const SizedBox(width: 8),
                SegmentedButton<bool?>(
                  segments: const [ButtonSegment(value: null, label: Text('All')), ButtonSegment(value: true, label: Text('Done')), ButtonSegment(value: false, label: Text('Failed'))],
                  selected: {_ok},
                  onSelectionChanged: (s) => setState(() => _ok = s.first),
                ),
              ]),
            ),
            if (!h.enabled) const MessageBox('History is turned off in Settings > Privacy; new operations are not recorded.', tone: Tone.warning),
            Expanded(
              child: list.isEmpty
                  ? const Center(child: Text('Nothing here yet.'))
                  : ListView.builder(
                      itemCount: list.length,
                      itemBuilder: (context, i) {
                        final e = list[i];
                        return ExpansionTile(
                          leading: Icon(e.ok ? Icons.check_circle : Icons.error, color: e.ok ? Colors.green : Theme.of(context).colorScheme.error),
                          title: Text('${_opLabel(e.operation)}: ${e.originalName}', overflow: TextOverflow.ellipsis),
                          subtitle: Text('${e.date.toLocal().toString().substring(0, 16)}   ${e.inputFormat}${e.outputFormat.isNotEmpty ? ' -> ${e.outputFormat}' : ''}'),
                          childrenPadding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
                          expandedCrossAxisAlignment: CrossAxisAlignment.stretch,
                          children: [
                            KeyValueTable([
                              ('Original', e.input),
                              ('Original size', formatBytes(e.inputBytes)),
                              if (e.output.isNotEmpty) ('Output', e.output),
                              if (e.outputBytes != null) ('Output size', formatBytes(e.outputBytes)),
                              if (e.seconds != null) ('Processing time', formatSpan(e.seconds)),
                              ('Result', e.ok ? 'Completed' : 'Failed'),
                              if (e.error != null) ('Error', e.error!),
                            ]),
                            Wrap(spacing: 8, children: [
                              TextButton(onPressed: () => _repeat(e), child: Text(e.ok ? 'Repeat' : 'Retry')),
                              if (e.output.isNotEmpty) TextButton(onPressed: () => PlatformBridge.openFile(e.output), child: const Text('Open output')),
                              if (e.output.isNotEmpty && !Platform.isAndroid)
                                TextButton(onPressed: () => PlatformBridge.revealInFolder(e.output), child: const Text('Open output folder')),
                              TextButton(onPressed: () => h.remove(e.id), child: const Text('Remove entry')),
                            ]),
                          ],
                        );
                      },
                    ),
            ),
          ]);
        },
      ),
    );
  }
}
