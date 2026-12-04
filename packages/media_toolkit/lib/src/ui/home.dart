// Dashboard and navigation (spec 4, 5, 47, 48).
import 'dart:async';
import 'dart:io';
import 'dart:ui' show AppExitResponse;

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../core/app_info.dart';
import '../core/format.dart';
import '../core/job_queue.dart';
import '../core/settings.dart';
import '../platform/files.dart';
import '../platform/platform_bridge.dart';
import 'modules.dart';
import 'screens/about_screen.dart';
import 'screens/batch_screen.dart';
import 'screens/compress_screen.dart';
import 'screens/convert_screen.dart';
import 'screens/decoder_screen.dart';
import 'screens/encrypted_screen.dart';
import 'screens/history_screen.dart';
import 'screens/inspector_screen.dart';
import 'screens/metadata_screen.dart';
import 'screens/player_screen.dart';
import 'screens/recovery_screen.dart';
import 'screens/repair_screen.dart';
import 'screens/settings_screen.dart';
import 'widgets/common.dart';
import 'workspace.dart';

/// Tools that work on one file at a time.
const singleFileModules = {ToolModule.inspector, ToolModule.decoder, ToolModule.repair, ToolModule.player};

Widget screenFor(ToolModule m, Workspace ws, {String? preset}) => switch (m) {
      ToolModule.videoConverter => ConvertScreen(ws: ws, mode: ConvertMode.video, initialPreset: preset),
      ToolModule.audioConverter => ConvertScreen(ws: ws, mode: ConvertMode.audio, initialPreset: preset),
      ToolModule.extractAudio => ConvertScreen(ws: ws, mode: ConvertMode.extract),
      ToolModule.videoCompressor => CompressScreen(ws: ws, audio: false),
      ToolModule.audioCompressor => CompressScreen(ws: ws, audio: true),
      ToolModule.batch => BatchScreen(ws: ws),
      ToolModule.inspector => InspectorScreen(ws: ws),
      ToolModule.decoder => DecoderScreen(ws: ws),
      ToolModule.repair => RepairScreen(ws: ws),
      ToolModule.recovery => RecoveryScreen(ws: ws),
      ToolModule.encrypted => EncryptedScreen(ws: ws),
      ToolModule.metadata => MetadataScreen(ws: ws),
      ToolModule.player => PlayerScreen(ws: ws),
      ToolModule.history => HistoryScreen(ws: ws),
      ToolModule.settings => SettingsScreen(ws: ws),
    };

/// Opens a tool, optionally with files (keeps the files already selected
/// there unless [files] is given). Used by the dashboard and host apps.
Future<void> openModule(BuildContext context, Workspace ws, ToolModule m, {List<String>? files, String? preset}) async {
  if (files != null && files.isNotEmpty) {
    singleFileModules.contains(m) ? ws.setFiles(m, files.take(1).toList()) : ws.addFiles(m, files);
  }
  final prev = ws.activeModule;
  ws.activeModule = m;
  await Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => screenFor(m, ws, preset: preset), settings: RouteSettings(name: m.name)));
  ws.activeModule = prev;
}

bool _typing() {
  final ctx = FocusManager.instance.primaryFocus?.context;
  return ctx != null && (ctx.widget is EditableText || ctx.findAncestorWidgetOfExactType<EditableText>() != null);
}

class ToolkitHome extends StatefulWidget {
  const ToolkitHome({super.key, required this.ws});
  final Workspace ws;

  @override
  State<ToolkitHome> createState() => _ToolkitHomeState();
}

class _ToolkitHomeState extends State<ToolkitHome> {
  Workspace get ws => widget.ws;
  final _nav = GlobalKey<NavigatorState>();
  bool _service = false;
  int _lastPercent = -1;
  late final AppLifecycleListener _life;

  @override
  void initState() {
    super.initState();
    ws.toolkit.incomingFiles.addListener(_incoming);
    ws.toolkit.queue.addListener(_queueChanged);
    ws.toolkit.finishedListeners.add(_jobFinished);
    _life = AppLifecycleListener(onPause: _flush, onHide: _flush, onDetach: _flush, onExitRequested: () async {
      await _flush();
      return AppExitResponse.exit;
    });
    // queue restored after a restart: continue with the pending jobs
    WidgetsBinding.instance.addPostFrameCallback((_) {
      ws.toolkit.queue.start();
      if (ws.toolkit.queue.interruptedAtStart > 0) _snack('${ws.toolkit.queue.interruptedAtStart} job(s) were interrupted last time - see Batch Processing to restart them.');
      if (ws.toolkit.incomingFiles.value.isNotEmpty) _incoming();
    });
  }

  @override
  void dispose() {
    ws.toolkit.incomingFiles.removeListener(_incoming);
    ws.toolkit.queue.removeListener(_queueChanged);
    ws.toolkit.finishedListeners.remove(_jobFinished);
    _life.dispose();
    super.dispose();
  }

  Future<void> _flush() => ws.toolkit.flush();

  void _snack(String s) {
    final c = _nav.currentContext;
    if (c != null) toast(c, s);
  }

  /// Android: keeps processing alive in the background with a notification.
  void _queueChanged() {
    if (!Platform.isAndroid) return;
    final q = ws.toolkit.queue;
    if (q.busy && !_service) {
      _service = true;
      PlatformBridge.jobServiceStart('JPV Media Toolkit');
    } else if (!q.busy && q.pendingCount == 0 && _service) {
      _service = false;
      _lastPercent = -1;
      PlatformBridge.jobServiceStop();
    }
    final cur = q.current;
    if (_service && cur != null) {
      final p = (cur.progress * 100).round();
      if (p != _lastPercent) {
        _lastPercent = p;
        PlatformBridge.jobServiceUpdate('${cur.op.label}: ${baseName(cur.input)}', p);
      }
    }
  }

  /// After a successful job: Android - add the result to the Gallery / Music
  /// app (setting); desktop - show it in its folder (setting).
  void _jobFinished(QueueItem it) {
    if (it.status != JobStatus.done || !it.op.producesFile) return;
    final s = ws.toolkit.settings;
    if (Platform.isAndroid) {
      if (s.get<bool>(SettingKeys.publishToGallery)) PlatformBridge.publishToGallery(it.output, mime: mimeFor(it.output));
    } else if (s.get<bool>(SettingKeys.openFolderAfter)) {
      PlatformBridge.revealInFolder(it.output);
    }
  }

  /// Dropped (Windows) or shared / "Open with" (Android) files: straight into
  /// the open tool, otherwise offer the matching actions.
  void _incoming() {
    final raw = ws.toolkit.incomingFiles.value;
    if (raw.isEmpty) return;
    ws.toolkit.incomingFiles.value = const [];
    final files = expandDropped(raw, recursive: ws.toolkit.settings.get<bool>(SettingKeys.includeSubfolders));
    if (files.isEmpty) {
      _snack('No media files were found in what was dropped.');
      return;
    }
    final m = ws.activeModule;
    if (m != null && m.acceptsFiles) {
      singleFileModules.contains(m) ? ws.setFiles(m, files.take(1).toList()) : ws.addFiles(m, files);
      ws.changed();
      _snack('${files.length} file(s) added to ${m.title}');
      return;
    }
    final c = _nav.currentContext;
    if (c == null) return;
    showModalBottomSheet<void>(
      context: c,
      showDragHandle: true,
      builder: (sc) => SafeArea(
        child: ListView(shrinkWrap: true, children: [
          ListTile(title: Text(files.length == 1 ? baseName(files.first) : '${files.length} files'), subtitle: const Text('What would you like to do?')),
          for (final (m, label) in const [
            (ToolModule.videoCompressor, 'Compress'),
            (ToolModule.videoConverter, 'Convert'),
            (ToolModule.repair, 'Repair'),
            (ToolModule.extractAudio, 'Extract Audio'),
            (ToolModule.inspector, 'Inspect'),
            (ToolModule.player, 'Play'),
            (ToolModule.batch, 'Add to Batch Processing'),
          ])
            ListTile(
              leading: Icon(m.icon),
              title: Text(label),
              onTap: () {
                Navigator.pop(sc);
                openModule(_nav.currentContext!, ws, m, files: files);
              },
            ),
        ]),
      ),
    );
  }

  Future<void> _openFilesShortcut() async {
    final m = ws.activeModule;
    final files = await pickFiles(kind: PickKind.any, multiple: m == null || !singleFileModules.contains(m));
    if (files.isEmpty) return;
    ws.toolkit.incomingFiles.value = files;
  }

  void _toggleMode() => ws.toolkit.settings.set(SettingKeys.advancedMode, !ws.toolkit.settings.advancedMode);

  @override
  Widget build(BuildContext context) {
    // Shortcuts only use modifier / function keys and are ignored while a
    // text or number field has focus, so typing is never intercepted.
    void guard(VoidCallback f) {
      if (!_typing()) f();
    }

    return CallbackShortcuts(
      bindings: {
        const SingleActivator(LogicalKeyboardKey.keyO, control: true): () => guard(_openFilesShortcut),
        const SingleActivator(LogicalKeyboardKey.comma, control: true): () => guard(() => openModule(_nav.currentContext!, ws, ToolModule.settings)),
        const SingleActivator(LogicalKeyboardKey.keyM, control: true): () => guard(_toggleMode),
        const SingleActivator(LogicalKeyboardKey.f1): () => guard(() => _nav.currentState?.push(MaterialPageRoute<void>(builder: (_) => AboutScreen(ws: ws)))),
        const SingleActivator(LogicalKeyboardKey.arrowLeft, alt: true): () => guard(() => _nav.currentState?.maybePop()),
        const SingleActivator(LogicalKeyboardKey.escape): () => guard(() => _nav.currentState?.maybePop()),
      },
      child: Focus(
        autofocus: true,
        child: Navigator(
          key: _nav,
          onGenerateRoute: (_) => MaterialPageRoute<void>(builder: (_) => Dashboard(ws: ws)),
        ),
      ),
    );
  }
}

class Dashboard extends StatelessWidget {
  const Dashboard({super.key, required this.ws});
  final Workspace ws;

  @override
  Widget build(BuildContext context) {
    final s = ws.toolkit.settings;
    return ListenableBuilder(
      listenable: Listenable.merge([s, ws.toolkit.queue]),
      builder: (context, _) {
        final adv = s.advancedMode;
        final q = ws.toolkit.queue;
        final width = MediaQuery.sizeOf(context).width;
        final cols = width >= 1200 ? 4 : width >= 840 ? 3 : width >= 520 ? 2 : 1;
        return Scaffold(
          appBar: AppBar(
            title: const Text(AppInfo.name),
            actions: [
              Tooltip(
                message: 'Switch Simple / Advanced Mode (Ctrl+M). Your files and settings are kept.',
                child: Row(children: [
                  Text(adv ? 'Advanced' : 'Simple'),
                  Switch(key: const Key('mode-switch'), value: adv, onChanged: (v) => s.set(SettingKeys.advancedMode, v)),
                ]),
              ),
              IconButton(tooltip: 'Settings (Ctrl+,)', onPressed: () => openModule(context, ws, ToolModule.settings), icon: const Icon(Icons.settings_outlined)),
              IconButton(
                tooltip: 'About (F1)',
                onPressed: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => AboutScreen(ws: ws))),
                icon: const Icon(Icons.info_outline),
              ),
            ],
          ),
          body: ListView(padding: const EdgeInsets.all(16), children: [
            if (q.busy || q.pendingCount > 0)
              Card(
                child: ListTile(
                  leading: const Icon(Icons.playlist_play),
                  title: Text(q.busy ? '${q.current!.op.label}: ${baseName(q.current!.input)}' : '${q.pendingCount} job(s) waiting${q.paused ? ' (paused)' : ''}'),
                  subtitle: q.busy ? LinearProgressIndicator(value: q.current!.progress <= 0 ? null : q.current!.progress) : null,
                  trailing: const Icon(Icons.chevron_right),
                  onTap: () => openModule(context, ws, ToolModule.batch),
                ),
              ),
            if (!adv) ...[
              Text('What would you like to do?', style: Theme.of(context).textTheme.titleLarge),
              const SizedBox(height: 8),
              Wrap(spacing: 10, runSpacing: 10, children: [
                for (final t in simpleTasks)
                  SizedBox(
                    width: cols == 1 ? double.infinity : 300,
                    child: FilledButton.tonalIcon(
                      style: FilledButton.styleFrom(alignment: Alignment.centerLeft, padding: const EdgeInsets.all(16)),
                      onPressed: () => openModule(context, ws, t.module, preset: t.preset),
                      icon: Icon(t.icon),
                      label: Text(t.label),
                    ),
                  ),
              ]),
              const SizedBox(height: 24),
              Text('All tools', style: Theme.of(context).textTheme.titleMedium),
              const SizedBox(height: 8),
            ],
            GridView.count(
              crossAxisCount: cols,
              shrinkWrap: true,
              physics: const NeverScrollableScrollPhysics(),
              childAspectRatio: cols == 1 ? 5 : 2.6,
              mainAxisSpacing: 8,
              crossAxisSpacing: 8,
              children: [
                for (final m in ToolModule.values)
                  Card(
                    key: Key('module-${m.name}'),
                    child: InkWell(
                      onTap: () => openModule(context, ws, m),
                      child: Padding(
                        padding: const EdgeInsets.all(12),
                        child: Row(children: [
                          Icon(m.icon, size: 32, color: Theme.of(context).colorScheme.primary),
                          const SizedBox(width: 12),
                          Expanded(
                            child: Column(mainAxisAlignment: MainAxisAlignment.center, crossAxisAlignment: CrossAxisAlignment.start, children: [
                              Text(m.title, style: Theme.of(context).textTheme.titleSmall),
                              if (s.get<bool>(SettingKeys.showDescriptions))
                                Text(m.description, maxLines: 2, overflow: TextOverflow.ellipsis, style: Theme.of(context).textTheme.bodySmall),
                            ]),
                          ),
                        ]),
                      ),
                    ),
                  ),
              ],
            ),
            const SizedBox(height: 16),
            Text(Platform.isAndroid ? 'Tip: share a video from your Gallery to JPV Media Toolkit.' : 'Tip: drag files from Explorer onto this window.',
                textAlign: TextAlign.center, style: Theme.of(context).textTheme.bodySmall),
          ]),
        );
      },
    );
  }
}
