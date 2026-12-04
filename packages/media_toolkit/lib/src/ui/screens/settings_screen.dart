// Settings (spec 55), live-saved (spec 46): every change is stored at once,
// there is no Save button. Also: import / export / restore defaults, codec
// capability report, diagnostics export, temporary-file cleanup, About.
import 'dart:convert';
import 'dart:io';

import 'package:file_selector/file_selector.dart';
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/diagnostics.dart';
import '../../core/job_queue.dart';
import '../../core/settings.dart';
import '../../platform/files.dart';
import '../../platform/platform_bridge.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../workspace.dart';
import 'about_screen.dart';
import 'batch_screen.dart' show saveTextReport;
import 'capability_screen.dart';

/// Keyboard shortcuts (they never act while a text or number field has focus).
const keyboardShortcuts = [
  ('Ctrl + O', 'Add files to the current tool'),
  ('Ctrl + ,', 'Settings'),
  ('Alt + Left / Escape', 'Back'),
  ('F1', 'About'),
  ('Ctrl + M', 'Switch Simple / Advanced Mode'),
  ('Space / Left / Right', 'Player: play-pause / previous / next frame'),
  ('Up / Down in a number field', 'Change the value (Shift x10, Alt x0.1)'),
  ('Enter / Escape in a number field', 'Apply / restore the previous value'),
];

class SettingsScreen extends StatefulWidget {
  const SettingsScreen({super.key, required this.ws, this.initial});
  final Workspace ws;
  final SettingsCategory? initial;

  @override
  State<SettingsScreen> createState() => _SettingsScreenState();
}

class _SettingsScreenState extends State<SettingsScreen> {
  Workspace get ws => widget.ws;
  late SettingsCategory _cat = widget.initial ?? SettingsCategory.general;

  Future<void> _export() async {
    final txt = const JsonEncoder.withIndent('  ').convert(ws.toolkit.settings.toJson());
    await saveTextReport(context, 'jpv_media_toolkit_settings', {'json': txt}, tempDir: ws.toolkit.tempDir);
  }

  Future<void> _import() async {
    final f = await pickFiles(kind: PickKind.any, multiple: false);
    if (f.isEmpty) return;
    try {
      final j = jsonDecode(File(f.first).readAsStringSync());
      if (j is! Map) throw const FormatException('not a settings file');
      final n = ws.toolkit.settings.importJson(j.cast<String, Object?>());
      if (mounted) toast(context, '$n settings imported');
    } catch (e) {
      if (mounted) toast(context, 'Not a valid settings file ($e)', error: true);
    }
  }

  Future<void> _diagnostics() async {
    final tk = ws.toolkit;
    Map<String, dynamic>? caps;
    try {
      caps = await tk.capabilities();
    } catch (_) {}
    final red = tk.settings.get<bool>(SettingKeys.redactReports);
    final rep = DiagnosticReport(
      engineVersion: tk.engine.version(),
      capabilities: caps,
      history: tk.history.entries,
      queueFailures: [
        for (final i in tk.queue.items)
          if (i.status == JobStatus.failed || i.status == JobStatus.interrupted)
            {'operation': i.op.label, 'input': i.input, 'error': i.error, 'notes': i.result?['notes'], 'validation': i.result?['validation']},
      ],
      extra: {'settings': tk.settings.toJson()},
    );
    if (!mounted) return;
    await saveTextReport(context, 'jpv_media_toolkit_diagnostics', {'json': rep.toJsonString(redactor: Redactor(paths: red, privateMetadata: true))}, tempDir: ws.toolkit.tempDir);
  }

  /// Deletes only the toolkit's own temporary files (stale *.part files are
  /// removed by the engine itself; outputs and originals are never touched).
  Future<void> _cleanTemp() async {
    final n = ws.toolkit.cleanTemporaryFiles();
    if (mounted) toast(context, n == 0 ? 'No temporary files to remove.' : '$n temporary item(s) removed. Originals and results were not touched.');
  }

  @override
  Widget build(BuildContext context) {
    final wide = MediaQuery.sizeOf(context).width >= 840;
    final s = ws.toolkit.settings;
    return ListenableBuilder(
      listenable: s,
      builder: (context, _) {
        final list = ListView(children: [
          for (final c in SettingsCategory.values)
            ListTile(
              selected: c == _cat,
              title: Text(c.label),
              onTap: () {
                if (c == SettingsCategory.about) {
                  Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => AboutScreen(ws: ws)));
                  return;
                }
                setState(() => _cat = c);
                if (!wide) {
                  Navigator.of(context).push(MaterialPageRoute<void>(
                    builder: (_) => Scaffold(appBar: AppBar(title: Text(c.label)), body: ListenableBuilder(listenable: s, builder: (context, _) => _page(context, c))),
                  ));
                }
              },
            ),
        ]);
        return Scaffold(
          appBar: AppBar(title: Text(ToolModule.settings.title), actions: [
            PopupMenuButton<String>(
              onSelected: (v) async {
                switch (v) {
                  case 'export':
                    await _export();
                  case 'import':
                    await _import();
                  case 'defaults':
                    if (await confirm(context, 'Restore default settings?', 'All preferences go back to their defaults. Files, queue and history are not affected.', ok: 'Restore')) s.restoreDefaults();
                }
              },
              itemBuilder: (_) => const [
                PopupMenuItem(value: 'export', child: Text('Export settings')),
                PopupMenuItem(value: 'import', child: Text('Import settings')),
                PopupMenuItem(value: 'defaults', child: Text('Restore defaults')),
              ],
            ),
          ]),
          body: Column(children: [
            if (s.saveError != null)
              MessageBox('Settings could not be saved (${s.saveError}). They stay active and saving is retried with the next change. Check free space and that the storage is available.',
                  tone: Tone.error),
            Expanded(
              child: wide
                  ? Row(children: [
                      SizedBox(width: 260, child: list),
                      const VerticalDivider(width: 1),
                      Expanded(child: _page(context, _cat)),
                    ])
                  : list,
            ),
          ]),
        );
      },
    );
  }

  Widget _page(BuildContext context, SettingsCategory c) {
    final s = ws.toolkit.settings;
    final defs = settingDefs.where((d) => d.category == c && (!d.advanced || s.advancedMode)).toList();
    final hidden = settingDefs.where((d) => d.category == c && d.advanced && !s.advancedMode).length;
    return ListView(padding: const EdgeInsets.all(16), children: [
      for (final d in defs) _setting(context, d),
      if (hidden > 0) Text('$hidden more option(s) in Advanced Mode.', style: Theme.of(context).textTheme.bodySmall),
      if (c == SettingsCategory.general || c == SettingsCategory.storage) ...[
        if (canPickFolders)
          Align(
            alignment: Alignment.centerLeft,
            child: TextButton.icon(
              onPressed: () async {
                final d = await pickFolder();
                if (d != null) s.set(SettingKeys.outputFolder, d);
              },
              icon: const Icon(Icons.folder_open),
              label: const Text('Choose output folder'),
            ),
          ),
        if (Platform.isAndroid)
          const Text('On Android, results are saved in the app\'s own folder and can be added to the Gallery, shared, or saved anywhere with "Save to folder" (no all-files access is needed).'),
      ],
      if (c == SettingsCategory.temporary)
        Align(alignment: Alignment.centerLeft, child: OutlinedButton(onPressed: _cleanTemp, child: const Text('Delete temporary files now'))),
      if (c == SettingsCategory.hardware)
        ListTile(
          leading: const Icon(Icons.developer_board),
          title: const Text('Codec and hardware capabilities'),
          subtitle: const Text('What this build can decode and encode, and which hardware encoders work on this device'),
          onTap: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => CapabilityScreen(ws: ws))),
        ),
      if (c == SettingsCategory.privacy) ...[
        const MessageBox(
            'JPV Media Toolkit works completely offline. It has no ads, accounts or telemetry, and never uploads files, previews, keys or passwords. '
            'Diagnostic reports are created only when you export one.'),
        Align(
          alignment: Alignment.centerLeft,
          child: TextButton(
            onPressed: () async {
              if (await confirm(context, 'Clear the processing history?', 'Only the list is cleared; no media file is deleted.', ok: 'Clear')) ws.toolkit.history.clear();
            },
            child: const Text('Clear processing history'),
          ),
        ),
      ],
      if (c == SettingsCategory.diagnostics) ...[
        const Text('A diagnostic report contains the app and engine versions, the operating system, available codecs, hardware acceleration, '
            'and recent failures with their error details. It never contains passwords or keys.'),
        const SizedBox(height: 8),
        Align(alignment: Alignment.centerLeft, child: FilledButton.tonal(onPressed: _diagnostics, child: const Text('Export diagnostics'))),
      ],
      if (c == SettingsCategory.shortcuts)
        KeyValueTable([for (final k in keyboardShortcuts) (k.$1, k.$2)], keyWidth: 220),
      if (c == SettingsCategory.storage && Platform.isAndroid)
        TextButton(onPressed: () => PlatformBridge.requestNotifications(), child: const Text('Allow progress notifications')),
    ]);
  }

  Widget _setting(BuildContext context, SettingDef d) {
    final s = ws.toolkit.settings;
    final v = s.get<Object>(d.key);
    final help = d.help.isEmpty ? null : Text(d.help);
    if (d.defaultValue is bool) {
      return SwitchListTile(value: v as bool, title: Text(d.label), subtitle: help, onChanged: (x) => s.set(d.key, x));
    }
    if (d.choices != null) {
      return Padding(
        padding: const EdgeInsets.symmetric(vertical: 4),
        child: ChoiceRow<String>(label: d.label, value: v as String, choices: d.choices!, help: d.help.isEmpty ? null : d.help, onChanged: (x) => s.set(d.key, x)),
      );
    }
    if (d.defaultValue is num) {
      return Padding(
        padding: const EdgeInsets.symmetric(vertical: 4),
        child: Row(children: [
          Expanded(child: Text(d.label)),
          NumField(
            key: ValueKey(d.key),
            value: (v as num).toDouble(),
            min: (d.min ?? -1e9).toDouble(),
            max: (d.max ?? 1e9).toDouble(),
            decimals: d.defaultValue is int ? 0 : 1,
            width: 140,
            onChanged: (x) => s.set(d.key, d.defaultValue is int ? x.round() : x),
          ),
        ]),
      );
    }
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 4),
      child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
        StableTextField(key: ValueKey(d.key), value: v as String, label: d.label, onChanged: (x) => s.set(d.key, x)),
        if (help != null) Padding(padding: const EdgeInsets.only(top: 2), child: help),
      ]),
    );
  }
}

/// Saves a file chosen by the user (desktop) - used by the About page for licences.
Future<void> saveBytesAs(BuildContext context, String name, List<int> bytes) async {
  final loc = await getSaveLocation(suggestedName: name);
  if (loc == null) return;
  File(loc.path).writeAsBytesSync(bytes);
}
