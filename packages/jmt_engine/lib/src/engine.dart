// High-level Dart API of the JPV Media Toolkit engine.
//
// Every analysis call runs in a background isolate (Isolate.run) so the UI
// never blocks; long operations are native jobs (own thread) that are polled
// for progress. Nothing here writes to an input file: every output is written
// as <name>.part, fully validated and only then renamed.
import 'dart:async';
import 'dart:convert';
import 'dart:ffi';
import 'dart:isolate';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'bindings.dart';

JmtBindings get _b => JmtBindings.instance;

Map<String, dynamic> _take(Pointer<Utf8> p) {
  if (p == nullptr) return <String, dynamic>{};
  try {
    final s = p.toDartString();
    final v = jsonDecode(s);
    return v is Map<String, dynamic> ? v : <String, dynamic>{'value': v};
  } finally {
    JmtBindings.instance.freeString(p);
  }
}

Map<String, dynamic> _call1(Pointer<Utf8> Function(Pointer<Utf8>) f, String a) {
  final pa = a.toNativeUtf8();
  try {
    return _take(f(pa));
  } finally {
    malloc.free(pa);
  }
}

Map<String, dynamic> _call2(Pointer<Utf8> Function(Pointer<Utf8>, Pointer<Utf8>) f, String a, String b) {
  final pa = a.toNativeUtf8(), pb = b.toNativeUtf8();
  try {
    return _take(f(pa, pb));
  } finally {
    malloc.free(pa);
    malloc.free(pb);
  }
}

/// Overwrites a native string with zeros before it is freed (used for
/// requests that contain a key or password).
void _wipeAndFree(Pointer<Utf8> p) {
  final n = p.length;
  final bytes = p.cast<Uint8>().asTypedList(n);
  for (var i = 0; i < n; i++) {
    bytes[i] = 0;
  }
  malloc.free(p);
}

/// An RGBA image (straight alpha) returned by the frame functions.
class RgbaImage {
  RgbaImage(this.width, this.height, this.pixels, {this.time});
  final int width;
  final int height;
  final Uint8List pixels;

  /// Presentation time of the decoded frame (seconds), when known.
  final double? time;
}

/// Native engine: capability report, inspection, identification, planning,
/// repair analysis and frames.
class JmtEngine {
  JmtEngine._();

  /// Engine version string (includes the libavcodec version).
  static String version() => _b.version().toDartString();

  /// C API version; the app refuses to start with a different major version.
  static int apiVersion() => _b.apiVersion();

  /// API version this Dart package was written for.
  static const int expectedApiVersion = 1;

  /// Hardware decoding for previews and analysis (DXVA2 / D3D11VA on Windows,
  /// MediaCodec on Android). Always falls back to software decoding.
  static void setHardwareDecoding(bool on) => _b.setHwDecoding(on ? 1 : 0);

  /// Codec, container and hardware capability report of this build.
  /// With [probeHardware] the hardware encoders are opened once to check that
  /// they really work on this device (takes a few seconds).
  static Future<Map<String, dynamic>> capabilities({bool probeHardware = true}) =>
      Isolate.run(() => _take(JmtBindings.instance.capabilities(probeHardware ? 1 : 0)));

  /// Full technical information (streams, codecs, colour, HDR, rotation,
  /// metadata, chapters) plus a beginner summary.
  static Future<Map<String, dynamic>> inspect(String path) => Isolate.run(() => _call1(JmtBindings.instance.inspect, path));

  /// Identifies a file by content (signatures, structures, entropy), not by
  /// its extension. Works on unknown and damaged files.
  static Future<Map<String, dynamic>> identify(String path) => Isolate.run(() => _call1(JmtBindings.instance.identify, path));

  /// MP4 / MOV box tree (also of damaged files).
  static Future<Map<String, dynamic>> mp4Structure(String path) => Isolate.run(() => _call1(JmtBindings.instance.mp4Structure, path));

  /// Encoding plan (resolution, bitrates, feasibility) for a request; fast.
  static Map<String, dynamic> plan(Map<String, dynamic> request) => _call1(_b.plan, jsonEncode(request));

  /// Motion / brightness analysis used for target-size planning.
  static Future<Map<String, dynamic>> analyzeVideo(String path, {int samples = 24}) => Isolate.run(() {
        final p = path.toNativeUtf8();
        try {
          return _take(JmtBindings.instance.analyzeVideo(p, samples));
        } finally {
          malloc.free(p);
        }
      });

  /// Recommended repair strategy with the evidence it is based on.
  static Future<Map<String, dynamic>> recommendRepair(String path) => Isolate.run(() => _call1(JmtBindings.instance.recommendRepair, path));

  /// Checks whether a reference video matches a damaged one (codec, profile,
  /// resolution, audio) for reference-assisted reconstruction.
  static Future<Map<String, dynamic>> compareReference(String damaged, String reference) =>
      Isolate.run(() => _call2(JmtBindings.instance.compareReference, damaged, reference));

  /// Compares an original with its protected copy (known-pair analysis).
  static Future<Map<String, dynamic>> knownPair(String original, String encrypted) =>
      Isolate.run(() => _call2(JmtBindings.instance.knownPair, original, encrypted));

  /// Readable text strings inside a file region.
  static Future<Map<String, dynamic>> strings(String path, {int offset = 0, int length = 1 << 20, int minLength = 5, int maxCount = 400}) =>
      Isolate.run(() {
        final p = path.toNativeUtf8();
        try {
          return _take(JmtBindings.instance.strings(p, offset, length, minLength, maxCount));
        } finally {
          malloc.free(p);
        }
      });

  /// Detects simple XOR obfuscation of a media file.
  static Future<Map<String, dynamic>> xorCheck(String path) => Isolate.run(() => _call1(JmtBindings.instance.xorCheck, path));

  /// Decodes the frame at [t] seconds scaled to fit [maxW] x [maxH].
  /// [tolerant] keeps decoding through damage (for repair previews).
  static Future<RgbaImage?> frame(String path, double t, {int maxW = 640, int maxH = 360, bool tolerant = false}) => Isolate.run(() {
        final b = JmtBindings.instance;
        final cap = maxW * maxH * 4;
        final buf = malloc<Uint8>(cap);
        final w = malloc<Int32>(), h = malloc<Int32>();
        final at = malloc<Double>();
        final p = path.toNativeUtf8();
        try {
          final r = b.frame(p, t, maxW, maxH, tolerant ? 1 : 0, buf, cap, w, h, at);
          if (r != 0 || w.value <= 0 || h.value <= 0) return null;
          return RgbaImage(w.value, h.value, Uint8List.fromList(buf.asTypedList(w.value * h.value * 4)), time: at.value);
        } finally {
          malloc.free(p);
          malloc.free(buf);
          malloc.free(w);
          malloc.free(h);
          malloc.free(at);
        }
      });

  /// Time of the previous (-1) or next (+1) frame relative to [t].
  static Future<Map<String, dynamic>> frameStep(String path, double t, int direction) => Isolate.run(() {
        final p = path.toNativeUtf8();
        try {
          return _take(JmtBindings.instance.frameStep(p, t, direction));
        } finally {
          malloc.free(p);
        }
      });
}

/// Progress of a native job.
class JobProgress {
  JobProgress(this.fraction, this.elapsed, this.eta, this.state, this.status);

  /// 0..1
  final double fraction;

  /// seconds
  final double elapsed;

  /// seconds, or null when unknown
  final double? eta;

  /// 0 running, 1 done, 2 failed, 3 cancelled
  final int state;

  /// Current stage and extra values reported by the engine.
  final Map<String, dynamic> status;

  bool get running => state == 0;
  String get stage => (status['stage'] as String?) ?? '';
}

/// Job kinds accepted by [JmtJob.start].
abstract final class JobKind {
  static const convert = 'convert';
  static const health = 'health';
  static const repair = 'repair';
  static const reconstruct = 'reconstruct';
  static const recover = 'recover';
  static const decoder = 'decoder';
  static const frames = 'frames';
  static const investigate = 'investigate';
  static const decrypt = 'decrypt';
  static const hash = 'hash';
  static const validate = 'validate';
  static const all = [convert, health, repair, reconstruct, recover, decoder, frames, investigate, decrypt, hash, validate];
}

/// A long-running native operation (conversion, compression, repair, ...).
/// Runs on its own native thread; poll [progress] or await [wait].
class JmtJob {
  JmtJob._(this.kind, this._h);
  final String kind;
  Pointer<Void> _h;
  Map<String, dynamic>? _result;

  /// Starts a job. Throws [ArgumentError] for an unknown kind.
  /// For [JobKind.decrypt] the native copy of the request (which contains the
  /// key or password) is wiped as soon as the engine has taken it.
  static JmtJob start(String kind, Map<String, dynamic> request) {
    final k = kind.toNativeUtf8();
    final r = jsonEncode(request).toNativeUtf8();
    try {
      final h = _b.jobStart(k, r);
      if (h == nullptr) throw ArgumentError.value(kind, 'kind', 'unknown job kind');
      return JmtJob._(kind, h);
    } finally {
      malloc.free(k);
      _wipeAndFree(r);
    }
  }

  bool get isFreed => _h == nullptr;

  JobProgress progress() {
    if (_h == nullptr) return JobProgress(1, 0, 0, _result?['ok'] == true ? 1 : 2, const {});
    final out = malloc<Double>(4);
    try {
      _b.jobProgress(_h, out);
      final st = _take(_b.jobStatus(_h));
      final eta = out[2];
      return JobProgress(out[0], out[1], eta < 0 ? null : eta, out[3].round(), st);
    } finally {
      malloc.free(out);
    }
  }

  /// Result JSON (null while running).
  Map<String, dynamic>? result() {
    if (_result != null) return _result;
    if (_h == nullptr) return null;
    final p = _b.jobResult(_h);
    if (p == nullptr) return null;
    final r = _take(p);
    if (r.isEmpty) return null;
    return _result = r;
  }

  void cancel() {
    if (_h != nullptr) _b.jobCancel(_h);
  }

  /// Polls until the job ends; returns the result and frees the job.
  Future<Map<String, dynamic>> wait({void Function(JobProgress)? onProgress, Duration interval = const Duration(milliseconds: 200)}) async {
    while (true) {
      final p = progress();
      onProgress?.call(p);
      if (!p.running) break;
      await Future<void>.delayed(interval);
    }
    final r = result() ?? <String, dynamic>{'ok': false, 'error': 'The engine returned no result.'};
    free();
    return r;
  }

  /// Releases the native job (cancels it first when still running; the
  /// engine waits for the worker thread and removes its .part file).
  void free() {
    if (_h == nullptr) return;
    _b.jobFree(_h);
    _h = nullptr;
  }
}

/// Player state snapshot.
class PlayerState {
  PlayerState(List<double> v)
      : position = v[0],
        duration = v[1],
        playing = v[2] > 0.5,
        peakL = v[3],
        peakR = v[4],
        frameSeq = v[6].round(),
        audioOk = v[8] > 0.5;
  final double position;
  final double duration;
  final bool playing;
  final double peakL;
  final double peakR;
  final int frameSeq;
  final bool audioOk;
}

/// Preview player (the JPV Video Editor 1.1.0 player, reused unchanged).
/// Plays a file without modifying it.
class JmtPlayer {
  JmtPlayer() : _h = _b.playerCreate();
  Pointer<Void> _h;
  Pointer<Uint8>? _buf;
  int _cap = 0;
  int _lastSeq = 0;
  final Pointer<Int32> _w = malloc<Int32>(), _hh = malloc<Int32>();
  final Pointer<Double> _st = malloc<Double>(9);

  /// Opens [path]. Returns null on success or an error message.
  String? open(String path, {required bool hasVideo, required double duration, int width = 0, int height = 0, int audioStream = -1}) {
    final m = jsonEncode({'path': path, 'hasVideo': hasVideo, 'duration': duration, 'width': width, 'height': height, 'audioStream': audioStream});
    final p = m.toNativeUtf8();
    try {
      final r = _b.playerOpen(_h, p);
      if (r == nullptr) return null;
      final e = _take(r);
      return (e['error'] as String?) ?? 'Cannot open the file for preview.';
    } finally {
      malloc.free(p);
    }
  }

  void setPreviewSize(int w, int h) => _b.playerSetPreviewSize(_h, w, h);
  void play() => _b.playerPlay(_h);
  void pause() => _b.playerPause(_h);
  void seek(double t) => _b.playerSeek(_h, t);
  void setVolume(double v) => _b.playerSetVolume(_h, v);

  PlayerState state() {
    _b.playerState(_h, _st);
    return PlayerState(List<double>.generate(9, (i) => _st[i]));
  }

  /// Latest frame, or null when it has not changed since the last call.
  /// [maxW] x [maxH] must be at least the preview size set with [setPreviewSize].
  RgbaImage? frame(int maxW, int maxH) {
    final need = maxW * maxH * 4;
    if (_cap < need) {
      if (_buf != null) malloc.free(_buf!);
      _buf = malloc<Uint8>(need);
      _cap = need;
    }
    final seq = _b.playerFrame(_h, _buf!, _cap, _w, _hh);
    if (seq <= 0 || seq == _lastSeq || _w.value <= 0 || _w.value * _hh.value * 4 > _cap) return null;
    _lastSeq = seq;
    return RgbaImage(_w.value, _hh.value, Uint8List.fromList(_buf!.asTypedList(_w.value * _hh.value * 4)));
  }

  void dispose() {
    if (_h == nullptr) return;
    _b.playerDestroy(_h);
    _h = nullptr;
    if (_buf != null) malloc.free(_buf!);
    malloc.free(_w);
    malloc.free(_hh);
    malloc.free(_st);
  }
}
