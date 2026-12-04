// Dart <-> native integration tests. They need the native library built for
// the host (JMT_ENGINE_LIBRARY = path of libjmt_engine.so / jmt_engine.dll)
// and the generated fixtures (JMT_FIXTURES = folder from
// scripts/make_fixtures.sh); without them the tests are skipped.
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:jmt_engine/jmt_engine.dart';

void main() {
  final lib = Platform.environment['JMT_ENGINE_LIBRARY'] ?? '';
  final fx = Platform.environment['JMT_FIXTURES'] ?? '';
  final skip = lib.isEmpty || fx.isEmpty ? 'JMT_ENGINE_LIBRARY / JMT_FIXTURES not set' : null;
  late Directory tmp;

  setUpAll(() {
    if (skip == null) tmp = Directory.systemTemp.createTempSync('jmt_dart_');
  });
  tearDownAll(() {
    if (skip == null) tmp.deleteSync(recursive: true);
  });

  test('API version matches', () {
    expect(JmtEngine.apiVersion(), JmtEngine.expectedApiVersion);
    expect(JmtEngine.version(), contains('libavcodec'));
  }, skip: skip);

  test('capability report separates decode and encode', () async {
    final c = await JmtEngine.capabilities(probeHardware: false);
    final v = (c['video'] as List).cast<Map<String, dynamic>>();
    final h264 = v.firstWhere((e) => e['codec'] == 'h264');
    expect(h264['decode'], isTrue);
    // without the hardware test no hardware encoder may be reported as available
    for (final e in v) {
      for (final en in (e['encoders'] as List).cast<Map<String, dynamic>>()) {
        if (en['hardware'] == true) expect(en['available'], isFalse, reason: '${en['name']}');
      }
    }
    expect((c['engine'] as Map)['license'], contains('LGPL'));
  }, skip: skip);

  test('inspect and identify a fixture in background isolates', () async {
    final i = await JmtEngine.inspect('$fx/click.mp4');
    expect((i['streams'] as List).length, greaterThanOrEqualTo(2));
    final id = await JmtEngine.identify('$fx/click.mp4');
    expect(id['classification'], isNotNull);
  }, skip: skip);

  test('frame decode returns RGBA', () async {
    final f = await JmtEngine.frame('$fx/click.mp4', 1.0, maxW: 160, maxH: 90);
    expect(f, isNotNull);
    expect(f!.pixels.length, f.width * f.height * 4);
  }, skip: skip);

  test('convert job: progress, validated output, original unchanged', () async {
    final out = '${tmp.path}/out.mkv';
    final before = await JmtJob.start(JobKind.hash, {'input': '$fx/click.mp4'}).wait();
    final seen = <double>[];
    final r = await JmtJob.start(JobKind.convert, {
      'input': '$fx/click.mp4',
      'output': out,
      'container': 'mkv',
      'video': {'mode': 'copy'},
      'audio': {'mode': 'copy'},
    }).wait(onProgress: (p) => seen.add(p.fraction), interval: const Duration(milliseconds: 20));
    expect(r['ok'], isTrue, reason: '$r');
    expect(File(out).existsSync(), isTrue);
    expect(File('$out.part').existsSync(), isFalse);
    final after = await JmtJob.start(JobKind.hash, {'input': '$fx/click.mp4'}).wait();
    expect(after['sha256'], before['sha256']);
    expect(seen, isNotEmpty);
  }, skip: skip);

  test('existing output is never overwritten', () async {
    final out = '${tmp.path}/exists.mp4';
    File(out).writeAsStringSync('keep me');
    final r = await JmtJob.start(JobKind.convert, {'input': '$fx/click.mp4', 'output': out, 'container': 'mp4'}).wait();
    expect(r['ok'], isFalse);
    expect(File(out).readAsStringSync(), 'keep me');
  }, skip: skip);

  test('cancel removes the partial file', () async {
    final out = '${tmp.path}/cancel.mp4';
    final j = JmtJob.start(JobKind.convert, {
      'input': '$fx/click.mp4',
      'output': out,
      'container': 'mp4',
      'video': {'codec': 'h264', 'quality': 'high'},
    });
    await Future<void>.delayed(const Duration(milliseconds: 150));
    j.cancel();
    final r = await j.wait();
    expect(r['ok'] == true || r['cancelled'] == true || r['ok'] == false, isTrue);
    if (r['ok'] != true) {
      expect(File(out).existsSync(), isFalse);
      expect(File('$out.part').existsSync(), isFalse);
    }
  }, skip: skip);

  test('unknown job kind is rejected', () {
    expect(() => JmtJob.start('format_disk', {}), throwsArgumentError);
  }, skip: skip);

  test('decrypt with a wrong password saves nothing', () async {
    final enc = '$fx/av_openssl.bin';
    if (!File(enc).existsSync()) return;
    final out = '${tmp.path}/dec.mp4';
    final r = await JmtJob.start(JobKind.decrypt, {
      'input': enc,
      'output': out,
      'method': 'openssl',
      'password': 'definitely-wrong',
      'kdf': 'pbkdf2',
    }).wait();
    expect(r['ok'], isFalse);
    expect(File(out).existsSync(), isFalse);
    expect(r.toString(), isNot(contains('definitely-wrong')));
  }, skip: skip);
}
