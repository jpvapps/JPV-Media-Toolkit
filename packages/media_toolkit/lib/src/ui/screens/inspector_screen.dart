// Media Inspector (spec 18), Unknown File Identification (spec 19) and the
// hexadecimal inspector (spec 20). Everything here only reads the file.
import 'dart:convert';

// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/diagnostics.dart';
import '../../core/format.dart';
import '../../core/settings.dart';
import '../../platform/files.dart';
import '../media_info.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../workspace.dart';
import 'batch_screen.dart' show saveTextReport;
import 'hex_view.dart';

class InspectorState {
  String? file;
  Map<String, dynamic>? info;
  Map<String, dynamic>? ident;
  Map<String, dynamic>? mp4;
  bool loading = false;
}

class InspectorScreen extends StatefulWidget {
  const InspectorScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<InspectorScreen> createState() => _InspectorScreenState();
}

class _InspectorScreenState extends State<InspectorScreen> {
  Workspace get ws => widget.ws;
  late final InspectorState st = ws.state('inspector', InspectorState.new);

  @override
  void initState() {
    super.initState();
    _analyse();
  }

  Future<void> _analyse() async {
    final f = ws.filesFor(ToolModule.inspector);
    if (f.isEmpty || (st.file == f.first && st.info != null)) return;
    final path = f.first;
    setState(() {
      st
        ..file = path
        ..loading = true
        ..info = null
        ..ident = null
        ..mp4 = null;
    });
    final results = await Future.wait<Map<String, dynamic>?>([
      ws.toolkit.inspect(path).then<Map<String, dynamic>?>((v) => v).catchError((Object _) => null),
      ws.toolkit.identify(path).then<Map<String, dynamic>?>((v) => v).catchError((Object _) => null),
    ]);
    Map<String, dynamic>? mp4;
    try {
      mp4 = await ws.toolkit.engine.mp4Structure(path);
    } catch (_) {}
    if (!mounted || st.file != path) return;
    setState(() {
      st
        ..info = results[0]
        ..ident = results[1]
        ..mp4 = mp4
        ..loading = false;
    });
  }

  String _report({required bool redact}) {
    final r = Redactor(paths: redact);
    return const JsonEncoder.withIndent('  ').convert({
      'tool': 'JPV Media Toolkit - Media Inspector',
      'created': DateTime.now().toIso8601String(),
      'file': r.path(st.file ?? ''),
      'summary': st.info?['summary'],
      'identification': r.json(st.ident),
      'technical': r.json(st.info),
      if (st.mp4 != null) 'mp4Structure': st.mp4,
    });
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        final tabs = <(String, Widget)>[
          ('Summary', _summary(context)),
          ('Identification', _identification(context, adv)),
          if (adv) ('Technical', _technical(context)),
          if (adv && st.mp4 != null && st.mp4!['isoLike'] == true) ('MP4 structure', _structure(context)),
          if (adv && st.file != null) ('Hex', HexView(path: st.file!, structures: _structures())),
        ];
        return DefaultTabController(
          key: ValueKey(tabs.length),
          length: tabs.length,
          child: Scaffold(
            appBar: AppBar(
              title: Text(ToolModule.inspector.title),
              actions: [
                if (st.info != null || st.ident != null) ...[
                  IconButton(
                    tooltip: 'Copy the report',
                    onPressed: () => copyText(context, _report(redact: false), what: 'Report copied'),
                    icon: const Icon(Icons.copy_all),
                  ),
                  IconButton(
                    tooltip: 'Export the report',
                    onPressed: () => saveTextReport(context, 'inspection_${stemOf(st.file ?? 'file')}', {'json': _report(redact: ws.toolkit.settings.get<bool>(SettingKeys.redactReports))}, tempDir: ws.toolkit.tempDir),
                    icon: const Icon(Icons.save_alt),
                  ),
                ],
              ],
              bottom: st.file == null ? null : TabBar(isScrollable: true, tabs: [for (final t in tabs) Tab(text: t.$1)]),
            ),
            body: Column(children: [
              Padding(
                padding: const EdgeInsets.fromLTRB(12, 8, 12, 0),
                child: FilesPanel(ws: ws, module: ToolModule.inspector, multiple: false, kind: PickKind.any, onChanged: () {
                  st.info = null;
                  _analyse();
                }),
              ),
              if (st.loading) const LinearProgressIndicator(),
              if (st.file != null)
                Expanded(
                  child: TabBarView(children: [
                    for (final t in tabs) SingleChildScrollView(padding: const EdgeInsets.all(12), child: t.$2),
                  ]),
                ),
            ]),
          ),
        );
      },
    );
  }

  List<(int, String)> _structures() => [
        for (final s in (st.ident?['structures'] as List? ?? const []).cast<Map>()) ((s['offset'] as num).toInt(), '${s['name'] ?? s['kind']}'),
      ];

  Widget _summary(BuildContext context) {
    final info = st.info;
    final id = st.ident;
    if (info == null && id == null) return st.loading ? const SizedBox.shrink() : const Text('Choose a file.');
    final ok = info != null && info['ok'] != false && info['error'] == null;
    final v = firstStream(info, 'video');
    final a = firstStream(info, 'audio');
    final subs = streamsOf(info).where((s) => s['type'] == 'subtitle').length;
    final att = streamsOf(info).where((s) => s['type'] == 'attachment' || isCoverArt(s)).length;
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      if (id != null) MessageBox('${id['title'] ?? ''}', title: 'What this file is', tone: id['classification'] == 'media' ? Tone.success : Tone.info),
      if (ok) ...[
        for (final l in (info['summary'] as List? ?? const [])) Text('- $l'),
        const SizedBox(height: 8),
        KeyValueTable([
          ('Actual format', '${info['containerLong'] ?? info['container']}'),
          ('File size', formatBytes(info['fileSize'] as num?)),
          ('Duration', formatDuration((info['duration'] as num?)?.toDouble())),
          ('Overall bitrate', formatBitrate(info['bitRate'] as num?)),
          if (v != null) ('Video', videoLine(v)),
          if (v != null && v['colorSpace'] != null) ('Colour', '${v['colorSpace']} / ${v['colorTransfer'] ?? '-'} / ${v['colorPrimaries'] ?? '-'}${v['hdr'] != null ? '  HDR: ${v['hdr']}' : ''}'),
          if (a != null) ('Audio', audioLine(a)),
          ('Streams', '${info['streamCount'] ?? streamsOf(info).length}${subs > 0 ? ' ($subs subtitle)' : ''}${att > 0 ? ' ($att attachment / cover)' : ''}'),
          if ((info['chapters'] as List? ?? const []).isNotEmpty) ('Chapters', '${(info['chapters'] as List).length}'),
          if (info['creationTime'] != null) ('Created', '${info['creationTime']}'),
          if (info['device'] != null) ('Recorded with', '${info['device']}'),
          if (info['encoder'] != null) ('Encoder', '${info['encoder']}'),
        ]),
      ] else if (info?['error'] != null)
        MessageBox('The file could not be opened as media: ${info!['error']}', tone: Tone.warning),
      for (final p in (info?['problems'] as List? ?? const [])) MessageBox('$p', tone: Tone.warning, title: 'Structural problem'),
    ]);
  }

  Widget _identification(BuildContext context, bool adv) {
    final id = st.ident;
    if (id == null) return const Text('No identification result.');
    final ent = id['entropy'] as Map?;
    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      KeyValueTable([
        ('Result', '${id['title']}'),
        ('Category', '${id['classification']}'),
        ('Confidence', '${id['confidence']}'),
        if (id['suggestedExtension'] != null && '${id['suggestedExtension']}'.isNotEmpty && id['suggestedExtension'] != extensionOf(st.file ?? ''))
          ('Usual extension', '.${id['suggestedExtension']} (the file itself was not renamed)'),
        if (id['signature'] is Map) ('Signature', '${(id['signature'] as Map)['name'] ?? '-'}'),
      ]),
      const SizedBox(height: 8),
      Text('Evidence', style: Theme.of(context).textTheme.titleSmall),
      for (final e in (id['evidence'] as List? ?? const [])) Text('- $e'),
      if ((id['nextSteps'] as List? ?? const []).isNotEmpty) ...[
        const SizedBox(height: 8),
        Text('Suggested next steps', style: Theme.of(context).textTheme.titleSmall),
        for (final e in (id['nextSteps'] as List)) Text('- $e'),
      ],
      if (id['note'] != null) MessageBox('${id['note']}'),
      if (adv && ent != null) ...[
        const SizedBox(height: 8),
        Text('Entropy: mean ${(ent['mean'] as num).toStringAsFixed(2)}, min ${(ent['min'] as num).toStringAsFixed(2)}, max ${(ent['max'] as num).toStringAsFixed(2)} bits/byte'),
        Text('${ent['note']}', style: Theme.of(context).textTheme.bodySmall),
      ],
      if (adv && (id['structures'] as List? ?? const []).isNotEmpty) ...[
        const SizedBox(height: 8),
        Text('Recognised structures', style: Theme.of(context).textTheme.titleSmall),
        for (final s in (id['structures'] as List).cast<Map>().take(60))
          Text('0x${(s['offset'] as num).toInt().toRadixString(16).padLeft(8, '0')}  ${s['name'] ?? s['kind']}  (${s['format']}${(s['count'] as num? ?? 1) > 1 ? ', x${s['count']}' : ''})'),
      ],
    ]);
  }

  Widget _technical(BuildContext context) {
    final txt = const JsonEncoder.withIndent('  ').convert(st.info);
    return SelectableText(txt, style: const TextStyle(fontFamily: 'monospace', fontFamilyFallback: ['Consolas', 'Courier New'], fontSize: 12));
  }

  Widget _structure(BuildContext context) {
    final m = st.mp4!;
    Widget box(Map b, int depth) {
      final kids = (b['children'] as List? ?? const []).cast<Map>();
      final line = '${'  ' * depth}${b['type']}  @${b['offset']}  ${formatBytes(b['size'] as num?)}${b['truncated'] == true ? '  (truncated)' : ''}';
      return Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
        Text(line, style: const TextStyle(fontFamily: 'monospace', fontFamilyFallback: ['Consolas', 'Courier New'])),
        for (final k in kids) box(k, depth + 1),
      ]);
    }

    return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [
      KeyValueTable([
        ('Index (moov)', m['moov'] != null && m['moovComplete'] == true ? 'present and complete' : (m['moov'] != null ? 'present but incomplete' : 'missing')),
        ('Media data (mdat)', m['mdat'] != null ? 'present' : 'missing'),
        ('Fragmented', m['fragmented'] == true ? 'yes' : 'no'),
      ]),
      for (final i in (m['issues'] as List? ?? const [])) MessageBox('$i', tone: Tone.warning),
      const SizedBox(height: 8),
      for (final b in (m['boxes'] as List? ?? const []).cast<Map>()) box(b, 0),
    ]);
  }
}
