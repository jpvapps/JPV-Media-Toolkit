// Interface state that must survive switching between Simple and Advanced
// Mode and moving between tools: the selected files and the options of every
// tool. (Persistent data - settings, queue, history - lives in MediaToolkit.)
import 'package:flutter/foundation.dart';

import '../core/toolkit.dart';
import 'modules.dart';

class Workspace extends ChangeNotifier {
  Workspace(this.toolkit);
  final MediaToolkit toolkit;

  final Map<ToolModule, List<String>> _files = {};
  final Map<String, Object> _state = {};

  /// Tool currently on screen (receives dropped files).
  ToolModule? activeModule;

  List<String> filesFor(ToolModule m) => List.unmodifiable(_files[m] ?? const []);

  void setFiles(ToolModule m, List<String> files) {
    _files[m] = _dedupe(files);
    notifyListeners();
  }

  void addFiles(ToolModule m, List<String> files) {
    _files[m] = _dedupe([...?_files[m], ...files]);
    notifyListeners();
  }

  void removeFile(ToolModule m, String f) {
    _files[m]?.remove(f);
    notifyListeners();
  }

  static List<String> _dedupe(List<String> l) {
    final seen = <String>{};
    return [for (final f in l) if (seen.add(f)) f];
  }

  /// Options object of a tool, created once and kept for the session.
  T state<T extends Object>(String key, T Function() create) => _state.putIfAbsent(key, create) as T;

  void changed() => notifyListeners();
}
