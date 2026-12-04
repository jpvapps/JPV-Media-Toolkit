// Video Decoder (spec 21): reports separately whether the container, video,
// audio, timestamps and frames can be read, previews decoded frames and
// offers conversion to standard MP4.
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/job_queue.dart';
import '../../platform/files.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../widgets/frame_strip.dart';
import '../widgets/job_panel.dart';
import '../workspace.dart';
import 'player_screen.dart';

class DecoderState {
  String? file;
  Map<String, dynamic>? result;
  double progress = 0;
  String stage = '';
  bool running = false;
  final List<QueueItem> jobs = [];
}

class DecoderScreen extends StatefulWidget {
  const DecoderScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<DecoderScreen> createState() => _DecoderScreenState();
}

class _DecoderScreenState extends State<DecoderScreen> {
  Workspace get ws => widget.ws;
  late final DecoderState st = ws.state('decoder', DecoderState.new);

  Future<void> _run() async {
    final f = ws.filesFor(ToolModule.decoder);
    if (f.isEmpty) return;
    setState(() {
      st
        ..file = f.first
        ..running = true
        ..result = null;
    });
    final r = await ws.toolkit.runDirect('decoder', {'input': f.first}, onProgress: (p, s) {
      if (mounted) {
        setState(() {
          st.progress = p;
          st.stage = s;
        });
      }
    });
    if (!mounted) return;
    setState(() {
      st
        ..running = false
        ..result = r;
    });
  }

  @override
  Widget build(BuildContext context) {
    final r = st.result;
    final rep = (r?['report'] as Map?)?.cast<String, dynamic>();
    final health = (r?['health'] as Map?)?.cast<String, dynamic>();
    final dur = ((health?['measuredDuration'] ?? health?['declaredDuration']) as num?)?.toDouble() ?? 0;
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        return Scaffold(
          appBar: AppBar(title: Text(ToolModule.decoder.title)),
          body: ListView(padding: const EdgeInsets.all(12), children: [
            FilesPanel(ws: ws, module: ToolModule.decoder, multiple: false, kind: PickKind.any, onChanged: () => setState(() => st.result = null)),
            Align(
              alignment: Alignment.centerRight,
              child: FilledButton.icon(onPressed: st.running ? null : _run, icon: const Icon(Icons.memory), label: const Text('Try to decode')),
            ),
            if (st.running) Padding(padding: const EdgeInsets.all(8), child: JobProgressView(fraction: st.progress, stage: st.stage)),
            if (r != null && r['ok'] != true) MessageBox('${r['error'] ?? 'The file could not be analysed.'}', tone: Tone.error),
            if (rep != null) ...[
              Section(title: 'Decoding results', children: [
                for (final k in const [('container', 'Container'), ('video', 'Video stream'), ('audio', 'Audio stream'), ('timestamps', 'Timestamps'), ('framesRecoverable', 'Frames')])
                  ListTile(
                    dense: true,
                    leading: Icon((rep[k.$1] as Map?)?['ok'] == true ? Icons.check_circle : Icons.cancel, color: (rep[k.$1] as Map?)?['ok'] == true ? Colors.green : Theme.of(context).colorScheme.error),
                    title: Text(k.$2),
                    subtitle: Text('${(rep[k.$1] as Map?)?['text'] ?? '-'}'),
                  ),
                MessageBox('${rep['note']}'),
                const Text('Decoding, decompression and decryption are different: a decoder turns compressed video into pictures; '
                    'decompression unpacks archives (ZIP, ...); decryption needs the key the data was encrypted with.'),
              ]),
              if (((rep['framesRecoverable'] as Map?)?['ok'] == true) && st.file != null)
                Section(title: 'Decoded frames', children: [
                  FrameStrip(engine: ws.toolkit.engine, path: st.file!, duration: dur),
                  Align(
                    alignment: Alignment.centerRight,
                    child: TextButton.icon(onPressed: () => openPlayer(context, ws, st.file!), icon: const Icon(Icons.play_arrow), label: const Text('Play / step through frames')),
                  ),
                ]),
              if (r?['canConvertToMp4'] == true && st.file != null)
                Section(title: 'Make a standard file', children: [
                  const Text('Copies every readable stream into a new MP4 (or MKV if MP4 cannot hold them), re-encoding only when necessary. The original stays as it is.'),
                  Align(
                    alignment: Alignment.centerRight,
                    child: FilledButton.tonal(
                      onPressed: () => setState(() => st.jobs.add(ws.toolkit.repair(st.file!, strategy: 'remux'))),
                      child: const Text('Convert to a standard file'),
                    ),
                  ),
                ]),
              if (adv && health != null)
                Section(title: 'Details', collapsible: true, initiallyExpanded: false, children: [
                  for (final c in (health['checks'] as List? ?? const []).cast<Map>()) Text('${c['status']}: ${c['check']} - ${c['detail']}'),
                ]),
            ],
            JobsPanel(toolkit: ws.toolkit, items: st.jobs, onPreview: (p) => openPlayer(context, ws, p)),
          ]),
        );
      },
    );
  }
}
