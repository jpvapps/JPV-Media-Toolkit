// MediaToolkit: the service layer shared by the interface, the batch queue
// and host applications (Super Media Player Pro). Every service builds its
// engine request in one place (operations.dart) and runs through the
// persistent queue, so the same safety rules apply everywhere:
// original files are only read, outputs get collision-safe names, results
// are validated before they are kept.
import 'dart:async';
import 'dart:io';

import 'package:flutter/foundation.dart';

import 'engine_gateway.dart';
import 'format.dart';
import 'history.dart';
import 'job_queue.dart';
import 'operations.dart';
import 'output_naming.dart';
import 'presets.dart';
import 'settings.dart';
import 'storage.dart';

/// Integration API version (bumped on breaking changes; see INTEGRATION_GUIDE.md).
const mediaToolkitApiVersion = 1;

class MediaToolkit {
  MediaToolkit._(this.dataDir, this.engine, this.settings, this.queue, this.history, this._presetStore, this.presetOverrides, this.defaultOutputDir);

  /// Creates the toolkit with its data in [dataDir] (settings.json,
  /// queue.json, history.json, presets.json). [engine] defaults to the
  /// native engine; tests and hosts may pass their own.
  /// [defaultOutputDir]: where results go when no output folder is set
  /// (Android: the app's own external folder - writing next to the original
  /// is not allowed there without all-files access). Null: next to the input.
  static MediaToolkit create({required String dataDir, EngineGateway? engine, StorageErrorHandler? onStorageError, String? defaultOutputDir}) {
    Directory(dataDir).createSync(recursive: true);
    JsonFileStore st(String n) => JsonFileStore(joinPath(dataDir, n), onError: onStorageError);
    final eng = engine ?? NativeEngineGateway();
    final settings = SettingsController(store: st('settings.json'));
    final history = HistoryStore(store: st('history.json'));
    final presetStore = st('presets.json');
    final overrides = PresetOverrides.fromJson(presetStore.read());
    late final MediaToolkit tk;
    final queue = JobQueue(engine: eng, store: st('queue.json'), onFinished: (it) => tk._recordHistory(it));
    tk = MediaToolkit._(dataDir, eng, settings, queue, history, presetStore, overrides, defaultOutputDir);
    tk._applySettings();
    settings.addListener(tk._applySettings);
    if (defaultOutputDir != null) {
      try {
        Directory(defaultOutputDir).createSync(recursive: true);
      } catch (_) {}
    }
    if (settings.get<bool>(SettingKeys.autoCleanTemp)) tk.cleanTemporaryFiles();
    return tk;
  }

  final String dataDir;
  final EngineGateway engine;
  final SettingsController settings;
  final JobQueue queue;
  final HistoryStore history;
  final JsonFileStore _presetStore;
  final PresetOverrides presetOverrides;
  final String? defaultOutputDir;

  /// Called after every finished queue job (after the history entry was
  /// written). The interface uses it for "show in folder" / Gallery.
  final List<void Function(QueueItem item)> finishedListeners = [];

  /// Files handed to the toolkit from outside (drag and drop, Android share,
  /// a host application). The interface shows them in the selected tool or
  /// offers actions for them.
  final ValueNotifier<List<String>> incomingFiles = ValueNotifier(const []);

  Map<String, dynamic>? _caps;

  void _applySettings() {
    queue.continueOnError = settings.get<bool>(SettingKeys.continueOnError);
    history.enabled = settings.get<bool>(SettingKeys.historyEnabled);
  }

  /// Capability report (cached; [refresh] re-runs it, [probeHardware] opens
  /// the hardware encoders once to verify them).
  Future<Map<String, dynamic>> capabilities({bool refresh = false, bool probeHardware = false}) async {
    if (_caps != null && !refresh && (!probeHardware || _caps!['probedHardware'] == true)) return _caps!;
    return _caps = await engine.capabilities(probeHardware: probeHardware);
  }

  Map<String, dynamic>? get cachedCapabilities => _caps;

  void savePresetOverride(String id, Map<String, Object?> values) {
    presetOverrides.set(id, values);
    _presetStore.save(presetOverrides.toJson());
  }

  void resetPreset(String id) {
    presetOverrides.reset(id);
    _presetStore.save(presetOverrides.toJson());
  }

  MediaPreset preset(MediaPreset p) => p.withOverrides(presetOverrides[p.id]);

  /// Output folder for [input]: the setting, else [defaultOutputDir]
  /// (Android), else the input's folder.
  String outputFolderFor(String input) {
    final s = settings.get<String>(SettingKeys.outputFolder);
    if (s.isNotEmpty && Directory(s).existsSync()) return s;
    if (defaultOutputDir != null) return defaultOutputDir!;
    return dirName(input);
  }

  /// The toolkit's own temporary folder: `jpv_media_toolkit_temp` inside the
  /// folder chosen in Settings (Temporary Files) or inside [dataDir]. Only the
  /// toolkit writes into it, and cleanup deletes only inside it - never by
  /// name pattern in a shared folder such as the system temp directory.
  /// (Partial results are not temporary files: they are written next to the
  /// final file as `.part` and renamed or removed by the engine.)
  String get tempDir {
    final parent = settings.get<String>(SettingKeys.tempFolder);
    final base = parent.isNotEmpty && Directory(parent).existsSync() ? parent : dataDir;
    final d = joinPath(base, tempDirName);
    try {
      Directory(d).createSync(recursive: true);
    } catch (_) {}
    return d;
  }

  static const tempDirName = 'jpv_media_toolkit_temp';

  /// Empties [tempDir]. Returns the number of items removed. Never touches
  /// anything outside that folder (originals, results, other programs).
  int cleanTemporaryFiles() {
    var n = 0;
    final d = Directory(tempDir);
    if (baseName(d.path) != tempDirName) return 0; // defensive: only our own folder
    try {
      for (final e in d.listSync(followLinks: false)) {
        try {
          e.deleteSync(recursive: true);
          n++;
        } catch (_) {}
      }
    } catch (_) {}
    return n;
  }

  /// Collision-safe output path for an operation.
  String planOutput(String input, Operation op, String ext, {String? folder}) =>
      uniqueOutputPath(input, op.suffix, ext, folder: folder ?? outputFolderFor(input), reserved: queue.reservedOutputs());

  ConvertOptions defaultOptions() => ConvertOptions(
        container: settings.get<String>(SettingKeys.videoContainer),
        video: {'codec': settings.get<String>(SettingKeys.videoCodec), 'autorotate': settings.get<bool>(SettingKeys.autorotate), 'fit': settings.get<String>(SettingKeys.fitMode)},
        audio: {
          'codec': settings.get<String>(SettingKeys.audioCodec),
          'bitrateKbps': settings.get<int>(SettingKeys.audioBitrate),
          if (settings.get<bool>(SettingKeys.normalize)) 'normalize': true,
        },
        strict: settings.get<bool>(SettingKeys.strictSize),
        maxAttempts: settings.get<int>(SettingKeys.maxAttempts),
        priority: settings.get<String>(SettingKeys.priority),
        allowFpsReduction: settings.get<bool>(SettingKeys.allowFpsReduction),
        hwMode: settings.hwMode,
        keepMetadata: settings.get<bool>(SettingKeys.keepMetadata),
        keepSubtitles: settings.get<bool>(SettingKeys.keepSubtitles),
        keepCoverArt: settings.get<bool>(SettingKeys.keepCoverArt),
      );

  // ------------------------------------------------------------------ services
  // Each returns the queued item; progress and the result are on the item
  // (listen to [queue]).

  /// Conversion / compression / extraction / metadata (all "convert" jobs).
  QueueItem enqueueConvert(Operation op, String input, ConvertOptions o, {String? output, String? folder}) {
    // "Avoid re-encoding when only the format changes" switched off: encode
    // even when a stream could be copied (unless a mode was chosen explicitly)
    if (!settings.get<bool>(SettingKeys.preferCopy) && (op == Operation.convertVideo || op == Operation.convertAudio)) {
      if (op == Operation.convertVideo && o.video['mode'] == null) o.video['mode'] = 'encode';
      if (o.audio['mode'] == null) o.audio['mode'] = 'encode';
    }
    final ext = outputExtension(op, o, input);
    if (op == Operation.metadata || op == Operation.removePrivateMetadata || op == Operation.fixAudio) o.container = ext;
    final out = output ?? planOutput(input, op, ext, folder: folder);
    return queue.add(op, buildConvertRequest(op, input, out, o));
  }

  /// Downloaded / incompatible video -> widely compatible MP4 (H.264 + AAC).
  QueueItem convertToCompatibleMp4(String input) =>
      enqueueConvert(Operation.convertVideo, input, ConvertOptions.fromPreset(preset(socialPresets.firstWhere((p) => p.id == 'compatible')), hwMode: settings.hwMode));

  /// Unsupported audio -> keeps the video, converts the sound to AAC.
  QueueItem fixAudioCompatibility(String input, {String audioCodec = 'aac', int bitrateKbps = 192}) =>
      enqueueConvert(Operation.fixAudio, input, defaultOptions()..audio = {'codec': audioCodec, 'bitrateKbps': bitrateKbps});

  /// Target-size compression.
  QueueItem compressToSize(String input, double megabytes, {CompressionPriority priority = CompressionPriority.balanced, bool strict = true}) {
    final o = defaultOptions()
      ..container = 'mp4'
      ..video = {'codec': 'h264', 'autorotate': true}
      ..audio = {'codec': 'aac'}
      ..targetMB = megabytes
      ..strict = strict
      ..priority = priority.id;
    return enqueueConvert(Operation.compressVideo, input, o);
  }

  /// Music from a video. [codec] 'copy' keeps the original audio stream.
  QueueItem extractAudio(String input, {String codec = 'copy', String container = 'm4a', int? bitrateKbps, double? from, double? to}) {
    final o = defaultOptions()
      ..container = container
      ..audio = codec == 'copy' ? {'mode': 'copy'} : {'codec': codec, if (bitrateKbps != null) 'bitrateKbps': bitrateKbps}
      ..from = from
      ..to = to;
    return enqueueConvert(Operation.extractAudio, input, o);
  }

  /// Damaged recording -> repair (strategy chosen from the analysis unless given).
  QueueItem repair(String input, {String strategy = 'auto', String? reference, String? output}) {
    final ext = extensionOf(input);
    final outExt = {'mp4', 'mov', 'm4v', 'mkv', 'avi', 'wav', 'mp3', '3gp'}.contains(ext) ? (ext == 'avi' || ext == '3gp' ? 'mkv' : ext) : 'mp4';
    final out = output ?? planOutput(input, Operation.repair, outExt);
    return queue.add(Operation.repair, {
      'input': input,
      'output': out,
      'strategy': strategy,
      if (reference != null && reference.isNotEmpty) 'reference': reference,
      'allowReencode': settings.get<bool>(SettingKeys.allowReencodeRepair),
      'workingCopy': settings.get<bool>(SettingKeys.workingCopy),
    });
  }

  /// Recovers readable parts (video, segments, audio, frames) into a folder.
  QueueItem recover(String input, {List<String> export = const ['video', 'audio'], String? outputDir}) =>
      queue.add(Operation.recover, {'input': input, 'outputDir': outputDir ?? outputFolderFor(input), 'export': export});

  QueueItem healthCheck(String input, {bool quick = false}) => queue.add(Operation.health, {'input': input, 'quick': quick});

  QueueItem exportFrames(String input, {required String outputDir, double interval = 1, String format = 'png', double? from, double? to}) => queue.add(
      Operation.frames, {'input': input, 'outputDir': outputDir, 'interval': interval, 'format': format, if (from != null) 'from': from, if (to != null) 'to': to});

  Future<Map<String, dynamic>> inspect(String path) => engine.inspect(path);
  Future<Map<String, dynamic>> identify(String path) => engine.identify(path);

  /// Runs a job outside the queue (used for decryption: the key never
  /// touches the queue, the history or the disk).
  Future<Map<String, dynamic>> runDirect(String kind, Map<String, dynamic> request, {void Function(double fraction, String stage)? onProgress}) async {
    final j = engine.start(kind, request);
    try {
      while (true) {
        final p = j.progress();
        onProgress?.call(p.fraction, p.stage);
        if (!p.running) break;
        await Future<void>.delayed(const Duration(milliseconds: 200));
      }
      return j.result() ?? {'ok': false, 'error': 'The engine returned no result.'};
    } finally {
      j.free();
    }
  }

  void _recordHistory(QueueItem it) {
    if (it.status == JobStatus.skipped) return;
    final r = it.result ?? const {};
    history.add(HistoryEntry(
      id: it.id,
      operation: it.op.name,
      input: it.input,
      output: it.status == JobStatus.done ? it.output : '',
      date: it.finishedAt ?? DateTime.now(),
      ok: it.status == JobStatus.done,
      inputFormat: extensionOf(it.input).toUpperCase(),
      outputFormat: it.op.producesFile ? extensionOf(it.output).toUpperCase() : '',
      inputBytes: it.inputBytes,
      outputBytes: (r['bytes'] as num?)?.toInt(),
      seconds: it.startedAt != null && it.finishedAt != null ? it.finishedAt!.difference(it.startedAt!).inMilliseconds / 1000.0 : null,
      error: it.status == JobStatus.done ? null : it.error,
      request: it.request,
    ));
    for (final l in List.of(finishedListeners)) {
      try {
        l(it);
      } catch (_) {}
    }
  }

  /// Writes all pending state (call when the app is paused or closed).
  Future<void> flush() async {
    await settings.flush();
    await queue.flush();
    await history.flush();
    await _presetStore.flush();
  }
}
