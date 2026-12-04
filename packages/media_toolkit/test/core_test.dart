import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:media_toolkit/core.dart';

import 'fake_engine.dart';

Future<void> waitFor(bool Function() cond, {Duration timeout = const Duration(seconds: 10)}) async {
  final end = DateTime.now().add(timeout);
  while (!cond()) {
    if (DateTime.now().isAfter(end)) throw StateError('timeout');
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

void main() {
  late Directory tmp;
  setUp(() => tmp = Directory.systemTemp.createTempSync('jmt_core_'));
  tearDown(() => tmp.deleteSync(recursive: true));

  group('output naming', () {
    test('collision-safe names never reuse the input or an existing file', () {
      final existing = {'/v/clip_converted.mp4', '/v/clip_converted_01.mp4'};
      final p = uniqueOutputPath('/v/clip.mp4', 'converted', 'mp4', exists: existing.contains);
      expect(p, '/v/clip_converted_02.mp4');
      expect(uniqueOutputPath('/v/clip.mp4', '', 'mp4', exists: (_) => false), '/v/clip_01.mp4', reason: 'same name as the input is never used');
      expect(uniqueOutputPath('/v/a.mov', 'repaired', 'mov', exists: (_) => false, reserved: {'/v/a_repaired.mov'}), '/v/a_repaired_01.mov');
    });
    test('Windows paths, Unicode and spaces', () {
      final p = uniqueOutputPath(r'C:\Vidéos\Dance class 1.mp4', 'compressed', 'mp4', exists: (_) => false);
      expect(p, r'C:\Vidéos\Dance class 1_compressed.mp4');
      expect(sanitizeFileName('a:b*c?.mp4'), 'a_b_c_.mp4');
      expect(sanitizeFileName('CON'), '_CON');
      expect(extensionOf(r'C:\x\Film.MKV'), 'mkv');
      expect(baseName('/storage/emulated/0/Movies/ಡಾನ್ಸ್.mp4'), 'ಡಾನ್ಸ್.mp4');
    });
  });

  group('settings live save', () {
    test('values are validated, saved automatically and restored', () async {
      final f = '${tmp.path}/settings.json';
      final s = SettingsController(store: JsonFileStore(f, debounce: Duration.zero));
      expect(s.set(SettingKeys.targetMB, 42.5), isTrue);
      expect(s.set(SettingKeys.hwMode, 'turbo'), isFalse, reason: 'unknown choice rejected');
      expect(s.set(SettingKeys.maxAttempts, 99), isTrue);
      expect(s.get<int>(SettingKeys.maxAttempts), 8, reason: 'clamped to the allowed range');
      expect(s.set(SettingKeys.advancedMode, true), isTrue);
      await s.flush();
      final s2 = SettingsController(store: JsonFileStore(f));
      expect(s2.get<double>(SettingKeys.targetMB), 42.5);
      expect(s2.advancedMode, isTrue);
    });
    test('an interrupted write falls back to the last good version', () async {
      final f = '${tmp.path}/settings.json';
      final s = SettingsController(store: JsonFileStore(f, debounce: Duration.zero));
      s.set(SettingKeys.priority, 'audio');
      await s.flush();
      s.set(SettingKeys.priority, 'video');
      await s.flush(); // settings.json.bak now holds 'audio'
      File(f).writeAsStringSync('{"conversion.contai'); // torn write
      final s2 = SettingsController(store: JsonFileStore(f));
      expect(s2.get<String>(SettingKeys.priority), 'audio');
    });
    test('export / import / restore defaults; unknown keys preserved', () {
      final s = SettingsController();
      s.set(SettingKeys.themeMode, 'dark');
      final j = jsonDecode(jsonEncode(s.toJson())) as Map<String, Object?>;
      final s2 = SettingsController();
      expect(s2.importJson({...j, 'future.option': 7, SettingKeys.audioBitrate: 'abc'}), greaterThan(10));
      expect(s2.get<String>(SettingKeys.themeMode), 'dark');
      expect(s2.toJson()['future.option'], 7);
      s2.restoreDefaults();
      expect(s2.get<String>(SettingKeys.themeMode), 'system');
    });
    test('a failing write is reported and retried', () async {
      final blocker = File('${tmp.path}/not_a_dir')..writeAsStringSync('x');
      Object? reported;
      final st = JsonFileStore('${blocker.path}/settings.json', debounce: Duration.zero, onError: (_, e) => reported = e);
      final s = SettingsController(store: st);
      s.set(SettingKeys.targetMB, 10.0);
      await s.flush();
      expect(reported, isNotNull);
      expect(s.saveError, isNotNull);
    });
  });

  group('request builders', () {
    test('extract audio drops the video and copies the sound', () {
      final o = ConvertOptions(container: 'm4a', audio: {'mode': 'copy'});
      final r = buildConvertRequest(Operation.extractAudio, '/a.mp4', '/a_audio.m4a', o);
      expect((r['video'] as Map)['mode'], 'drop');
      expect((r['audio'] as Map)['mode'], 'copy');
      expect(r.containsKey('target'), isFalse);
    });
    test('fix audio keeps the video stream and re-encodes only the sound', () {
      final r = buildConvertRequest(Operation.fixAudio, '/a.mkv', '/a_audio_fixed.mkv', ConvertOptions(audio: {'codec': 'aac', 'bitrateKbps': 192}));
      expect((r['video'] as Map)['mode'], 'copy');
      expect((r['audio'] as Map)['mode'], 'encode');
      expect((r['audio'] as Map)['codec'], 'aac');
      expect(outputExtension(Operation.fixAudio, ConvertOptions(), '/x/raw.ts'), 'mkv');
    });
    test('metadata edits never re-encode and remove private metadata on request', () {
      final r = buildConvertRequest(Operation.removePrivateMetadata, '/a.mp4', '/a_clean.mp4', ConvertOptions(container: 'mp4'));
      expect((r['video'] as Map)['mode'], 'copy');
      expect((r['audio'] as Map)['mode'], 'copy');
      expect((r['metadata'] as Map)['removePrivate'], isTrue);
    });
    test('compression carries the size target, strict mode and priority', () {
      final o = ConvertOptions(targetMB: 45, priority: 'audio', strict: true);
      final r = buildConvertRequest(Operation.compressVideo, '/d.mp4', '/d_compressed.mp4', o);
      expect(r['target'], containsPair('megabytes', 45.0));
      expect(r['target'], containsPair('priority', 'audio'));
      expect(r['target'], containsPair('strict', true));
    });
    test('dance preset: motion-aware target, denoise for dim venues', () {
      final r = DancePreset.request(targetMB: 45, priority: CompressionPriority.balanced, lowLight: true);
      expect((r['video'] as Map)['denoise'], isTrue);
      expect((r['target'] as Map)['autoResolution'], isTrue);
    });
    test('beginner description distinguishes remux / audio-only / video / full', () {
      expect(describeConversion(srcVideoCodec: 'h264', srcAudioCodec: 'aac', o: ConvertOptions(video: {'codec': 'h264'}, audio: {'codec': 'aac'})), contains('Lossless'));
      expect(describeConversion(srcVideoCodec: 'h264', srcAudioCodec: 'ac3', o: ConvertOptions(video: {'codec': 'h264'}, audio: {'codec': 'aac'})), contains('Audio-only'));
      expect(describeConversion(srcVideoCodec: 'hevc', srcAudioCodec: 'aac', o: ConvertOptions(video: {'codec': 'h264'}, audio: {'codec': 'aac'})), contains('Video re-encoding'));
      expect(describeConversion(srcVideoCodec: 'hevc', srcAudioCodec: 'ac3', o: ConvertOptions(video: {'codec': 'h264'}, audio: {'codec': 'aac'})), contains('Full'));
    });
    test('presets keep individual customisations', () {
      final ov = PresetOverrides();
      ov.set('whatsapp', {'targetMB': 12.0});
      final wa = socialPresets.firstWhere((p) => p.id == 'whatsapp').withOverrides(ov['whatsapp']);
      final yt = socialPresets.firstWhere((p) => p.id == 'youtube').withOverrides(ov['youtube']);
      expect(wa.targetMB, 12.0);
      expect(yt.targetMB, isNull, reason: 'WhatsApp settings never leak into YouTube');
      final back = PresetOverrides.fromJson(jsonDecode(jsonEncode(ov.toJson())));
      expect(back['whatsapp']?['targetMB'], 12.0);
    });
  });

  group('queue', () {
    test('runs jobs in order, continues after a failure, records history', () async {
      final eng = FakeEngine()..failInputs.add('${tmp.path}/b.mp4');
      final tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: eng);
      for (final n in ['a', 'b', 'c']) {
        File('${tmp.path}/$n.mp4').writeAsStringSync(n);
      }
      final items = [for (final n in ['a', 'b', 'c']) tk.convertToCompatibleMp4('${tmp.path}/$n.mp4')];
      await waitFor(() => items.every((i) => i.finished));
      expect(items.map((i) => i.status).toList(), [JobStatus.done, JobStatus.failed, JobStatus.done]);
      expect(File(items[0].output).existsSync(), isTrue);
      expect(File('${items[1].output}.part').existsSync(), isFalse, reason: 'failed job leaves no partial file');
      expect(items.map((i) => i.output).toSet().length, 3, reason: 'distinct outputs');
      expect(items[0].output, endsWith('a_converted.mp4'));
      expect(tk.history.entries.length, 3);
      expect(tk.history.search('', ok: false).single.error, 'Simulated failure');
      expect(eng.freed, 3, reason: 'native jobs released');
      expect(File('${tmp.path}/a.mp4').readAsStringSync(), 'a', reason: 'original untouched');
    });

    test('stop on first failure when "continue" is off', () async {
      final eng = FakeEngine()..failInputs.add('${tmp.path}/a.mp4');
      final tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: eng);
      tk.settings.set(SettingKeys.continueOnError, false);
      File('${tmp.path}/a.mp4').writeAsStringSync('a');
      File('${tmp.path}/b.mp4').writeAsStringSync('b');
      final a = tk.compressToSize('${tmp.path}/a.mp4', 40);
      final b = tk.compressToSize('${tmp.path}/b.mp4', 40);
      await waitFor(() => a.finished);
      await Future<void>.delayed(const Duration(milliseconds: 50));
      expect(tk.queue.paused, isTrue);
      expect(b.status, JobStatus.pending);
      tk.queue.resume();
      await waitFor(() => b.finished);
      expect(b.status, JobStatus.done);
    });

    test('pause, reorder, skip, retry, cancel', () async {
      final eng = FakeEngine()..steps = 6;
      final tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: eng);
      tk.queue.pause();
      final files = [for (final n in ['1', '2', '3']) (File('${tmp.path}/$n.wav')..writeAsStringSync(n)).path];
      final it = [for (final f in files) tk.extractAudio(f, codec: 'mp3', container: 'mp3')];
      expect(it.every((i) => i.status == JobStatus.pending), isTrue, reason: 'paused queue starts nothing');
      tk.queue.move(2, 0); // 3 first
      expect(tk.queue.items.first.id, it[2].id);
      tk.queue.skip(it[1].id);
      tk.queue.resume();
      await waitFor(() => it[2].finished && it[0].finished);
      expect(eng.started.first.request['input'], files[2], reason: 'reordered job ran first');
      expect(it[1].status, JobStatus.skipped);
      tk.queue.retry(it[1].id);
      await waitFor(() => it[1].status == JobStatus.running);
      tk.queue.cancel(it[1].id);
      await waitFor(() => it[1].finished);
      expect(it[1].status, JobStatus.cancelled);
      expect(File('${it[1].output}.part').existsSync(), isFalse);
      expect(File(it[1].output).existsSync(), isFalse, reason: 'a cancelled job is never shown as a result');
      tk.queue.retry(it[1].id);
      await waitFor(() => it[1].finished);
      expect(it[1].status, JobStatus.done);
    });

    test('queue survives a crash: running job becomes interrupted, partial file removed', () async {
      final data = '${tmp.path}/data';
      final eng = FakeEngine()..steps = 1000000;
      var tk = MediaToolkit.create(dataDir: data, engine: eng);
      final f = (File('${tmp.path}/x.mp4')..writeAsStringSync('x')).path;
      final a = tk.convertToCompatibleMp4(f);
      final b = tk.convertToCompatibleMp4(f);
      await waitFor(() => File('${a.output}.part').existsSync());
      await tk.flush(); // last state that reached the disk before the "crash"
      // simulated crash: a new instance reads the stored queue
      final tk2 = MediaToolkit.create(dataDir: data, engine: FakeEngine());
      final a2 = tk2.queue.items.firstWhere((i) => i.id == a.id);
      expect(a2.status, JobStatus.interrupted);
      expect(a2.error, contains('restart'));
      expect(File('${a.output}.part').existsSync(), isFalse);
      expect(tk2.queue.items.firstWhere((i) => i.id == b.id).status, JobStatus.pending);
      expect(tk2.queue.interruptedAtStart, 1);
      // stop the first ("crashed") instance: pause before cancelling so it
      // does not go on to job b, whose fake job never finishes
      tk.queue.pause();
      tk.queue.cancelCurrent();
      await waitFor(() => !tk.queue.busy);
      tk2.queue.pause(); // only a2 should run in the second instance
      tk2.queue.retry(a2.id);
      tk2.queue.resume();
      await waitFor(() => a2.finished);
      expect(a2.status, JobStatus.done);
      tk = tk2;
    });

    test('decryption can never be queued (the key would be stored)', () {
      final tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: FakeEngine());
      expect(() => tk.queue.add(Operation.decrypt, {'input': 'x', 'password': 'p'}), throwsArgumentError);
    });

    test('reports (JSON / CSV) with redacted paths', () async {
      final tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: FakeEngine());
      final f = (File('${tmp.path}/secret name.mp4')..writeAsStringSync('x')).path;
      final i = tk.convertToCompatibleMp4(f);
      await waitFor(() => i.finished);
      final r = Redactor();
      final js = tk.queue.reportJson(redactPath: r.path);
      expect(js, isNot(contains('secret name')));
      expect(js, contains('file-1.mp4'));
      final csv = tk.queue.reportCsv();
      expect(csv.split('\n').first, startsWith('operation,input'));
      expect(csv, contains('secret name'));
    });
  });

  group('temporary files', () {
    test('cleanup deletes only inside the toolkit\'s own temp folder (never by name pattern elsewhere)', () {
      // look-alike names that an over-broad pattern would match
      final sysTemp = Directory.systemTemp.createTempSync('jmt_foreign_');
      final foreignInSysTemp = File('${sysTemp.path}/processing_report_keep.json')..writeAsStringSync('x');
      final parent = Directory('${tmp.path}/chosen')..createSync();
      final foreignInParent = File('${parent.path}/jmt_keep.mp4')..writeAsStringSync('media');
      final tk = MediaToolkit.create(dataDir: '${tmp.path}/data', engine: FakeEngine());
      tk.settings.set(SettingKeys.tempFolder, parent.path);
      final own = File('${tk.tempDir}/jmt_report.json')..writeAsStringSync('tmp');
      expect(tk.tempDir, endsWith(MediaToolkit.tempDirName));
      expect(tk.cleanTemporaryFiles(), 1);
      expect(own.existsSync(), isFalse);
      expect(foreignInSysTemp.existsSync(), isTrue, reason: 'files outside the toolkit folder are never deleted');
      expect(foreignInParent.existsSync(), isTrue, reason: 'the chosen parent folder itself is never emptied');
      expect(sysTemp.existsSync(), isTrue, reason: 'other jmt_* folders in the system temp are left alone');
      sysTemp.deleteSync(recursive: true);
    });
    test('automatic cleanup at start-up stays inside the toolkit folder', () {
      final sysTemp = Directory.systemTemp.createTempSync('jmt_foreign2_');
      MediaToolkit.create(dataDir: '${tmp.path}/data2', engine: FakeEngine());
      expect(sysTemp.existsSync(), isTrue);
      sysTemp.deleteSync(recursive: true);
    });
  });

  group('history and diagnostics', () {
    test('history never stores secrets; removal never deletes files', () {
      final h = HistoryStore();
      final out = File('${tmp.path}/o.mp4')..writeAsStringSync('o');
      h.add(HistoryEntry(id: '1', operation: 'decrypt', input: 'x', output: out.path, date: DateTime.now(), ok: true, request: {'password': 'hunter2', 'nested': {'keyHex': 'aa'}, 'mode': 'cbc'}));
      expect(jsonEncode(h.entries.first.toJson()), isNot(contains('hunter2')));
      expect(jsonEncode(h.entries.first.toJson()), isNot(contains('"aa"')));
      h.remove('1');
      expect(out.existsSync(), isTrue);
    });
    test('redaction: paths, private metadata, secrets', () {
      final r = Redactor();
      final j = r.json({
        'input': r'C:\Users\Asha\Videos\family.mp4',
        'error': r'Cannot open C:\Users\Asha\Videos\family.mp4 (locked)',
        'tags': {'location': '+12.97+077.59/', 'title': 'Recital', 'com.android.model': 'V2027'},
        'password': 'x',
      }) as Map;
      expect(j['input'], 'file-1.mp4');
      expect(j['error'], 'Cannot open file-1.mp4 (locked)');
      expect((j['tags'] as Map)['location'], contains('removed'));
      expect((j['tags'] as Map)['com.android.model'], contains('removed'));
      expect((j['tags'] as Map)['title'], 'Recital');
      expect(j['password'], '<removed>');
    });
    test('diagnostic report lists codecs and hardware honestly', () async {
      final eng = FakeEngine();
      final rep = DiagnosticReport(engineVersion: eng.version(), capabilities: await eng.capabilities());
      final m = rep.build(redactor: Redactor());
      expect((m['codecs'] as Map)['videoEncode'], ['H.264']);
      final hw = ((m['hardwareAcceleration'] as Map)['encoders'] as List).single as Map;
      expect(hw['available'], isFalse);
      expect(m['application'], containsPair('version', '1.0.0'));
    });
  });

  group('hex viewer (read-only, random access)', () {
    test('reads pages, searches forward / backward, parses input', () async {
      final f = File('${tmp.path}/big.bin');
      final raf = f.openSync(mode: FileMode.write);
      raf.setPositionSync(3 * 1024 * 1024 + 5);
      raf.writeFromSync(utf8.encode('ftypisom'));
      raf.setPositionSync(200);
      raf.writeFromSync(utf8.encode('moov'));
      raf.setPositionSync(5 * 1024 * 1024);
      raf.writeFromSync([0]);
      raf.closeSync();
      final before = f.statSync().modified;
      final h = await HexSource.open(f.path);
      expect(h.length, 5 * 1024 * 1024 + 1);
      final b = await h.read(3 * 1024 * 1024 + 5, 8);
      expect(utf8.decode(b), 'ftypisom');
      expect(await h.find(parseHexPattern('66 74 79 70')!, 0), 3 * 1024 * 1024 + 5);
      expect(await h.find(Uint8List.fromList(utf8.encode('MOOV')), h.length, backward: true, caseInsensitiveAscii: true), 200);
      expect(await h.find(Uint8List.fromList(utf8.encode('zzzz')), 0), isNull);
      expect(await h.read(h.length - 1, 100), hasLength(1));
      await h.close();
      expect(f.statSync().modified, before, reason: 'viewer never writes');
      expect(parseOffset('0x400'), 1024);
      expect(parseOffset('400h'), 1024);
      expect(parseOffset('1,024'), 1024);
      expect(parseHexPattern('0x66 7'), isNull);
      expect(hexLine(16, Uint8List.fromList([0x66, 0x74, 0x79, 0x70, 0])), startsWith('0000000010  66 74 79 70 00'));
    });
  });

  test('format helpers', () {
    expect(formatBytes(40000000), '40.0 MB');
    expect(formatBytes(999), '999 B');
    expect(formatDuration(1800), '30:00');
    expect(formatDuration(3723), '1:02:03');
    expect(formatSpan(75), '1 min 15 s');
    expect(mimeFor('x.MKV'), 'video/x-matroska');
    expect(AppInfo.name, 'JPV Media Toolkit');
    expect(AppInfo.version, '1.0.0');
    expect(AppInfo.website, 'https://jpvapps.com');
  });
}
