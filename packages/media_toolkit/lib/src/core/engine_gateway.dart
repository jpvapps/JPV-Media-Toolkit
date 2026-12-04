// Seam between the services and the native engine. The interface and the
// queue talk to [EngineGateway]; the app uses [NativeEngineGateway]
// (dart:ffi), the tests use a fake. A host application (Super Media Player)
// can share one gateway between its modules.
import 'package:jmt_engine/jmt_engine.dart';

/// A running engine job as seen by the services.
abstract class EngineJob {
  JobProgress progress();
  Map<String, dynamic>? result();
  void cancel();
  void free();
}

abstract class EngineGateway {
  EngineJob start(String kind, Map<String, dynamic> request);
  Future<Map<String, dynamic>> inspect(String path);
  Future<Map<String, dynamic>> identify(String path);
  Future<Map<String, dynamic>> recommendRepair(String path);
  Future<Map<String, dynamic>> capabilities({bool probeHardware = true});

  Future<Map<String, dynamic>> mp4Structure(String path);
  Future<Map<String, dynamic>> compareReference(String damaged, String reference);
  Future<Map<String, dynamic>> knownPair(String original, String encrypted);
  Future<RgbaImage?> frame(String path, double t, {int maxW = 640, int maxH = 360, bool tolerant = false});

  /// Size / resolution plan for a target (fast, synchronous).
  Map<String, dynamic> plan(Map<String, dynamic> request);
  String version();
}

class _NativeJob implements EngineJob {
  _NativeJob(this.j);
  final JmtJob j;
  @override
  JobProgress progress() => j.progress();
  @override
  Map<String, dynamic>? result() => j.result();
  @override
  void cancel() => j.cancel();
  @override
  void free() => j.free();
}

class NativeEngineGateway implements EngineGateway {
  @override
  EngineJob start(String kind, Map<String, dynamic> request) => _NativeJob(JmtJob.start(kind, request));
  @override
  Future<Map<String, dynamic>> inspect(String path) => JmtEngine.inspect(path);
  @override
  Future<Map<String, dynamic>> identify(String path) => JmtEngine.identify(path);
  @override
  Future<Map<String, dynamic>> recommendRepair(String path) => JmtEngine.recommendRepair(path);
  @override
  Future<Map<String, dynamic>> capabilities({bool probeHardware = true}) => JmtEngine.capabilities(probeHardware: probeHardware);
  @override
  Future<Map<String, dynamic>> mp4Structure(String path) => JmtEngine.mp4Structure(path);
  @override
  Future<Map<String, dynamic>> compareReference(String damaged, String reference) => JmtEngine.compareReference(damaged, reference);
  @override
  Future<Map<String, dynamic>> knownPair(String original, String encrypted) => JmtEngine.knownPair(original, encrypted);
  @override
  Future<RgbaImage?> frame(String path, double t, {int maxW = 640, int maxH = 360, bool tolerant = false}) =>
      JmtEngine.frame(path, t, maxW: maxW, maxH: maxH, tolerant: tolerant);
  @override
  Map<String, dynamic> plan(Map<String, dynamic> request) => JmtEngine.plan(request);
  @override
  String version() => JmtEngine.version();
}
