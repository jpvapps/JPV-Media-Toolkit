// Encrypted File Inspector (spec 32), Vivo Safe folder investigation
// (spec 33) and authorised decryption (spec 34, 35).
//
// Rules this screen follows:
//  - everything runs on this device; nothing is uploaded;
//  - no universal "Vivo Safe" algorithm is assumed or claimed: the evidence
//    decides, and real Vivo compatibility is unverified (no real sample was
//    available during development);
//  - decryption only with the user's own key / password / known original;
//    no guessing, no password cracking, no bypassing device security;
//  - the key / password is never written to disk, the queue, the history or
//    a report, and the field is cleared after use.
// material.dart: compatible with Flutter 3.41 and newer (material_ui exists only from 3.47).
// ignore: deprecated_member_use
import 'package:flutter/material.dart';

import '../../core/diagnostics.dart';
import '../../core/history.dart';
import '../../core/format.dart';
import '../../core/operations.dart';
import '../../core/output_naming.dart';
import '../../core/settings.dart';
import '../../platform/files.dart';
import '../modules.dart';
import '../widgets/common.dart';
import '../widgets/files_panel.dart';
import '../workspace.dart';
import 'batch_screen.dart' show saveTextReport;
import 'player_screen.dart';

class EncryptedState {
  String? knownOriginal;
  String? knownEncrypted;
  Map<String, dynamic>? result;
  bool running = false;
  double progress = 0;
  String stage = '';
  // decryption (secrets live only in memory, in the text field controllers)
  String method = 'auto-xor';
  String aesMode = 'cbc';
  String kdf = 'pbkdf2';
  int iterations = 10000;
  bool authorised = false;
  Map<String, dynamic>? decryptResult;
}

const decryptMethods = {
  'auto-xor': 'Detected simple transform (no key needed)',
  'pair': 'Use a known original + protected copy pair',
  'xor': 'XOR with a key I have',
  'aes': 'AES with my key (hex)',
  'openssl': 'OpenSSL-encrypted file with my password',
};

class EncryptedScreen extends StatefulWidget {
  const EncryptedScreen({super.key, required this.ws});
  final Workspace ws;

  @override
  State<EncryptedScreen> createState() => _EncryptedScreenState();
}

class _EncryptedScreenState extends State<EncryptedScreen> {
  Workspace get ws => widget.ws;
  late final EncryptedState st = ws.state('encrypted', EncryptedState.new);

  // secrets: only here, never in EncryptedState (which outlives the screen)
  final _key = TextEditingController();
  final _iv = TextEditingController();
  final _password = TextEditingController();
  bool _decrypting = false;

  @override
  void dispose() {
    _wipe();
    _key.dispose();
    _iv.dispose();
    _password.dispose();
    super.dispose();
  }

  void _wipe() {
    _key.clear();
    _iv.clear();
    _password.clear();
  }

  Future<void> _investigate() async {
    final files = ws.filesFor(ToolModule.encrypted);
    if (files.isEmpty) {
      toast(context, 'Add one or more files to investigate.');
      return;
    }
    setState(() {
      st
        ..running = true
        ..result = null;
    });
    final r = await ws.toolkit.runDirect('investigate', {
      'files': files,
      if (st.knownOriginal != null && st.knownEncrypted != null) 'knownOriginal': st.knownOriginal,
      if (st.knownOriginal != null && st.knownEncrypted != null) 'knownEncrypted': st.knownEncrypted,
    }, onProgress: (p, s) {
      if (mounted) {
        setState(() {
          st.progress = p;
          st.stage = s;
        });
      }
    });
    if (mounted) {
      setState(() {
        st
          ..running = false
          ..result = r;
      });
    }
  }

  Future<void> _decrypt(String input) async {
    if (!st.authorised) {
      toast(context, 'Please confirm that you own this file or are authorised to recover it.', error: true);
      return;
    }
    final tk = ws.toolkit;
    final out = uniqueOutputPath(input, st.method == 'auto-xor' || st.method == 'xor' ? OutputSuffix.deobfuscated : OutputSuffix.decrypted, 'mp4',
        folder: tk.outputFolderFor(input), reserved: tk.queue.reservedOutputs());
    final req = <String, dynamic>{'input': input, 'output': out, 'method': st.method};
    switch (st.method) {
      case 'xor':
        req['keyHex'] = _key.text.replaceAll(RegExp(r'\s'), '');
        req['coverage'] = 'whole';
      case 'pair':
        if (st.knownOriginal == null || st.knownEncrypted == null) {
          toast(context, 'Add the known original and its protected copy first.', error: true);
          return;
        }
        req['knownOriginal'] = st.knownOriginal;
        req['knownEncrypted'] = st.knownEncrypted;
      case 'aes':
        req['keyHex'] = _key.text.replaceAll(RegExp(r'\s'), '');
        req['ivHex'] = _iv.text.replaceAll(RegExp(r'\s'), '');
        req['mode'] = st.aesMode;
      case 'openssl':
        req['password'] = _password.text;
        req['kdf'] = st.kdf;
        req['iterations'] = st.iterations;
    }
    setState(() {
      _decrypting = true;
      st.decryptResult = null;
    });
    // runs outside the persistent queue: the request (with the secret) is
    // passed straight to the engine, which wipes its copy
    final started = DateTime.now();
    final r = await tk.runDirect(Operation.decrypt.jobKind, req);
    req
      ..remove('keyHex')
      ..remove('ivHex')
      ..remove('password');
    _wipe();
    if (!mounted) return;
    setState(() {
      _decrypting = false;
      st.decryptResult = r;
    });
    // history without any secret
    tk.history.add(HistoryEntryFactory.decrypt(input, r, started, req));
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: ws.toolkit.settings,
      builder: (context, _) {
        final adv = ws.toolkit.settings.advancedMode;
        final r = st.result;
        return Scaffold(
          appBar: AppBar(title: Text(ToolModule.encrypted.title), actions: [
            if (r != null)
              IconButton(
                tooltip: 'Export the investigation report',
                onPressed: () {
                  final red = Redactor(paths: ws.toolkit.settings.get<bool>(SettingKeys.redactReports));
                  saveTextReport(context, 'investigation', {'json': _pretty(red.json(r))}, tempDir: ws.toolkit.tempDir);
                },
                icon: const Icon(Icons.save_alt),
              ),
          ]),
          body: ListView(padding: const EdgeInsets.all(12), children: [
            const MessageBox(
              'Everything here runs on this device. Files, previews, keys and passwords are never uploaded. '
              'The files are only read; any restored copy is saved as a new file.',
              title: 'Private and offline',
            ),
            FilesPanel(ws: ws, module: ToolModule.encrypted, kind: PickKind.any, title: 'Files to investigate'),
            Section(title: 'Optional: a known pair', subtitle: 'An original video and its protected copy (for example one file you recovered earlier)', collapsible: true, initiallyExpanded: st.knownOriginal != null, children: [
              _pickRow('Original (plays normally)', st.knownOriginal, (v) => setState(() => st.knownOriginal = v)),
              _pickRow('The same video, protected', st.knownEncrypted, (v) => setState(() => st.knownEncrypted = v)),
              const Text('Comparing the two shows whether the protection is a simple reversible transform or real encryption.'),
            ]),
            Align(
              alignment: Alignment.centerRight,
              child: FilledButton.icon(onPressed: st.running ? null : _investigate, icon: const Icon(Icons.search), label: const Text('Investigate')),
            ),
            if (st.running) Padding(padding: const EdgeInsets.all(8), child: JobProgressView(fraction: st.progress, stage: st.stage)),
            if (r != null && r['ok'] != true) MessageBox('${r['error'] ?? 'Investigation failed'}', tone: Tone.error),
            if (r != null && r['ok'] == true) ...[
              _nextSteps(context, r),
              for (final f in (r['files'] as List? ?? const []).cast<Map>()) _fileCard(context, f.cast<String, dynamic>(), adv),
              if (r['comparison'] != null) _comparison(context, (r['comparison'] as Map).cast<String, dynamic>()),
              if (r['knownPair'] != null) _pair(context, (r['knownPair'] as Map).cast<String, dynamic>()),
            ],
            _vivoNote(context),
            _decryptCard(context, adv),
          ]),
        );
      },
    );
  }

  static String _pretty(Object? o) {
    final b = StringBuffer();
    void w(Object? v, String ind) {
      if (v is Map) {
        b.writeln('{');
        v.forEach((k, x) {
          b.write('$ind  "$k": ');
          w(x, '$ind  ');
        });
        b.writeln('$ind}');
      } else if (v is List) {
        b.writeln('[');
        for (final x in v) {
          b.write('$ind  ');
          w(x, '$ind  ');
        }
        b.writeln('$ind]');
      } else {
        b.writeln(v is String ? '"${v.replaceAll('"', '\\"')}",' : '$v,');
      }
    }

    w(o, '');
    return b.toString();
  }

  Widget _pickRow(String label, String? value, ValueChanged<String?> onPick) => Row(children: [
        SizedBox(width: 200, child: Text(label)),
        Expanded(child: Text(value == null ? '-' : baseName(value), overflow: TextOverflow.ellipsis)),
        TextButton(
          onPressed: () async {
            final f = await pickFiles(kind: PickKind.any, multiple: false);
            if (f.isNotEmpty) onPick(f.first);
          },
          child: const Text('Choose'),
        ),
        if (value != null) IconButton(onPressed: () => onPick(null), icon: const Icon(Icons.close)),
      ]);

  Widget _nextSteps(BuildContext context, Map<String, dynamic> r) => Section(title: 'Result and next steps', children: [
        for (final s in (r['nextSteps'] as List? ?? const [])) Text('- $s'),
        if ((r['nextSteps'] as List? ?? const []).isEmpty) const Text('No clear next step: see the evidence for each file below.'),
        Text('${r['note'] ?? ''}', style: Theme.of(context).textTheme.bodySmall),
      ]);

  Widget _fileCard(BuildContext context, Map<String, dynamic> f, bool adv) {
    final x = (f['xor'] as Map?)?.cast<String, dynamic>();
    final cls = '${f['classification']}';
    final ent = f['entropy'] as Map?;
    return Section(title: '${f['name']}', subtitle: '${formatBytes(f['size'] as num?)} - ${f['title']}', children: [
      KeyValueTable([
        ('Category', cls),
        ('Confidence', '${f['confidence']}'),
        if (ent != null) ('Entropy', 'mean ${(ent['mean'] as num).toStringAsFixed(2)} bits/byte (high entropy alone proves nothing)'),
        if (x?['found'] == true) ('Transform', 'Simple XOR (${x!['keyLength'] ?? '?'}-byte key), covers ${x['coverage'] ?? 'unknown'}'),
      ]),
      for (final e in (f['evidence'] as List? ?? const []).take(adv ? 30 : 5)) Text('- $e'),
      if (adv) ...[
        const SizedBox(height: 6),
        SelectableText('Start: ${f['headHex']}\nEnd:   ${f['tailHex']}', style: const TextStyle(fontFamily: 'monospace', fontFamilyFallback: ['Consolas', 'Courier New'], fontSize: 12)),
        if ((f['stringsAtStart'] as List? ?? const []).isNotEmpty)
          Text('Readable text near the start: ${(f['stringsAtStart'] as List).take(8).map((s) => s is Map ? s['text'] : s).join(' | ')}'),
        if ((f['stringsAtEnd'] as List? ?? const []).isNotEmpty)
          Text('Readable text near the end: ${(f['stringsAtEnd'] as List).take(8).map((s) => s is Map ? s['text'] : s).join(' | ')}'),
      ],
      Wrap(spacing: 8, children: [
        if (cls == 'media' || cls == 'damaged-media' || cls == 'partially-readable')
          TextButton(onPressed: () => openPlayer(context, ws, '${f['file']}'), child: const Text('Try to play')),
        if (x?['found'] == true)
          TextButton(
            onPressed: () {
              setState(() => st.method = 'auto-xor');
              _decrypt('${f['file']}');
            },
            child: const Text('Restore a copy (detected transform)'),
          ),
      ]),
    ]);
  }

  Widget _comparison(BuildContext context, Map<String, dynamic> c) => Section(title: 'Comparison of the files', children: [
        if ((c['commonHeaderBytes'] as num? ?? 0) > 0) Text('All files start with the same ${c['commonHeaderBytes']} bytes: ${c['commonHeaderHex']}'),
        if ((c['commonFooterBytes'] as num? ?? 0) > 0) Text('All files end with the same ${c['commonFooterBytes']} bytes: ${c['commonFooterHex']}'),
        for (final e in (c['evidence'] as List? ?? const [])) Text('- $e'),
      ]);

  Widget _pair(BuildContext context, Map<String, dynamic> p) => Section(title: 'Known pair analysis', children: [
        if (p['ok'] != true) Text('${p['error'] ?? 'The pair could not be compared.'}'),
        if (p['keystreamShape'] != null) Text('Difference pattern: ${p['keystreamShape']}'),
        for (final e in (p['evidence'] as List? ?? const [])) Text('- $e'),
      ]);

  Widget _vivoNote(BuildContext context) => const Section(
        title: 'About Vivo Safe (and other phone vault) files',
        collapsible: true,
        initiallyExpanded: false,
        children: [
          Text('Different Vivo models, Android versions and vault apps store protected files differently. Some only rename files or change '
              'their first bytes; others really encrypt them, sometimes with a key kept in the phone\'s hardware security module.'),
          Text('This app does not assume one "Vivo method". It examines the evidence in your files and tells you which case applies. '
              'Compatibility with real Vivo Safe files has NOT been verified yet, because no real sample was available while this '
              'version was made.'),
          Text('If the files are truly encrypted and the key was tied to the old phone (Android Keystore), software alone may not be able '
              'to decrypt them. A working copy of the same phone with your account, or a backup made by the vault app, may then be the only way.'),
          Text('This app never tries to guess passwords or bypass phone security.'),
        ],
      );

  Widget _decryptCard(BuildContext context, bool adv) {
    final files = ws.filesFor(ToolModule.encrypted);
    return Section(title: 'Authorised recovery', subtitle: 'Only for your own files - with your own key, password or known original', children: [
      ChoiceRow<String>(label: 'Method', value: st.method, choices: decryptMethods, onChanged: (v) => setState(() => st.method = v)),
      if (st.method == 'xor' || st.method == 'aes')
        Padding(padding: const EdgeInsets.symmetric(vertical: 4), child: _secretField(_key, 'Key (hexadecimal)')),
      if (st.method == 'aes') ...[
        Padding(padding: const EdgeInsets.symmetric(vertical: 4), child: _secretField(_iv, 'IV (hexadecimal, not needed for ECB)')),
        ChoiceRow<String>(label: 'Mode', value: st.aesMode, choices: const {'cbc': 'CBC', 'ctr': 'CTR', 'ecb': 'ECB'}, onChanged: (v) => setState(() => st.aesMode = v)),
      ],
      if (st.method == 'openssl') ...[
        Padding(padding: const EdgeInsets.symmetric(vertical: 4), child: _secretField(_password, 'Password')),
        ChoiceRow<String>(label: 'Key derivation', value: st.kdf, choices: const {'pbkdf2': 'PBKDF2-SHA256 (openssl -pbkdf2)', 'md5': 'Legacy MD5 (old openssl enc)'}, onChanged: (v) => setState(() => st.kdf = v)),
        if (st.kdf == 'pbkdf2')
          Row(children: [
            const SizedBox(width: 150, child: Text('Iterations')),
            NumField(value: st.iterations.toDouble(), min: 1, max: 10000000, decimals: 0, width: 140, onChanged: (v) => setState(() => st.iterations = v.round())),
          ]),
      ],
      CheckboxListTile(
        value: st.authorised,
        onChanged: (v) => setState(() => st.authorised = v ?? false),
        title: const Text('I own these files or am authorised to recover them'),
        controlAffinity: ListTileControlAffinity.leading,
      ),
      const Text('A wrong key or password is detected and nothing is saved. The key or password is used only for this operation and is not stored anywhere.',
          style: TextStyle(fontStyle: FontStyle.italic)),
      if (_decrypting) const Padding(padding: EdgeInsets.all(8), child: LinearProgressIndicator()),
      Wrap(spacing: 8, runSpacing: 8, children: [
        for (final f in files.take(20))
          OutlinedButton(onPressed: _decrypting ? null : () => _decrypt(f), child: Text('Recover ${baseName(f)}', overflow: TextOverflow.ellipsis)),
      ]),
      if (st.decryptResult != null) _decryptResult(context, st.decryptResult!),
    ]);
  }

  Widget _secretField(TextEditingController c, String label) => TextField(
        controller: c,
        obscureText: true,
        enableSuggestions: false,
        autocorrect: false,
        enableIMEPersonalizedLearning: false,
        keyboardType: TextInputType.visiblePassword,
        decoration: InputDecoration(labelText: label, isDense: true),
      );

  Widget _decryptResult(BuildContext context, Map<String, dynamic> r) {
    if (r['ok'] != true) return MessageBox('${r['error'] ?? 'Recovery failed.'}', tone: Tone.error);
    final out = '${r['output']}';
    return MessageBox(
      'Saved as ${baseName(out)} (${formatBytes(r['bytes'] as num?)}).${r['originalUnchanged'] == true ? ' The original is unchanged (SHA-256 verified).' : ''}'
      '${(r['notes'] as List? ?? const []).isNotEmpty ? '\n${(r['notes'] as List).join('\n')}' : ''}',
      tone: Tone.success,
      actions: [TextButton(onPressed: () => openPlayer(context, ws, out), child: const Text('Preview'))],
    );
  }
}
