// Test double of the native engine: jobs advance in steps, can fail, be
// cancelled, and "write" their output the way the engine does
// (.part first, renamed when finished).
import 'dart:io';

import 'package:jmt_engine/jmt_engine.dart';
import 'package:media_toolkit/core.dart';

class FakeJob implements EngineJob {
  FakeJob(this.kind, this.request, this.engine);
  final String kind;
  final Map<String, dynamic> request;
  final FakeEngine engine;
  int step = 0;
  bool cancelled = false;
  Map<String, dynamic>? _result;

  bool get fails => engine.failInputs.contains(request['input']);

  @override
  JobProgress progress() {
    if (_result == null) {
      step++;
      final out = request['output'] as String?;
      if (cancelled) {
        if (out != null) File('$out.part').existsSync() ? File('$out.part').deleteSync() : null;
        _result = {'ok': false, 'cancelled': true, 'error': 'Cancelled'};
        return JobProgress(step / engine.steps, 0, null, 3, const {});
      }
      if (step == 1 && out != null) File('$out.part').writeAsStringSync('partial');
      if (step >= engine.steps) {
        if (fails) {
          if (out != null) File('$out.part').deleteSync();
          _result = {'ok': false, 'error': 'Simulated failure'};
        } else {
          if (out != null) File('$out.part').renameSync(out);
          _result = {'ok': true, 'output': out, 'bytes': 1234};
        }
      }
    }
    final st = _result == null ? 0 : (_result!['ok'] == true ? 1 : (_result!['cancelled'] == true ? 3 : 2));
    return JobProgress((step / engine.steps).clamp(0, 1), step * 0.1, 1, st, {'stage': 'Processing'});
  }

  @override
  Map<String, dynamic>? result() => _result;
  @override
  void cancel() => cancelled = true;
  @override
  void free() => engine.freed++;
}

class FakeEngine implements EngineGateway {
  int steps = 3;
  int freed = 0;
  final Set<String> failInputs = {};
  final List<FakeJob> started = [];

  @override
  EngineJob start(String kind, Map<String, dynamic> request) {
    final j = FakeJob(kind, request, this);
    started.add(j);
    return j;
  }

  @override
  Future<Map<String, dynamic>> inspect(String path) async => {'path': path, 'streams': []};
  @override
  Future<Map<String, dynamic>> identify(String path) async => {'classification': 'media'};
  @override
  Future<Map<String, dynamic>> recommendRepair(String path) async => {'strategy': 'remux'};
  @override
  Future<Map<String, dynamic>> capabilities({bool probeHardware = true}) async => {
        'video': [
          {
            'label': 'H.264',
            'codec': 'h264',
            'decode': true,
            'encode': true,
            'encoders': [
              {'name': 'libopenh264', 'hardware': false, 'available': true},
              {'name': 'h264_nvenc', 'hardware': true, 'available': false, 'tested': false},
            ]
          }
        ],
        'audio': [],
        'engine': {'license': 'LGPL-2.1-or-later'},
      };
  @override
  Future<Map<String, dynamic>> mp4Structure(String path) async => {'isoLike': false};
  @override
  Future<Map<String, dynamic>> compareReference(String damaged, String reference) async => {'compatible': true};
  @override
  Future<Map<String, dynamic>> knownPair(String original, String encrypted) async => {'ok': true};
  @override
  Future<RgbaImage?> frame(String path, double t, {int maxW = 640, int maxH = 360, bool tolerant = false}) async => null;
  @override
  Map<String, dynamic> plan(Map<String, dynamic> request) => {'feasible': true, 'width': 854, 'height': 480, 'videoKbps': 150, 'audioKbps': 64, 'expectedQuality': 'low', 'warnings': []};
  @override
  String version() => 'fake 1.0';
}
