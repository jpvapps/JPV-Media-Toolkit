// Searchable local processing history (spec 53). Removing an entry or
// clearing the history never deletes a media file.
import 'dart:convert';

import 'package:flutter/foundation.dart';

import 'format.dart';
import 'storage.dart';

class HistoryEntry {
  HistoryEntry({
    required this.id,
    required this.operation,
    required this.input,
    required this.date,
    required this.ok,
    this.output = '',
    this.inputFormat = '',
    this.outputFormat = '',
    this.inputBytes,
    this.outputBytes,
    this.seconds,
    this.error,
    this.request,
  });

  final String id;

  /// Operation name (Operation.name) and label for display.
  final String operation;
  final String input;
  final String output;
  final DateTime date;
  final bool ok;
  final String inputFormat;
  final String outputFormat;
  final int? inputBytes;
  final int? outputBytes;
  final double? seconds;
  final String? error;

  /// Request to repeat the operation (no secrets: decryption requests are
  /// stored without key / password - see [HistoryStore.add]).
  final Map<String, Object?>? request;

  String get originalName => baseName(input);

  Map<String, Object?> toJson() => {
        'id': id,
        'operation': operation,
        'input': input,
        'output': output,
        'date': date.toIso8601String(),
        'ok': ok,
        'inputFormat': inputFormat,
        'outputFormat': outputFormat,
        'inputBytes': inputBytes,
        'outputBytes': outputBytes,
        'seconds': seconds,
        'error': error,
        'request': request,
      };

  static HistoryEntry? fromJson(Object? j) {
    if (j is! Map) return null;
    final d = DateTime.tryParse('${j['date']}');
    if (d == null) return null;
    return HistoryEntry(
      id: '${j['id']}',
      operation: '${j['operation']}',
      input: '${j['input'] ?? ''}',
      output: '${j['output'] ?? ''}',
      date: d,
      ok: j['ok'] == true,
      inputFormat: '${j['inputFormat'] ?? ''}',
      outputFormat: '${j['outputFormat'] ?? ''}',
      inputBytes: (j['inputBytes'] as num?)?.toInt(),
      outputBytes: (j['outputBytes'] as num?)?.toInt(),
      seconds: (j['seconds'] as num?)?.toDouble(),
      error: j['error'] as String?,
      request: (j['request'] as Map?)?.cast<String, Object?>(),
    );
  }
}

/// Keys never written to the history (or to reports).
const secretKeys = {'password', 'keyHex', 'ivHex', 'key', 'iv', 'passphrase', 'secret'};

Map<String, Object?> withoutSecrets(Map<String, Object?> m) => {
      for (final e in m.entries)
        if (!secretKeys.contains(e.key)) e.key: e.value is Map ? withoutSecrets((e.value as Map).cast<String, Object?>()) : e.value,
    };

class HistoryStore extends ChangeNotifier {
  HistoryStore({JsonFileStore? store, this.maxEntries = 2000}) : _store = store {
    final j = store?.read();
    final list = j is Map ? j['entries'] : null;
    if (list is List) {
      for (final e in list) {
        final h = HistoryEntry.fromJson(e);
        if (h != null) entries.add(h);
      }
    }
  }

  final JsonFileStore? _store;
  final int maxEntries;
  final List<HistoryEntry> entries = [];

  /// When false (Privacy setting), nothing new is recorded.
  bool enabled = true;

  void add(HistoryEntry e) {
    if (!enabled) return;
    final clean = e.request == null
        ? e
        : HistoryEntry(
            id: e.id,
            operation: e.operation,
            input: e.input,
            output: e.output,
            date: e.date,
            ok: e.ok,
            inputFormat: e.inputFormat,
            outputFormat: e.outputFormat,
            inputBytes: e.inputBytes,
            outputBytes: e.outputBytes,
            seconds: e.seconds,
            error: e.error,
            request: withoutSecrets(e.request!),
          );
    entries.insert(0, clean);
    if (entries.length > maxEntries) entries.removeRange(maxEntries, entries.length);
    _save();
    notifyListeners();
  }

  /// Removes the entry only (the media files stay where they are).
  void remove(String id) {
    entries.removeWhere((e) => e.id == id);
    _save();
    notifyListeners();
  }

  void clear() {
    entries.clear();
    _save();
    notifyListeners();
  }

  List<HistoryEntry> search(String query, {bool? ok}) {
    final q = query.trim().toLowerCase();
    return entries.where((e) {
      if (ok != null && e.ok != ok) return false;
      if (q.isEmpty) return true;
      return e.originalName.toLowerCase().contains(q) ||
          e.operation.toLowerCase().contains(q) ||
          e.output.toLowerCase().contains(q) ||
          e.outputFormat.toLowerCase().contains(q) ||
          (e.error ?? '').toLowerCase().contains(q);
    }).toList();
  }

  String exportJson(List<HistoryEntry> list, {String Function(String)? redactPath}) {
    final rp = redactPath ?? (String p) => p;
    return const JsonEncoder.withIndent('  ').convert([
      for (final e in list)
        {
          ...e.toJson(),
          'input': rp(e.input),
          'output': rp(e.output),
          'request': null,
        }
    ]);
  }

  void _save() => _store?.save({'version': 1, 'entries': [for (final e in entries) e.toJson()]});

  Future<void> flush() => _store?.flush() ?? Future<void>.value();
}

/// History entries for operations that run outside the queue.
abstract final class HistoryEntryFactory {
  /// Authorised decryption: records what was done, never the key / password
  /// (the request passes through [withoutSecrets] in [HistoryStore.add]).
  static HistoryEntry decrypt(String input, Map<String, dynamic> result, DateTime started, Map<String, Object?> request) => HistoryEntry(
        id: 'dec_${started.microsecondsSinceEpoch.toRadixString(36)}',
        operation: 'decrypt',
        input: input,
        output: result['ok'] == true ? '${result['output']}' : '',
        date: DateTime.now(),
        ok: result['ok'] == true,
        inputFormat: extensionOf(input).toUpperCase(),
        outputFormat: result['ok'] == true ? extensionOf('${result['output']}').toUpperCase() : '',
        outputBytes: (result['bytes'] as num?)?.toInt(),
        seconds: DateTime.now().difference(started).inMilliseconds / 1000.0,
        error: result['ok'] == true ? null : result['error'] as String?,
        request: withoutSecrets(request),
      );
}
