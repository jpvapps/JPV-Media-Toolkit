// Raw dart:ffi bindings for the C API in src/jmt_api.h (API version 1).
//
// Hand-written (no code generation) so the project builds without ffigen,
// following the pattern of the JPV Video Editor 1.1.0 engine bindings.
// Keep in sync with jmt_api.h.
import 'dart:ffi';
import 'dart:io';

import 'package:ffi/ffi.dart';

typedef _VoidStrN = Pointer<Utf8> Function();
typedef _IntN = Int32 Function();
typedef _IntD = int Function();
typedef _FreeN = Void Function(Pointer<Utf8>);
typedef _FreeD = void Function(Pointer<Utf8>);
typedef _IntVoidN = Void Function(Int32);
typedef _IntVoidD = void Function(int);
typedef _IntStrN = Pointer<Utf8> Function(Int32);
typedef _IntStrD = Pointer<Utf8> Function(int);
typedef _StrN = Pointer<Utf8> Function(Pointer<Utf8>);
typedef _Str2N = Pointer<Utf8> Function(Pointer<Utf8>, Pointer<Utf8>);
typedef _StrIntN = Pointer<Utf8> Function(Pointer<Utf8>, Int32);
typedef _StrIntD = Pointer<Utf8> Function(Pointer<Utf8>, int);
typedef _StringsN = Pointer<Utf8> Function(Pointer<Utf8>, Int64, Int64, Int32, Int32);
typedef _StringsD = Pointer<Utf8> Function(Pointer<Utf8>, int, int, int, int);
typedef _FrameN = Int32 Function(Pointer<Utf8>, Double, Int32, Int32, Int32, Pointer<Uint8>, Int32, Pointer<Int32>, Pointer<Int32>, Pointer<Double>);
typedef _FrameD = int Function(Pointer<Utf8>, double, int, int, int, Pointer<Uint8>, int, Pointer<Int32>, Pointer<Int32>, Pointer<Double>);
typedef _StepN = Pointer<Utf8> Function(Pointer<Utf8>, Double, Int32);
typedef _StepD = Pointer<Utf8> Function(Pointer<Utf8>, double, int);
typedef _JobStartN = Pointer<Void> Function(Pointer<Utf8>, Pointer<Utf8>);
typedef _PtrN = Pointer<Void> Function();
typedef _PtrVoidN = Void Function(Pointer<Void>);
typedef _PtrVoidD = void Function(Pointer<Void>);
typedef _PtrStrN = Pointer<Utf8> Function(Pointer<Void>);
typedef _PtrStrStrN = Pointer<Utf8> Function(Pointer<Void>, Pointer<Utf8>);
typedef _PtrOutN = Void Function(Pointer<Void>, Pointer<Double>);
typedef _PtrOutD = void Function(Pointer<Void>, Pointer<Double>);
typedef _PtrIntIntN = Void Function(Pointer<Void>, Int32, Int32);
typedef _PtrIntIntD = void Function(Pointer<Void>, int, int);
typedef _PtrDblN = Void Function(Pointer<Void>, Double);
typedef _PtrDblD = void Function(Pointer<Void>, double);
typedef _PFrameN = Int64 Function(Pointer<Void>, Pointer<Uint8>, Int32, Pointer<Int32>, Pointer<Int32>);
typedef _PFrameD = int Function(Pointer<Void>, Pointer<Uint8>, int, Pointer<Int32>, Pointer<Int32>);

/// Name of the native library file on the current platform.
String jmtLibraryName() {
  if (Platform.isWindows) return 'jmt_engine.dll';
  if (Platform.isMacOS) return 'libjmt_engine.dylib';
  return 'libjmt_engine.so';
}

/// Opens the native library. [overridePath] (or the environment variable
/// JMT_ENGINE_LIBRARY) is used by tests on a development machine.
DynamicLibrary openJmtLibrary([String? overridePath]) {
  final p = overridePath ?? Platform.environment['JMT_ENGINE_LIBRARY'];
  if (p != null && p.isNotEmpty) return DynamicLibrary.open(p);
  if (Platform.isWindows) {
    try {
      return DynamicLibrary.open('jmt_engine.dll'); // MSVC build
    } on ArgumentError {
      return DynamicLibrary.open('libjmt_engine.dll'); // MinGW build
    }
  }
  if (Platform.isAndroid || Platform.isLinux) return DynamicLibrary.open('libjmt_engine.so');
  if (Platform.isMacOS || Platform.isIOS) return DynamicLibrary.process();
  throw UnsupportedError('JPV Media Toolkit engine: unsupported platform');
}

/// Function table of the native engine.
class JmtBindings {
  JmtBindings(DynamicLibrary l)
      : version = l.lookupFunction<_VoidStrN, _VoidStrN>('jmt_version'),
        apiVersion = l.lookupFunction<_IntN, _IntD>('jmt_api_version'),
        freeString = l.lookupFunction<_FreeN, _FreeD>('jmt_free_string'),
        setHwDecoding = l.lookupFunction<_IntVoidN, _IntVoidD>('jmt_set_hw_decoding'),
        capabilities = l.lookupFunction<_IntStrN, _IntStrD>('jmt_capabilities'),
        inspect = l.lookupFunction<_StrN, _StrN>('jmt_inspect'),
        identify = l.lookupFunction<_StrN, _StrN>('jmt_identify'),
        mp4Structure = l.lookupFunction<_StrN, _StrN>('jmt_mp4_structure'),
        plan = l.lookupFunction<_StrN, _StrN>('jmt_plan'),
        analyzeVideo = l.lookupFunction<_StrIntN, _StrIntD>('jmt_analyze_video'),
        recommendRepair = l.lookupFunction<_StrN, _StrN>('jmt_recommend_repair'),
        compareReference = l.lookupFunction<_Str2N, _Str2N>('jmt_compare_reference'),
        knownPair = l.lookupFunction<_Str2N, _Str2N>('jmt_known_pair'),
        strings = l.lookupFunction<_StringsN, _StringsD>('jmt_strings'),
        xorCheck = l.lookupFunction<_StrN, _StrN>('jmt_xor_check'),
        frame = l.lookupFunction<_FrameN, _FrameD>('jmt_frame'),
        frameStep = l.lookupFunction<_StepN, _StepD>('jmt_frame_step'),
        jobStart = l.lookupFunction<_JobStartN, _JobStartN>('jmt_job_start'),
        jobProgress = l.lookupFunction<_PtrOutN, _PtrOutD>('jmt_job_progress'),
        jobStatus = l.lookupFunction<_PtrStrN, _PtrStrN>('jmt_job_status'),
        jobResult = l.lookupFunction<_PtrStrN, _PtrStrN>('jmt_job_result'),
        jobCancel = l.lookupFunction<_PtrVoidN, _PtrVoidD>('jmt_job_cancel'),
        jobFree = l.lookupFunction<_PtrVoidN, _PtrVoidD>('jmt_job_free'),
        playerCreate = l.lookupFunction<_PtrN, _PtrN>('jmt_player_create'),
        playerDestroy = l.lookupFunction<_PtrVoidN, _PtrVoidD>('jmt_player_destroy'),
        playerOpen = l.lookupFunction<_PtrStrStrN, _PtrStrStrN>('jmt_player_open'),
        playerSetPreviewSize = l.lookupFunction<_PtrIntIntN, _PtrIntIntD>('jmt_player_set_preview_size'),
        playerPlay = l.lookupFunction<_PtrVoidN, _PtrVoidD>('jmt_player_play'),
        playerPause = l.lookupFunction<_PtrVoidN, _PtrVoidD>('jmt_player_pause'),
        playerSeek = l.lookupFunction<_PtrDblN, _PtrDblD>('jmt_player_seek'),
        playerSetVolume = l.lookupFunction<_PtrDblN, _PtrDblD>('jmt_player_set_volume'),
        playerState = l.lookupFunction<_PtrOutN, _PtrOutD>('jmt_player_state'),
        playerFrame = l.lookupFunction<_PFrameN, _PFrameD>('jmt_player_frame');

  final Pointer<Utf8> Function() version;
  final int Function() apiVersion;
  final void Function(Pointer<Utf8>) freeString;
  final void Function(int) setHwDecoding;
  final Pointer<Utf8> Function(int) capabilities;
  final Pointer<Utf8> Function(Pointer<Utf8>) inspect;
  final Pointer<Utf8> Function(Pointer<Utf8>) identify;
  final Pointer<Utf8> Function(Pointer<Utf8>) mp4Structure;
  final Pointer<Utf8> Function(Pointer<Utf8>) plan;
  final Pointer<Utf8> Function(Pointer<Utf8>, int) analyzeVideo;
  final Pointer<Utf8> Function(Pointer<Utf8>) recommendRepair;
  final Pointer<Utf8> Function(Pointer<Utf8>, Pointer<Utf8>) compareReference;
  final Pointer<Utf8> Function(Pointer<Utf8>, Pointer<Utf8>) knownPair;
  final Pointer<Utf8> Function(Pointer<Utf8>, int, int, int, int) strings;
  final Pointer<Utf8> Function(Pointer<Utf8>) xorCheck;
  final int Function(Pointer<Utf8>, double, int, int, int, Pointer<Uint8>, int, Pointer<Int32>, Pointer<Int32>, Pointer<Double>) frame;
  final Pointer<Utf8> Function(Pointer<Utf8>, double, int) frameStep;
  final Pointer<Void> Function(Pointer<Utf8>, Pointer<Utf8>) jobStart;
  final void Function(Pointer<Void>, Pointer<Double>) jobProgress;
  final Pointer<Utf8> Function(Pointer<Void>) jobStatus;
  final Pointer<Utf8> Function(Pointer<Void>) jobResult;
  final void Function(Pointer<Void>) jobCancel;
  final void Function(Pointer<Void>) jobFree;
  final Pointer<Void> Function() playerCreate;
  final void Function(Pointer<Void>) playerDestroy;
  final Pointer<Utf8> Function(Pointer<Void>, Pointer<Utf8>) playerOpen;
  final void Function(Pointer<Void>, int, int) playerSetPreviewSize;
  final void Function(Pointer<Void>) playerPlay;
  final void Function(Pointer<Void>) playerPause;
  final void Function(Pointer<Void>, double) playerSeek;
  final void Function(Pointer<Void>, double) playerSetVolume;
  final void Function(Pointer<Void>, Pointer<Double>) playerState;
  final int Function(Pointer<Void>, Pointer<Uint8>, int, Pointer<Int32>, Pointer<Int32>) playerFrame;

  static JmtBindings? _instance;

  /// Bindings of the process (opened on first use, also inside isolates).
  static JmtBindings get instance => _instance ??= JmtBindings(openJmtLibrary());
}
