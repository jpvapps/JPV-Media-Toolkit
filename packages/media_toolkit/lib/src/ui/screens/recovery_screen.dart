// Media Recovery (spec 27, 29, 30, 38) - saves what still decodes from a
// damaged file - and the clearly separated note on deleted-file recovery
// (spec 52, not part of 1.0.0).
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../platform/files.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../widgets/job_panel.dart';
import '../workspace.dart';
import 'player_screen.dart';

class RecoveryState {
  final Set<String> export = {'video', 'audio'};
  String? folder;
  final List<QueueItem> jobs = [];
}

class RecoveryScreen extends StatefulWidget {
  const RecoveryScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<RecoveryScreen> createState() => _RecoveryScreenState();
}

class _RecoveryScreenState extends State<RecoveryScreen> {
  Workspace get ws => widget.ws;
  late final RecoveryState st = ws.state('recovery', RecoveryState.new);

  static const exports = {
    'video': ('Readable video', 'Everything that decodes, in one MP4'),
    'segments': ('Separate readable parts', 'One file per undamaged section'),
    'audio': ('Sound only', 'The decodable audio as M4A'),
    'frames': ('Still frames', 'One picture per second as PNG'),
    'thumbnails': ('Embedded pictures', 'Cover art and thumbnails stored in the file'),
  };

  Future<String> _outputDir(String input) async => st.folder ?? ws.toolkit.outputFolderFor(input);

  Future<void> _start() async {
    final files = ws.filesFor(ToolModule.recovery);
    if (files.isEmpty || st.export.isEmpty) {
      toast(context, files.isEmpty ? 'Choose a file first.' : 'Choose what to recover.');
      return;
    }
    for (final f in files) {
      final dir = await _outputDir(f);
      st.jobs.add(ws.toolkit.recover(f, export: st.export.toList(), outputDir: dir));
    }
    if (mounted) setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(title: Text(ToolModule.recovery.title)),
      body: ListView(padding: const EdgeInsets.all(12), children: [
        FilesPanel(ws: ws, module: ToolModule.recovery, kind: PickKind.any),
        Section(title: 'What to recover', children: [
          for (final e in exports.entries)
            CheckboxListTile(
              value: st.export.contains(e.key),
              title: Text(e.value.$1),
              subtitle: Text(e.value.$2),
              onChanged: (v) => setState(() => v == true ? st.export.add(e.key) : st.export.remove(e.key)),
            ),
          if (canPickFolders)
            Row(children: [
              Expanded(child: Text(st.folder == null ? 'Saved next to the original file' : 'Saved in ${st.folder}')),
              TextButton(
                onPressed: () async {
                  final d = await pickFolder();
                  if (d != null) setState(() => st.folder = d);
                },
                child: const Text('Choose folder'),
              ),
            ]),
          const Text('Only content that really decodes is saved. Damaged or missing sections are listed, never filled in or invented.'),
          Align(alignment: Alignment.centerRight, child: FilledButton.icon(onPressed: _start, icon: const Icon(Icons.restore), label: const Text('Recover'))),
        ]),
        JobsPanel(toolkit: ws.toolkit, items: st.jobs, onPreview: (p) => openPlayer(context, ws, p), extra: (it) => _outputs(context, it)),
        const _DeletedFilesNote(),
      ]),
    );
  }

  Widget _outputs(BuildContext context, QueueItem it) {
    final r = it.result ?? const {};
    final outs = (r['outputs'] as List? ?? const []).cast<Map>();
    final missing = (r['unavailableSections'] as List? ?? const []).cast<Map>();
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      for (final o in outs)
        ListTile(
          dense: true,
          leading: Icon(o['type'] == 'audio' ? Icons.music_note : (o['type'] == 'frames' || o['type'] == 'image' ? Icons.image_outlined : Icons.movie_outlined)),
          title: Text(o['path'] != null ? baseName('${o['path']}') : '${o['count']} frames'),
          subtitle: o['from'] != null ? Text('${formatDuration(o['from'] as num?)} - ${formatDuration(o['to'] as num?)}') : null,
          trailing: o['path'] != null && o['type'] != 'image' ? IconButton(icon: const Icon(Icons.play_arrow), onPressed: () => openPlayer(context, ws, '${o['path']}')) : null,
        ),
      if (missing.isNotEmpty)
        MessageBox('Unavailable sections: ${missing.map((m) => '${formatDuration(m['from'] as num?)}-${formatDuration(m['to'] as num?)}').join(', ')}', tone: Tone.warning),
      if (r['note'] != null) Text('${r['note']}', style: Theme.of(context).textTheme.bodySmall),
    ]);
  }
}

class _DeletedFilesNote extends StatelessWidget {
  const _DeletedFilesNote();

  @override
  Widget build(BuildContext context) {
    return const Section(
      title: 'Deleted files (separate topic)',
      collapsible: true,
      initiallyExpanded: false,
      children: [
        Text('This tool repairs and recovers files you still have. Recovering DELETED files from a disk or memory card is a different '
            'operation and is not part of version 1.0.0. Things to know before trying any undelete tool:'),
        Text('- SSDs and most phones erase deleted blocks automatically (TRIM), so deleted data is usually gone.'),
        Text('- Overwritten sectors cannot be recovered by any software.'),
        Text('- Android internal storage is encrypted and not accessible block by block without root; permanently deleted Android files '
            'generally cannot be recovered without a backup.'),
        Text('- Never save recovered files onto the same card or drive you are scanning.'),
        Text('Check your phone\'s Recently Deleted / Trash folders and your backups first.'),
      ],
    );
  }
}
