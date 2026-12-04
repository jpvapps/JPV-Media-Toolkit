// Safe local storage for settings, the processing queue and history.
//
// Same principles as the JPV Video Editor 1.1.0 Live Save system:
//  - every write goes to <file>.tmp, is flushed to disk and then renamed over
//    the real file (a power cut leaves either the old or the new version);
//  - the previous good version is kept as <file>.bak and used when the main
//    file is missing or unreadable (interrupted write, corrupted sector);
//  - writes are debounced and serialised; a failed write (storage full,
//    removed USB drive, missing external storage) keeps the data in memory,
//    is reported through [onError] and retried on the next change.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

typedef StorageErrorHandler = void Function(String file, Object error);

class JsonFileStore {
  JsonFileStore(this.path, {this.debounce = const Duration(milliseconds: 400), this.onError});

  final String path;
  final Duration debounce;
  StorageErrorHandler? onError;

  Timer? _timer;
  Object? _pending;
  bool _hasPending = false;
  Future<void> _chain = Future<void>.value();

  /// Last write error (null after a successful write).
  Object? lastError;

  /// Reads the stored JSON (main file, else the backup). Null when neither
  /// exists or both are unreadable.
  Object? read() {
    for (final p in [path, '$path.bak']) {
      try {
        final f = File(p);
        if (!f.existsSync()) continue;
        final s = f.readAsStringSync();
        if (s.trim().isEmpty) continue;
        return jsonDecode(s);
      } catch (_) {
        // try the backup
      }
    }
    return null;
  }

  /// Schedules a write of [value] (debounced). The latest value wins.
  void save(Object? value) {
    _pending = value;
    _hasPending = true;
    _timer?.cancel();
    _timer = Timer(debounce, flush);
  }

  /// Writes the pending value now (also called on app pause / exit).
  Future<void> flush() {
    _timer?.cancel();
    _timer = null;
    if (!_hasPending) return _chain;
    final v = _pending;
    _hasPending = false;
    _chain = _chain.then((_) => _write(v));
    return _chain;
  }

  /// Synchronous write, for shutdown paths where awaiting is not possible.
  void flushSync() {
    _timer?.cancel();
    _timer = null;
    if (!_hasPending) return;
    _hasPending = false;
    _writeSync(_pending);
  }

  Future<void> _write(Object? v) async {
    try {
      await Future<void>(() => _writeSync(v));
    } catch (_) {}
  }

  void _writeSync(Object? v) {
    final tmp = File('$path.tmp');
    try {
      final dir = File(path).parent;
      if (!dir.existsSync()) dir.createSync(recursive: true);
      final data = const JsonEncoder.withIndent(' ').convert(v);
      final raf = tmp.openSync(mode: FileMode.write);
      try {
        raf.writeStringSync(data);
        raf.flushSync();
      } finally {
        raf.closeSync();
      }
      final main = File(path);
      if (main.existsSync()) {
        // keep the last good version
        try {
          final bak = File('$path.bak');
          if (bak.existsSync()) bak.deleteSync();
          main.copySync('$path.bak');
        } catch (_) {}
      }
      tmp.renameSync(path);
      lastError = null;
    } catch (e) {
      lastError = e;
      _hasPending = true; // keep it for the next attempt
      try {
        if (tmp.existsSync()) tmp.deleteSync();
      } catch (_) {}
      onError?.call(path, e);
    }
  }
}
