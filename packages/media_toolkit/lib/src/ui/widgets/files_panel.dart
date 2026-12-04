import 'dart:io';

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/format.dart';
import '../../core/settings.dart';
import '../../platform/files.dart';
import '../modules.dart';
import '../workspace.dart';

/// Selected files of a tool: add files / a folder, remove, clear. Dropped and
/// shared files arrive here too (the home screen routes them).
class FilesPanel extends StatelessWidget {
  const FilesPanel({super.key, required this.ws, required this.module, this.kind = PickKind.media, this.multiple = true, this.title, this.onChanged});
  final Workspace ws;
  final ToolModule module;
  final PickKind kind;
  final bool multiple;
  final String? title;
  final VoidCallback? onChanged;

  Future<void> _add(BuildContext context) async {
    final f = await pickFiles(kind: kind, multiple: multiple);
    if (f.isEmpty) return;
    multiple ? ws.addFiles(module, f) : ws.setFiles(module, f.take(1).toList());
    onChanged?.call();
  }

  Future<void> _addFolder(BuildContext context) async {
    final d = await pickFolder();
    if (d == null) return;
    final rec = ws.toolkit.settings.get<bool>(SettingKeys.includeSubfolders);
    final f = mediaFilesIn(d, recursive: rec, includeUnknown: kind == PickKind.any);
    if (f.isEmpty) {
      if (context.mounted) {
        ScaffoldMessenger.of(context).showSnackBar(const SnackBar(content: Text('No media files found in that folder.')));
      }
      return;
    }
    ws.addFiles(module, f);
    onChanged?.call();
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: ws,
      builder: (context, _) {
        final files = ws.filesFor(module);
        return Card(
          child: Padding(
            padding: const EdgeInsets.all(12),
            child: Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
              Row(children: [
                Expanded(child: Text(title ?? (multiple ? 'Files (${files.length})' : 'File'), style: Theme.of(context).textTheme.titleMedium)),
                FilledButton.tonalIcon(
                  key: const Key('add-files'),
                  onPressed: () => _add(context),
                  icon: const Icon(Icons.add),
                  label: Text(multiple ? 'Add files' : (files.isEmpty ? 'Choose file' : 'Change file')),
                ),
                if (multiple && canPickFolders) ...[
                  const SizedBox(width: 8),
                  OutlinedButton.icon(onPressed: () => _addFolder(context), icon: const Icon(Icons.folder_open), label: const Text('Add folder')),
                ],
                if (files.isNotEmpty && multiple)
                  IconButton(
                    tooltip: 'Clear the list (files are not deleted)',
                    onPressed: () {
                      ws.setFiles(module, const []);
                      onChanged?.call();
                    },
                    icon: const Icon(Icons.clear_all),
                  ),
              ]),
              if (files.isEmpty)
                Padding(
                  padding: const EdgeInsets.symmetric(vertical: 16),
                  child: Text(
                    Platform.isAndroid ? 'Choose a file, or share one to JPV Media Toolkit from your Gallery or file manager.' : 'Choose a file or drag it here from Explorer.',
                    textAlign: TextAlign.center,
                    style: Theme.of(context).textTheme.bodySmall,
                  ),
                ),
              for (final f in files.take(200))
                ListTile(
                  dense: true,
                  leading: Icon(looksLikeAudio(f) ? Icons.music_note : (looksLikeVideo(f) ? Icons.movie : Icons.insert_drive_file_outlined)),
                  title: Text(baseName(f), overflow: TextOverflow.ellipsis),
                  subtitle: Text(_size(f), style: Theme.of(context).textTheme.bodySmall),
                  trailing: IconButton(
                    tooltip: 'Remove from the list',
                    icon: const Icon(Icons.close),
                    onPressed: () {
                      ws.removeFile(module, f);
                      onChanged?.call();
                    },
                  ),
                ),
              if (files.length > 200) Text('... and ${files.length - 200} more', textAlign: TextAlign.center),
            ]),
          ),
        );
      },
    );
  }

  static String _size(String f) {
    try {
      return '${formatBytes(File(f).lengthSync())}   ${dirName(f)}';
    } catch (_) {
      return 'not readable';
    }
  }
}
