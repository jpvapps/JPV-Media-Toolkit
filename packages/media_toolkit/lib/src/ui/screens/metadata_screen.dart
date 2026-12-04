// Metadata Editor (spec 43): shows the tags of a file, lets the user change
// common fields, artwork and rotation, or remove private metadata - always
// into a new file, without re-encoding. Existing metadata is kept unless the
// user changes it.
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/diagnostics.dart';
import '../../core/format.dart';
import '../../core/job_queue.dart';
import '../../core/operations.dart';
import '../../platform/files.dart';
import '../media_info.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../widgets/job_panel.dart';
import '../workspace.dart';
import 'player_screen.dart';

const audioTagFields = {
  'title': 'Title',
  'artist': 'Artist',
  'album': 'Album',
  'album_artist': 'Album artist',
  'genre': 'Genre',
  'date': 'Year',
  'track': 'Track number',
  'composer': 'Composer',
  'comment': 'Comments',
  'TBPM': 'BPM',
};
const videoTagFields = {
  'title': 'Title',
  'description': 'Description',
  'artist': 'Author',
  'creation_time': 'Creation time (YYYY-MM-DDTHH:MM:SS)',
  'comment': 'Comments',
};

class MetadataState {
  String? file;
  Map<String, dynamic>? info;
  final Map<String, String> edits = {};
  final Set<String> remove = {};
  String? cover;
  int? rotation;
  final List<QueueItem> jobs = [];
}

class MetadataScreen extends StatefulWidget {
  const MetadataScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<MetadataScreen> createState() => _MetadataScreenState();
}

class _MetadataScreenState extends State<MetadataScreen> {
  Workspace get ws => widget.ws;
  late final MetadataState st = ws.state('metadata', MetadataState.new);

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    final f = ws.filesFor(ToolModule.metadata);
    if (f.isEmpty || st.file == f.first) return;
    st
      ..file = f.first
      ..info = null
      ..edits.clear()
      ..remove.clear()
      ..cover = null
      ..rotation = null;
    final i = await ws.toolkit.inspect(f.first).catchError((Object _) => <String, dynamic>{});
    if (mounted && st.file == f.first) setState(() => st.info = i);
  }

  Map<String, String> get _tags => {for (final e in ((st.info?['tags'] as Map?) ?? const {}).entries) '${e.key}': '${e.value}'};

  bool get _isAudio => firstStream(st.info, 'video') == null;

  String? _tagValue(String key) {
    final t = _tags;
    for (final e in t.entries) {
      if (e.key.toLowerCase() == key.toLowerCase()) return e.value;
    }
    return null;
  }

  void _apply({required bool removePrivate}) {
    final files = ws.filesFor(ToolModule.metadata);
    if (files.isEmpty) return;
    final tk = ws.toolkit;
    for (final f in files) {
      final o = tk.defaultOptions()
        ..keepMetadata = true
        ..keepCoverArt = true
        ..metadataSet = removePrivate ? null : Map.of(st.edits)
        ..metadataRemove = removePrivate ? null : st.remove.toList()
        ..removePrivate = removePrivate
        ..coverImage = removePrivate ? null : st.cover;
      if (!removePrivate && st.rotation != null) o.video['rotationMetadata'] = st.rotation;
      st.jobs.add(tk.enqueueConvert(removePrivate ? Operation.removePrivateMetadata : Operation.metadata, f, o));
    }
    setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    final fields = _isAudio ? audioTagFields : videoTagFields;
    final tags = _tags;
    final files = ws.filesFor(ToolModule.metadata);
    final v = firstStream(st.info, 'video');
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        return Scaffold(
          appBar: AppBar(title: Text(ToolModule.metadata.title)),
          body: ListView(padding: const EdgeInsets.all(12), children: [
            FilesPanel(ws: ws, module: ToolModule.metadata, onChanged: () {
              st.file = null;
              _load();
            }),
            if (files.length > 1)
              const MessageBox('Several files are selected: the fields you change are written to every file; all other metadata of each file is kept.'),
            if (st.info != null) ...[
              Section(title: files.length > 1 ? 'Fields to set (shown: first file)' : 'Fields', children: [
                for (final e in fields.entries)
                  Padding(
                    padding: const EdgeInsets.symmetric(vertical: 4),
                    child: StableTextField(
                      key: ValueKey('${st.file}-${e.key}'),
                      value: st.edits[e.key] ?? _tagValue(e.key) ?? '',
                      label: e.value,
                      maxLines: e.key == 'description' || e.key == 'comment' ? 3 : 1,
                      onChanged: (val) => st.edits[e.key] = val,
                    ),
                  ),
                if (_isAudio)
                  Row(children: [
                    Expanded(child: Text(st.cover == null ? 'Album artwork: ${streamsOf(st.info).any(isCoverArt) ? 'present (kept)' : 'none'}' : 'New artwork: ${baseName(st.cover!)}')),
                    TextButton(
                      onPressed: () async {
                        final f = await pickFiles(kind: PickKind.image, multiple: false);
                        if (f.isNotEmpty) setState(() => st.cover = f.first);
                      },
                      child: const Text('Choose artwork'),
                    ),
                  ]),
                if (v != null)
                  ChoiceRow<int>(
                    label: 'Rotation',
                    value: st.rotation ?? ((v['rotation'] as num?)?.toInt() ?? 0),
                    choices: const {0: '0°', 90: '90°', 180: '180°', 270: '270°'},
                    help: 'Changes only the rotation flag; the picture is not re-encoded.',
                    onChanged: (r) => setState(() => st.rotation = r),
                  ),
              ]),
              if (adv)
                Section(title: 'All tags in the file', collapsible: true, initiallyExpanded: false, children: [
                  for (final e in tags.entries)
                    Row(children: [
                      Expanded(child: Text('${e.key}: ${e.value}${isPrivateMetadataKey(e.key) ? '   (private)' : ''}')),
                      Checkbox(
                        value: st.remove.contains(e.key),
                        onChanged: (c) => setState(() => c == true ? st.remove.add(e.key) : st.remove.remove(e.key)),
                      ),
                      const Text('remove'),
                    ]),
                  if (tags.isEmpty) const Text('No tags.'),
                ]),
              Wrap(alignment: WrapAlignment.end, spacing: 8, runSpacing: 8, children: [
                OutlinedButton.icon(
                  onPressed: () => _apply(removePrivate: true),
                  icon: const Icon(Icons.privacy_tip_outlined),
                  label: const Text('Remove private metadata'),
                ),
                FilledButton.icon(onPressed: () => _apply(removePrivate: false), icon: const Icon(Icons.save_outlined), label: const Text('Save as new file')),
              ]),
              const Text('"Remove private metadata" removes location, device model / serial and owner fields. Technical data needed for playback '
                  '(rotation, colour, chapters, language) is kept. The original file is not changed.',
                  style: TextStyle(fontStyle: FontStyle.italic)),
            ],
            JobsPanel(toolkit: ws.toolkit, items: st.jobs, onPreview: (p) => openPlayer(context, ws, p)),
          ]),
        );
      },
    );
  }
}
