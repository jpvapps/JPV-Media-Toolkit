// Codec capability report (spec 6-8, 49): decode and encode are listed
// separately; a hardware encoder is shown as available only after it was
// opened successfully on this device.
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../widgets/common.dart';
import '../workspace.dart';

class CapabilityScreen extends StatefulWidget {
  const CapabilityScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<CapabilityScreen> createState() => _CapabilityScreenState();
}

class _CapabilityScreenState extends State<CapabilityScreen> {
  Map<String, dynamic>? _caps;
  bool _busy = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    _load(false);
  }

  Future<void> _load(bool probe) async {
    setState(() => _busy = true);
    try {
      final c = await widget.ws.toolkit.capabilities(refresh: probe, probeHardware: probe);
      if (mounted) setState(() => _caps = c);
    } catch (e) {
      if (mounted) setState(() => _error = '$e');
    }
    if (mounted) setState(() => _busy = false);
  }

  @override
  Widget build(BuildContext context) {
    final c = _caps;
    return Scaffold(
      appBar: AppBar(title: const Text('Codec capabilities')),
      body: ListView(padding: const EdgeInsets.all(12), children: [
        if (_busy) const LinearProgressIndicator(),
        if (_error != null) MessageBox(_error!, tone: Tone.error),
        if (c != null) ...[
          KeyValueTable([
            ('Engine', widget.ws.toolkit.engine.version()),
            ('Licence', '${(c['engine'] as Map?)?['license'] ?? '-'}'),
            ('Platform', '${c['platform']}'),
            ('Hardware encoders', c['probedHardware'] == true ? 'tested on this device' : 'not tested yet'),
          ]),
          Align(
            alignment: Alignment.centerLeft,
            child: OutlinedButton.icon(
              onPressed: _busy ? null : () => _load(true),
              icon: const Icon(Icons.speed),
              label: const Text('Test hardware encoders on this device'),
            ),
          ),
          _table(context, 'Video', (c['video'] as List? ?? const []).cast<Map>()),
          _table(context, 'Audio', (c['audio'] as List? ?? const []).cast<Map>()),
          Section(title: 'Containers', children: [
            for (final k in (c['containers'] as List? ?? const []).cast<Map>())
              Text('${k['label']}: read ${k['read'] == true ? 'yes' : 'no'}, write ${k['write'] == true ? 'yes' : 'no'}'),
          ]),
          Section(title: 'Hardware decoding', children: [
            for (final d in (c['hardwareDecoding'] as List? ?? const []).cast<Map>())
              Text('${d['type']}: ${d['available'] == null ? 'in the build, not tested yet' : d['available'] == true ? 'works on this device' : 'not available (${d['error'] ?? 'no device'})'}'),
            if ((c['hardwareDecoding'] as List? ?? const []).isEmpty) const Text('None in this build.'),
          ]),
        ],
      ]),
    );
  }

  Widget _table(BuildContext context, String title, List<Map> rows) {
    return Section(title: title, children: [
      for (final r in rows)
        ListTile(
          dense: true,
          title: Text('${r['label']}'),
          subtitle: Text([
            'Decode: ${r['decode'] == true ? 'yes' : 'no'}',
            'Encode: ${r['encode'] == true ? 'yes' : 'no'}',
            for (final e in (r['encoders'] as List? ?? const []).cast<Map>())
              '${e['name']}${e['hardware'] == true ? ' (hardware${e['available'] == true ? ', works' : e['tested'] == true ? ', failed: ${e['error'] ?? 'not usable'}' : ', not tested'})' : ''}',
          ].join('  -  ')),
        ),
    ]);
  }
}
