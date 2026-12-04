// Persistent processing queue (spec 17 and 45).
//
// - Jobs run one at a time (reliability over parallelism; long encodes already
//   use every core). A failure never stops the remaining jobs unless the user
//   turned "continue with the next file" off.
// - The queue is live-saved after every change. After a crash or power loss,
//   a job that was running is marked "interrupted" and its partial output
//   (<name>.part) is deleted: an encode cannot safely continue from an
//   arbitrary position, so the job is offered for a restart instead.
// - Pause stops the queue after the current job; the running job itself can
//   be cancelled (its partial file is removed) and restarted later.
// - Incomplete files are never shown as results: the engine writes
//   <name>.part and renames it only after validation.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';

import 'engine_gateway.dart';
import 'format.dart';
import 'operations.dart';
import 'output_naming.dart';
import 'storage.dart';

enum JobStatus { pending, running, done, failed, cancelled, skipped, interrupted }

class QueueItem {
  QueueItem({
    required this.id,
    required this.op,
    required this.request,
    this.status = JobStatus.pending,
    this.progress = 0,
    this.stage = '',
    this.error,
    this.result,
    this.addedAt,
    this.startedAt,
    this.finishedAt,
    this.inputBytes,
  });

  final String id;
  final Operation op;

  /// Native request (input, output / outputDir and options). Never contains
  /// secrets: decryption jobs are not queueable.
  Map<String, Object?> request;
  JobStatus status;
  double progress;
  String stage;
  String? error;
  Map<String, Object?>? result;
  DateTime? addedAt;
  DateTime? startedAt;
  DateTime? finishedAt;
  int? inputBytes;

  /// Seconds left of the running job (engine estimate), null when unknown.
  double? eta;

  String get input => request['input'] as String? ?? '';
  String get output => (request['output'] ?? request['outputDir']) as String? ?? '';
  bool get finished => status == JobStatus.done || status == JobStatus.failed || status == JobStatus.cancelled || status == JobStatus.skipped;

  Map<String, Object?> toJson() => {
        'id': id,
        'op': op.name,
        'request': request,
        'status': status.name,
        'error': error,
        'result': result,
        'addedAt': addedAt?.toIso8601String(),
        'startedAt': startedAt?.toIso8601String(),
        'finishedAt': finishedAt?.toIso8601String(),
        'inputBytes': inputBytes,
      };

  static QueueItem? fromJson(Object? j) {
    if (j is! Map) return null;
    final op = Operation.byName('${j['op']}');
    final req = j['request'];
    if (op == null || !op.queueable || req is! Map) return null;
    var st = JobStatus.values.firstWhere((s) => s.name == j['status'], orElse: () => JobStatus.pending);
    return QueueItem(
      id: '${j['id']}',
      op: op,
      request: req.cast<String, Object?>(),
      status: st,
      error: j['error'] as String?,
      result: (j['result'] as Map?)?.cast<String, Object?>(),
      addedAt: DateTime.tryParse('${j['addedAt']}'),
      startedAt: DateTime.tryParse('${j['startedAt']}'),
      finishedAt: DateTime.tryParse('${j['finishedAt']}'),
      inputBytes: (j['inputBytes'] as num?)?.toInt(),
    );
  }
}

/// Called when a job ends (history, notifications).
typedef JobFinished = void Function(QueueItem item);

class JobQueue extends ChangeNotifier {
  JobQueue({required this.engine, JsonFileStore? store, this.onFinished, this.pollInterval = const Duration(milliseconds: 250)}) : _store = store {
    _load();
  }

  final EngineGateway engine;
  final JsonFileStore? _store;
  JobFinished? onFinished;
  final Duration pollInterval;

  /// Keep going after a failed job (setting "Continue with the next file").
  bool continueOnError = true;

  final List<QueueItem> items = [];
  bool _paused = false;
  bool _running = false;
  EngineJob? _current;
  QueueItem? _currentItem;
  int _seq = 0;

  bool get paused => _paused;
  bool get busy => _currentItem != null;
  QueueItem? get current => _currentItem;
  int get pendingCount => items.where((i) => i.status == JobStatus.pending).length;

  /// Number of items restored as interrupted at start-up.
  int interruptedAtStart = 0;

  void _load() {
    final j = _store?.read();
    final list = j is Map ? j['items'] : null;
    if (list is! List) return;
    for (final e in list) {
      final it = QueueItem.fromJson(e);
      if (it == null) continue;
      if (it.status == JobStatus.running) {
        it.status = JobStatus.interrupted;
        it.error = 'The app was closed or the device lost power while this job was running. '
            'The incomplete file was removed; restart the job to process the file again.';
        interruptedAtStart++;
        _deletePart(it);
      }
      items.add(it);
    }
    _seq = items.length;
    _paused = j is Map && j['paused'] == true;
  }

  static void _deletePart(QueueItem it) {
    final o = it.request['output'];
    if (o is String && o.isNotEmpty) {
      try {
        final p = File('$o.part');
        if (p.existsSync()) p.deleteSync();
      } catch (_) {}
    }
  }

  void _save() => _store?.save({
        'version': 1,
        'paused': _paused,
        'items': [for (final i in items) i.toJson()],
      });

  String _newId() => '${DateTime.now().microsecondsSinceEpoch.toRadixString(36)}_${(_seq++).toRadixString(36)}';

  /// Outputs already planned by queued items (for collision-free names).
  Set<String> reservedOutputs() => {
        for (final i in items)
          if (!i.finished || i.status == JobStatus.done) i.output,
      };

  /// Adds a job. Throws [ArgumentError] for operations that cannot be queued.
  QueueItem add(Operation op, Map<String, Object?> request, {bool start = true}) {
    if (!op.queueable) throw ArgumentError.value(op, 'op', 'cannot be queued (would store secrets)');
    int? size;
    try {
      size = File(request['input'] as String).lengthSync();
    } catch (_) {}
    final it = QueueItem(id: _newId(), op: op, request: Map.of(request), addedAt: DateTime.now(), inputBytes: size);
    items.add(it);
    _save();
    notifyListeners();
    if (start) _pump();
    return it;
  }

  void pause() {
    _paused = true;
    _save();
    notifyListeners();
  }

  void resume() {
    _paused = false;
    _save();
    notifyListeners();
    _pump();
  }

  /// Starts processing (after loading a saved queue the app calls this).
  void start() => _pump();

  void cancelCurrent() => _current?.cancel();

  /// Cancels a pending or running item.
  void cancel(String id) {
    final it = _find(id);
    if (it == null) return;
    if (it == _currentItem) {
      _current?.cancel();
      return;
    }
    if (!it.finished) {
      it.status = JobStatus.cancelled;
      it.finishedAt = DateTime.now();
      _save();
      notifyListeners();
    }
  }

  /// Skips a pending / interrupted item (stays in the list, is not processed).
  void skip(String id) {
    final it = _find(id);
    if (it == null || it == _currentItem || it.finished) return;
    it.status = JobStatus.skipped;
    _save();
    notifyListeners();
  }

  /// Puts a failed, cancelled, skipped or interrupted item back in the queue.
  void retry(String id) {
    final it = _find(id);
    if (it == null || it == _currentItem || it.status == JobStatus.done || it.status == JobStatus.pending) return;
    it
      ..status = JobStatus.pending
      ..error = null
      ..result = null
      ..progress = 0
      ..stage = '';
    _ensureFreeOutput(it);
    _save();
    notifyListeners();
    _pump();
  }

  void retryAllFailed() {
    for (final it in items) {
      if (it.status == JobStatus.failed || it.status == JobStatus.interrupted) {
        it
          ..status = JobStatus.pending
          ..error = null
          ..progress = 0;
        _ensureFreeOutput(it);
      }
    }
    _save();
    notifyListeners();
    _pump();
  }

  /// Removes an item from the list (never deletes any media file).
  void remove(String id) {
    final it = _find(id);
    if (it == null || it == _currentItem) return;
    items.remove(it);
    _save();
    notifyListeners();
  }

  void clearFinished() {
    items.removeWhere((i) => i.finished && i != _currentItem);
    _save();
    notifyListeners();
  }

  /// Moves an item (ReorderableListView semantics: [newIndex] counted before removal).
  void move(int oldIndex, int newIndex) {
    if (oldIndex < 0 || oldIndex >= items.length) return;
    if (newIndex > oldIndex) newIndex--;
    newIndex = newIndex.clamp(0, items.length - 1);
    final it = items.removeAt(oldIndex);
    items.insert(newIndex, it);
    _save();
    notifyListeners();
  }

  QueueItem? _find(String id) {
    for (final i in items) {
      if (i.id == id) return i;
    }
    return null;
  }

  void _ensureFreeOutput(QueueItem it) {
    final o = it.request['output'];
    if (o is! String || o.isEmpty) return;
    if (!File(o).existsSync()) return;
    final reserved = reservedOutputs()..remove(o);
    final ext = extensionOf(o);
    final dir = dirName(o);
    final stem = stemOf(o);
    // keep the planned name's stem; uniqueOutputPath appends _01, _02, ...
    it.request['output'] = uniqueOutputPath(joinPath(dir, '$stem.$ext'), '', ext, folder: dir, reserved: reserved);
  }

  /// Overall progress 0..1 over the items that are not skipped / cancelled.
  double get overallProgress {
    final rel = items.where((i) => i.status != JobStatus.skipped && i.status != JobStatus.cancelled).toList();
    if (rel.isEmpty) return 0;
    var s = 0.0;
    for (final i in rel) {
      s += i.status == JobStatus.done || i.status == JobStatus.failed ? 1 : (i == _currentItem ? i.progress : 0);
    }
    return s / rel.length;
  }

  /// Rough time left for the whole queue (seconds), null when unknown.
  double? get overallEta {
    final done = items.where((i) => i.status == JobStatus.done && i.startedAt != null && i.finishedAt != null).toList();
    final cur = _currentItem;
    double? curEta = cur?.eta;
    final pending = pendingCount;
    if (pending == 0) return curEta;
    if (done.isEmpty) return null;
    final avg = done.map((i) => i.finishedAt!.difference(i.startedAt!).inMilliseconds / 1000.0).reduce((a, b) => a + b) / done.length;
    return (curEta ?? 0) + avg * pending;
  }

  Future<void> _pump() async {
    if (_running) return;
    _running = true;
    try {
      while (!_paused) {
        final next = items.where((i) => i.status == JobStatus.pending).firstOrNull;
        if (next == null) break;
        await _run(next);
        if (next.status == JobStatus.failed && !continueOnError) {
          _paused = true;
          _save();
          notifyListeners();
        }
      }
    } finally {
      _running = false;
    }
  }

  Future<void> _run(QueueItem it) async {
    _ensureFreeOutput(it);
    it
      ..status = JobStatus.running
      ..startedAt = DateTime.now()
      ..progress = 0
      ..stage = 'Starting';
    _currentItem = it;
    _save();
    notifyListeners();
    try {
      if (it.op == Operation.inspect) {
        final r = await engine.inspect(it.input);
        it.result = r;
        it.status = r['error'] == null ? JobStatus.done : JobStatus.failed;
        it.error = r['error'] as String?;
      } else {
        final job = engine.start(it.op.jobKind, Map<String, dynamic>.of(it.request));
        _current = job;
        while (true) {
          final p = job.progress();
          it.progress = p.fraction;
          it.stage = p.stage;
          it.eta = p.eta;
          notifyListeners();
          if (!p.running) break;
          await Future<void>.delayed(pollInterval);
        }
        final r = job.result() ?? {'ok': false, 'error': 'The engine returned no result.'};
        final state = job.progress().state;
        job.free();
        _current = null;
        it.result = r;
        if (state == 3 || r['cancelled'] == true) {
          it.status = JobStatus.cancelled;
          it.error = 'Cancelled. Nothing was saved.';
        } else if (r['ok'] == true) {
          it.status = JobStatus.done;
          it.progress = 1;
        } else {
          it.status = JobStatus.failed;
          it.error = r['error'] as String? ?? 'Processing failed.';
        }
      }
    } catch (e) {
      it.status = JobStatus.failed;
      it.error = '$e';
      _current = null;
    }
    it.finishedAt = DateTime.now();
    it.eta = null;
    _currentItem = null;
    _save();
    notifyListeners();
    try {
      onFinished?.call(it);
    } catch (_) {}
  }

  /// Processing report (spec 17): JSON with every item.
  String reportJson({String Function(String path)? redactPath}) {
    final rp = redactPath ?? (String p) => p;
    return const JsonEncoder.withIndent('  ').convert({
      'generated': DateTime.now().toIso8601String(),
      'items': [
        for (final i in items)
          {
            'operation': i.op.label,
            'input': rp(i.input),
            'output': rp(i.output),
            'status': i.status.name,
            if (i.error != null) 'error': i.error,
            if (i.inputBytes != null) 'inputBytes': i.inputBytes,
            if (i.result?['bytes'] != null) 'outputBytes': i.result!['bytes'],
            if (i.startedAt != null && i.finishedAt != null) 'seconds': i.finishedAt!.difference(i.startedAt!).inMilliseconds / 1000.0,
          }
      ],
    });
  }

  /// Plain-text report (CSV) for spreadsheets.
  String reportCsv({String Function(String path)? redactPath}) {
    final rp = redactPath ?? (String p) => p;
    String q(Object? v) => '"${'${v ?? ''}'.replaceAll('"', '""')}"';
    final b = StringBuffer('operation,input,output,status,input_bytes,output_bytes,seconds,error\n');
    for (final i in items) {
      final secs = i.startedAt != null && i.finishedAt != null ? (i.finishedAt!.difference(i.startedAt!).inMilliseconds / 1000.0).toStringAsFixed(1) : '';
      b.writeln([q(i.op.label), q(rp(i.input)), q(rp(i.output)), q(i.status.name), q(i.inputBytes), q(i.result?['bytes']), q(secs), q(i.error)].join(','));
    }
    return b.toString();
  }

  Future<void> flush() => _store?.flush() ?? Future<void>.value();
}
