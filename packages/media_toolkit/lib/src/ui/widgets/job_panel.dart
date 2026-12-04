import 'dart:io';

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../core/settings.dart';
import '../../core/toolkit.dart';
import '../../platform/platform_bridge.dart';
import 'common.dart';

/// Shows queued items started from a tool: progress, then the validated
/// result (or the error) with actions.
class JobsPanel extends StatelessWidget {
  const JobsPanel({super.key, required this.toolkit, required this.items, this.onPreview, this.extra});
  final MediaToolkit toolkit;
  final List<QueueItem> items;
  final void Function(String path)? onPreview;

  /// Extra widgets for a finished item (tool-specific details).
  final Widget Function(QueueItem item)? extra;

  @override
  Widget build(BuildContext context) {
    if (items.isEmpty) return const SizedBox.shrink();
    return ListenableBuilder(
      listenable: toolkit.queue,
      builder: (context, _) => Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
        for (final it in items.reversed.take(50)) _ItemCard(toolkit: toolkit, item: it, onPreview: onPreview, extra: extra),
      ]),
    );
  }
}

class _ItemCard extends StatelessWidget {
  const _ItemCard({required this.toolkit, required this.item, this.onPreview, this.extra});
  final MediaToolkit toolkit;
  final QueueItem item;
  final void Function(String path)? onPreview;
  final Widget Function(QueueItem item)? extra;

  @override
  Widget build(BuildContext context) {
    final it = item;
    final r = it.result ?? const {};
    final advanced = toolkit.settings.advancedMode;
    final children = <Widget>[
      Text('${it.op.label}: ${baseName(it.input)}', style: Theme.of(context).textTheme.titleSmall),
      const SizedBox(height: 6),
    ];
    switch (it.status) {
      case JobStatus.pending:
        children.add(Text(toolkit.queue.paused ? 'Waiting - the queue is paused (Batch Processing).' : 'Waiting in the queue...'));
      case JobStatus.running:
        children.add(JobProgressView(
          fraction: it.progress,
          stage: it.stage,
          eta: it.eta,
          onCancel: () async {
            final ask = toolkit.settings.get<bool>(SettingKeys.confirmBeforeCancel);
            if (!ask || await confirm(context, 'Cancel this job?', 'The incomplete file is deleted; the original is not affected.', ok: 'Cancel job')) {
              toolkit.queue.cancel(it.id);
            }
          },
        ));
      case JobStatus.done:
        children.add(_success(context, it, r, advanced));
      case JobStatus.failed || JobStatus.interrupted:
        children.add(MessageBox(it.error ?? 'Failed', tone: Tone.error, title: it.status == JobStatus.interrupted ? 'Interrupted' : 'Not completed', actions: [
          TextButton(onPressed: () => toolkit.queue.retry(it.id), child: const Text('Retry')),
        ]));
        if (advanced && r['notes'] is List) children.add(_notes(r['notes'] as List));
      case JobStatus.cancelled:
        children.add(const Text('Cancelled - nothing was saved.'));
      case JobStatus.skipped:
        children.add(const Text('Skipped.'));
    }
    if (it.status == JobStatus.done && extra != null) children.add(extra!(it));
    return Card(child: Padding(padding: const EdgeInsets.all(12), child: Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: children)));
  }

  Widget _success(BuildContext context, QueueItem it, Map<String, Object?> r, bool advanced) {
    final out = it.op.producesFile ? it.output : '';
    final bytes = (r['bytes'] as num?)?.toInt();
    final lines = <String>[
      if (out.isNotEmpty) 'Saved as ${baseName(out)}${bytes != null ? '  (${formatBytes(bytes)}' : ''}'
          '${bytes != null && it.inputBytes != null && it.inputBytes! > 0 ? ', ${(100 * bytes / it.inputBytes!).toStringAsFixed(0)} % of the original)' : bytes != null ? ')' : ''}',
      if (r['validation'] is Map && (r['validation'] as Map)['ok'] == true) 'Checked: the new file opens and every frame decodes.',
      if (r['originalUnchanged'] == true) 'The original file is unchanged (SHA-256 verified).',
    ];
    final notes = (r['notes'] as List?)?.cast<Object?>() ?? const [];
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      MessageBox(lines.isEmpty ? 'Done.' : lines.join('\n'), tone: Tone.success, actions: [
        if (out.isNotEmpty && onPreview != null) TextButton.icon(onPressed: () => onPreview!(out), icon: const Icon(Icons.play_arrow), label: const Text('Preview')),
        if (out.isNotEmpty) TextButton(onPressed: () => PlatformBridge.openFile(out), child: const Text('Open')),
        if (out.isNotEmpty && !Platform.isAndroid) TextButton(onPressed: () => PlatformBridge.revealInFolder(out), child: const Text('Show in folder')),
        if (out.isNotEmpty && Platform.isAndroid) ...[
          TextButton(onPressed: () => PlatformBridge.share(out, mime: mimeFor(out)), child: const Text('Share')),
          TextButton(
              onPressed: () async {
                try {
                  final u = await PlatformBridge.saveAs(out, mime: mimeFor(out));
                  if (u != null && context.mounted) toast(context, 'Saved');
                } catch (e) {
                  if (context.mounted) toast(context, '$e', error: true);
                }
              },
              child: const Text('Save to folder...')),
          TextButton(
              onPressed: () async {
                final u = await PlatformBridge.publishToGallery(out, mime: mimeFor(out));
                if (context.mounted) toast(context, u != null ? 'Added to the Gallery / Music app' : 'Could not add it to the Gallery', error: u == null);
              },
              child: const Text('Add to Gallery')),
        ],
      ]),
      if (notes.isNotEmpty && (advanced || toolkit.settings.get<bool>(SettingKeys.detailedNotes))) _notes(notes)
      else if (notes.isNotEmpty) Text(notes.first.toString(), style: Theme.of(context).textTheme.bodySmall),
      if (advanced && r['attempts'] is List && (r['attempts'] as List).length > 1)
        Text('Size attempts: ${(r['attempts'] as List).map((a) => formatBytes((a as Map)['bytes'] as num?)).join(' -> ')}', style: Theme.of(context).textTheme.bodySmall),
    ]);
  }

  Widget _notes(List notes) => Padding(
        padding: const EdgeInsets.only(top: 4),
        child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [for (final n in notes) Text('- $n')]),
      );
}
